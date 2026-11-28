using System.Text.Json.Nodes;
using Terravision.Application;
using Terravision.Application.Calibration;
using Terravision.Application.Evidence;
using Terravision.Application.RoadAhead;
using Terravision.Application.State;
using Terravision.Domain;
using Xunit;
using static Terravision.Tests.TestData;

namespace Terravision.Tests;

/// <summary>Stands in for the C++ engine: runaway risk depends on speed and the engine brake.</summary>
internal sealed class FakeEngine : IRoadAheadEngine
{
    public List<(string Route, JsonObject Body)> Requests { get; } = new();

    public Task<JsonArray?> RoutesAsync(CancellationToken ct) => Task.FromResult<JsonArray?>(new JsonArray
    {
        new JsonObject { ["id"] = "r1", ["name"] = "I-70 WB", ["vertical"] = "mountain-grade", ["hazmatAlternativeId"] = "r1-hazmat" },
        new JsonObject { ["id"] = "r1-hazmat", ["name"] = "I-70 WB hazmat", ["vertical"] = "hazmat-tanker" },
    });

    public Task<JsonObject?> RouteAsync(string routeId, double stepM, CancellationToken ct)
    {
        // Due west along 39.6 N; 0.002 deg of longitude ~ 171 m.
        var pts = new JsonArray();
        for (var i = 0; i <= 100; i++)
            pts.Add(new JsonObject { ["stationM"] = i * 171.4, ["lat"] = 39.6, ["lon"] = -106.0 - i * 0.002, ["mp"] = 216 - i * 171.4 / 1609.344 });
        return Task.FromResult<JsonObject?>(new JsonObject { ["id"] = routeId, ["profile"] = pts });
    }

    public Task<(int Status, JsonObject? Body)> AssessAsync(string routeId, JsonObject request, CancellationToken ct)
    {
        Requests.Add((routeId, (JsonObject)request.DeepClone()));
        var v = request["driver"]?["speedMps"]?.GetValue<double>() ?? 26;
        var eb = request["driver"]?["usesEngineBrake"]?.GetValue<bool>() ?? false;
        var from = request["fromStationM"]?.GetValue<double>() ?? 0;
        var lik = v > 22 && !eb ? 0.85 : v > 22 ? 0.4 : 0.05;
        var segs = new JsonArray
        {
            Seg(2, "Tunnel approach", from, from + 4000, "rollover", 0.02),
            Seg(3, "Straight Creek descent", from + 4000, from + 12000, "runaway", lik),
        };
        var hazards = new JsonArray();
        if (lik >= 0.15)
            hazards.Add(new JsonObject
            {
                ["segment"] = Seg(3, "Straight Creek descent", from + 4000, from + 12000, "runaway", lik),
                ["mechanism"] = "runaway",
                ["likelihood"] = lik,
                ["distanceAheadM"] = 4000,
                ["distanceAheadMi"] = 2.5,
                ["etaS"] = 4000 / v,
                ["headline"] = "This truck reaches a 7% downgrade in 2.5 mi.",
                ["advice"] = new JsonObject { ["actions"] = new JsonArray("Engine brake on and a low gear selected before Straight Creek descent.") },
                ["cost"] = new JsonObject { ["carrierDirectTotal"] = 400000 },
                ["position"] = new JsonObject { ["lat"] = 39.6, ["lon"] = -106.05 },
                ["render"] = request["render"]?.GetValue<bool>() == true ? new JsonObject { ["key"] = "abc", ["status"] = "queued" } : null,
            });
        var compliance = new JsonArray();
        if (request["truck"]?["cargo"]?.GetValue<string>() == "hazmat_tanker" && routeId == "r1")
            compliance.Add(new JsonObject { ["code"] = "hazmat_tunnel", ["message"] = "Hazmat prohibited", ["milepost"] = 214.4 });
        return Task.FromResult<(int, JsonObject?)>((200, new JsonObject
        {
            ["routeId"] = routeId,
            ["routeName"] = routeId == "r1" ? "I-70 WB" : "I-70 WB hazmat",
            ["fromPosition"] = "MP 216.0",
            ["position"] = new JsonObject { ["lat"] = 39.6, ["lon"] = -106.0 },
            ["input"] = new JsonObject { ["driver"] = new JsonObject { ["speedMps"] = v } },
            ["segments"] = segs,
            ["hazards"] = hazards,
            ["compliance"] = compliance,
            ["expectedCarrierExposureUsd"] = lik * 400000,
        }));
    }

