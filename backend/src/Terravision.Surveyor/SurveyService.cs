using System.Collections.Concurrent;
using System.Globalization;
using System.Text.Json.Nodes;

namespace Terravision.Surveyor;

/// <summary>Walks the road at a fix, builds the route and caches the result on disk.</summary>
public sealed class SurveyService(IOsmSource osm, IElevationSource elevation, SurveyorOptions options, TimeProvider clock)
{
    private readonly ConcurrentDictionary<string, Lazy<Task<JsonObject?>>> _inflight = new();

    public async Task<JsonObject?> SurveyAsync(double lat, double lon, double? heading, double aheadM, double behindM, CancellationToken ct)
    {
        // Fixes a few metres apart on the same heading share a survey.
        var key = string.Create(CultureInfo.InvariantCulture,
            $"{lat:0.0000}_{lon:0.0000}_{(heading is { } h ? ((int)Math.Round(((h % 360) + 360) % 360 / 15) % 24).ToString(CultureInfo.InvariantCulture) : "x")}_{aheadM:0}_{behindM:0}");
        var path = Path.Combine(options.CacheDirectory, "survey", key + ".json");
        if (await DiskCache.ReadAsync(path, TimeSpan.FromDays(options.SurveyTtlDays), ct) is JsonObject cached)
        {
            cached["survey"]!["cached"] = true;
            return cached;
        }

        var lazy = _inflight.GetOrAdd(key, _ => new Lazy<Task<JsonObject?>>(() => RunAsync(lat, lon, heading, aheadM, behindM, path)));
        try
        {
            var route = await lazy.Value.WaitAsync(ct);
            return route?.DeepClone().AsObject();
        }
        finally
        {
            if (lazy.Value.IsCompleted) _inflight.TryRemove(new KeyValuePair<string, Lazy<Task<JsonObject?>>>(key, lazy));
        }
    }

    private async Task<JsonObject?> RunAsync(double lat, double lon, double? heading, double aheadM, double behindM, string path)
    {
        // Not tied to one caller's token: concurrent callers share the work.
        using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(options.SurveyTimeoutSeconds));
        try
        {
            var walker = new RoadWalker(osm) { MaxSnapM = options.MaxSnapM };
            var road = await walker.WalkAsync(new LatLon(lat, lon), heading, aheadM, behindM, cts.Token);
            if (road is null) return null;
            var route = await new RouteBuilder(elevation).BuildAsync(road, heading, clock.GetUtcNow(), cts.Token);
            route["survey"]!["cached"] = false;
            await DiskCache.WriteAsync(path, route, cts.Token);
            return route;
        }
        catch (OperationCanceledException) when (cts.IsCancellationRequested)
        {
            throw new SurveyException(504, $"The survey took longer than {options.SurveyTimeoutSeconds:0} s (map data still loading); try again shortly.");
        }
    }
}
