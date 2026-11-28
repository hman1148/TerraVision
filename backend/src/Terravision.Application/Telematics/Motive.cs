using System.Globalization;
using System.Net;
using System.Text.Json.Nodes;
using Terravision.Domain;

namespace Terravision.Application.Telematics;

public sealed class MotiveOptions
{
    /// <summary>API key (X-Api-Key) or OAuth access token (sent as Bearer when UseBearer is true).</summary>
    public string ApiKey { get; set; } = "";
    public bool UseBearer { get; set; }
    public string BaseUrl { get; set; } = "https://api.gomotive.com";
    public int IntervalSeconds { get; set; } = 30;
    /// <summary>
    /// Unit of current_location.speed. Assumed mph; confirm against a live account before relying on
    /// Motive speeds for risk scoring.
    /// </summary>
    public string SpeedUnit { get; set; } = "mph";
    public int MaxPages { get; set; } = 20;
}

/// <summary>
/// Translation of Motive's v1/vehicle_locations response ("vehicles": [{ "vehicle": { id, number,
/// current_location: { lat, lon, bearing, speed, located_at } } }], "pagination": { per_page,
/// page_no, total }). Location is a last-known snapshot, so the poller keeps only fixes newer than the
/// previous one it saw for each vehicle.
/// </summary>
public static class MotiveMapper
{
    public const string Vendor = "motive";

    public static (List<TelemetryPoint> Points, int Total, int PerPage) MapVehicleLocations(JsonNode? body, VehicleIdMap ids, string speedUnit)
    {
        var points = new List<TelemetryPoint>();
        var factor = speedUnit.Equals("kph", StringComparison.OrdinalIgnoreCase) ? 1 / 3.6 : 0.44704;
        foreach (var w in body?["vehicles"] as JsonArray ?? [])
        {
            var v = w?["vehicle"];
            var loc = v?["current_location"];
            if (v is null || loc is null) continue;
            var lat = loc["lat"]?.GetValue<double>();
            var lon = loc["lon"]?.GetValue<double>();
            var atText = loc["located_at"]?.GetValue<string>();
            if (lat is null || lon is null || atText is null ||
                !DateTimeOffset.TryParse(atText, CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal, out var at)) continue;
            var vehicleId = ids.Resolve(Vendor, v["id"]?.ToString() ?? "", v["number"]?.GetValue<string>());
            points.Add(new TelemetryPoint(vehicleId, at, lat.Value, lon.Value, (loc["speed"]?.GetValue<double>() ?? 0) * factor,
                HeadingDeg: loc["bearing"]?.GetValue<double>()));
        }
        var pg = body?["pagination"];
        return (points, pg?["total"]?.GetValue<int>() ?? points.Count, pg?["per_page"]?.GetValue<int>() ?? 100);
    }
}

public sealed class MotiveSource(HttpClient http, MotiveOptions options, VehicleIdMap ids, string name = "motive") : ITelematicsSource
{
    private readonly Dictionary<string, DateTimeOffset> _lastFix = new();

    public string Name => name;
    public string Vendor => MotiveMapper.Vendor;
    public TimeSpan MinInterval => TimeSpan.FromSeconds(Math.Max(5, options.IntervalSeconds));

    public async Task<TelematicsBatch> PollAsync(CancellationToken ct)
    {
        var fresh = new List<TelemetryPoint>();
        for (var page = 1; page <= options.MaxPages; page++)
        {
            using var req = new HttpRequestMessage(HttpMethod.Get,
                new Uri(new Uri(options.BaseUrl.TrimEnd('/') + "/"), $"v1/vehicle_locations?per_page=100&page_no={page}"));
            if (options.UseBearer) req.Headers.Authorization = new("Bearer", options.ApiKey);
            else req.Headers.Add("X-Api-Key", options.ApiKey);
            using var res = await http.SendAsync(req, ct);
            if (res.StatusCode == (HttpStatusCode)429)
                throw new TelematicsRateLimitedException(res.Headers.RetryAfter?.Delta ?? TimeSpan.FromSeconds(60));
            if (!res.IsSuccessStatusCode)
                throw new HttpRequestException($"Motive vehicle_locations returned {(int)res.StatusCode}", null, res.StatusCode);
            var (pts, total, perPage) = MotiveMapper.MapVehicleLocations(JsonNode.Parse(await res.Content.ReadAsStringAsync(ct)), ids, options.SpeedUnit);
            foreach (var p in pts)
            {
                if (_lastFix.TryGetValue(p.VehicleId, out var last) && p.Timestamp <= last) continue;
                _lastFix[p.VehicleId] = p.Timestamp;
                fresh.Add(p);
            }
            if (page * perPage >= total || pts.Count == 0) break;
        }
        return new TelematicsBatch(fresh, []);
    }
}
