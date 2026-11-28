using System.Globalization;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;

namespace Terravision.Surveyor;

/// <summary>Ground elevation (m) for points; null where there is no coverage.</summary>
public interface IElevationSource
{
    string Name { get; }
    Task<double?[]> ElevationsAsync(IReadOnlyList<LatLon> points, CancellationToken ct);
}

public sealed class RouteBuilderOptions
{
    public double SampleM { get; set; } = 10;
    public double ElevationSampleM { get; set; } = 30;
    /// <summary>Horizontal smoothing (Gaussian sigma) that removes OSM node jitter without flattening real curves.</summary>
    public double SmoothSigmaM { get; set; } = 12;
    /// <summary>Half-width of the moving average applied to DEM elevations (cuts, fills, noise).</summary>
    public double ElevationSmoothM { get; set; } = 50;
    /// <summary>Douglas-Peucker tolerance on the elevation profile when finding grade breaks.</summary>
    public double GradeBreakToleranceM { get; set; } = 4;
    public double MinSegmentM { get; set; } = 400;
    public double MergeGradeDiff { get; set; } = 0.008;
    public int MaxSegments { get; set; } = 40;
    public double ControlSpacingM { get; set; } = 20;
    /// <summary>Radius below which a stretch counts as a curve.</summary>
    public double CurveRadiusM { get; set; } = 1500;
}

/// <summary>
/// Turns a walked road path into a route in the scenario engine's format: segments (grade, steepest
/// pitch, curves, tunnels, truck limits, hazmat rules, escape ramps) and the surveyed centreline with
/// elevations, which the engine uses as the road geometry.
/// </summary>
public sealed class RouteBuilder(IElevationSource elevation, RouteBuilderOptions? options = null)
{
    private readonly RouteBuilderOptions _o = options ?? new RouteBuilderOptions();
    private const double Mile = 1609.344;

    private sealed record Sample(double S, double X, double Y, OsmWay Way)
    {
        public double Z { get; set; }
        public double K { get; set; }
    }

