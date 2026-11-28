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
    double A,                   // beta calibration: logit(q) = A ln p - B ln(1 - p) + C
    double B,                   // A = B = 1, C = 0 is the identity (trust the physics score as is)
    double C,
    double BrierRaw,
    double BrierCalibrated,
    double LogLossRaw,
    double LogLossCalibrated,
    IReadOnlyList<ReliabilityBin> Bins,
    IReadOnlyDictionary<string, double> RouteOffsets,
    IReadOnlyList<CalibrationNode> Nodes);

/// <summary>A point of the final calibration curve: mean physics score of a band and its calibrated value.</summary>
public sealed record CalibrationNode(double Raw, double Calibrated, int Count);

public sealed record CalibratedValue(double Raw, double Calibrated, string Status);

/// <summary>
/// Fits a per-mechanism beta calibration (Kull, Silva Filho &amp; Flach 2017: logistic regression on
/// ln p and ln(1 - p) of the physics score) with a prior centred on "no change", plus a per-route
/// offset shrunk toward zero. Beta calibration, unlike Platt scaling, can learn that a score near 1
/// still only means, say, 55%: physics scores saturate when a limit is clearly exceeded.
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
        return new(raw, Sigmoid(Logit(Curve(f, raw)) + offset), f.Status);
    }

    // ------------------------------------------------------------------ fitting

    public static MechanismCalibration Fit(string mechanism, IReadOnlyList<CalibrationObservation> obs)
    {
        var n = obs.Count;
        var pos = obs.Count(o => o.Occurred);
        var status = n >= MinForCalibrated && pos >= MinPositivesCalibrated ? "calibrated"
            : n >= MinForProvisional && pos >= MinPositivesProvisional ? "provisional" : "uncalibrated";

        var lp = obs.Select(o => Math.Log(Clamp(o.Predicted))).ToArray();
        var lq = obs.Select(o => -Math.Log(1 - Clamp(o.Predicted))).ToArray();
        var y = obs.Select(o => o.Occurred ? 1.0 : 0.0).ToArray();

        // MAP logistic regression on features (ln p, -ln(1-p), 1), Newton's method.
        // Priors: A ~ N(1, 0.5^2), B ~ N(1, 1^2), C ~ N(0, 1^2) - the identity map with moderate doubt.
        var w = new[] { 1.0, 1.0, 0.0 };
        var mu = new[] { 1.0, 1.0, 0.0 };
        var prec = new[] { 4.0, 1.0, 1.0 };
        for (var it = 0; it < 60; it++)
        {
            var g = new double[3];
            var h = new double[3, 3];
            for (var k = 0; k < 3; k++)
            {
                g[k] = -prec[k] * (w[k] - mu[k]);
                h[k, k] = -prec[k];
            }
            for (var i = 0; i < n; i++)
            {
                var f = new[] { lp[i], lq[i], 1.0 };
                var p = Sigmoid(w[0] * f[0] + w[1] * f[1] + w[2]);
                var r = y[i] - p;
                var wt = p * (1 - p);
                for (var k = 0; k < 3; k++)
                {
                    g[k] += r * f[k];
                    for (var m = 0; m < 3; m++) h[k, m] -= wt * f[k] * f[m];
                }
            }
            var step = Solve3(h, g);
            if (step is null) break;
            for (var k = 0; k < 3; k++) w[k] -= step[k];
            w[0] = Math.Clamp(w[0], 0, 6);
            w[1] = Math.Clamp(w[1], 0, 6);
            w[2] = Math.Clamp(w[2], -12, 12);
            if (step.Sum(Math.Abs) < 1e-8) break;
        }
        double a = w[0], b = w[1], c0 = w[2];
        var x = obs.Select(o => Linear(a, b, c0, o.Predicted)).ToArray();

        // Score bands: observed rate in each band, shrunk toward the fitted curve (m pseudo-observations),
        // made monotone (pool adjacent violators). The parametric fit carries sparse bands; dense bands
        // follow the data, which fixes the fit's shape where the physics score saturates near 1.
        var nodes = BuildNodes(obs.Select(o => Clamp(o.Predicted)).ToArray(), x.Select(Sigmoid).ToArray(), y);
        var fitNoOffsets = new MechanismCalibration(mechanism, status, n, pos, a, b, c0, 0, 0, 0, 0, [], new Dictionary<string, double>(), nodes);
        x = obs.Select(o => Logit(Curve(fitNoOffsets, o.Predicted))).ToArray();

        // Per-route offsets, each shrunk toward 0 with prior N(0, 0.5^2).
        var offsets = new Dictionary<string, double>();
        foreach (var grp in obs.Select((o, i) => (o, i)).Where(t => t.o.RouteId is not null).GroupBy(t => t.o.RouteId!))
        {
            double c = 0;
            const double precC = 1 / 0.25;
            for (var it = 0; it < 30; it++)
            {
                double grad = -precC * c, hess = -precC;
                foreach (var (_, i) in grp)
                {
                    var p = Sigmoid(x[i] + c);
                    grad += y[i] - p;
                    hess -= p * (1 - p);
                }
                var st = grad / hess;
                c -= st;
                if (Math.Abs(st) < 1e-8) break;
            }
            if (grp.Count() >= 20) offsets[grp.Key] = Math.Round(Math.Clamp(c, -3, 3), 4);
        }

        double Cal(int i, string? route) =>
            Sigmoid(x[i] + (route is not null && offsets.TryGetValue(route, out var c) ? c : 0));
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
        return new MechanismCalibration(mechanism, status, n, pos, Math.Round(a, 4), Math.Round(b, 4), Math.Round(c0, 4),
            Math.Round(Brier(raw, y), 5), Math.Round(Brier(cal, y), 5), Math.Round(LogLoss(raw, y), 5), Math.Round(LogLoss(cal, y), 5),
            bins, offsets, nodes);
    }

    private const double PseudoCount = 20;

    private static List<CalibrationNode> BuildNodes(double[] raw, double[] param, double[] y)
    {
        var nodes = new List<(double Raw, double Value, double Weight, int Count)>();
        for (var k = 0; k < 10; k++)
        {
            double lo = k / 10.0, hi = (k + 1) / 10.0;
            var idx = Enumerable.Range(0, raw.Length).Where(i => raw[i] >= lo && (raw[i] < hi || k == 9)).ToList();
            if (idx.Count == 0) continue;
            var pos = idx.Sum(i => y[i]);
            var meanParam = idx.Average(i => param[i]);
            nodes.Add((idx.Average(i => raw[i]), (pos + PseudoCount * meanParam) / (idx.Count + PseudoCount), idx.Count + PseudoCount, idx.Count));
        }
        // Pool adjacent violators: calibrated value must not fall as the physics score rises.
        var blocks = new List<(double SumW, double SumWV, double SumWR, int Count)>();
        foreach (var nd in nodes)
        {
            blocks.Add((nd.Weight, nd.Weight * nd.Value, nd.Weight * nd.Raw, nd.Count));
            while (blocks.Count > 1 && blocks[^2].SumWV / blocks[^2].SumW > blocks[^1].SumWV / blocks[^1].SumW)
            {
                var l = blocks[^1];
                var p = blocks[^2];
                blocks.RemoveAt(blocks.Count - 1);
                blocks[^1] = (p.SumW + l.SumW, p.SumWV + l.SumWV, p.SumWR + l.SumWR, p.Count + l.Count);
            }
        }
        return blocks.Select(bk => new CalibrationNode(Math.Round(bk.SumWR / bk.SumW, 5), Math.Round(bk.SumWV / bk.SumW, 5), bk.Count)).ToList();
    }

    /// <summary>Calibration curve before route offsets: interpolated band values, the fitted curve outside them.</summary>
    public static double Curve(MechanismCalibration f, double raw)
    {
        raw = Clamp(raw);
        var param = Sigmoid(Linear(f.A, f.B, f.C, raw));
        var nodes = f.Nodes;
        if (nodes.Count == 0) return param;
        if (raw <= nodes[0].Raw)
        {
            // Below the first band: the fitted curve, scaled to meet the first node.
            var p0 = Sigmoid(Linear(f.A, f.B, f.C, nodes[0].Raw));
            return Math.Clamp(param * (p0 > 1e-9 ? nodes[0].Calibrated / p0 : 1), 1e-4, 1 - 1e-4);
        }
        if (raw >= nodes[^1].Raw) return Math.Clamp(nodes[^1].Calibrated, 1e-4, 1 - 1e-4);
        for (var i = 0; i + 1 < nodes.Count; i++)
            if (raw <= nodes[i + 1].Raw)
            {
                var u = (raw - nodes[i].Raw) / Math.Max(1e-9, nodes[i + 1].Raw - nodes[i].Raw);
                return Math.Clamp(nodes[i].Calibrated + u * (nodes[i + 1].Calibrated - nodes[i].Calibrated), 1e-4, 1 - 1e-4);
            }
        return param;
    }

    public static double Logit(double p)
    {
        p = Clamp(p);
        return Math.Log(p / (1 - p));
    }

    private static double Clamp(double p) => Math.Clamp(p, 1e-4, 1 - 1e-4);

    /// <summary>Beta-calibration linear predictor: A ln p - B ln(1 - p) + C.</summary>
    public static double Linear(double a, double b, double c, double p) => a * Math.Log(Clamp(p)) - b * Math.Log(1 - Clamp(p)) + c;

    private static double[]? Solve3(double[,] m, double[] v)
    {
        // Gaussian elimination with partial pivoting on a copy.
        var a = new double[3, 4];
        for (var i = 0; i < 3; i++)
        {
            for (var j = 0; j < 3; j++) a[i, j] = m[i, j];
            a[i, 3] = v[i];
        }
        for (var col = 0; col < 3; col++)
        {
            var piv = col;
            for (var r = col + 1; r < 3; r++)
                if (Math.Abs(a[r, col]) > Math.Abs(a[piv, col])) piv = r;
            if (Math.Abs(a[piv, col]) < 1e-12) return null;
            for (var j = 0; j < 4; j++) (a[col, j], a[piv, j]) = (a[piv, j], a[col, j]);
            for (var r = 0; r < 3; r++)
            {
                if (r == col) continue;
                var f = a[r, col] / a[col, col];
                for (var j = col; j < 4; j++) a[r, j] -= f * a[col, j];
            }
        }
        return [a[0, 3] / a[0, 0], a[1, 3] / a[1, 1], a[2, 3] / a[2, 2]];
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
