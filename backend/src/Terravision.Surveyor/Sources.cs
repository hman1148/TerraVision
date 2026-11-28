using System.Globalization;
using System.Net;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Terravision.Surveyor;

public sealed class SurveyorOptions
{
    public string[] OverpassEndpoints { get; set; } =
        [
            "https://overpass-api.de/api/interpreter",
            "https://overpass.kumi.systems/api/interpreter",
            "https://maps.mail.ru/osm/tools/overpass/api/interpreter",
        ];
    public string ElevationEndpoint { get; set; } =
        "https://elevation.nationalmap.gov/arcgis/rest/services/3DEPElevation/ImageServer/getSamples";
    public string CacheDirectory { get; set; } = "/data";
    public double AheadM { get; set; } = 8047;
    public double BehindM { get; set; } = 1609;
    public double MaxAheadM { get; set; } = 40_000;
    public double MaxSnapM { get; set; } = 75;
    public double TileTtlDays { get; set; } = 14;
    public double SurveyTtlDays { get; set; } = 7;
    public double SurveyTimeoutSeconds { get; set; } = 240;
    public int ElevationBatch { get; set; } = 150;
    public string UserAgent { get; set; } = "Terravision-Surveyor/1.0 (fleet road-risk survey)";
}

/// <summary>Writes a file atomically (temp file + rename) so a crash never leaves half a cache entry.</summary>
internal static class DiskCache
{
    public static async Task<JsonNode?> ReadAsync(string path, TimeSpan ttl, CancellationToken ct)
    {
        try
        {
            var info = new FileInfo(path);
            if (!info.Exists || DateTime.UtcNow - info.LastWriteTimeUtc > ttl) return null;
            await using var f = File.OpenRead(path);
            return await JsonNode.ParseAsync(f, cancellationToken: ct);
        }
        catch (Exception e) when (e is IOException or JsonException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    public static async Task WriteAsync(string path, JsonNode node, CancellationToken ct)
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            var tmp = path + "." + Guid.NewGuid().ToString("N")[..8] + ".tmp";
            await File.WriteAllTextAsync(tmp, node.ToJsonString(), ct);
            File.Move(tmp, path, overwrite: true);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            // A read-only or full cache volume only costs a refetch.
        }
    }
}

/// <summary>OSM highways per tile from the Overpass API, cached on disk. One request at a time, as Overpass asks.</summary>
public sealed class OverpassOsmSource(HttpClient http, SurveyorOptions options, ILogger<OverpassOsmSource> log) : IOsmSource
{
    private static readonly SemaphoreSlim Gate = new(1, 1);

    public async Task<IReadOnlyList<OsmWay>> WaysAsync(Tile tile, CancellationToken ct)
    {
        var path = Path.Combine(options.CacheDirectory, "osm", tile.Key + ".json");
        var ttl = TimeSpan.FromDays(options.TileTtlDays);
        if (await DiskCache.ReadAsync(path, ttl, ct) is { } cached) return OsmWay.ParseOverpass(cached);

        await Gate.WaitAsync(ct);
        try
        {
            if (await DiskCache.ReadAsync(path, ttl, ct) is { } again) return OsmWay.ParseOverpass(again);
            var (s, w, n, e) = tile.Bounds;
            var query = string.Create(CultureInfo.InvariantCulture,
                $"[out:json][timeout:60];(way[\"highway\"~\"{OsmWay.HighwayFilter}\"]({s},{w},{n},{e}););out body geom;");
            var doc = await FetchAsync(query, ct);
            var ways = OsmWay.ParseOverpass(doc);
            var slim = new JsonObject { ["elements"] = new JsonArray(ways.Select(x => (JsonNode)x.ToJson()).ToArray()) };
            await DiskCache.WriteAsync(path, slim, ct);
            log.LogInformation("Fetched OSM tile {Tile}: {Ways} ways", tile.Key, ways.Count);
            return ways;
        }
        finally
        {
            Gate.Release();
        }
    }

