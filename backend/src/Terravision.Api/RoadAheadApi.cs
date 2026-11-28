using System.Text.Json.Nodes;
using System.ComponentModel.DataAnnotations;
using Microsoft.AspNetCore.SignalR;
using Terravision.Application;
using Terravision.Application.Calibration;
using Terravision.Application.Evidence;
using Terravision.Application.RoadAhead;
using Terravision.Application.Telematics;
using Terravision.Application.Weather;
using Terravision.Domain;

namespace Terravision.Api;

/// <summary>The C++ engine's /routes endpoints over HTTP.</summary>
public sealed class HttpRoadAheadEngine(ScenarioClient client) : IRoadAheadEngine
{
    public async Task<JsonArray?> RoutesAsync(CancellationToken ct) => await client.GetAsync("/routes", ct) as JsonArray;

    public async Task<JsonObject?> RouteAsync(string routeId, double stepM, CancellationToken ct) =>
        await client.GetAsync($"/routes/{Uri.EscapeDataString(routeId)}?step={stepM}", ct) as JsonObject;

    public async Task<(int Status, JsonObject? Body)> AssessAsync(string routeId, JsonObject request, CancellationToken ct)
    {
        var (status, body) = await client.PostAsync($"/routes/{Uri.EscapeDataString(routeId)}/ahead", request, ct);
        if (body is JsonObject o)
            foreach (var h in o["hazards"] as JsonArray ?? [])
                if (h?["render"] is JsonObject r) VehicleScenarioService.RewriteRenderStatus(r);
        return (status, body as JsonObject);
    }
}

public sealed class TelematicsOptions
{
    public SamsaraOptions? Samsara { get; set; }
    public MotiveOptions? Motive { get; set; }
    /// <summary>"vendor:vendorVehicleId" → Terravision vehicle id, for trucks whose names differ between systems.</summary>
    public Dictionary<string, string> VehicleMap { get; set; } = new();
}

/// <summary>Polls every configured telematics source and feeds the risk pipeline and the pilot loop.</summary>
public sealed class TelematicsPollingService(
    IEnumerable<ITelematicsSource> sources,
    TelematicsStatusBoard board,
    RiskService risk,
    RoadAheadService roadAhead,
    TelematicsWeatherBook weather,
    IHubContext<FleetHub> hub,
    ILogger<TelematicsPollingService> log) : BackgroundService
{
    protected override Task ExecuteAsync(CancellationToken ct)
    {
        var configured = sources.ToList();
        if (configured.Any(s => string.IsNullOrWhiteSpace(s.Name) || s.MinInterval <= TimeSpan.Zero) ||
            configured.GroupBy(s => s.Name, StringComparer.Ordinal).Any(g => g.Count() > 1))
            throw new InvalidOperationException("Telematics plugins must have unique nonempty names and positive polling intervals.");
        return Task.WhenAll(configured.Select(s => RunAsync(s, ct)));
    }

    private async Task RunAsync(ITelematicsSource source, CancellationToken ct)
    {
        board.Register(source.Name, source.Vendor);
        log.LogInformation("Polling {Vendor} source {Name} every {Interval}", source.Vendor, source.Name, source.MinInterval);
        var backoff = TimeSpan.Zero;
        while (!ct.IsCancellationRequested)
        {
            var wait = source.MinInterval;
            try
            {
                var batch = await source.PollAsync(ct);
                foreach (var observation in batch.Weather)
                {
                    try { weather.Ingest(observation.VehicleId, observation.Observation); }
                    catch (ValidationException ex)
                    {
                        log.LogWarning("Rejected weather from {Source} for {VehicleId}: {Error}",
                            source.Name, observation.VehicleId, ex.Message);
                    }
                }
                board.Success(source.Name, batch);
                if (batch.Points.Count > 0)
                {
                    var r = risk.IngestTelemetry(batch.Points);
                    if (r.Events.Count > 0) await hub.Clients.All.SendAsync(FleetHubEvents.EventsDetected, r.Events, ct);
                }
                if (batch.SafetyEvents.Count > 0)
                {
                    var mapped = batch.SafetyEvents.Where(e => e.MappedType is not null)
                        .Select(e => new SafetyEvent(e.VehicleId, e.MappedType!.Value, EventSource.Vendor, e.At,
                            Severity: Math.Clamp((e.MaxAccelerationG ?? 0.4) / 0.6, 0.3, 1), Magnitude: (e.MaxAccelerationG ?? 0) * 9.80665,  // m/s², like detector events
                            e.Latitude, e.Longitude)).ToList();
                    var added = risk.IngestVendorEvents(mapped);
                    if (added.Count > 0) await hub.Clients.All.SendAsync(FleetHubEvents.EventsDetected, added, ct);
                    roadAhead.OnVendorEvents(batch.SafetyEvents);
                }
                backoff = TimeSpan.Zero;
            }
            catch (OperationCanceledException) when (ct.IsCancellationRequested)
            {
                return;
            }
            catch (TelematicsRateLimitedException rl)
            {
                board.Failure(source.Name, rl.Message);
                wait = rl.RetryAfter;
            }
            catch (Exception ex)
            {
                board.Failure(source.Name, ex.Message);
                backoff = backoff == TimeSpan.Zero ? TimeSpan.FromSeconds(5) : TimeSpan.FromSeconds(Math.Min(300, backoff.TotalSeconds * 2));
                wait = backoff;
                log.LogWarning("Telematics source {Name} failed: {Error} (retry in {Wait})", source.Name, ex.Message, wait);
            }
            try
            {
                await Task.Delay(wait, ct);
            }
            catch (OperationCanceledException)
            {
                return;
            }
        }
    }
}

