using System.Collections.Concurrent;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using Terravision.Application;
using Terravision.Application.RoadAhead;
using Terravision.Application.State;
using Terravision.Application.Weather;
using Terravision.Domain;

namespace Terravision.Api;

public sealed class ScenarioOptions
{
    /// <summary>Base URL of tv-scenario-server (C++ scenario engine + Vulkan renderer). Empty disables scenarios.</summary>
    public string Endpoint { get; set; } = "";
    /// <summary>Max distance (m) from a corridor centreline for a truck to be matched to it.</summary>
    public double MatchRadiusM { get; set; } = 150;
}


/// <summary>Road conditions reported for a corridor (weather feed, road reports, a dispatcher).</summary>
public sealed record CorridorConditions(string? Surface, double? VisibilityM, bool? Night);

public sealed record CorridorMatch(string CorridorId, string CorridorName, double StationM, double DistanceM);

/// <summary>Thin HTTP client for tv-scenario-server.</summary>
public sealed class ScenarioClient(HttpClient http)
{
    public async Task<JsonNode?> GetAsync(string path, CancellationToken ct)
    {
        using var res = await http.GetAsync(path, ct);
        return res.IsSuccessStatusCode ? JsonNode.Parse(await res.Content.ReadAsStringAsync(ct)) : null;
    }

    public async Task<(int Status, JsonNode? Body)> PostAsync(string path, JsonNode body, CancellationToken ct)
    {
        using var content = new StringContent(body.ToJsonString(), Encoding.UTF8, "application/json");
        using var res = await http.PostAsync(path, content, ct);
        var text = await res.Content.ReadAsStringAsync(ct);
        return ((int)res.StatusCode, string.IsNullOrWhiteSpace(text) ? null : JsonNode.Parse(text));
    }

    public async Task<(byte[] Bytes, string ContentType)?> GetFileAsync(string path, CancellationToken ct)
    {
        using var res = await http.GetAsync(path, ct);
        if (!res.IsSuccessStatusCode) return null;
        return (await res.Content.ReadAsByteArrayAsync(ct), res.Content.Headers.ContentType?.MediaType ?? "application/octet-stream");
    }
}

/// <summary>
/// Map-matches a position to the nearest modeled corridor. Corridor geometry is fetched once from the
/// scenario service and cached; matching is a nearest-point search (corridors are a few km long).
/// </summary>
public sealed class CorridorMatcher(ScenarioClient client, ScenarioOptions options, ILogger<CorridorMatcher> log)
{
    private sealed record Pt(double S, double Lat, double Lon);
    private sealed record Corridor(string Id, string Name, List<Pt> Points);
    private List<Corridor>? _corridors;
    private readonly SemaphoreSlim _gate = new(1, 1);

    public async Task<CorridorMatch?> MatchAsync(double lat, double lon, CancellationToken ct)
    {
        var corridors = await LoadAsync(ct);
        CorridorMatch? best = null;
        foreach (var c in corridors)
        {
            foreach (var p in c.Points)
            {
                var d = Haversine(lat, lon, p.Lat, p.Lon);
                if (d <= options.MatchRadiusM && (best is null || d < best.DistanceM))
                    best = new CorridorMatch(c.Id, c.Name, p.S, d);
            }
        }
        return best;
    }

    public async Task<IReadOnlyList<(string Id, string Name)>> ListAsync(CancellationToken ct) =>
        (await LoadAsync(ct)).Select(c => (c.Id, c.Name)).ToList();

    private async Task<List<Corridor>> LoadAsync(CancellationToken ct)
    {
        if (_corridors is not null) return _corridors;
        await _gate.WaitAsync(ct);
        try
        {
            if (_corridors is not null) return _corridors;
            var list = new List<Corridor>();
            var summary = await client.GetAsync("/corridors", ct) as JsonArray ?? new JsonArray();
            foreach (var c in summary)
            {
                var id = c!["id"]!.GetValue<string>();
                var geo = await client.GetAsync($"/corridors/{id}/geometry?step=10", ct);
                var pts = (geo?["points"] as JsonArray ?? new JsonArray())
                    .Select(p => new Pt(p!["s"]!.GetValue<double>(), p["lat"]!.GetValue<double>(), p["lon"]!.GetValue<double>()))
                    .ToList();
                list.Add(new Corridor(id, c["name"]!.GetValue<string>(), pts));
            }
            log.LogInformation("Loaded {Count} scenario corridors for map matching", list.Count);
            return _corridors = list;
        }
        finally
        {
            _gate.Release();
        }
    }