    public async Task<JsonObject> BuildAsync(RoadPath path, double? headingDeg, DateTimeOffset fetchedAt, CancellationToken ct)
    {
        var frame = new LocalFrame(path.Points[0]);
        var cum = new double[path.Points.Count];
        for (var i = 1; i < path.Points.Count; i++) cum[i] = cum[i - 1] + Geo.Distance(path.Points[i - 1], path.Points[i]);
        var length = cum[^1];
        if (length < 100) throw new SurveyException(422, "the road found here is shorter than 100 m");

        var samples = Resample(path, frame, cum, length);
        Smooth(samples);
        var notes = new List<string>();
        var elevationOk = await AttachElevationAsync(samples, frame, notes, ct);
        Curvature(samples);

        var truckS = cum[path.TruckIndex];
        var rampStations = path.EscapeRampPoints.Select(i => cum[i]).ToList();
        var forced = ForcedBreaks(samples);
        var bounds = Segment(samples, forced);
        var curves = FindCurves(samples);

        // Route-level labels from the road ahead of the truck.
        var ahead = samples.Where(s => s.S >= truckS).ToList();
        var main = Majority(ahead.Count > 1 ? ahead : samples, s => s.Way);
        var bearing = Geo.Bearing(frame.ToLatLon(ahead[0].X, ahead[0].Y), frame.ToLatLon(ahead[^1].X, ahead[^1].Y));
        var dir = Geo.Cardinal(headingDeg ?? bearing);
        var label = main.Label;

        var segs = new JsonArray();
        for (var j = 0; j + 1 < bounds.Count; j++)
        {
            var (i0, i1) = (bounds[j], bounds[j + 1]);
            var run = samples.Skip(i0).Take(i1 - i0 + 1).ToList();
            var s0 = samples[i0].S;
            var s1 = samples[i1].S;
            var len = s1 - s0;
            var grade = (samples[i1].Z - samples[i0].Z) / len;
            var way = Majority(run.Take(run.Count - 1).DefaultIfEmpty(run[0]).ToList(), s => s.Way);
            var tunnel = run.Take(run.Count - 1).Count(s => s.Way.Tunnel) * 2 > run.Count - 1;
            var bridge = run.Take(run.Count - 1).Count(s => s.Way.Bridge) * 2 > run.Count - 1;
            var limit = run.Take(run.Count - 1).Select(s => s.Way.TruckLimitMph).Where(v => v is > 0).Select(v => v!.Value)
                .DefaultIfEmpty(0).Min();
            var segCurves = curves.Where(c => c.MidS >= s0 && c.MidS < s1).ToList();
            var ramps = rampStations.Where(r => r >= s0 && r < s1).Select(r => Math.Round(r / Mile, 2)).ToList();
            var end = frame.ToLatLon(samples[i1].X, samples[i1].Y);
            var wayIds = run.Select(s => s.Way.Id).Distinct().ToList();
            var segNotes = new List<string> { "OSM way" + (wayIds.Count > 1 ? "s " : " ") + string.Join(", ", wayIds.Take(6)) + (wayIds.Count > 6 ? ", ..." : "") };
            if (bridge) segNotes.Add("bridge");
            if (way.TruckLimitMph is null && limit > 0) segNotes.Add($"posted limit {limit:0} mph (no separate truck limit tagged)");
            segs.Add(new JsonObject
            {
                ["name"] = SegmentName(way, grade, tunnel, bridge, segCurves),
                ["highway"] = $"{way.Label} {dir}",
                ["mpStart"] = Math.Round(s0 / Mile, 4),
                ["mpEnd"] = Math.Round(s1 / Mile, 4),
                ["grade"] = Math.Round(grade, 4),
                ["maxGrade"] = Math.Round(SteepestPitch(samples, i0, i1, grade), 4),
                ["curveRadiusM"] = segCurves.Count > 0 ? Math.Round(segCurves.Min(c => c.MinRadiusM)) : 0,
                ["curves"] = segCurves.Count,
                ["curveDeltaDeg"] = segCurves.Count > 0 ? Math.Round(segCurves.Average(c => c.DeflectionDeg)) : 25,
                ["tunnel"] = tunnel,
                ["hazmatProhibited"] = run.Take(run.Count - 1).Any(s => s.Way.HazmatProhibited),
                ["escapeRampsMp"] = new JsonArray(ramps.Select(r => (JsonNode)r).ToArray()),
                ["truckSpeedLimitMph"] = limit,
                ["notes"] = string.Join("; ", segNotes),
                ["end"] = new JsonObject { ["lat"] = Math.Round(end.Lat, 7), ["lon"] = Math.Round(end.Lon, 7) },
            });
        }

        var polyline = new JsonArray();
        var step = Math.Max(1, (int)Math.Round(_o.ControlSpacingM / _o.SampleM));
        for (var i = 0; i < samples.Count; i += step) polyline.Add(Control(samples[i], frame));
        if ((samples.Count - 1) % step != 0) polyline.Add(Control(samples[^1], frame));

        var start = frame.ToLatLon(samples[0].X, samples[0].Y);
        var truck = path.Snap.Point;
        var aheadM = length - truckS;
        var zs = samples.Select(s => s.Z).ToList();
        var relief = zs.Max() - zs.Min();
        var maxDown = segs.Select(s => s!["grade"]!.GetValue<double>()).DefaultIfEmpty(0).Min();
        var minR = curves.Select(c => c.MinRadiusM).DefaultIfEmpty(double.PositiveInfinity).Min();
        if (!elevationOk) notes.Add("No elevation coverage here: the profile is flat and grade risks are not assessed.");
        if (path.AheadEnd != "distance reached") notes.Add($"The survey stopped {aheadM / Mile:0.0} mi ahead: {path.AheadEnd}.");
        if (headingDeg is null) notes.Add("No heading in the fix: direction of travel was assumed.");

        var route = new JsonObject
        {
            ["name"] = $"{label} {DirectionWord(dir)}, {aheadM / Mile:0.0} mi ahead of {truck.Lat:0.0000}, {truck.Lon:0.0000} (surveyed)",
            ["region"] = "Surveyed",
            ["highway"] = label,
            ["direction"] = dir,
            ["vertical"] = "surveyed",
            ["milepostLabel"] = "mile",
            ["milepostSuffix"] = "of survey",
            ["summary"] = Invariant($"{length / Mile:0.0} mi of {label} surveyed around the truck: elevation {zs.Min() / 0.3048:0}-{zs.Max() / 0.3048:0} ft, ") +
                          (maxDown <= -0.02 ? Invariant($"steepest descent {-maxDown * 100:0.#}%, ") : "no sustained descent, ") +
                          (double.IsFinite(minR) ? Invariant($"tightest curve {minR:0} m radius.") : "no significant curves."),
            ["sources"] = new JsonArray(
                $"Road geometry and tags: OpenStreetMap contributors (ODbL), fetched {fetchedAt:yyyy-MM-dd}",
                $"Elevation: {elevation.Name}"),
            ["roadClass"] = RoadClass(main),
            ["speedLimitMph"] = main.MaxSpeedMph ?? DefaultLimit(main),
            ["lanesPerDirection"] = LanesPerDirection(main),
            ["startElevationM"] = Math.Round(samples[0].Z, 2),
            ["start"] = new JsonObject { ["lat"] = Math.Round(start.Lat, 7), ["lon"] = Math.Round(start.Lon, 7) },
            ["segments"] = segs,
            ["polyline"] = polyline,
            ["survey"] = new JsonObject
            {
                ["truckStationM"] = Math.Round(truckS, 1),
                ["truck"] = new JsonObject { ["lat"] = truck.Lat, ["lon"] = truck.Lon },
                ["snapOffsetM"] = Math.Round(path.Snap.OffsetM, 1),
                ["headingDeg"] = headingDeg,
                ["roadBearingDeg"] = Math.Round(path.Snap.Bearing, 1),
                ["aheadM"] = Math.Round(aheadM),
                ["behindM"] = Math.Round(truckS),
                ["aheadEnd"] = path.AheadEnd,
                ["behindEnd"] = path.BehindEnd,
                ["reliefM"] = Math.Round(relief, 1),
                ["elevation"] = elevationOk,
                ["osmWays"] = new JsonArray(path.Edges.Select(e => e.Id).Distinct().Select(id => (JsonNode)id).ToArray()),
                ["fetchedAt"] = fetchedAt,
                ["notes"] = new JsonArray(notes.Select(n => (JsonNode)n).ToArray()),
            },
        };
        route["id"] = "survey-" + ContentHash(route);
        return route;
    }

