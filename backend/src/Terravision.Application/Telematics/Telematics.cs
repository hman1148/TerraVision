using System.Collections.Concurrent;
using Terravision.Domain;
using Terravision.Application.Weather;

namespace Terravision.Application.Telematics;

/// <summary>
/// A safety event detected by the telematics vendor's own hardware (camera AI, accelerometer),
/// kept alongside its raw label so nothing the vendor reports is lost when it doesn't map cleanly.
/// </summary>
public sealed record VendorSafetyEvent(
    string Vendor,
    string VendorEventId,
    string VehicleId,
    DateTimeOffset At,
    string Label,
    SafetyEventType? MappedType,
    bool IsCollision,
    double? Latitude,
    double? Longitude,
    double? MaxAccelerationG,
    string? DetailUrl);

public sealed record TelematicsWeatherObservation(string VehicleId, WeatherObservation Observation);

public sealed record TelematicsBatch(IReadOnlyList<TelemetryPoint> Points, IReadOnlyList<VendorSafetyEvent> SafetyEvents)
{
    public IReadOnlyList<TelematicsWeatherObservation> Weather { get; init; } = [];
}

/// <summary>
/// One connection to a telematics provider. Terravision sits on top of whatever hardware a fleet
/// already runs (Samsara, Motive, or a generic push into /api/v1/telemetry), so a mixed fleet is a
/// set of sources feeding the same pipeline.
/// </summary>
public interface ITelematicsSource
{
    string Name { get; }
    string Vendor { get; }
    /// <summary>Minimum time between polls the vendor allows (Samsara asks for no more often than every 5 s).</summary>
    TimeSpan MinInterval { get; }
    Task<TelematicsBatch> PollAsync(CancellationToken ct);
}

/// <summary>
/// Maps vendor vehicle ids to Terravision vehicle ids. Explicit entries win (configure them when the
/// same truck appears under different ids in two systems); otherwise the vendor's vehicle name is
/// used, normalised, so "Truck 201" in Samsara and "truck-201" in Motive meet as the same truck.
/// </summary>
public sealed class VehicleIdMap
{
    private readonly ConcurrentDictionary<string, string> _explicit = new(StringComparer.OrdinalIgnoreCase);

    public VehicleIdMap(IEnumerable<KeyValuePair<string, string>>? entries = null)
    {
        foreach (var (k, v) in entries ?? []) _explicit[k] = v;
    }

    public void Set(string vendor, string vendorVehicleId, string vehicleId) => _explicit[$"{vendor}:{vendorVehicleId}"] = vehicleId;

    public string Resolve(string vendor, string vendorVehicleId, string? vendorName)
    {
        if (_explicit.TryGetValue($"{vendor}:{vendorVehicleId}", out var id)) return id;
        if (!string.IsNullOrWhiteSpace(vendorName)) return Normalise(vendorName);
        return $"{vendor}-{vendorVehicleId}";
    }

    public static string Normalise(string name)
    {
        var chars = name.Trim().ToLowerInvariant().Select(c => char.IsLetterOrDigit(c) ? c : '-').ToArray();
        var s = new string(chars);
        while (s.Contains("--")) s = s.Replace("--", "-");
        return s.Trim('-');
    }

    public IReadOnlyDictionary<string, string> Entries => _explicit;
}

public sealed record SourceStatus(
    string Name,
    string Vendor,
    bool Enabled,
    DateTimeOffset? LastPollAt,
    DateTimeOffset? LastSuccessAt,
    string? LastError,
    long PointsIngested,
    long SafetyEventsIngested,
    int VehiclesSeen,
    DateTimeOffset? NewestDataAt,
    double? DataLagSeconds,
    int ConsecutiveFailures);

/// <summary>Live health of every telematics source, for the Integrations page.</summary>
public sealed class TelematicsStatusBoard(TimeProvider clock)
{
    private sealed class Entry
    {
        public required string Vendor;
        public bool Enabled = true;
        public DateTimeOffset? LastPoll, LastSuccess, Newest;
        public string? Error;
        public long Points, Events;
        public int Failures;
        public readonly HashSet<string> Vehicles = new();
    }

    private readonly ConcurrentDictionary<string, Entry> _entries = new();

    public void Register(string name, string vendor, bool enabled = true) =>
        _entries.AddOrUpdate(name, _ => new Entry { Vendor = vendor, Enabled = enabled }, (_, e) =>
        {
            e.Enabled = enabled;
            return e;
        });

    public void Success(string name, TelematicsBatch batch)
    {
        if (!_entries.TryGetValue(name, out var e)) return;
        lock (e)
        {
            e.LastPoll = e.LastSuccess = clock.GetUtcNow();
            e.Error = null;
            e.Failures = 0;
            e.Points += batch.Points.Count;
            e.Events += batch.SafetyEvents.Count;
            foreach (var p in batch.Points)
            {
                e.Vehicles.Add(p.VehicleId);
                if (e.Newest is null || p.Timestamp > e.Newest) e.Newest = p.Timestamp;
            }
        }
    }

    public void Failure(string name, string error)
    {
        if (!_entries.TryGetValue(name, out var e)) return;
        lock (e)
        {
            e.LastPoll = clock.GetUtcNow();
            e.Error = error;
            e.Failures++;
        }
    }

    public IReadOnlyList<SourceStatus> Snapshot()
    {
        var now = clock.GetUtcNow();
        return _entries.Select(kv =>
        {
            var e = kv.Value;
            lock (e)
                return new SourceStatus(kv.Key, e.Vendor, e.Enabled, e.LastPoll, e.LastSuccess, e.Error, e.Points, e.Events,
                    e.Vehicles.Count, e.Newest, e.Newest is { } n ? Math.Round((now - n).TotalSeconds, 1) : null, e.Failures);
        }).OrderBy(s => s.Name).ToList();
    }
}

/// <summary>Thrown by sources when the vendor rate-limits; the poller waits RetryAfter before trying again.</summary>
public sealed class TelematicsRateLimitedException(TimeSpan retryAfter) : Exception($"rate limited, retry after {retryAfter.TotalSeconds:0} s")
{
    public TimeSpan RetryAfter { get; } = retryAfter;
}