    private static double Haversine(double lat1, double lon1, double lat2, double lon2)
    {
        const double r = 6_371_000;
        var dLat = (lat2 - lat1) * Math.PI / 180;
        var dLon = (lon2 - lon1) * Math.PI / 180;
        var a = Math.Sin(dLat / 2) * Math.Sin(dLat / 2) +
                Math.Cos(lat1 * Math.PI / 180) * Math.Cos(lat2 * Math.PI / 180) * Math.Sin(dLon / 2) * Math.Sin(dLon / 2);
        return 2 * r * Math.Asin(Math.Sqrt(a));
    }
}

/// <summary>
/// Builds scenario requests from a truck's live state and runs them: where it is (map-matched corridor
/// and station), how it is driven (recent speed, following distance from the dashcam, hours behind the
/// wheel), what it carries (profile) and road conditions, plus any what-if overrides from the UI.
/// </summary>
public sealed class VehicleScenarioService(
    ScenarioClient client,
    CorridorMatcher matcher,
    IVehicleStateStore store,
    RiskService risk,
    IDispatchNotificationHandler notifications,
    VehicleProfileBook profiles,
    VehicleWeatherService weather,
    ILogger<VehicleScenarioService> log)
{
    private readonly ConcurrentDictionary<string, CorridorConditions> _conditions = new();
    private readonly Dictionary<string, DateTimeOffset> _lastNotified = new();
    private readonly object _notifyGate = new();

    /** Claims the right to notify for this truck (at most once per 10 minutes, race-free). */
    private bool TryClaim(string vehicleId)
    {
        lock (_notifyGate)
        {
            if (_lastNotified.TryGetValue(vehicleId, out var at) && DateTimeOffset.UtcNow - at < TimeSpan.FromMinutes(10)) return false;
            _lastNotified[vehicleId] = DateTimeOffset.UtcNow;
            return true;
        }
    }

    private void Release(string vehicleId)
    {
        lock (_notifyGate) _lastNotified.Remove(vehicleId);
    }

    public void SetProfile(string vehicleId, VehicleProfile p) => profiles.Set(vehicleId, p);
    public VehicleProfile? Profile(string vehicleId) => profiles.Get(vehicleId);
    public void SetConditions(string corridorId, CorridorConditions c) => _conditions[corridorId] = c;
    public IReadOnlyDictionary<string, CorridorConditions> Conditions => _conditions;

    public async Task<(int Status, JsonNode Body)> PredictAsync(string vehicleId, JsonObject? overrides, bool render, CancellationToken ct)
    {
        var state = store.Find(vehicleId);
        if (state is null) return (404, new JsonObject { ["error"] = "unknown vehicle" });

        TelemetryPoint? last;
        double avgSpeed;
        double? headway;
        lock (state.Gate)
        {
            last = state.Points.Count > 0 ? state.Points[^1] : null;
            var from = last?.Timestamp.AddSeconds(-60) ?? DateTimeOffset.MinValue;
            var recent = state.Points.Where(p => p.Timestamp >= from).ToList();
            avgSpeed = recent.Count > 0 ? recent.Average(p => p.SpeedMps) : 0;
            headway = state.Vision.LastOrDefault(v => v.HeadwayS is > 0)?.HeadwayS;
        }
        if (last is null) return (404, new JsonObject { ["error"] = "no position for this truck yet" });

        var match = await matcher.MatchAsync(last.Latitude, last.Longitude, ct);
        if (match is null)
            return (409, new JsonObject { ["error"] = "This truck is not on a modeled corridor, so there is no 3D scenario for its location yet." });

        var assessment = await risk.AssessAsync(vehicleId, ct);
        var req = new JsonObject
        {
            ["corridorId"] = match.CorridorId,
            ["startStationM"] = match.StationM,
            ["render"] = render,
        };
        var driver = new JsonObject();
        if (avgSpeed > 5) driver["speedMps"] = Math.Round(avgSpeed, 2);
        if (headway is not null) driver["headwayS"] = Math.Round(headway.Value, 2);
        if (assessment?.Features.ContinuousDrivingHours > 8) driver["fatigued"] = true;
        if (driver.Count > 0) req["driver"] = driver;

        if (Profile(vehicleId) is { } p)
        {
            var truck = new JsonObject();
            if (p.Cargo is not null) truck["cargo"] = p.Cargo;
            if (p.LoadFraction is not null) truck["loadFraction"] = p.LoadFraction;
            if (p.CargoValueUsd is not null) truck["cargoValueUsd"] = p.CargoValueUsd;
            if (p.TruckValueUsd is not null) truck["truckValueUsd"] = p.TruckValueUsd;
            req["truck"] = truck;
        }
        var weatherResult = await weather.ResolveAsync(last, ct);
        foreach (var warning in weatherResult.Warnings)
            log.LogWarning("Scenario weather for {VehicleId}: {Warning}", vehicleId, warning);
        var weatherConditions = JsonSerializer.SerializeToNode(weatherResult.Conditions, WeatherScenarioJson.Options) as JsonObject;
        if (weatherConditions is { Count: > 0 }) req["conditions"] = weatherConditions;
        if (_conditions.TryGetValue(match.CorridorId, out var c))
        {
            var cond = req["conditions"] as JsonObject ?? new JsonObject();
            if (c.Surface is not null) cond["surface"] = c.Surface;
            if (c.VisibilityM is not null) cond["visibilityM"] = c.VisibilityM;
            if (c.Night is not null) cond["night"] = c.Night;
            req["conditions"] = cond;
        }
        if (overrides is not null) Merge(req, overrides);

        var (status, body) = await client.PostAsync("/predict", req, ct);
        if (body is not JsonObject obj) return (502, new JsonObject { ["error"] = "scenario service returned no result" });
        obj["vehicleId"] = vehicleId;
        obj["match"] = new JsonObject
        {
            ["corridorId"] = match.CorridorId,
            ["corridorName"] = match.CorridorName,
            ["stationM"] = match.StationM,
            ["distanceFromCentrelineM"] = Math.Round(match.DistanceM, 1),
        };
        obj["sentRequest"] = req.DeepClone();
        obj["weather"] = JsonSerializer.SerializeToNode(weatherResult, WeatherScenarioJson.Options);
        RewriteRender(obj);
        return (status, obj);
    }

    /// <summary>On escalation: predict, and if an incident is likely, put it in the dispatcher inbox.</summary>
    public async Task NotifyPredictionAsync(string vehicleId, CancellationToken ct)
    {
        if (!TryClaim(vehicleId)) return;
        // Predict without rendering first; only queue a 3D render for incidents worth a notification.
        var (status, body) = await PredictAsync(vehicleId, null, render: false, ct);
        var ml = body["mostLikely"] as JsonObject;
        var type = ml?["type"]?.GetValue<string>();
        var likelihood = ml?["likelihood"]?.GetValue<double>() ?? 0;
        if (status != 200 || ml is null || type is null or "none" || likelihood < 0.3)
        {
            Release(vehicleId);  // nothing to say yet; check again on the next pass
            return;
        }
        _ = await PredictAsync(vehicleId, null, render: true, ct);

        var seconds = body["timeToEventS"]?.GetValue<double>() ?? 0;
        var cost = body["cost"]?["carrierDirectTotal"]?.GetValue<double>() ?? 0;
        var corridor = body["match"]?["corridorName"]?.GetValue<string>() ?? "this corridor";
        var envelope = new JsonObject
        {
            ["event_id"] = $"scenario-{vehicleId}-{Guid.NewGuid():N}",
            ["event_type"] = NotificationIngestor.EventType,
            ["schema_version"] = NotificationIngestor.SchemaVersion,
            ["produced_at"] = DateTimeOffset.UtcNow,
            ["producer"] = "scenario-engine",
            ["payload"] = new JsonObject
            {
                ["title"] = $"{vehicleId}: {ml["label"]?.GetValue<string>()} likely on {corridor}",
                ["body"] = $"{likelihood * 100:0}% likely in about {FormatEta(seconds)} at current speed. " +
                           $"Estimated carrier cost if it happens: ${cost:N0}. {ml["reason"]?.GetValue<string>()}",
                ["severity"] = likelihood >= 0.6 ? "critical" : "warning",
                ["category"] = "predicted_incident",
                ["vehicle_id"] = vehicleId,
                ["link"] = $"/vehicles/{vehicleId}?scenario=1",
            },
        };
        var r = await notifications.HandleAsync(envelope.ToJsonString(), ct);
        log.LogInformation("Scenario notification for {VehicleId}: {Status}", vehicleId, r.Status);
    }

    private static string FormatEta(double s) => s < 90 ? $"{s:0} s" : $"{s / 60:0} min";

    private static void RewriteRender(JsonObject obj)
    {
        if (obj["render"] is not JsonObject r) return;
        RewriteRenderStatus(r);
    }

    public static void RewriteRenderStatus(JsonObject obj)
    {
        foreach (var key in new[] { "clipUrl", "posterUrl", "previewUrl", "previewPosterUrl" })
            if (obj[key]?.GetValue<string>() is { } url) obj[key] = "/api/v1/scenarios" + url;
    }

    /// <summary>Deep merge: objects merge recursively, everything else replaces.</summary>
    private static void Merge(JsonObject target, JsonObject source)
    {
        foreach (var (k, v) in source)
        {
            if (v is JsonObject so && target[k] is JsonObject to) Merge(to, so);
            else target[k] = v?.DeepClone();
        }
    }
}