    private List<Sample> Resample(RoadPath path, LocalFrame frame, double[] cum, double length)
    {
        var list = new List<Sample>();
        var n = Math.Max(1, (int)Math.Ceiling(length / _o.SampleM));
        var e = 0;
        for (var k = 0; k <= n; k++)
        {
            var s = Math.Min(length, k * length / n);
            while (e < path.Edges.Count - 1 && cum[e + 1] < s) e++;
            var segLen = cum[e + 1] - cum[e];
            var t = segLen > 0 ? Math.Clamp((s - cum[e]) / segLen, 0, 1) : 0;
            var (x, y) = frame.ToXY(Geo.Lerp(path.Points[e], path.Points[e + 1], t));
            list.Add(new Sample(s, x, y, path.Edges[e]));
        }
        return list;
    }

    private void Smooth(List<Sample> samples)
    {
        var h = _o.SampleM;
        var half = (int)Math.Ceiling(3 * _o.SmoothSigmaM / h);
        var w = Enumerable.Range(-half, 2 * half + 1).Select(j => Math.Exp(-0.5 * Math.Pow(j * h / _o.SmoothSigmaM, 2))).ToArray();
        var xs = samples.Select(s => s.X).ToArray();
        var ys = samples.Select(s => s.Y).ToArray();
        for (var i = 0; i < samples.Count; i++)
        {
            // Symmetric window shrunk at the ends so the endpoints stay put.
            var r = Math.Min(half, Math.Min(i, samples.Count - 1 - i));
            double sx = 0, sy = 0, sw = 0;
            for (var j = -r; j <= r; j++)
            {
                sx += w[j + half] * xs[i + j];
                sy += w[j + half] * ys[i + j];
                sw += w[j + half];
            }
            samples[i] = samples[i] with { X = sx / sw, Y = sy / sw };
        }
        // Re-measure stations along the smoothed line.
        double acc = 0;
        for (var i = 1; i < samples.Count; i++)
        {
            acc += Math.Sqrt(Math.Pow(samples[i].X - samples[i - 1].X, 2) + Math.Pow(samples[i].Y - samples[i - 1].Y, 2));
            samples[i] = samples[i] with { S = acc };
        }
    }

