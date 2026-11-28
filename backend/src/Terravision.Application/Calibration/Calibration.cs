using System.Text.Json;

namespace Terravision.Application.Calibration;

/// <summary>
/// One resolved prediction: what the physics engine scored for a mechanism on a stretch of road, and
/// whether a near miss or an incident of that kind actually happened there on that pass. Near misses
/// count as positives on purpose: crashes are rare, near misses outnumber them several to one, and
/// they show risk earlier. The calibrated number is therefore "chance of a near miss or worse".
/// </summary>
public sealed record CalibrationObservation(
    string Mechanism,
    string? RouteId,
    int? SegmentIndex,
    double Predicted,
    bool Occurred,
    DateTimeOffset At,
    string Source,              // "pilot" (live predictions resolved by outcomes), "import", "simulated"
    string? VehicleId = null,
    string? CaseId = null,
    string? OutcomeKind = null); // incident | near_miss | none

public sealed record ReliabilityBin(double From, double To, int Count, double MeanPredicted, double MeanCalibrated, double ObservedRate);

public sealed record MechanismCalibration(
    string Mechanism,
    string Status,              // uncalibrated | provisional | calibrated
    int Observations,
    int Positives,
    double Slope,               // a in sigmoid(a * logit(p) + b); 1 and 0 = trust the physics score as is
    double Intercept,
    double BrierRaw,
    double BrierCalibrated,
    double LogLossRaw,
    double LogLossCalibrated,
    IReadOnlyList<ReliabilityBin> Bins,
    IReadOnlyDictionary<string, double> RouteOffsets);

public sealed record CalibratedValue(double Raw, double Calibrated, string Status);

/// <summary>
/// Fits a per-mechanism Platt scaling (logistic regression on the logit of the physics score) with a
/// prior centred on "no change" (slope 1, intercept 0), plus a per-route offset shrunk toward zero.
/// With little data the prior dominates and predictions pass through almost unchanged; as resolved
/// outcomes accumulate, the fleet's own history takes over. Corridor-specific, fleet-specific data
/// is the part a competitor can't copy.
/// </summary>
public sealed class Calibrator
{
    public const int MinForProvisional = 50, MinPositivesProvisional = 5;
    public const int MinForCalibrated = 300, MinPositivesCalibrated = 30;

    private readonly List<CalibrationObservation> _obs = new();
    private readonly object _gate = new();
    private Dictionary<string, MechanismCalibration>? _fits;
    private readonly string? _path;
    private static readonly JsonSerializerOptions Json = new(JsonSerializerDefaults.Web);