public static class ScenarioEndpoints
{
    public static void MapScenarioEndpoints(this RouteGroupBuilder api, bool enabled)
    {
        var s = api.MapGroup("/scenarios");
        IResult Disabled() => Results.Problem("Scenario service is not configured (Terravision:Scenario:Endpoint).", statusCode: 503);

        s.MapGet("/corridors", async (ScenarioClient c, CancellationToken ct) =>
            !enabled ? Disabled() : await c.GetAsync("/corridors", ct) is { } j ? Results.Json(j) : Results.StatusCode(502));

        s.MapGet("/corridors/{id}/geometry", async (string id, double? step, ScenarioClient c, CancellationToken ct) =>
            !enabled ? Disabled() : await c.GetAsync($"/corridors/{Uri.EscapeDataString(id)}/geometry?step={step ?? 25}", ct) is { } j
                ? Results.Json(j) : Results.NotFound());

        s.MapGet("/conditions", (VehicleScenarioService v) =>
            !enabled ? Disabled() : Results.Ok(v.Conditions));

        // Road conditions for a corridor (e.g. from a weather feed or a dispatcher's road report).
        s.MapPut("/corridors/{id}/conditions", (string id, CorridorConditions body, VehicleScenarioService v) =>
        {
            if (!enabled) return Disabled();
            v.SetConditions(id, body);
            return Results.Ok(body);
        });

        // Free-form prediction on a showcase corridor (scenario library / what-if without a truck).
        s.MapPost("/predict", async (HttpRequest req, ScenarioClient c, CancellationToken ct) =>
        {
            if (!enabled) return Disabled();
            var body = await JsonNode.ParseAsync(req.Body, cancellationToken: ct) as JsonObject ?? new JsonObject();
            var (status, res) = await c.PostAsync("/predict", body, ct);
            if (res is JsonObject o && o["render"] is JsonObject r) VehicleScenarioService.RewriteRenderStatus(r);
            return Results.Json(res, statusCode: status);
        });

        s.MapGet("/renders/{key}", async (string key, ScenarioClient c, CancellationToken ct) =>
        {
            if (!enabled) return Disabled();
            if (await c.GetAsync($"/renders/{Uri.EscapeDataString(key)}", ct) is not JsonObject o) return Results.NotFound();
            VehicleScenarioService.RewriteRenderStatus(o);
            return Results.Json(o);
        });

        s.MapGet("/files/{key}/{file}", async (string key, string file, ScenarioClient c, CancellationToken ct) =>
        {
            if (!enabled) return Disabled();
            if (file is not ("clip.mp4" or "poster.png")) return Results.NotFound();
            var f = await c.GetFileAsync($"/files/{Uri.EscapeDataString(key)}/{file}", ct);
            return f is null ? Results.NotFound() : Results.File(f.Value.Bytes, f.Value.ContentType, enableRangeProcessing: true);
        });

        // Quick low-resolution preview rendered ahead of the full clip.
        s.MapGet("/files/{key}/preview/{file}", async (string key, string file, ScenarioClient c, CancellationToken ct) =>
        {
            if (!enabled) return Disabled();
            if (file is not ("clip.mp4" or "poster.png")) return Results.NotFound();
            var f = await c.GetFileAsync($"/files/{Uri.EscapeDataString(key)}/preview/{file}", ct);
            return f is null ? Results.NotFound() : Results.File(f.Value.Bytes, f.Value.ContentType, enableRangeProcessing: true);
        });

        api.MapPost("/vehicles/{vehicleId}/scenario", async (string vehicleId, HttpRequest req, VehicleScenarioService v, CancellationToken ct) =>
        {
            if (!enabled) return Disabled();
            JsonObject? overrides = null;
            if (req.ContentLength > 0) overrides = await JsonNode.ParseAsync(req.Body, cancellationToken: ct) as JsonObject;
            var render = overrides?["render"]?.GetValue<bool>() ?? true;
            overrides?.Remove("render");
            var (status, body) = await v.PredictAsync(vehicleId, overrides, render, ct);
            return Results.Json(body, statusCode: status);
        });

        api.MapPut("/vehicles/{vehicleId}/profile", (string vehicleId, VehicleProfile body, VehicleScenarioService v) =>
        {
            if (!enabled) return Disabled();
            v.SetProfile(vehicleId, body);
            return Results.Ok(body);
        });

        api.MapGet("/vehicles/{vehicleId}/profile", (string vehicleId, VehicleScenarioService v) =>
            !enabled ? Disabled() : v.Profile(vehicleId) is { } p ? Results.Ok(p) : Results.NotFound());
    }
}