/// <summary>Watches trucks with fresh positions: road ahead, pilot-loop bookkeeping, notifications.</summary>
public sealed class RoadAheadWorker(
    RoadAheadService roadAhead,
    PredictionTracker tracker,
    Terravision.Application.State.IVehicleStateStore store,
    IHubContext<FleetHub> hub,
    IConfiguration config,
    TimeProvider clock,
    ILogger<RoadAheadWorker> log) : BackgroundService
{
    protected override async Task ExecuteAsync(CancellationToken ct)
    {
        using var timer = new PeriodicTimer(TimeSpan.FromSeconds(config.GetValue("Terravision:RoadAhead:IntervalSeconds", 15)));
        while (await timer.WaitForNextTickAsync(ct))
        {
            try
            {
                tracker.ExpireStale();
                var now = clock.GetUtcNow();
                foreach (var s in store.All())
                {
                    DateTimeOffset? last;
                    lock (s.Gate) last = s.Points.Count > 0 ? s.Points[^1].Timestamp : null;
                    if (last is null || now - last > TimeSpan.FromMinutes(3)) continue;
                    var res = await roadAhead.MonitorAsync(s.VehicleId, ct);
                    if (res is null) continue;
                    await hub.Clients.All.SendAsync(FleetHubEvents.RoadAheadUpdated, RoadAheadEndpoints.Brief(res), ct);
                    if (res["notifiedCaseId"]?.GetValue<string>() is { } caseId)
                        await hub.Clients.All.SendAsync(FleetHubEvents.CaseUpdated, new { caseId, vehicleId = s.VehicleId }, ct);
                }
            }
            catch (Exception ex) when (ex is not OperationCanceledException)
            {
                log.LogError(ex, "Road-ahead pass failed");
            }
        }
    }
}

public static class RoadAheadEndpoints
{
    /// <summary>Compact per-truck summary for the fleet board.</summary>
    public static JsonObject Brief(JsonObject res)
    {
        var top = (res["hazards"] as JsonArray ?? []).OfType<JsonObject>().FirstOrDefault();
        return new JsonObject
        {
            ["vehicleId"] = res["vehicleId"]?.DeepClone(),
            ["routeId"] = res["routeId"]?.DeepClone(),
            ["routeName"] = res["routeName"]?.DeepClone(),
            ["fromPosition"] = res["fromPosition"]?.DeepClone(),
            ["stationM"] = res["match"]?["stationM"]?.DeepClone() ?? res["fromStationM"]?.DeepClone(),
            ["milepost"] = res["match"]?["milepost"]?.DeepClone() ?? res["fromMilepost"]?.DeepClone(),
            ["speedMps"] = res["input"]?["driver"]?["speedMps"]?.DeepClone(),
            ["cargo"] = res["input"]?["truck"]?["cargo"]?.DeepClone(),
            ["hazardCount"] = (res["hazards"] as JsonArray)?.Count ?? 0,
            ["top"] = top is null ? null : new JsonObject
            {
                ["mechanism"] = top["mechanism"]?.DeepClone(),
                ["likelihood"] = top["calibrated"]?["likelihood"]?.DeepClone(),
                ["segment"] = top["segment"]?["name"]?.DeepClone(),
                ["distanceAheadMi"] = top["distanceAheadMi"]?.DeepClone(),
                ["etaS"] = top["etaS"]?.DeepClone(),
                ["headline"] = top["headline"]?.DeepClone(),
            },
            ["expectedCarrierExposureUsd"] = res["expectedCarrierExposureUsd"]?.DeepClone(),
            ["calibration"] = res["calibration"]?["status"]?.DeepClone(),
        };
    }