    public Calibrator(string? path = null)
    {
        _path = path;
        if (_path is null) return;
        Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(_path))!);
        if (!File.Exists(_path)) return;
        foreach (var line in File.ReadLines(_path))
            if (!string.IsNullOrWhiteSpace(line) && JsonSerializer.Deserialize<CalibrationObservation>(line, Json) is { } o)
                _obs.Add(o);
    }

    public int Count
    {
        get
        {
            lock (_gate) return _obs.Count;
        }
    }

    public void Add(IEnumerable<CalibrationObservation> observations)
    {
        lock (_gate)
        {
            var list = observations.Where(o => o.Predicted is >= 0 and <= 1).ToList();
            _obs.AddRange(list);
            _fits = null;
            if (_path is not null && list.Count > 0)
                File.AppendAllLines(_path, list.Select(o => JsonSerializer.Serialize(o, Json)));
        }
    }

    public void Clear(string? source = null)
    {
        lock (_gate)
        {
            if (source is null) _obs.Clear();
            else _obs.RemoveAll(o => o.Source == source);
            _fits = null;
            if (_path is not null) File.WriteAllLines(_path, _obs.Select(o => JsonSerializer.Serialize(o, Json)));
        }
    }

    public IReadOnlyList<CalibrationObservation> Observations(int limit = 1000)
    {
        lock (_gate) return _obs.TakeLast(limit).ToList();
    }

    public IReadOnlyDictionary<string, MechanismCalibration> Fits()
    {
        lock (_gate)
        {
            if (_fits is not null) return _fits;
            _fits = _obs.GroupBy(o => o.Mechanism).ToDictionary(g => g.Key, g => Fit(g.Key, g.ToList()));
            return _fits;
        }
    }

    public CalibratedValue Apply(string mechanism, string? routeId, double raw)
    {
        raw = Math.Clamp(raw, 0, 1);
        if (!Fits().TryGetValue(mechanism, out var f) || f.Status == "uncalibrated") return new(raw, raw, "uncalibrated");
        var offset = routeId is not null && f.RouteOffsets.TryGetValue(routeId, out var c) ? c : 0;
        return new(raw, Sigmoid(f.Slope * Logit(raw) + f.Intercept + offset), f.Status);
    }

    // ------------------------------------------------------------------ fitting

    public static MechanismCalibration Fit(string mechanism, IReadOnlyList<CalibrationObservation> obs)
    {
        var n = obs.Count;
        var pos = obs.Count(o => o.Occurred);
        var status = n >= MinForCalibrated && pos >= MinPositivesCalibrated ? "calibrated"
            : n >= MinForProvisional && pos >= MinPositivesProvisional ? "provisional" : "uncalibrated";

        var x = obs.Select(o => Logit(o.Predicted)).ToArray();
        var y = obs.Select(o => o.Occurred ? 1.0 : 0.0).ToArray();

        // MAP logistic regression, Newton's method. Priors: slope ~ N(1, 0.5^2), intercept ~ N(0, 1^2).
        double a = 1, b = 0;
        const double precA = 1 / 0.25, precB = 1 / 1.0;
        for (var it = 0; it < 50; it++)
        {
            double ga = -precA * (a - 1), gb = -precB * b, haa = -precA, hbb = -precB, hab = 0;
            for (var i = 0; i < n; i++)
            {
                var p = Sigmoid(a * x[i] + b);
                var r = y[i] - p;
                var w = p * (1 - p);
                ga += r * x[i];
                gb += r;
                haa -= w * x[i] * x[i];
                hbb -= w;
                hab -= w * x[i];
            }
            var det = haa * hbb - hab * hab;
            if (Math.Abs(det) < 1e-12) break;
            var da = (hbb * ga - hab * gb) / det;
            var db = (haa * gb - hab * ga) / det;
            a -= da;
            b -= db;
            a = Math.Clamp(a, 0.05, 5);
            b = Math.Clamp(b, -10, 10);
            if (Math.Abs(da) + Math.Abs(db) < 1e-8) break;
        }

        // Per-route offsets, each shrunk toward 0 with prior N(0, 0.5^2).
        var offsets = new Dictionary<string, double>();
        foreach (var g in obs.Select((o, i) => (o, i)).Where(t => t.o.RouteId is not null).GroupBy(t => t.o.RouteId!))
        {
            double c = 0;
            const double precC = 1 / 0.25;
            for (var it = 0; it < 30; it++)
            {
                double grad = -precC * c, hess = -precC;
                foreach (var (_, i) in g)
                {
                    var p = Sigmoid(a * x[i] + b + c);
                    grad += y[i] - p;
                    hess -= p * (1 - p);
                }
                var step = grad / hess;
                c -= step;
                if (Math.Abs(step) < 1e-8) break;
            }
            if (g.Count() >= 20) offsets[g.Key] = Math.Round(Math.Clamp(c, -3, 3), 4);
        }

        double Cal(int i, string? route) =>
            Sigmoid(a * x[i] + b + (route is not null && offsets.TryGetValue(route, out var c) ? c : 0));
        var cal = obs.Select((o, i) => Cal(i, o.RouteId)).ToArray();
        var raw = obs.Select(o => Math.Clamp(o.Predicted, 1e-4, 1 - 1e-4)).ToArray();

        var bins = new List<ReliabilityBin>();
        for (var k = 0; k < 10; k++)
        {
            double lo = k / 10.0, hi = (k + 1) / 10.0;
            var idx = Enumerable.Range(0, n).Where(i => raw[i] >= lo && (raw[i] < hi || (k == 9 && raw[i] <= 1))).ToList();
            if (idx.Count == 0) continue;
            bins.Add(new ReliabilityBin(lo, hi, idx.Count, Math.Round(idx.Average(i => raw[i]), 4), Math.Round(idx.Average(i => cal[i]), 4),
                Math.Round(idx.Average(i => y[i]), 4)));
        }
        return new MechanismCalibration(mechanism, status, n, pos, Math.Round(a, 4), Math.Round(b, 4),
            Math.Round(Brier(raw, y), 5), Math.Round(Brier(cal, y), 5), Math.Round(LogLoss(raw, y), 5), Math.Round(LogLoss(cal, y), 5),
            bins, offsets);
    }

    public static double Logit(double p)
    {
        p = Math.Clamp(p, 1e-4, 1 - 1e-4);
        return Math.Log(p / (1 - p));
    }

    public static double Sigmoid(double z) => 1 / (1 + Math.Exp(-z));

    private static double Brier(double[] p, double[] y) => p.Length == 0 ? 0 : p.Zip(y, (a, b) => (a - b) * (a - b)).Average();

    private static double LogLoss(double[] p, double[] y) => p.Length == 0
        ? 0
        : -p.Zip(y, (a, b) => b * Math.Log(Math.Clamp(a, 1e-6, 1)) + (1 - b) * Math.Log(Math.Clamp(1 - a, 1e-6, 1))).Average();
}