    private static JsonObject Seg(int i, string name, double s0, double s1, string mech, double lik) => new()
    {
        ["index"] = i,
        ["name"] = name,
        ["startStationM"] = s0,
        ["endStationM"] = s1,
        ["top"] = new JsonObject { ["type"] = mech, ["likelihood"] = lik },
        ["mechanisms"] = new JsonArray(new JsonObject { ["type"] = mech, ["likelihood"] = lik },
                                       new JsonObject { ["type"] = "rear_end", ["likelihood"] = 0.01 }),
    };
}

internal sealed class InboxHandler(NotificationIngestor ingestor) : IDispatchNotificationHandler
{
    public Task<NotificationIngestResult> HandleAsync(string json, CancellationToken ct) => Task.FromResult(ingestor.Ingest(json));
}

public class RoadAheadTests
{
    private sealed record Rig(RoadAheadService Svc, FakeEngine Engine, InMemoryVehicleStateStore Store, EvidenceLedger Ledger,
                              InMemoryNotificationBook Inbox, PredictionTracker Tracker, TripBook Trips, VehicleProfileBook Profiles,
                              FixedClock Clock);

    private static Rig Setup()
    {
        var clock = new FixedClock(T0);
        var engine = new FakeEngine();
        var store = new InMemoryVehicleStateStore();
        var ledger = new EvidenceLedger(clock);
        var inbox = new InMemoryNotificationBook();
        var cal = new Calibrator();
        var tracker = new PredictionTracker(cal, clock);
        var trips = new TripBook();
        var profiles = new VehicleProfileBook();
        var svc = new RoadAheadService(engine, new RouteMatcher(engine), trips, new RouteConditionsBook(), profiles, store, ledger, cal,
            tracker, new InboxHandler(new NotificationIngestor(inbox, clock)), new RoadAheadOptions { AssumeEngineBrake = false }, clock);
        return new Rig(svc, engine, store, ledger, inbox, tracker, trips, profiles, clock);
    }

    private static void Drive(Rig r, string vehicleId, double lon, double mph, double heading = 270)
    {
        var s = r.Store.GetOrAdd(vehicleId);
        lock (s.Gate)
            for (var i = 0; i < 6; i++)
                s.Points.Add(new TelemetryPoint(vehicleId, r.Clock.GetUtcNow().AddSeconds(-50 + i * 10), 39.6, lon - i * 0.0001,
                    mph * 0.44704, heading));
    }

    [Fact]
    public async Task MatcherRespectsDirectionAndHazmatRouting()
    {
        var engine = new FakeEngine();
        var m = new RouteMatcher(engine);
        var hit = await m.MatchAsync(39.6005, -106.05, 268, hazmat: false, null, default);
        Assert.NotNull(hit);
        Assert.Equal("r1", hit!.RouteId);
        Assert.InRange(hit.StationM, 4000, 4400);
        Assert.Null(await m.MatchAsync(39.6005, -106.05, 90, hazmat: false, null, default));   // eastbound on the same road
        Assert.Null(await m.MatchAsync(39.70, -106.05, 270, hazmat: false, null, default));    // 11 km away
        Assert.Equal("r1-hazmat", (await m.MatchAsync(39.6005, -106.05, 270, hazmat: true, null, default))!.RouteId);
    }

    [Fact]
    public async Task MonitoringNotifiesOnceAndRecordsEvidence()
    {
        var r = Setup();
        r.Profiles.Set("truck-201", new VehicleProfile("dry_van", 1, 120000, 165000));
        Drive(r, "truck-201", -106.01, 60);
        var res = await r.Svc.MonitorAsync("truck-201", default);
        Assert.NotNull(res);
        var caseId = res!["notifiedCaseId"]?.GetValue<string>();
        Assert.NotNull(caseId);
        var n = Assert.Single(r.Inbox.List());
        Assert.Equal("road_ahead", n.Category);
        Assert.Equal(caseId, n.CaseId);
        Assert.True(n.Title.Contains("runaway", StringComparison.OrdinalIgnoreCase), n.Title);
        Assert.Equal(NotificationSeverity.Critical, n.Severity);
        var kinds = r.Ledger.List(caseId: caseId).Select(e => e.Kind).ToList();
        Assert.Equal(EvidenceKinds.PredictionIssued, kinds[0]);
        Assert.Equal(EvidenceKinds.NotificationDelivered, kinds[1]);
        Assert.True(r.Tracker.OpenCount >= 2);
        // The live request carried the truck's real speed and the profile's load.
        var sent = r.Engine.Requests.Last().Body;
        Assert.Equal(60 * 0.44704, sent["driver"]!["speedMps"]!.GetValue<double>(), 1);
        Assert.Equal("dry_van", sent["truck"]!["cargo"]!.GetValue<string>());

        await r.Svc.MonitorAsync("truck-201", default);
        Assert.Single(r.Inbox.List());  // same hazard, no repeat
    }