    private async Task<bool> AttachElevationAsync(List<Sample> samples, LocalFrame frame, List<string> notes, CancellationToken ct)
    {
        var every = Math.Max(1, (int)Math.Round(_o.ElevationSampleM / _o.SampleM));
        var idx = Enumerable.Range(0, samples.Count).Where(i => i % every == 0 || i == samples.Count - 1).ToList();
        double?[] z;
        try
        {
            z = await elevation.ElevationsAsync(idx.Select(i => frame.ToLatLon(samples[i].X, samples[i].Y)).ToList(), ct);
        }
        catch (SurveyException e)
        {
            // Curves, tunnels and limits are still worth having without a profile.
            notes.Add(e.Message);
            return false;
        }
        var known = idx.Select((i, k) => (I: i, Z: z[k])).Where(p => p.Z is not null).Select(p => (p.I, Z: p.Z!.Value)).ToList();
        if (known.Count == 0) return false;
        if (known.Count < idx.Count) notes.Add($"{idx.Count - known.Count} of {idx.Count} elevation samples had no data and were interpolated.");

        var raw = new double[samples.Count];
        for (var i = 0; i < samples.Count; i++) raw[i] = Interpolate(known, i);

        // DEMs see the valley under a bridge and the mountain over a tunnel: carry the deck straight across.
        var structures = 0;
        for (var i = 0; i < samples.Count;)
        {
            if (!(samples[i].Way.Bridge || samples[i].Way.Tunnel)) { i++; continue; }
            var a = i;
            while (i < samples.Count && (samples[i].Way.Bridge || samples[i].Way.Tunnel)) i++;
            var b = i;  // first sample after the structure
            double za = raw[Math.Max(0, a - 1)], zb = raw[Math.Min(samples.Count - 1, b)];
            for (var k = a; k < b; k++) raw[k] = za + (zb - za) * (k - a + 1) / (b - a + 1);
            structures++;
        }
        if (structures > 0) notes.Add($"Elevation carried straight across {structures} bridge/tunnel structure(s).");

        var half = Math.Max(1, (int)Math.Round(_o.ElevationSmoothM / _o.SampleM));
        var once = MovingAverage(raw, half);
        var twice = MovingAverage(once, half);
        for (var i = 0; i < samples.Count; i++) samples[i].Z = twice[i];
        return true;
    }

    private static double Interpolate(List<(int I, double Z)> known, int i)
    {
        if (i <= known[0].I) return known[0].Z;
        if (i >= known[^1].I) return known[^1].Z;
        var hi = known.FindIndex(k => k.I >= i);
        var (a, b) = (known[hi - 1], known[hi]);
        return a.Z + (b.Z - a.Z) * (i - a.I) / (double)(b.I - a.I);
    }

    private static double[] MovingAverage(double[] v, int half)
    {
        var o = new double[v.Length];
        for (var i = 0; i < v.Length; i++)
        {
            var r = Math.Min(half, Math.Min(i, v.Length - 1 - i));
            double s = 0;
            for (var j = -r; j <= r; j++) s += v[i + j];
            o[i] = s / (2 * r + 1);
        }
        return o;
    }

