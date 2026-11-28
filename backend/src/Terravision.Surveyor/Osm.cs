using System.Globalization;
using System.Text.Json.Nodes;

namespace Terravision.Surveyor;

/// <summary>An OpenStreetMap highway way with the tags the survey uses, interpreted.</summary>
public sealed class OsmWay
{
    public long Id { get; }
    public long[] Nodes { get; }
    public LatLon[] Geometry { get; }
    public IReadOnlyDictionary<string, string> Tags { get; }

    public string Highway { get; }
    public bool IsLink { get; }
    public bool IsEscape { get; }
    /// <summary>0 = motorway ... 5 = unclassified; links sit half a step below their parent class.</summary>
    public double Rank { get; }
    /// <summary>+1: travel only in node order; -1: only against it; 0: both.</summary>
    public int Oneway { get; }
    public bool Tunnel { get; }
    public bool Bridge { get; }
    public bool HazmatProhibited { get; }
    public string? Ref { get; }
    public string? Name { get; }
    public double? MaxSpeedMph { get; }
    public double? MaxSpeedHgvMph { get; }
    public int? Lanes { get; }

    /// <summary>
    /// Initializes a new instance of the <see cref="OsmWay"/> class with the specified ID, nodes, geometry, and tags.
    /// </summary>
    /// <param name="id">The unique identifier of the way.</param>
    /// <param name="nodes">The array of node IDs that make up the way.</param>
    /// <param name="geometry">The array of geographic coordinates corresponding to the nodes.</param>
    /// <param name="tags">The dictionary of tags associated with the way.</param>
    /// <exception cref="ArgumentException">Thrown when the nodes and geometry arrays do not match in length or contain fewer than two elements.</exception>
    public OsmWay(long id, long[] nodes, LatLon[] geometry, IReadOnlyDictionary<string, string> tags)
    {
        if (nodes.Length != geometry.Length || nodes.Length < 2) throw new ArgumentException("way needs matching nodes and geometry");
        Id = id;
        Nodes = nodes;
        Geometry = geometry;
        Tags = tags;
        Highway = Tag("highway") ?? "";
        IsLink = Highway.EndsWith("_link", StringComparison.Ordinal);
        IsEscape = Highway == "escape";
        var baseClass = IsLink ? Highway[..^5] : Highway;
        Rank = Array.IndexOf(RankOrder, baseClass) is var i and >= 0 ? i + (IsLink ? 0.5 : 0) : RankOrder.Length;
        Oneway = Tag("oneway") switch
        {
            "yes" or "true" or "1" => 1,
            "-1" or "reverse" => -1,
            "no" or "false" or "0" => 0,
            _ => Tag("junction") is "roundabout" or "circular" || Highway is "motorway" or "motorway_link" ? 1 : 0,
        };
        Tunnel = Tag("tunnel") is "yes" or "avalanche_protector" or "building_passage" || Tag("covered") == "yes";
        Bridge = Tag("bridge") is { } b && b != "no";
        HazmatProhibited = tags.Any(kv => kv.Key.StartsWith("hazmat", StringComparison.Ordinal) && kv.Value == "no");
        Ref = Tag("ref");
        Name = Tag("tunnel:name") is { } tn && Tunnel ? tn : Tag("bridge:name") is { } bn && Bridge ? bn : Tag("name");
        MaxSpeedMph = ParseSpeedMph(Tag("maxspeed"));
        MaxSpeedHgvMph = ParseSpeedMph(Tag("maxspeed:hgv"));
        Lanes = int.TryParse(Tag("lanes"), NumberStyles.Integer, CultureInfo.InvariantCulture, out var l) ? l : null;
    }

    private static readonly string[] RankOrder = ["motorway", "trunk", "primary", "secondary", "tertiary", "unclassified"];

    /// <summary>Highway values the survey fetches (escape = runaway truck ramps, used as features only).</summary>
    public const string HighwayFilter =
        "^(motorway|trunk|primary|secondary|tertiary|unclassified|motorway_link|trunk_link|primary_link|secondary_link|tertiary_link|escape)$";

    public string? Tag(string key) => Tags.TryGetValue(key, out var v) ? v : null;

    public bool Drivable => !IsEscape && Tag("access") is not ("no" or "private") && Tag("hgv") is not "no";

    /// <summary>Can a truck travel this way in node order (+1) or against it (-1)?</summary>
    public bool Allows(int dir) => Oneway == 0 || Oneway == dir;

