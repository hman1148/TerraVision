namespace Terravision.Surveyor;

/// <summary>OSM highway ways indexed by node, loaded tile by tile as a walk needs them.</summary>
public sealed class OsmGraph(IOsmSource source)
{
    private readonly Dictionary<long, OsmWay> _ways = new();
    private readonly Dictionary<long, List<(OsmWay Way, int Index)>> _byNode = new();
    private readonly HashSet<Tile> _tiles = new();

    public IEnumerable<OsmWay> Ways => _ways.Values;
    public int TileCount => _tiles.Count;

    public async Task EnsureAsync(IEnumerable<Tile> tiles, CancellationToken ct)
    {
        foreach (var t in tiles)
        {
            if (_tiles.Contains(t)) continue;
            foreach (var w in await source.WaysAsync(t, ct)) Add(w);
            _tiles.Add(t);
        }
    }

    public void Add(OsmWay w)
    {
        if (!_ways.TryAdd(w.Id, w)) return;
        for (var i = 0; i < w.Nodes.Length; i++)
        {
            if (!_byNode.TryGetValue(w.Nodes[i], out var list)) _byNode[w.Nodes[i]] = list = new();
            list.Add((w, i));
        }
    }

    public IReadOnlyList<(OsmWay Way, int Index)> At(long node) => _byNode.TryGetValue(node, out var l) ? l : [];
}

/// <summary>Where a GPS fix lands on the road network, and which way along it the truck is going.</summary>
public sealed record Snap(OsmWay Way, int Edge, int Dir, LatLon Point, double OffsetM, double Bearing);

/// <summary>
/// The road a truck is on, in travel order: points with the OSM way of each edge between them.
/// Edges[i] joins Points[i] and Points[i + 1].
/// </summary>
public sealed record RoadPath(
    List<LatLon> Points,
    List<OsmWay> Edges,
    int TruckIndex,
    Snap Snap,
    string AheadEnd,
    string BehindEnd,
    List<int> EscapeRampPoints);

/// <summary>
/// Follows the road a truck is on: snaps the fix to the carriageway matching its heading, then walks
/// forward (and back, for brake warm-up) through junctions, preferring the same route number or name,
/// the smallest turn, and staying off ramps.
/// </summary>
public sealed class RoadWalker(IOsmSource source)
{
    public double MaxSnapM { get; init; } = 75;
    /// <summary>A fix whose heading differs from the road by more than this is the other carriageway (or another road).</summary>
    public double MaxHeadingDiffDeg { get; init; } = 60;
    /// <summary>Turns sharper than this at a junction are not taken (U-turns, doubling back on a ramp).</summary>
    public double MaxTurnDeg { get; init; } = 110;

    public async Task<RoadPath?> WalkAsync(LatLon fix, double? headingDeg, double aheadM, double behindM, CancellationToken ct)
    {
        var graph = new OsmGraph(source);
        await graph.EnsureAsync(Tile.Around(fix, MaxSnapM + 50), ct);
        var snap = FindSnap(graph, fix, headingDeg);
        if (snap is null) return null;

        var ahead = await FollowAsync(graph, snap, aheadM, reverse: false, ct);
        var behind = behindM > 0
            ? await FollowAsync(graph, snap, behindM, reverse: true, ct)
            : (Points: new List<(LatLon P, long? Node)> { (snap.Point, null) }, Edges: new List<OsmWay>(), End: "not requested");

        // Behind was walked backwards from the truck: reverse it and join it to the road ahead.
        var pts = new List<(LatLon P, long? Node)>();
        var edges = new List<OsmWay>();
        for (var i = behind.Points.Count - 1; i >= 1; i--) pts.Add(behind.Points[i]);
        for (var i = behind.Edges.Count - 1; i >= 0; i--) edges.Add(behind.Edges[i]);
        var truckIndex = pts.Count;
        pts.AddRange(ahead.Points);
        edges.AddRange(ahead.Edges);

        // Runaway truck ramps: escape ways that leave the route at one of its nodes.
        await graph.EnsureAsync(pts.Select(p => Tile.Of(p.P)).Distinct(), ct);
        var ramps = new List<int>();
        for (var i = 0; i < pts.Count; i++)
            if (pts[i].Node is { } n && graph.At(n).Any(r => r.Way.IsEscape))
                ramps.Add(i);

        return new RoadPath(pts.Select(p => p.P).ToList(), edges, truckIndex, snap, ahead.End, behind.End, ramps);
    }