    public static void MapRoadAheadEndpoints(this RouteGroupBuilder api, bool enabled)
    {
        IResult Disabled() => Results.Problem("Scenario service is not configured (Terravision:Scenario:Endpoint).", statusCode: 503);

        // ---------------------------------------------------------------- routes
        api.MapGet("/routes", async (IRoadAheadEngine e, CancellationToken ct) =>
            !enabled ? Disabled() : await e.RoutesAsync(ct) is { } j ? Results.Json(j) : Results.StatusCode(502));

        api.MapGet("/routes/{id}", async (string id, double? step, IRoadAheadEngine e, CancellationToken ct) =>
            !enabled ? Disabled() : await e.RouteAsync(id, step ?? 400, ct) is { } j ? Results.Json(j) : Results.NotFound());

        api.MapGet("/routes/conditions", (RouteConditionsBook b) => Results.Ok(b.All));

        api.MapGet("/routes/{id}/conditions", (string id, RouteConditionsBook b) => Results.Ok(b.Get(id)));

        api.MapPut("/routes/{id}/conditions", (string id, RouteConditions body, RouteConditionsBook b, TimeProvider clock) =>
        {
            if (!IsSurface(body.Surface) || !IsSurface(body.AboveSnowLine))
                return Results.BadRequest(new { error = "surface must be dry, wet, snow or ice" });
            var c = body with { UpdatedAt = clock.GetUtcNow() };
            b.Set(id, c);
            return Results.Ok(c);
        });

        // ---------------------------------------------------------------- trips (pre-trip)
        api.MapPost("/trips/assess", async (PreTripRequest body, RoadAheadService svc, CancellationToken ct) =>
        {
            if (!enabled) return Disabled();
            if (string.IsNullOrWhiteSpace(body.VehicleId) || string.IsNullOrWhiteSpace(body.RouteId))
                return Results.BadRequest(new { error = "vehicleId and routeId are required" });
            var (status, res) = await svc.PreTripAsync(body, ct);
            return Results.Json(res, statusCode: status);
        });

        api.MapGet("/trips", (TripBook trips) => Results.Ok(trips.All().Select(RoadAheadService.TripJson)));

        api.MapDelete("/trips/{vehicleId}", (string vehicleId, TripBook trips) => trips.Remove(vehicleId) ? Results.NoContent() : Results.NotFound());

        // ---------------------------------------------------------------- live road ahead
        api.MapGet("/vehicles/{vehicleId}/road-ahead", async (string vehicleId, bool? fresh, RoadAheadService svc, CancellationToken ct) =>
        {
            if (!enabled) return Disabled();
            if (fresh != true && svc.LastLive(vehicleId) is { } cached) return Results.Json(cached);
            var (status, res) = await svc.LiveAsync(vehicleId, null, render: false, ct);
            return Results.Json(res, statusCode: status);
        });

        // What-if: overrides merge into the engine request (driver.speedMps, driver.usesEngineBrake, conditions...).
        api.MapPost("/vehicles/{vehicleId}/road-ahead", async (string vehicleId, HttpRequest req, RoadAheadService svc, CancellationToken ct) =>
        {
            if (!enabled) return Disabled();
            JsonObject? overrides = null;
            if (req.ContentLength > 0) overrides = await JsonNode.ParseAsync(req.Body, cancellationToken: ct) as JsonObject;
            var render = overrides?["render"]?.GetValue<bool>() ?? false;
            overrides?.Remove("render");
            var (status, res) = await svc.LiveAsync(vehicleId, overrides is { Count: > 0 } ? overrides : null, render, ct);
            return Results.Json(res, statusCode: status);
        });

        api.MapGet("/fleet/road-ahead", (RoadAheadService svc, Terravision.Application.State.IVehicleStateStore store) =>
            Results.Json(new JsonArray(store.All().Select(s => svc.LastLive(s.VehicleId)).OfType<JsonObject>()
                .Select(r => (JsonNode)Brief(r)).ToArray())));

        // ---------------------------------------------------------------- cases & evidence
        api.MapGet("/cases", (string? vehicleId, int? limit, IEvidenceLedger ledger) =>
            Results.Ok(ledger.Cases(vehicleId, Math.Clamp(limit ?? 200, 1, 2000))));

        api.MapGet("/cases/{caseId}", (string caseId, IEvidenceLedger ledger) =>
        {
            var entries = ledger.List(caseId: caseId, limit: int.MaxValue);
            if (entries.Count == 0) return Results.NotFound();
            return Results.Json(new JsonObject
            {
                ["caseId"] = caseId,
                ["summary"] = System.Text.Json.JsonSerializer.SerializeToNode(ledger.Cases(entries[0].VehicleId, 2000)
                    .FirstOrDefault(c => c.CaseId == caseId), new System.Text.Json.JsonSerializerOptions(System.Text.Json.JsonSerializerDefaults.Web)),
                ["entries"] = new JsonArray(entries.Select(e => (JsonNode)RoadAheadService.RecordJson(e)).ToArray()),
            });
        });

        api.MapPost("/cases/{caseId}/acknowledge", async (string caseId, AcknowledgeRequest body, RoadAheadService svc,
                                                         IHubContext<FleetHub> hub, CancellationToken ct) =>
        {
            if (string.IsNullOrWhiteSpace(body.User)) return Results.BadRequest(new { error = "user is required" });
            var rec = svc.Acknowledge(caseId, body.User.Trim(), body.Note);
            if (rec is null) return Results.NotFound();
            await hub.Clients.All.SendAsync(FleetHubEvents.CaseUpdated, new { caseId, vehicleId = rec.VehicleId }, ct);
            return Results.Json(RoadAheadService.RecordJson(rec));
        });

        api.MapPost("/cases/{caseId}/actions", async (string caseId, CaseActionRequest body, RoadAheadService svc,
                                                     IHubContext<FleetHub> hub, CancellationToken ct) =>
        {
            if (string.IsNullOrWhiteSpace(body.User)) return Results.BadRequest(new { error = "user is required" });
            var (status, res) = await svc.RecordActionAsync(caseId, body with { User = body.User.Trim() }, ct);
            if (status == 200) await hub.Clients.All.SendAsync(FleetHubEvents.CaseUpdated, new { caseId }, ct);
            return Results.Json(res, statusCode: status);
        });

        // Self-contained, verifiable record of one case (download as a file for claims or counsel).
        api.MapGet("/cases/{caseId}/packet", (string caseId, IEvidenceLedger ledger, TimeProvider clock) =>
            ledger.CasePacket(caseId, clock.GetUtcNow()) is { } p
                ? Results.Text(p.ToJsonString(new System.Text.Json.JsonSerializerOptions { WriteIndented = true }), "application/json")
                : Results.NotFound());

        api.MapGet("/evidence", (string? vehicleId, string? kind, int? limit, IEvidenceLedger ledger) =>
            Results.Json(new JsonArray(ledger.List(null, vehicleId, kind, Math.Clamp(limit ?? 200, 1, 5000))
                .Select(e => (JsonNode)RoadAheadService.RecordJson(e)).ToArray())));

        api.MapGet("/evidence/verify", (IEvidenceLedger ledger) => Results.Ok(ledger.Verify()));

        // ---------------------------------------------------------------- outcomes & calibration
        api.MapPost("/outcomes", async (OutcomeRequest body, RoadAheadService svc, IHubContext<FleetHub> hub, CancellationToken ct) =>
        {
            if (string.IsNullOrWhiteSpace(body.VehicleId)) return Results.BadRequest(new { error = "vehicleId is required" });
            var r = svc.RecordOutcome(body);
            if (r["caseId"]?.GetValue<string>() is { } caseId)
                await hub.Clients.All.SendAsync(FleetHubEvents.CaseUpdated, new { caseId, vehicleId = body.VehicleId }, ct);
            return Results.Json(r);
        });

        api.MapGet("/calibration", (Calibrator cal, PredictionTracker tracker) => Results.Ok(new
        {
            observations = cal.Count,
            openPredictions = tracker.OpenCount,
            thresholds = new
            {
                provisional = new { observations = Calibrator.MinForProvisional, positives = Calibrator.MinPositivesProvisional },
                calibrated = new { observations = Calibrator.MinForCalibrated, positives = Calibrator.MinPositivesCalibrated },
            },
            bySource = cal.Observations(int.MaxValue).GroupBy(o => o.Source).ToDictionary(g => g.Key, g => g.Count()),
            mechanisms = cal.Fits().Values.OrderBy(m => m.Mechanism),
        }));

        // Bulk import of resolved predictions (historical claims matched to scores, or simulated pilot data).
        api.MapPost("/calibration/observations", (List<CalibrationObservation> body, Calibrator cal) =>
        {
            if (body.Count > 200_000) return Results.BadRequest(new { error = "max 200000 observations per request" });
            cal.Add(body);
            return Results.Ok(new { added = body.Count, total = cal.Count });
        });

        api.MapDelete("/calibration/observations", (string? source, Calibrator cal) =>
        {
            cal.Clear(source);
            return Results.Ok(new { total = cal.Count });
        });

        // ---------------------------------------------------------------- integrations
        api.MapGet("/integrations", (TelematicsStatusBoard board, VehicleIdMap map) => Results.Ok(new
        {
            sources = board.Snapshot(),
            vehicleMap = map.Entries,
            generic = new { endpoint = "/api/v1/telemetry", note = "Any gateway can push TelemetryPoint batches here." },
        }));
    }

    private static bool IsSurface(string? s) => s is "dry" or "wet" or "snow" or "ice";
}