    private async Task<JsonNode> FetchAsync(string query, CancellationToken ct)
    {
        Exception? last = null;
        for (var attempt = 0; attempt < 2 * options.OverpassEndpoints.Length; attempt++)
        {
            var endpoint = options.OverpassEndpoints[attempt % options.OverpassEndpoints.Length];
            try
            {
                using var req = new HttpRequestMessage(HttpMethod.Post, endpoint)
                {
                    Content = new FormUrlEncodedContent([new("data", query)]),
                };
                req.Headers.UserAgent.ParseAdd(options.UserAgent);
                req.Headers.Accept.ParseAdd("application/json");
                using var res = await http.SendAsync(req, ct);
                if (res.StatusCode is HttpStatusCode.TooManyRequests or >= HttpStatusCode.InternalServerError)
                {
                    last = new HttpRequestException($"{endpoint} returned {(int)res.StatusCode}");
                    await Task.Delay(TimeSpan.FromSeconds(2 * (attempt + 1)), ct);
                    continue;
                }
                res.EnsureSuccessStatusCode();
                var doc = await JsonNode.ParseAsync(await res.Content.ReadAsStreamAsync(ct), cancellationToken: ct)
                          ?? throw new JsonException("empty Overpass response");
                // Overpass reports query timeouts inside a 200 response.
                if (doc["remark"]?.GetValue<string>() is { } remark && remark.Contains("error", StringComparison.OrdinalIgnoreCase))
                {
                    last = new HttpRequestException($"{endpoint}: {remark}");
                    continue;
                }
                return doc;
            }
            catch (Exception e) when (e is HttpRequestException or JsonException or TaskCanceledException && !ct.IsCancellationRequested)
            {
                last = e;
                log.LogWarning("Overpass request to {Endpoint} failed: {Error}", endpoint, e.Message);
            }
        }
        throw new SurveyException(502, "OpenStreetMap (Overpass) is unavailable: " + last?.Message);
    }
}

/// <summary>Ground elevation from the USGS 3DEP image service (US coverage, ~10 m resolution or better).</summary>
public sealed class UsgsElevationSource(HttpClient http, SurveyorOptions options, ILogger<UsgsElevationSource> log) : IElevationSource
{
    public string Name => "USGS 3D Elevation Program (3DEP) via elevation.nationalmap.gov";

    public async Task<double?[]> ElevationsAsync(IReadOnlyList<LatLon> points, CancellationToken ct)
    {
        var result = new double?[points.Count];
        for (var start = 0; start < points.Count; start += options.ElevationBatch)
        {
            var chunk = points.Skip(start).Take(options.ElevationBatch).ToList();
            var values = await FetchAsync(chunk, ct);
            for (var i = 0; i < chunk.Count; i++) result[start + i] = values[i];
        }
        return result;
    }

    private async Task<double?[]> FetchAsync(List<LatLon> chunk, CancellationToken ct)
    {
        var geometry = new JsonObject
        {
            ["points"] = new JsonArray(chunk.Select(p => (JsonNode)new JsonArray(p.Lon, p.Lat)).ToArray()),
            ["spatialReference"] = new JsonObject { ["wkid"] = 4326 },
        };
        Exception? last = null;
        for (var attempt = 0; attempt < 3; attempt++)
        {
            try
            {
                using var req = new HttpRequestMessage(HttpMethod.Post, options.ElevationEndpoint)
                {
                    Content = new FormUrlEncodedContent([
                        new("geometry", geometry.ToJsonString()),
                        new("geometryType", "esriGeometryMultipoint"),
                        new("returnFirstValueOnly", "true"),
                        new("f", "json"),
                    ]),
                };
                req.Headers.UserAgent.ParseAdd(options.UserAgent);
                using var res = await http.SendAsync(req, ct);
                res.EnsureSuccessStatusCode();
                var doc = await JsonNode.ParseAsync(await res.Content.ReadAsStreamAsync(ct), cancellationToken: ct);
                if (doc?["error"] is { } err) throw new HttpRequestException("3DEP error: " + err.ToJsonString());
                var values = new double?[chunk.Count];
                // Samples come back in any order; locationId is the index into the multipoint.
                foreach (var s in doc?["samples"] as JsonArray ?? [])
                {
                    var id = s?["locationId"]?.GetValue<int>() ?? -1;
                    if (id < 0 || id >= chunk.Count) continue;
                    var raw = s!["value"];
                    var v = double.NaN;
                    var ok = raw is JsonValue jv && (jv.TryGetValue(out v) ||
                             (jv.TryGetValue<string>(out var str) && double.TryParse(str, NumberStyles.Float, CultureInfo.InvariantCulture, out v)));
                    // 3DEP fills voids with large negative numbers.
                    if (ok && v > -500 && v < 9000) values[id] = v;
                }
                return values;
            }
            catch (Exception e) when (e is HttpRequestException or JsonException or InvalidOperationException
                                          or TaskCanceledException && !ct.IsCancellationRequested)
            {
                last = e;
                log.LogWarning("3DEP request failed (attempt {Attempt}): {Error}", attempt + 1, e.Message);
                await Task.Delay(TimeSpan.FromSeconds(attempt + 1), ct);
            }
        }
        throw new SurveyException(502, "USGS 3DEP elevation is unavailable: " + last?.Message);
    }
}