    private void Curvature(List<Sample> samples)
    {
        var n = samples.Count;
        var lag = Math.Max(1, (int)Math.Round(20 / _o.SampleM));
        for (var i = 0; i < n; i++)
        {
            int a = Math.Max(0, i - lag), b = Math.Min(n - 1, i + lag);
            if (b - a < 2) continue;
            var m = (a + b) / 2;
            var h1 = Math.Atan2(samples[m].Y - samples[a].Y, samples[m].X - samples[a].X);
            var h2 = Math.Atan2(samples[b].Y - samples[m].Y, samples[b].X - samples[m].X);
            var dh = Math.IEEERemainder(h2 - h1, 2 * Math.PI);
            samples[i].K = dh / Math.Max(1, (samples[b].S - samples[a].S) / 2);
        }
    }

    private sealed record Curve(double MidS, double MinRadiusM, double DeflectionDeg);

    private List<Curve> FindCurves(List<Sample> samples)
    {
        var list = new List<Curve>();
        var kMin = 1 / _o.CurveRadiusM;
        for (var i = 0; i < samples.Count;)
        {
            if (Math.Abs(samples[i].K) < kMin) { i++; continue; }
            var sign = Math.Sign(samples[i].K);
            var a = i;
            while (i < samples.Count && Math.Abs(samples[i].K) >= kMin && Math.Sign(samples[i].K) == sign) i++;
            var run = samples.Skip(a).Take(i - a).ToList();
            var len = run[^1].S - run[0].S + _o.SampleM;
            if (len < 30) continue;
            var defl = Math.Abs(run.Sum(s => s.K) * _o.SampleM) * 180 / Math.PI;
            if (defl < 3) continue;
            list.Add(new Curve((run[0].S + run[^1].S) / 2, Math.Round(1 / run.Max(s => Math.Abs(s.K))), Math.Round(defl, 1)));
        }
        return list;
    }

    private static string AttrKey(OsmWay w) =>
        $"{w.Tunnel}|{w.TruckLimitMph}|{w.HazmatProhibited}|{w.Label}";

    /// <summary>Sample indices where tunnel, truck limit, hazmat rule or road changes (pieces at least 60 m long).</summary>
    private List<int> ForcedBreaks(List<Sample> samples)
    {
        var breaks = new List<int>();
        var last = 0;
        for (var i = 1; i < samples.Count - 1; i++)
        {
            if (AttrKey(samples[i - 1].Way) == AttrKey(samples[i].Way)) continue;
            if (samples[i].S - samples[last].S < 60) continue;
            breaks.Add(i);
            last = i;
        }
        if (breaks.Count > 0 && samples[^1].S - samples[breaks[^1]].S < 60) breaks.RemoveAt(breaks.Count - 1);
        return breaks;
    }

    /// <summary>Segment boundaries (sample indices, first and last included).</summary>
    private List<int> Segment(List<Sample> samples, List<int> forced)
    {
        var dp = new SortedSet<int> { 0, samples.Count - 1 };
        DouglasPeucker(samples, 0, samples.Count - 1, dp);
        var bounds = dp.Union(forced).Distinct().OrderBy(i => i).ToList();
        var fixedSet = new HashSet<int>(forced) { 0, samples.Count - 1 };

        double Grade(int j) => (samples[bounds[j + 1]].Z - samples[bounds[j]].Z) / Math.Max(1, samples[bounds[j + 1]].S - samples[bounds[j]].S);
        double Len(int j) => samples[bounds[j + 1]].S - samples[bounds[j]].S;

        while (true)
        {
            var best = -1;
            var bestScore = double.MaxValue;
            var tooMany = bounds.Count - 1 > _o.MaxSegments;
            for (var b = 1; b < bounds.Count - 1; b++)
            {
                if (fixedSet.Contains(bounds[b])) continue;
                var diff = Math.Abs(Grade(b - 1) - Grade(b));
                var shortSide = Math.Min(Len(b - 1), Len(b)) < _o.MinSegmentM;
                if (!(shortSide || diff < _o.MergeGradeDiff || tooMany)) continue;
                // Short pieces first, then the most similar grades.
                var score = diff + (shortSide ? 0 : 1);
                if (score < bestScore)
                {
                    bestScore = score;
                    best = b;
                }
            }
            if (best < 0) break;
            bounds.RemoveAt(best);
        }
        return bounds;
    }