    [Fact]
    public async Task ActionIsRecordedWithResidualRisk()
    {
        var r = Setup();
        Drive(r, "truck-201", -106.01, 60);
        var res = await r.Svc.MonitorAsync("truck-201", default);
        var caseId = res!["notifiedCaseId"]!.GetValue<string>();
        Assert.NotNull(r.Svc.Acknowledge(caseId, "maria", "calling the driver"));
        var (status, body) = await r.Svc.RecordActionAsync(caseId, new CaseActionRequest("maria", "slow_down", "radioed", 45, true, null), default);
        Assert.Equal(200, status);
        var residual = body["residual"]!["data"]!;
        Assert.Equal(0.85, residual["likelihoodBefore"]!.GetValue<double>(), 3);
        Assert.True(residual["likelihoodAfter"]!.GetValue<double>() < 0.15);
        Assert.True(r.Ledger.Verify().Ok);
        var summary = Assert.Single(r.Ledger.Cases());
        Assert.Equal("actioned", summary.Status);
        Assert.Equal("slow_down", summary.LastAction);
        var (bad, _) = await r.Svc.RecordActionAsync(caseId, new CaseActionRequest("maria", "teleport", null, null, null, null), default);
        Assert.Equal(400, bad);
    }

    [Fact]
    public async Task PreTripForHazmatComparesTheMandatedDetour()
    {
        var r = Setup();
        var (status, body) = await r.Svc.PreTripAsync(new PreTripRequest("truck-205", "r1", "hazmat_tanker", 1, 60000, null, 60, false,
            "Lee", null, null, new RouteConditions("wet", 10000, "snow"), "maria"), default);
        Assert.Equal(200, status);
        Assert.NotNull(body["alternative"]);
        Assert.Equal("r1-hazmat", body["alternative"]!["routeId"]!.GetValue<string>());
        var trip = r.Trips.ForVehicle("truck-205");
        Assert.NotNull(trip);
        var entry = Assert.Single(r.Ledger.List(caseId: trip!.CaseId));
        Assert.Equal(EvidenceKinds.PreTripAssessment, entry.Kind);
        Assert.Equal("runaway", entry.Data["mechanism"]!.GetValue<string>());
        // Conditions set with the plan are sent to the engine.
        Assert.Equal(10000, r.Engine.Requests[0].Body["conditions"]!["snowLineFt"]!.GetValue<double>(), 3);

        // Dispatch changes the plan: engine brake on. The residual is computed on the pre-trip request.
        var (s2, res2) = await r.Svc.RecordActionAsync(trip.CaseId, new CaseActionRequest("maria", "engine_brake", null, null, true, null), default);
        Assert.Equal(200, s2);
        Assert.True(res2["residual"]!["data"]!["likelihoodAfter"]!.GetValue<double>() < 0.5);
        Assert.True(r.Trips.ForVehicle("truck-205")!.EngineBrake);
    }

    [Fact]
    public async Task OutcomesCloseCasesAndFeedThePilotLoop()
    {
        var r = Setup();
        Drive(r, "truck-201", -106.01, 60);
        var res = await r.Svc.MonitorAsync("truck-201", default);
        var caseId = res!["notifiedCaseId"]!.GetValue<string>();
        var o = r.Svc.RecordOutcome(new OutcomeRequest("truck-201", "near_miss", "runaway", caseId, "driver report", "used the MP 209 ramp"));
        Assert.True(o["matchedPredictions"]!.GetValue<int>() >= 1);
        Assert.Equal("closed", r.Ledger.Cases()[0].Status);
        r.Svc.OnVendorEvents([new Terravision.Application.Telematics.VendorSafetyEvent("samsara", "e1", "truck-201", T0, "Crash", null, true,
            null, null, 1.2, null)]);
        Assert.True(r.Ledger.Verify().Ok);
    }
}