    /// <summary>Speed limit that applies to a heavy truck: the truck limit if tagged, else the general limit.</summary>
    public double? TruckLimitMph => MaxSpeedHgvMph ?? MaxSpeedMph;

    /// <summary>"I 70", "US 6", a road name, or the highway class.</summary>
    public string Label => Ref?.Split(';')[0].Trim() ?? Tag("name") ?? Highway.Replace('_', ' ');

    /// <summary>OSM maxspeed: "65 mph", "100" (km/h), "50 km/h"; "none", "signals" and zone codes are ignored.</summary>
    public static double? ParseSpeedMph(string? v)
    {
        if (string.IsNullOrWhiteSpace(v)) return null;
        v = v.Split(';')[0].Trim();
        var mph = v.EndsWith("mph", StringComparison.OrdinalIgnoreCase);
        var num = new string(v.TakeWhile(c => char.IsDigit(c) || c == '.').ToArray());
        if (!double.TryParse(num, NumberStyles.Float, CultureInfo.InvariantCulture, out var x) || x <= 0) return null;
        return mph ? x : Math.Round(x / 1.609344, 1);
    }

    /// <summary>Parses Overpass JSON ("out body geom") into ways; skips anything without node ids and geometry.</summary>
    public static List<OsmWay> ParseOverpass(JsonNode? doc)
    {
        var list = new List<OsmWay>();
        foreach (var e in doc?["elements"] as JsonArray ?? [])
        {
            if (e?["type"]?.GetValue<string>() != "way") continue;
            if (e["nodes"] is not JsonArray nodes || e["geometry"] is not JsonArray geom || nodes.Count != geom.Count || nodes.Count < 2)
                continue;
            if (geom.Any(g => g is null)) continue;  // partial geometry outside a clipped bbox
            var tags = new Dictionary<string, string>();
            if (e["tags"] is JsonObject t)
                foreach (var kv in t)
                    if (kv.Value is JsonValue jv && jv.TryGetValue<string>(out var s)) tags[kv.Key] = s;
            list.Add(new OsmWay(e["id"]!.GetValue<long>(), nodes.Select(n => n!.GetValue<long>()).ToArray(),
                geom.Select(g => new LatLon(g!["lat"]!.GetValue<double>(), g["lon"]!.GetValue<double>())).ToArray(), tags));
        }
        return list;
    }

    public JsonObject ToJson()
    {
        var tags = new JsonObject();
        foreach (var kv in Tags) tags[kv.Key] = kv.Value;
        return new JsonObject
        {
            ["type"] = "way",
            ["id"] = Id,
            ["nodes"] = new JsonArray(Nodes.Select(n => (JsonNode)n).ToArray()),
            ["geometry"] = new JsonArray(Geometry.Select(g => (JsonNode)new JsonObject { ["lat"] = g.Lat, ["lon"] = g.Lon }).ToArray()),
            ["tags"] = tags,
        };
    }
}

/// <summary>Fixed lat/lon tiles the survey fetches and caches OSM data in (~11 km north-south): Overpass answers in 20-30 s whatever the size, so fewer, larger requests win.</summary>
public readonly record struct Tile(int Y, int X)
{
    public const double Size = 0.1;

    public static Tile Of(LatLon p) => new((int)Math.Floor(p.Lat / Size), (int)Math.Floor(p.Lon / Size));

    public (double South, double West, double North, double East) Bounds => (Y * Size, X * Size, (Y + 1) * Size, (X + 1) * Size);

    /// <summary>Tiles within `radiusM` of a point (the point's own tile first).</summary>
    public static IEnumerable<Tile> Around(LatLon p, double radiusM)
    {
        var t = Of(p);
        yield return t;
        var dLat = radiusM / 111_000;
        var dLon = radiusM / (111_000 * Math.Max(0.1, Math.Cos(p.Lat * Math.PI / 180)));
        var seen = new HashSet<Tile> { t };
        foreach (var lat in new[] { p.Lat - dLat, p.Lat, p.Lat + dLat })
            foreach (var lon in new[] { p.Lon - dLon, p.Lon, p.Lon + dLon })
                if (seen.Add(Of(new LatLon(lat, lon)))) yield return Of(new LatLon(lat, lon));
    }

    public string Key => FormattableString.Invariant($"{Y}_{X}");
}

/// <summary>Source of OSM highway ways by tile (Overpass with a disk cache in production; fixtures in tests).</summary>
public interface IOsmSource
{
    Task<IReadOnlyList<OsmWay>> WaysAsync(Tile tile, CancellationToken ct);
}
