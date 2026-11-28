using System.Globalization;
using System.Net;
using System.Text.Json.Nodes;
using Terravision.Domain;

namespace Terravision.Application.Telematics;

public sealed class SamsaraOptions
{
    /// <summary>API token with "Read Vehicle Statistics" (and "Read Safety Events &amp; Scores" for camera events).</summary>
    public string ApiToken { get; set; } = "";
    /// <summary>https://api.samsara.com (US) or https://api.eu.samsara.com (EU). A mock server URL works for demos.</summary>
    public string BaseUrl { get; set; } = "https://api.samsara.com";
    /// <summary>Samsara asks for no more than one feed request every 5 seconds.</summary>
    public int StatsIntervalSeconds { get; set; } = 5;
    public bool SafetyEvents { get; set; } = true;
    public int SafetyIntervalSeconds { get; set; } = 30;
    /// <summary>Upper bound on feed pages read per poll (each page is a burst of updates).</summary>
    public int MaxPagesPerPoll { get; set; } = 10;
}

/// <summary>
/// Pure translation of Samsara API responses into Terravision types. Field names follow the
/// Samsara API reference: vehicle stats feed (gps: time, latitude, longitude, headingDegrees,
/// speedMilesPerHour; ecuSpeedMph: time, value) and the safety events stream (id, asset, location,
/// behaviorLabels[].label, startMs / createdAtTime, maxAccelerationGForce).
/// </summary>
public static class SamsaraMapper
{
    public const string Vendor = "samsara";
    private const double MphToMps = 0.44704;

    public static (List<TelemetryPoint> Points, string? EndCursor, bool HasNextPage) MapStatsFeed(JsonNode? body, VehicleIdMap ids)
    {
        var points = new List<TelemetryPoint>();
        foreach (var v in body?["data"] as JsonArray ?? [])
        {
            if (v is null) continue;
            var vendorId = v["id"]?.ToString() ?? "";
            var vehicleId = ids.Resolve(Vendor, vendorId, v["name"]?.GetValue<string>());
            // ECU speed is more accurate than GPS speed; use it when a reading is within 3 s of the fix.
            var ecu = (v["ecuSpeedMph"] as JsonArray ?? [])
                .Select(e => (At: ParseTime(e?["time"]), Mph: e?["value"]?.GetValue<double>()))
                .Where(e => e.At is not null && e.Mph is not null)
                .ToList();
            foreach (var g in v["gps"] as JsonArray ?? [])
            {
                var at = ParseTime(g?["time"]);
                var lat = g?["latitude"]?.GetValue<double>();
                var lon = g?["longitude"]?.GetValue<double>();
                if (at is null || lat is null || lon is null) continue;
                var mph = g!["speedMilesPerHour"]?.GetValue<double>() ?? 0;
                var nearestEcu = ecu.Where(e => Math.Abs((e.At!.Value - at.Value).TotalSeconds) <= 3)
                    .OrderBy(e => Math.Abs((e.At!.Value - at.Value).TotalSeconds)).Select(e => e.Mph).FirstOrDefault();
                if (nearestEcu is not null) mph = nearestEcu.Value;
                points.Add(new TelemetryPoint(vehicleId, at.Value, lat.Value, lon.Value, mph * MphToMps,
                    HeadingDeg: g["headingDegrees"]?.GetValue<double>()));
            }
        }
        var pg = body?["pagination"];
        return (points, pg?["endCursor"]?.GetValue<string>(), pg?["hasNextPage"]?.GetValue<bool>() ?? false);
    }

    public static (List<VendorSafetyEvent> Events, string? EndCursor, bool HasNextPage) MapSafetyStream(JsonNode? body, VehicleIdMap ids)
    {
        var events = new List<VendorSafetyEvent>();
        foreach (var e in body?["data"] as JsonArray ?? [])
        {
            if (e is null) continue;
            var asset = e["asset"];
            var vendorId = asset?["id"]?.ToString() ?? "";
            if (vendorId.Length == 0) continue;
            var vehicleId = ids.Resolve(Vendor, vendorId, asset?["name"]?.GetValue<string>());
            var at = e["startMs"] is { } ms
                ? DateTimeOffset.FromUnixTimeMilliseconds(ms.GetValue<long>())
                : ParseTime(e["createdAtTime"]) ?? DateTimeOffset.UtcNow;
            var labels = (e["behaviorLabels"] as JsonArray ?? []).Select(l => l?["label"]?.GetValue<string>()).OfType<string>().ToList();
            var label = labels.FirstOrDefault() ?? "Unknown";
            var mapped = labels.Select(MapLabel).FirstOrDefault(t => t is not null);
            events.Add(new VendorSafetyEvent(Vendor, e["id"]?.ToString() ?? Guid.NewGuid().ToString("N"), vehicleId, at,
                string.Join(",", labels.DefaultIfEmpty("Unknown")), mapped, labels.Any(IsCollisionLabel),
                e["location"]?["latitude"]?.GetValue<double>(), e["location"]?["longitude"]?.GetValue<double>(),
                e["maxAccelerationGForce"]?.GetValue<double>(), e["inboxEventUrl"]?.GetValue<string>()));
        }
        var pg = body?["pagination"];
        return (events, pg?["endCursor"]?.GetValue<string>(), pg?["hasNextPage"]?.GetValue<bool>() ?? false);
    }