    public Snap? FindSnap(OsmGraph graph, LatLon fix, double? headingDeg)
    {
        var frame = new LocalFrame(fix);
        Snap? best = null;
        var bestScore = double.MaxValue;
        foreach (var w in graph.Ways)
        {
            if (!w.Drivable) continue;
            for (var i = 0; i + 1 < w.Geometry.Length; i++)
            {
                var (ax, ay) = frame.ToXY(w.Geometry[i]);
                var (bx, by) = frame.ToXY(w.Geometry[i + 1]);
                double dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
                if (len2 < 0.01) continue;
                var u = Math.Clamp(-(ax * dx + ay * dy) / len2, 0, 1);
                double px = ax + u * dx, py = ay + u * dy, d = Math.Sqrt(px * px + py * py);
                if (d > MaxSnapM) continue;
                foreach (var dir in new[] { 1, -1 })
                {
                    if (!w.Allows(dir)) continue;
                    var bearing = dir > 0 ? Geo.Bearing(w.Geometry[i], w.Geometry[i + 1]) : Geo.Bearing(w.Geometry[i + 1], w.Geometry[i]);
                    double diff;
                    if (headingDeg is { } h)
                    {
                        diff = Geo.AngleDiff(h, bearing);
                        if (diff > MaxHeadingDiffDeg) continue;
                    }
                    else diff = dir > 0 ? 0 : 0.2;  // no heading: prefer node order on two-way roads
                    var score = d + 0.5 * diff + (w.IsLink ? 15 : 0) + w.Rank;
                    if (score >= bestScore) continue;
                    bestScore = score;
                    best = new Snap(w, i, dir, frame.ToLatLon(px, py), d, bearing);
                }
            }
        }
        return best;
    }

    private async Task<(List<(LatLon P, long? Node)> Points, List<OsmWay> Edges, string End)> FollowAsync(
        OsmGraph graph, Snap snap, double targetM, bool reverse, CancellationToken ct)
    {
        var pts = new List<(LatLon P, long? Node)> { (snap.Point, null) };
        var edges = new List<OsmWay>();
        var way = snap.Way;
        var dir = reverse ? -snap.Dir : snap.Dir;           // direction along the way's node order
        var idx = dir > 0 ? snap.Edge + 1 : snap.Edge;      // next vertex
        var visited = new HashSet<(long, int)> { (way.Id, dir) };
        var dist = 0.0;
        var prev = snap.Point;
        while (true)
        {
            var v = way.Geometry[idx];
            var seg = Geo.Distance(prev, v);
            if (seg > 1e-6)
            {
                if (dist + seg >= targetM)
                {
                    pts.Add((Geo.Lerp(prev, v, (targetM - dist) / seg), null));
                    edges.Add(way);
                    return (pts, edges, "distance reached");
                }
                dist += seg;
                pts.Add((v, way.Nodes[idx]));
                edges.Add(way);
                prev = v;
            }
            var atEnd = dir > 0 ? idx == way.Nodes.Length - 1 : idx == 0;
            if (!atEnd)
            {
                idx += dir;
                continue;
            }
            await graph.EnsureAsync([Tile.Of(v)], ct);
            var next = Continue(graph, way, dir, way.Nodes[idx], BearingIn(pts), reverse);
            if (next is null) return (pts, edges, dist < 1 ? "no road" : "road ends or turns sharply");
            (way, dir, idx) = next.Value;
            if (!visited.Add((way.Id, dir))) return (pts, edges, "loop");
        }
    }

    /// <summary>Bearing of travel arriving at the last point, measured over ~30 m to ignore tiny edges.</summary>
    private static double BearingIn(List<(LatLon P, long? Node)> pts)
    {
        var end = pts[^1].P;
        for (var i = pts.Count - 2; i >= 0; i--)
            if (Geo.Distance(pts[i].P, end) >= 30 || i == 0)
                return Geo.Bearing(pts[i].P, end);
        return 0;
    }

    private static double BearingOut(OsmWay w, int k, int dir)
    {
        var a = w.Geometry[k];
        for (var j = k + dir; j >= 0 && j < w.Geometry.Length; j += dir)
            if (Geo.Distance(a, w.Geometry[j]) >= 30 || j == 0 || j == w.Geometry.Length - 1)
                return Geo.Bearing(a, w.Geometry[j]);
        return 0;
    }

    private (OsmWay Way, int Dir, int Next)? Continue(OsmGraph graph, OsmWay cur, int curDir, long node, double bearingIn, bool reverse)
    {
        (OsmWay, int, int)? best = null;
        var bestScore = double.MaxValue;
        foreach (var (w, k) in graph.At(node))
        {
            if (!w.Drivable) continue;
            foreach (var d in new[] { 1, -1 })
            {
                var n = k + d;
                if (n < 0 || n >= w.Nodes.Length) continue;
                if (w.Id == cur.Id && d == -curDir) continue;
                // Walking back from the truck traces where it came from: against the way's permitted direction.
                if (!w.Allows(reverse ? -d : d)) continue;
                var turn = Geo.AngleDiff(bearingIn, BearingOut(w, k, d));
                if (turn > MaxTurnDeg) continue;
                var score = turn + Penalty(cur, w);
                if (score >= bestScore) continue;
                bestScore = score;
                best = (w, d, n);
            }
        }
        return best;
    }

    private static double Penalty(OsmWay cur, OsmWay next)
    {
        double p = 0;
        if (cur.Ref is not null) p += next.Ref is null ? 25 : SharesRef(cur.Ref, next.Ref) ? 0 : 40;
        else if (cur.Name is not null && next.Name != cur.Name) p += 15;
        if (!cur.IsLink && next.IsLink) p += 50;
        p += Math.Max(0, next.Rank - cur.Rank) * 8;
        return p;
    }

    private static bool SharesRef(string a, string b)
    {
        static IEnumerable<string> Split(string s) => s.Split(';').Select(x => x.Trim().ToUpperInvariant().Replace("-", " "));
        return Split(a).Intersect(Split(b)).Any();
    }
}