/// <summary>
/// The pilot loop: every segment a tracked truck is about to drive gets an open prediction per
/// mechanism (the score just before it entered). Outcomes (a vendor crash event, a harsh-braking
/// near miss, a reported runaway-ramp use, a claim) mark the matching prediction as occurred; when
/// the truck clears the segment, or the window expires, whatever is still open resolves as "did not
/// happen". Resolved predictions feed the <see cref="Calibrator"/>.
/// </summary>
public sealed class PredictionTracker(Calibrator calibrator, TimeProvider clock)
{
    private sealed record Open(string VehicleId, string RouteId, int Segment, string Mechanism, double Predicted,
                               DateTimeOffset OpenedAt, DateTimeOffset ExpiresAt, double SegmentEndStationM, string? CaseId)
    {
        public bool Occurred { get; set; }
        public string? OutcomeKind { get; set; }
    }

    private readonly Dictionary<(string, string, int, string), Open> _open = new();
    private readonly object _gate = new();

    public int OpenCount
    {
        get
        {
            lock (_gate) return _open.Count;
        }
    }

    /// <summary>Registers or refreshes the score for a segment ahead (keeps the latest score before entry).</summary>
    public void Expect(string vehicleId, string routeId, int segment, string mechanism, double predicted, double segmentEndStationM,
                       TimeSpan window, string? caseId = null, bool truckAlreadyOnSegment = false)
    {
        var now = clock.GetUtcNow();
        lock (_gate)
        {
            var key = (vehicleId, routeId, segment, mechanism);
            if (_open.TryGetValue(key, out var o))
            {
                // Once the truck is on the segment the pre-entry score is the prediction; don't chase it.
                if (truckAlreadyOnSegment) return;
                _open[key] = o with { Predicted = predicted, ExpiresAt = now + window, CaseId = caseId ?? o.CaseId };
                _open[key].Occurred = o.Occurred;
                return;
            }
            if (truckAlreadyOnSegment) return;  // joined mid-segment: no clean pre-entry score
            _open[key] = new Open(vehicleId, routeId, segment, mechanism, predicted, now, now + window, segmentEndStationM, caseId);
        }
    }

    /// <summary>Marks an outcome. Returns how many open predictions it matched.</summary>
    public int RecordOutcome(string vehicleId, string? mechanism, string kind, string? routeId = null, int? segment = null)
    {
        lock (_gate)
        {
            var matches = _open.Values.Where(o => o.VehicleId == vehicleId && (mechanism is null || o.Mechanism == mechanism) &&
                                                  (routeId is null || o.RouteId == routeId) && (segment is null || o.Segment == segment))
                .ToList();
            if (mechanism is null && segment is null)
            {
                // A generic near miss counts against the riskiest open mechanism on the earliest open segment.
                var seg = matches.Select(m => m.Segment).DefaultIfEmpty(-1).Min();
                matches = matches.Where(m => m.Segment == seg).OrderByDescending(m => m.Predicted).Take(1).ToList();
            }
            foreach (var m in matches)
            {
                m.Occurred = true;
                m.OutcomeKind = kind;
            }
            return matches.Count;
        }
    }

    /// <summary>Resolves predictions for segments the truck has cleared (station past the end) and expired ones.</summary>
    public int Advance(string vehicleId, string routeId, double stationM) => Resolve(o =>
        o.VehicleId == vehicleId && o.RouteId == routeId && stationM > o.SegmentEndStationM);

    public int ExpireStale() => Resolve(o => clock.GetUtcNow() > o.ExpiresAt);

    private int Resolve(Func<Open, bool> done)
    {
        List<Open> finished;
        lock (_gate)
        {
            finished = _open.Values.Where(done).ToList();
            foreach (var o in finished) _open.Remove((o.VehicleId, o.RouteId, o.Segment, o.Mechanism));
        }
        calibrator.Add(finished.Select(o => new CalibrationObservation(o.Mechanism, o.RouteId, o.Segment, o.Predicted, o.Occurred,
            clock.GetUtcNow(), "pilot", o.VehicleId, o.CaseId, o.Occurred ? o.OutcomeKind : "none")));
        return finished.Count;
    }
}