    private void DouglasPeucker(List<Sample> s, int a, int b, SortedSet<int> keep)
    {
        if (b - a < 2) return;
        var worst = -1;
        var worstD = 0.0;
        for (var i = a + 1; i < b; i++)
        {
            var line = s[a].Z + (s[b].Z - s[a].Z) * (s[i].S - s[a].S) / Math.Max(1e-6, s[b].S - s[a].S);
            var d = Math.Abs(s[i].Z - line);
            if (d > worstD)
            {
                worstD = d;
                worst = i;
            }
        }
        if (worstD <= _o.GradeBreakToleranceM) return;
        keep.Add(worst);
        DouglasPeucker(s, a, worst, keep);
        DouglasPeucker(s, worst, b, keep);
    }

    /// <summary>Steepest 200 m pitch in the segment's direction of grade, if clearly steeper than its mean; else 0.</summary>
    private double SteepestPitch(List<Sample> s, int i0, int i1, double grade)
    {
        var w = Math.Max(1, (int)Math.Round(200 / _o.SampleM));
        if (i1 - i0 <= w) return 0;
        var ext = grade;
        for (var i = i0; i + w <= i1; i++)
        {
            var g = (s[i + w].Z - s[i].Z) / Math.Max(1, s[i + w].S - s[i].S);
            if (grade < 0 ? g < ext : g > ext) ext = g;
        }
        return Math.Abs(ext) > Math.Abs(grade) + 0.005 ? ext : 0;
    }

    private static string SegmentName(OsmWay way, double grade, bool tunnel, bool bridge, List<Curve> curves)
    {
        var label = way.Name ?? way.Label;
        if (tunnel) return way.Name ?? $"{way.Label} tunnel";
        var g = grade * 100;
        var kind = g <= -2.5 ? Invariant($"{-g:0.#}% descent")
                 : g >= 2.5 ? Invariant($"{g:0.#}% climb")
                 : curves.Count >= 2 && curves.Min(c => c.MinRadiusM) < 500 ? "curves"
                 : "level";
        if (bridge) kind = kind == "level" ? "bridge" : $"bridge, {kind}";
        return $"{label}: {kind}";
    }

    private static string RoadClass(OsmWay w) => w.IsLink ? "ramp" : w.Highway switch
    {
        "motorway" => "rural_interstate",
        "trunk" when w.Oneway != 0 => "rural_interstate",
        _ => "rural_two_lane",
    };

    private static double DefaultLimit(OsmWay w) => w.IsLink ? 35 : w.Highway switch
    {
        "motorway" => 65,
        "trunk" or "primary" => 55,
        "secondary" => 45,
        _ => 35,
    };

    private static int LanesPerDirection(OsmWay w)
    {
        if (w.Lanes is not { } l || l <= 0) return w.Highway is "motorway" || (w.Highway == "trunk" && w.Oneway != 0) ? 2 : 1;
        return Math.Clamp(w.Oneway != 0 ? l : l / 2, 1, 6);
    }

    private static string DirectionWord(string dir) => dir switch
    {
        "NB" => "northbound",
        "EB" => "eastbound",
        "SB" => "southbound",
        _ => "westbound",
    };

    private static JsonArray Control(Sample s, LocalFrame frame)
    {
        var p = frame.ToLatLon(s.X, s.Y);
        return new JsonArray(Math.Round(s.S, 2), Math.Round(p.Lat, 7), Math.Round(p.Lon, 7), Math.Round(s.Z, 2), s.Way.Bridge ? 1 : 0);
    }

    private static T Majority<T>(List<Sample> run, Func<Sample, T> key) where T : notnull =>
        run.GroupBy(key).OrderByDescending(g => g.Count()).First().Key;

    private static string ContentHash(JsonObject route)
    {
        var text = route["segments"]!.ToJsonString() + route["polyline"]!.ToJsonString();
        return Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(text)))[..16].ToLowerInvariant();
    }

    private static string Invariant(FormattableString s) => s.ToString(CultureInfo.InvariantCulture);
}

public sealed class SurveyException(int status, string message) : Exception(message)
{
    public int Status { get; } = status;
}