    /// <summary>Samsara behavior labels to Terravision event types (null = kept as a raw label only).</summary>
    public static SafetyEventType? MapLabel(string label)
    {
        var l = label.ToLowerInvariant();
        if (l.Contains("brak")) return SafetyEventType.HarshBrake;
        if (l.Contains("accel")) return SafetyEventType.HarshAcceleration;
        if (l.Contains("turn") || l.Contains("corner")) return SafetyEventType.HarshCornering;
        if (l.Contains("speed")) return SafetyEventType.Speeding;
        if (l.Contains("followingdistance") || l.Contains("following_distance") || l.Contains("tailgat")) return SafetyEventType.Tailgating;
        if (l.Contains("forwardcollision") || l.Contains("nearcollision") || l.Contains("near_collision")) return SafetyEventType.ForwardCollisionRisk;
        if (l.Contains("pedestrian") || l.Contains("vulnerable")) return SafetyEventType.VulnerableRoadUserInPath;
        return null;
    }

    public static bool IsCollisionLabel(string label) =>
        label.Contains("crash", StringComparison.OrdinalIgnoreCase) ||
        (label.Contains("collision", StringComparison.OrdinalIgnoreCase) &&
         !label.Contains("near", StringComparison.OrdinalIgnoreCase) && !label.Contains("forward", StringComparison.OrdinalIgnoreCase));

    private static DateTimeOffset? ParseTime(JsonNode? n) =>
        n?.GetValue<string>() is { } s && DateTimeOffset.TryParse(s, CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal, out var t)
            ? t
            : null;
}

/// <summary>
/// Polls Samsara's vehicle stats feed (gps, ecuSpeedMph, engineStates; the feed allows up to three
/// types per request) and the safety events stream, following each endCursor so every update is read
/// once, and backing off on HTTP 429.
/// </summary>
public sealed class SamsaraSource(HttpClient http, SamsaraOptions options, VehicleIdMap ids, TimeProvider clock, string name = "samsara")
    : ITelematicsSource
{
    private string? _statsCursor;
    private string? _safetyCursor;
    private DateTimeOffset _lastSafetyPoll = DateTimeOffset.MinValue;
    private readonly DateTimeOffset _startedAt = clock.GetUtcNow();

    public string Name => name;
    public string Vendor => SamsaraMapper.Vendor;
    public TimeSpan MinInterval => TimeSpan.FromSeconds(Math.Max(5, options.StatsIntervalSeconds));

    public async Task<TelematicsBatch> PollAsync(CancellationToken ct)
    {
        var points = new List<TelemetryPoint>();
        for (var page = 0; page < options.MaxPagesPerPoll; page++)
        {
            var url = "/fleet/vehicles/stats/feed?types=gps,ecuSpeedMph,engineStates" +
                      (_statsCursor is null ? "" : "&after=" + Uri.EscapeDataString(_statsCursor));
            var body = await GetAsync(url, ct);
            var (pts, cursor, more) = SamsaraMapper.MapStatsFeed(body, ids);
            points.AddRange(pts);
            if (cursor is not null) _statsCursor = cursor;
            if (!more) break;
        }

        var events = new List<VendorSafetyEvent>();
        var now = clock.GetUtcNow();
        if (options.SafetyEvents && now - _lastSafetyPoll >= TimeSpan.FromSeconds(Math.Max(5, options.SafetyIntervalSeconds)))
        {
            _lastSafetyPoll = now;
            for (var page = 0; page < options.MaxPagesPerPoll; page++)
            {
                // Without endTime the stream is an unending feed; startTime only matters for the first call.
                var url = "/safety-events/stream?includeAsset=true&startTime=" +
                          Uri.EscapeDataString(_startedAt.AddHours(-1).ToString("yyyy-MM-ddTHH:mm:ssZ", CultureInfo.InvariantCulture)) +
                          (_safetyCursor is null ? "" : "&after=" + Uri.EscapeDataString(_safetyCursor));
                JsonNode? body;
                try
                {
                    body = await GetAsync(url, ct);
                }
                catch (HttpRequestException ex) when (ex.StatusCode is HttpStatusCode.Forbidden or HttpStatusCode.NotFound)
                {
                    break;  // token lacks the safety scope, or the plan has no cameras: telematics still flows
                }
                var (evs, cursor, more) = SamsaraMapper.MapSafetyStream(body, ids);
                events.AddRange(evs);
                if (cursor is not null) _safetyCursor = cursor;
                if (!more) break;
            }
        }
        return new TelematicsBatch(points, events);
    }

    private async Task<JsonNode?> GetAsync(string pathAndQuery, CancellationToken ct)
    {
        using var req = new HttpRequestMessage(HttpMethod.Get, new Uri(new Uri(options.BaseUrl.TrimEnd('/') + "/"), pathAndQuery.TrimStart('/')));
        req.Headers.Authorization = new("Bearer", options.ApiToken);
        using var res = await http.SendAsync(req, ct);
        if (res.StatusCode == (HttpStatusCode)429)
            throw new TelematicsRateLimitedException(res.Headers.RetryAfter?.Delta ?? TimeSpan.FromSeconds(30));
        if (!res.IsSuccessStatusCode)
            throw new HttpRequestException($"Samsara {req.RequestUri!.AbsolutePath} returned {(int)res.StatusCode}", null, res.StatusCode);
        return JsonNode.Parse(await res.Content.ReadAsStringAsync(ct));
    }
}
