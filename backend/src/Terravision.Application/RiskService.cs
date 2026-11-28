using Terravision.Application.Detection;
using Terravision.Application.Features;
using Terravision.Application.Models;
using Terravision.Application.State;
using Terravision.Domain;

namespace Terravision.Application;

public sealed record IngestResult(int Accepted, int Rejected, IReadOnlyList<SafetyEvent> Events);

public sealed record ScorePoint(DateTimeOffset At, int Score, RiskBand Band, double Probability, bool InsufficientData);

public sealed record TrackPoint(DateTimeOffset At, double Latitude, double Longitude, double SpeedMps);

/// <summary>
/// Use cases: ingest telematics and vision observations, detect events, score risk, and raise an
/// alert when a vehicle escalates into High or Critical.
/// </summary>
public sealed class RiskService(
    IVehicleStateStore store,
    SafetyEventDetector detector,
    FeatureBuilder features,
    IRiskModel model,
    IAlertSink alerts,
    RiskOptions options,
    TimeProvider clock,
    IFleetNotifier? notifier = null)
{
    private readonly IFleetNotifier _notifier = notifier ?? NullFleetNotifier.Instance;

    /// <summary>Score span in log-odds that maps onto 0–100 above the clean-driver baseline.</summary>
    public const double ScoreSpanLogOdds = 5.0;

    public IngestResult IngestTelemetry(IEnumerable<TelemetryPoint> batch)
    {
        int accepted = 0, rejected = 0;
        var events = new List<SafetyEvent>();
        foreach (var group in batch.GroupBy(p => p.VehicleId))
        {
            var state = store.GetOrAdd(group.Key);
            lock (state.Gate)
            {
                foreach (var p in group.OrderBy(p => p.Timestamp))
                {
                    // Detection needs ordered samples; late or duplicate points are rejected
                    // rather than silently corrupting derived acceleration.
                    if (!IsValid(p) || (state.Points.Count > 0 && p.Timestamp <= state.Points[^1].Timestamp))
                    {
                        rejected++;
                        continue;
                    }
                    state.Points.Add(p);
                    var found = detector.Process(p, state.Detector).ToList();
                    state.Events.AddRange(found);
                    events.AddRange(found);
                    accepted++;
                }
                state.Prune(Cutoff(state));
            }
        }
        return new IngestResult(accepted, rejected, events);
    }

    public IReadOnlyList<SafetyEvent> IngestVision(VisionObservation obs)
    {
        var state = store.GetOrAdd(obs.VehicleId);
        lock (state.Gate)
        {
            state.Vision.Add(obs);
            if (state.Vision.Count > 1 && state.Vision[^2].Timestamp > obs.Timestamp)
                state.Vision.Sort((a, b) => a.Timestamp.CompareTo(b.Timestamp));
            var found = detector.Process(obs, state.Detector).ToList();
            state.Events.AddRange(found);
            state.Prune(Cutoff(state));
            return found;
        }
    }

    /// <summary>
    /// Safety events reported by a telematics vendor (already detected on their hardware). Duplicates
    /// (same type and timestamp) are ignored, so re-delivered feed pages are harmless.
    /// </summary>
    public IReadOnlyList<SafetyEvent> IngestVendorEvents(IEnumerable<SafetyEvent> events)
    {
        var added = new List<SafetyEvent>();
        foreach (var group in events.GroupBy(e => e.VehicleId))
        {
            var state = store.GetOrAdd(group.Key);
            lock (state.Gate)
            {
                foreach (var e in group)
                {
                    if (state.Events.Any(x => x.Type == e.Type && x.Timestamp == e.Timestamp && x.Source == e.Source)) continue;
                    state.Events.Add(e);
                    added.Add(e);
                }
                state.Events.Sort((a, b) => a.Timestamp.CompareTo(b.Timestamp));
                state.Prune(Cutoff(state));
            }
        }
        return added;
    }

    public async Task<RiskAssessment?> AssessAsync(string vehicleId, CancellationToken ct = default)
    {
        var state = store.Find(vehicleId);
        if (state is null) return null;

        RiskAssessment assessment;
        RiskBand? previous;
        lock (state.Gate)
        {
            var asOf = state.Points.Count > 0 ? Max(state.Points[^1].Timestamp, LastVision(state)) : clock.GetUtcNow();
            assessment = Score(state, asOf);
            previous = state.LastAssessment?.Band;
            state.LastAssessment = assessment;
        }

        if (!assessment.InsufficientData && assessment.Band >= RiskBand.High && assessment.Band > (previous ?? RiskBand.Low))
        {
            await alerts.PublishAsync(new RiskAlert(Guid.NewGuid().ToString("N"), vehicleId, clock.GetUtcNow(), previous ?? RiskBand.Low,
                assessment.Band, assessment.Score, assessment.Drivers.Take(3).ToList()), ct);
        }
        await _notifier.AssessmentUpdatedAsync(assessment, ct);
        return assessment;
    }

    /// <summary>
    /// Score timeline recomputed from the stored window at fixed steps, so it is the same whether
    /// data arrived live or was replayed. Each point uses only data up to that time.
    /// </summary>
    public IReadOnlyList<ScorePoint> History(string vehicleId, double hours, int stepMinutes)
    {
        var state = store.Find(vehicleId);
        if (state is null) return Array.Empty<ScorePoint>();
        lock (state.Gate)
        {
            if (state.Points.Count == 0) return Array.Empty<ScorePoint>();
            var end = state.Points[^1].Timestamp;
            var start = Max(end.AddHours(-hours), state.Points[0].Timestamp);
            var step = TimeSpan.FromMinutes(Math.Max(1, stepMinutes));
            var result = new List<ScorePoint>();
            for (var t = start + step; t <= end + TimeSpan.FromSeconds(1); t += step)
            {
                var a = Score(state, t);
                result.Add(new ScorePoint(t, a.Score, a.Band, a.Probability, a.InsufficientData));
            }
            return result;
        }
    }

    /// <summary>Positions downsampled to one per <paramref name="stepSeconds"/>, oldest first.</summary>
    public IReadOnlyList<TrackPoint> Track(string vehicleId, int stepSeconds = 30, double hours = 12)
    {
        var state = store.Find(vehicleId);
        if (state is null) return Array.Empty<TrackPoint>();
        lock (state.Gate)
        {
            if (state.Points.Count == 0) return Array.Empty<TrackPoint>();
            var from = state.Points[^1].Timestamp.AddHours(-hours);
            var result = new List<TrackPoint>();
            var next = DateTimeOffset.MinValue;
            foreach (var p in state.Points)
            {
                if (p.Timestamp < from || p.Timestamp < next) continue;
                result.Add(new TrackPoint(p.Timestamp, p.Latitude, p.Longitude, p.SpeedMps));
                next = p.Timestamp.AddSeconds(stepSeconds);
            }
            var last = state.Points[^1];
            if (result.Count == 0 || result[^1].At != last.Timestamp)
                result.Add(new TrackPoint(last.Timestamp, last.Latitude, last.Longitude, last.SpeedMps));
            return result;
        }
    }

    public TrackPoint? LastPosition(string vehicleId)
    {
        var state = store.Find(vehicleId);
        if (state is null) return null;
        lock (state.Gate)
        {
            if (state.Points.Count == 0) return null;
            var p = state.Points[^1];
            return new TrackPoint(p.Timestamp, p.Latitude, p.Longitude, p.SpeedMps);
        }
    }

    /// <summary>Events across the fleet, newest first. Used by the map.</summary>
    public IReadOnlyList<SafetyEvent> FleetEvents(DateTimeOffset? since, int limit)
    {
        var all = new List<SafetyEvent>();
        foreach (var s in store.All())
            lock (s.Gate)
                all.AddRange(s.Events.Where(e => since is null || e.Timestamp >= since));
        return all.OrderByDescending(e => e.Timestamp).Take(limit).ToList();
    }

    private RiskAssessment Score(VehicleState state, DateTimeOffset asOf)
    {
        var f = features.Build(state.VehicleId, asOf, state.Points, state.Vision, state.Events);
        var output = model.Predict(f);
        var score = (int)Math.Round(Math.Clamp((output.LogOdds - model.BaselineLogOdds) / ScoreSpanLogOdds, 0, 1) * 100);
        return new RiskAssessment(state.VehicleId, asOf, output.Probability, score, BandFor(score),
            output.Drivers, f, model.Version, f.InsufficientExposure);
    }

    public async Task<IReadOnlyList<RiskAssessment>> AssessFleetAsync(int top, CancellationToken ct = default)
    {
        var results = new List<RiskAssessment>();
        foreach (var s in store.All())
        {
            ct.ThrowIfCancellationRequested();
            if (await AssessAsync(s.VehicleId, ct) is { } a) results.Add(a);
        }
        return results.OrderByDescending(a => a.Score).ThenBy(a => a.VehicleId).Take(top).ToList();
    }

    public IReadOnlyList<SafetyEvent> Events(string vehicleId, DateTimeOffset? since = null)
    {
        var state = store.Find(vehicleId);
        if (state is null) return Array.Empty<SafetyEvent>();
        lock (state.Gate)
            return state.Events.Where(e => since is null || e.Timestamp >= since).OrderByDescending(e => e.Timestamp).ToList();
    }

    public static RiskBand BandFor(int score) => score switch
    {
        < 25 => RiskBand.Low,
        < 50 => RiskBand.Moderate,
        < 75 => RiskBand.High,
        _ => RiskBand.Critical,
    };

    // Relative to the vehicle's newest data, not the wall clock, so historical replays and
    // backfills keep their window.
    private DateTimeOffset Cutoff(VehicleState s)
    {
        var newest = Max(s.Points.Count > 0 ? s.Points[^1].Timestamp : DateTimeOffset.MinValue, LastVision(s));
        return newest == DateTimeOffset.MinValue ? newest : newest.AddHours(-options.RetentionHours);
    }

    private static DateTimeOffset LastVision(VehicleState s) =>
        s.Vision.Count > 0 ? s.Vision[^1].Timestamp : DateTimeOffset.MinValue;

    private static DateTimeOffset Max(DateTimeOffset a, DateTimeOffset b) => a > b ? a : b;

    private static bool IsValid(TelemetryPoint p) =>
        !string.IsNullOrWhiteSpace(p.VehicleId)
        && p.SpeedMps is >= 0 and < 70          // < ~155 mph: anything above is a sensor fault
        && p.Latitude is >= -90 and <= 90
        && p.Longitude is >= -180 and <= 180;
}
