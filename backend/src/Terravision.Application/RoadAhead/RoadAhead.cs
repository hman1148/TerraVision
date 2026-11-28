using System.Collections.Concurrent;
using System.Text.Json.Nodes;
using Terravision.Application.Calibration;
using Terravision.Application.Evidence;
using Terravision.Application.State;
using Terravision.Application.Telematics;
using Terravision.Domain;

namespace Terravision.Application.RoadAhead;

/// <summary>What the dispatcher knows about the load (overrides engine defaults).</summary>
public sealed record VehicleProfile(string? Cargo, double? LoadFraction, double? CargoValueUsd, double? TruckValueUsd);

public sealed class VehicleProfileBook
{
    private readonly ConcurrentDictionary<string, VehicleProfile> _profiles = new();
    public void Set(string vehicleId, VehicleProfile p) => _profiles[vehicleId] = p;
    public VehicleProfile? Get(string vehicleId) => _profiles.TryGetValue(vehicleId, out var p) ? p : null;
}

/// <summary>Weather on a route: one surface below the snow line, another above it.</summary>
public sealed record RouteConditions(
    string Surface = "dry",
    double? SnowLineFt = null,
    string AboveSnowLine = "snow",
    double? VisibilityM = null,
    bool Night = false,
    string Source = "dispatcher",
    DateTimeOffset? UpdatedAt = null);

public sealed class RouteConditionsBook
{
    private readonly ConcurrentDictionary<string, RouteConditions> _byRoute = new();
    public void Set(string routeId, RouteConditions c) => _byRoute[routeId] = c;
    public RouteConditions Get(string routeId) => _byRoute.TryGetValue(routeId, out var c) ? c : new RouteConditions();
    public IReadOnlyDictionary<string, RouteConditions> All => _byRoute;
}

public sealed record TripPlan(
    string TripId,
    string VehicleId,
    string RouteId,
    string Cargo,
    double LoadFraction,
    double? CargoValueUsd,
    double? TruckValueUsd,
    double PlannedSpeedMph,
    bool EngineBrake,
    string? Driver,
    DateTimeOffset? DepartAt,
    string CreatedBy,
    DateTimeOffset CreatedAt,
    string CaseId,
    double? FromMilepost = null);

public sealed class TripBook
{
    private readonly ConcurrentDictionary<string, TripPlan> _byVehicle = new();
    public void Set(TripPlan t) => _byVehicle[t.VehicleId] = t;
    public TripPlan? ForVehicle(string vehicleId) => _byVehicle.TryGetValue(vehicleId, out var t) ? t : null;
    public IReadOnlyList<TripPlan> All() => _byVehicle.Values.OrderByDescending(t => t.CreatedAt).ToList();
    public bool Remove(string vehicleId) => _byVehicle.TryRemove(vehicleId, out _);
}

/// <summary>The C++ engine's road-ahead endpoints (implemented over HTTP by the API).</summary>
public interface IRoadAheadEngine
{
    Task<JsonArray?> RoutesAsync(CancellationToken ct);
    Task<JsonObject?> RouteAsync(string routeId, double stepM, CancellationToken ct);
    Task<(int Status, JsonObject? Body)> AssessAsync(string routeId, JsonObject request, CancellationToken ct);
}

public sealed record RouteMatch(string RouteId, string RouteName, double StationM, double Milepost, double OffsetM);

/// <summary>
/// Map-matches a GPS fix to a route: nearest point on the route polyline within MaxOffsetM, travelling
/// the route's direction (a truck going the other way on the same interstate doesn't match).
/// </summary>
public sealed class RouteMatcher(IRoadAheadEngine engine)
{
    public double MaxOffsetM { get; init; } = 400;

    private sealed record Pt(double S, double Lat, double Lon, double Mp);
    private sealed record R(string Id, string Name, bool Hazmat, List<Pt> Pts);
    private List<R>? _routes;
    private readonly SemaphoreSlim _gate = new(1, 1);

    public async Task<IReadOnlyList<string>> RouteIdsAsync(CancellationToken ct) => (await LoadAsync(ct)).Select(r => r.Id).ToList();

    public async Task<RouteMatch?> MatchAsync(double lat, double lon, double? headingDeg, bool hazmat, string? preferRouteId,
                                              CancellationToken ct)
    {
        var routes = await LoadAsync(ct);
        var candidates = new List<(R Route, RouteMatch M)>();
        foreach (var r in routes)
        {
            RouteMatch? best = null;
            double bestBearing = 0;
            for (var i = 0; i + 1 < r.Pts.Count; i++)
            {
                var (d, u) = DistanceToSegment(lat, lon, r.Pts[i], r.Pts[i + 1]);
                if (d > MaxOffsetM || (best is not null && d >= best.OffsetM)) continue;
                var s = r.Pts[i].S + u * (r.Pts[i + 1].S - r.Pts[i].S);
                var mp = r.Pts[i].Mp + u * (r.Pts[i + 1].Mp - r.Pts[i].Mp);
                best = new RouteMatch(r.Id, r.Name, s, Math.Round(mp, 2), d);
                bestBearing = Bearing(r.Pts[i], r.Pts[i + 1]);
            }
            if (best is null) continue;
            if (headingDeg is { } h && AngleDiff(h, bestBearing) > 100) continue;  // opposite direction
            candidates.Add((r, best));
        }
        if (candidates.Count == 0) return null;
        if (preferRouteId is not null && candidates.FirstOrDefault(c => c.Route.Id == preferRouteId) is { Route: not null } p) return p.M;
        // Shared stretches: hazmat loads belong on the hazmat routing, everyone else on the main one.
        var minD = candidates.Min(c => c.M.OffsetM);
        var near = candidates.Where(c => c.M.OffsetM <= minD + 60).ToList();
        var pick = near.FirstOrDefault(c => c.Route.Hazmat == hazmat);
        return (pick.Route is not null ? pick : near[0]).M;
    }

    private async Task<List<R>> LoadAsync(CancellationToken ct)
    {
        if (_routes is not null) return _routes;
        await _gate.WaitAsync(ct);
        try
        {
            if (_routes is not null) return _routes;
            var list = new List<R>();
            foreach (var s in await engine.RoutesAsync(ct) ?? [])
            {
                var id = s!["id"]!.GetValue<string>();
                var d = await engine.RouteAsync(id, 200, ct);
                var pts = (d?["profile"] as JsonArray ?? []).Select(p => new Pt(p!["stationM"].Num()!.Value,
                    p["lat"].Num()!.Value, p["lon"].Num()!.Value, p["mp"].Num()!.Value)).ToList();
                list.Add(new R(id, s["name"]!.GetValue<string>(), s["vertical"]?.GetValue<string>() == "hazmat-tanker", pts));
            }
            return _routes = list;
        }
        finally
        {
            _gate.Release();
        }
    }

    private static (double D, double U) DistanceToSegment(double lat, double lon, Pt a, Pt b)
    {
        var mLat = 111_320.0;
        var mLon = 111_320.0 * Math.Cos(lat * Math.PI / 180);
        double bx = (b.Lon - a.Lon) * mLon, by = (b.Lat - a.Lat) * mLat, px = (lon - a.Lon) * mLon, py = (lat - a.Lat) * mLat;
        var len2 = Math.Max(1, bx * bx + by * by);
        var u = Math.Clamp((px * bx + py * by) / len2, 0, 1);
        double dx = px - u * bx, dy = py - u * by;
        return (Math.Sqrt(dx * dx + dy * dy), u);
    }

    private static double Bearing(Pt a, Pt b)
    {
        var y = (b.Lon - a.Lon) * Math.Cos(a.Lat * Math.PI / 180);
        var x = b.Lat - a.Lat;
        return (Math.Atan2(y, x) * 180 / Math.PI + 360) % 360;
    }

    private static double AngleDiff(double a, double b)
    {
        var d = Math.Abs(a - b) % 360;
        return d > 180 ? 360 - d : d;
    }
}

public sealed class RoadAheadOptions
{
    /// <summary>Calibrated likelihood at which a hazard ahead goes to the dispatcher inbox.</summary>
    public double NotifyThreshold { get; set; } = 0.3;
    /// <summary>Only notify for hazards the truck reaches within this many minutes.</summary>
    public double NotifyWithinMinutes { get; set; } = 25;
    public double LookaheadMiles { get; set; } = 30;
    /// <summary>Don't repeat a notification for the same truck, segment and mechanism within this window.</summary>
    public double RenotifyMinutes { get; set; } = 30;
    /// <summary>
    /// Engine-brake use assumed for trucks without a trip plan (telematics doesn't report it). A trip
    /// plan or a dispatcher instruction overrides it.
    /// </summary>
    public bool AssumeEngineBrake { get; set; } = true;
}

public sealed record PreTripRequest(
    string VehicleId,
    string RouteId,
    string? Cargo,
    double? LoadFraction,
    double? CargoValueUsd,
    double? TruckValueUsd,
    double? PlannedSpeedMph,
    bool? EngineBrake,
    string? Driver,
    DateTimeOffset? DepartAt,
    double? FromMilepost,
    RouteConditions? Conditions,
    string? User);

public sealed record CaseActionRequest(string User, string Action, string? Note, double? SpeedMph, bool? EngineBrake, string? RouteId);

public sealed record OutcomeRequest(string VehicleId, string Kind, string? Mechanism, string? CaseId, string? Source, string? Note,
                                    string? RouteId = null, int? SegmentIndex = null);

/// <summary>
/// Road-ahead risk for dispatch: pre-trip plans, live monitoring of trucks on modeled routes,
/// notifications for hazards ahead, the evidence trail of what dispatch saw and did, and the pilot
/// loop that resolves predictions into calibration data.
/// </summary>
public sealed class RoadAheadService(
    IRoadAheadEngine engine,
    RouteMatcher matcher,
    TripBook trips,
    RouteConditionsBook conditions,
    VehicleProfileBook profiles,
    IVehicleStateStore store,
    IEvidenceLedger ledger,
    Calibrator calibrator,
    PredictionTracker tracker,
    IDispatchNotificationHandler notifications,
    RoadAheadOptions options,
    TimeProvider clock)
{
    private readonly ConcurrentDictionary<string, DateTimeOffset> _notified = new();
    private readonly ConcurrentDictionary<string, JsonObject> _lastLive = new();
    private const double Mile = 1609.344;
    private const double MphToMps = 0.44704;

    public static readonly string[] Actions = ["slow_down", "engine_brake", "hold", "reroute", "chain_up", "driver_briefed", "no_action"];

    // ------------------------------------------------------------------ pre-trip

    public async Task<(int Status, JsonObject Body)> PreTripAsync(PreTripRequest r, CancellationToken ct)
    {
        var cargo = r.Cargo ?? profiles.Get(r.VehicleId)?.Cargo ?? "dry_van";
        var trip = new TripPlan($"trip-{Guid.NewGuid():N}"[..13], r.VehicleId, r.RouteId, cargo,
            r.LoadFraction ?? profiles.Get(r.VehicleId)?.LoadFraction ?? 1.0, r.CargoValueUsd ?? profiles.Get(r.VehicleId)?.CargoValueUsd,
            r.TruckValueUsd ?? profiles.Get(r.VehicleId)?.TruckValueUsd, r.PlannedSpeedMph ?? 60, r.EngineBrake ?? true, r.Driver,
            r.DepartAt, r.User ?? "dispatcher", clock.GetUtcNow(), "", r.FromMilepost);
        trip = trip with { CaseId = "case-" + trip.TripId };
        if (r.Conditions is not null) conditions.Set(r.RouteId, r.Conditions with { UpdatedAt = clock.GetUtcNow() });

        var body = BuildRequest(trip, null, speedMps: trip.PlannedSpeedMph * MphToMps, headwayS: null, fatigued: false);
        body["lookaheadM"] = 200_000;
        if (r.FromMilepost is { } mp) body["fromMilepost"] = mp;
        var (status, res) = await engine.AssessAsync(r.RouteId, body, ct);
        if (res is null || status != 200) return (status == 200 ? 502 : status, res ?? Error("road-ahead engine returned no result"));
        ApplyCalibration(res, r.RouteId);

        // Hazmat on a route with a mandated detour: assess the detour too, so dispatch can compare.
        JsonObject? alternative = null;
        if (cargo == "hazmat_tanker" && (res["compliance"] as JsonArray ?? []).Any(c => c?["code"]?.GetValue<string>() == "hazmat_tunnel"))
        {
            var routes = await engine.RoutesAsync(ct) ?? [];
            var altId = routes.FirstOrDefault(x => x?["id"]?.GetValue<string>() == r.RouteId)?["hazmatAlternativeId"]?.GetValue<string>();
            if (altId is not null)
            {
                var (s2, alt) = await engine.AssessAsync(altId, body, ct);
                if (s2 == 200 && alt is not null)
                {
                    ApplyCalibration(alt, altId);
                    alternative = alt;
                }
            }
        }

        trips.Set(trip);
        var summary = Summarise(res);
        ledger.Append(EvidenceKinds.PreTripAssessment, trip.CaseId, trip.VehicleId, trip.CreatedBy,
            $"Pre-trip assessment for {trip.VehicleId} on {res["routeName"]?.GetValue<string>()}: {summary.Headline}",
            new JsonObject
            {
                ["trip"] = TripJson(trip),
                ["request"] = body.DeepClone(),
                ["mechanism"] = summary.Mechanism,
                ["likelihood"] = summary.Likelihood,
                ["expectedCarrierExposureUsd"] = res["expectedCarrierExposureUsd"]?.DeepClone(),
                ["hazards"] = HazardDigest(res),
                ["compliance"] = res["compliance"]?.DeepClone(),
                ["conditions"] = res["conditions"]?.DeepClone(),
                ["calibration"] = res["calibration"]?.DeepClone(),
                ["notes"] = res["notes"]?.DeepClone(),
            });
        return (200, new JsonObject
        {
            ["trip"] = TripJson(trip),
            ["assessment"] = res,
            ["alternative"] = alternative,
        });
    }

    // ------------------------------------------------------------------ live

    public async Task<(int Status, JsonObject Body)> LiveAsync(string vehicleId, JsonObject? overrides, bool render, CancellationToken ct)
    {
        var state = store.Find(vehicleId);
        if (state is null) return (404, Error("unknown vehicle"));
        TelemetryPoint? last;
        double avg;
        double? headway;
        lock (state.Gate)
        {
            last = state.Points.Count > 0 ? state.Points[^1] : null;
            var from = last?.Timestamp.AddSeconds(-60) ?? DateTimeOffset.MinValue;
            var recent = state.Points.Where(p => p.Timestamp >= from).ToList();
            avg = recent.Count > 0 ? recent.Average(p => p.SpeedMps) : 0;
            headway = state.Vision.LastOrDefault(v => v.HeadwayS is > 0)?.HeadwayS;
        }
        if (last is null) return (404, Error("no position for this truck yet"));
        var trip = trips.ForVehicle(vehicleId);
        var hazmat = (trip?.Cargo ?? profiles.Get(vehicleId)?.Cargo) == "hazmat_tanker";
        var match = await matcher.MatchAsync(last.Latitude, last.Longitude, last.HeadingDeg, hazmat, trip?.RouteId, ct);
        if (match is null) return (409, Error("This truck is not on a modeled mountain route."));

        var plan = trip ?? new TripPlan("", vehicleId, match.RouteId, profiles.Get(vehicleId)?.Cargo ?? "dry_van",
            profiles.Get(vehicleId)?.LoadFraction ?? 1, profiles.Get(vehicleId)?.CargoValueUsd, profiles.Get(vehicleId)?.TruckValueUsd,
            avg / MphToMps, options.AssumeEngineBrake, null, null, "auto", clock.GetUtcNow(), "");
        var speed = avg > 4 ? avg : plan.PlannedSpeedMph * MphToMps;
        var body = BuildRequest(plan with { RouteId = match.RouteId }, match.StationM, speed, headway,
            fatigued: false);
        body["lookaheadM"] = options.LookaheadMiles * Mile;
        // The truck has been driving the route behind it: warm the brakes up over the last 5 miles.
        body["warmupM"] = 8000;
        body["render"] = render;
        if (overrides is not null) Merge(body, overrides);
        var (status, res) = await engine.AssessAsync(match.RouteId, body, ct);
        if (res is null || status != 200) return (status == 200 ? 502 : status, res ?? Error("road-ahead engine returned no result"));
        ApplyCalibration(res, match.RouteId);
        res["vehicleId"] = vehicleId;
        res["match"] = new JsonObject
        {
            ["routeId"] = match.RouteId,
            ["routeName"] = match.RouteName,
            ["stationM"] = Math.Round(match.StationM),
            ["milepost"] = match.Milepost,
            ["offsetM"] = Math.Round(match.OffsetM, 1),
        };
        res["trip"] = trip is null ? null : TripJson(trip);
        res["sentRequest"] = body.DeepClone();
        if (overrides is null) _lastLive[vehicleId] = (JsonObject)res.DeepClone();
        return (200, res);
    }

    public JsonObject? LastLive(string vehicleId) => _lastLive.TryGetValue(vehicleId, out var j) ? j : null;

    /// <summary>
    /// One monitoring pass for a truck: assess the road ahead, feed the pilot loop, and notify dispatch
    /// once per hazard when it is likely enough and close enough.
    /// </summary>
    public async Task<JsonObject?> MonitorAsync(string vehicleId, CancellationToken ct)
    {
        var (status, res) = await LiveAsync(vehicleId, null, render: false, ct);
        if (status != 200) return null;
        var routeId = res["match"]!["routeId"]!.GetValue<string>();
        var station = res["match"]!["stationM"].Num()!.Value;

        // Pilot loop: resolve segments the truck has cleared; register scores for the ones ahead.
        tracker.Advance(vehicleId, routeId, station);
        foreach (var seg in res["segments"] as JsonArray ?? [])
        {
            var start = seg!["startStationM"].Num()!.Value;
            var end = seg["endStationM"].Num()!.Value;
            var on = station >= start - 1;
            var etaMin = (start - station) / Math.Max(5, res["input"]?["driver"]?["speedMps"].Num() ?? 20) / 60;
            foreach (var m in seg["mechanisms"] as JsonArray ?? [])
                tracker.Expect(vehicleId, routeId, seg["index"].Int()!.Value, m!["type"]!.GetValue<string>(),
                    m["likelihood"].Num()!.Value, end, TimeSpan.FromMinutes(Math.Max(0, etaMin) + 45), truckAlreadyOnSegment: on);
        }

        var hz = (res["hazards"] as JsonArray ?? []).OfType<JsonObject>().FirstOrDefault(h =>
            h["calibrated"]?["likelihood"].Num() >= options.NotifyThreshold &&
            h["etaS"].Num() <= options.NotifyWithinMinutes * 60);
        if (hz is null) return res;
        var segIndex = hz["segment"]!["index"].Int()!.Value;
        var mech = hz["mechanism"]!.GetValue<string>();
        var key = $"{vehicleId}|{routeId}|{segIndex}|{mech}";
        var now = clock.GetUtcNow();
        if (_notified.TryGetValue(key, out var at) && now - at < TimeSpan.FromMinutes(options.RenotifyMinutes)) return res;
        _notified[key] = now;

        // Queue the 3D clip for this hazard (preview first) so it is ready when the dispatcher opens it.
        var (rs, rendered) = await LiveAsync(vehicleId, null, render: true, ct);
        var renderStatus = rs == 200 ? (rendered["hazards"] as JsonArray)?.FirstOrDefault()?["render"]?.DeepClone() : null;

        var caseId = $"case-{vehicleId}-{now:yyyyMMddHHmmss}";
        var lik = hz["calibrated"]!["likelihood"].Num()!.Value;
        var cost = hz["cost"]?["carrierDirectTotal"].Num() ?? 0;
        var etaS = hz["etaS"].Num() ?? 0;
        var headline = hz["headline"]?.GetValue<string>() ?? "";
        var firstAction = (hz["advice"]?["actions"] as JsonArray)?.FirstOrDefault()?.GetValue<string>();
        tracker.Expect(vehicleId, routeId, segIndex, mech, hz["likelihood"].Num()!.Value,
            hz["segment"]!["endStationM"].Num()!.Value, TimeSpan.FromMinutes(etaS / 60 + 45), caseId);
        ledger.Append(EvidenceKinds.PredictionIssued, caseId, vehicleId, "terravision",
            headline, new JsonObject
            {
                ["routeId"] = routeId,
                ["segment"] = hz["segment"]!.DeepClone(),
                ["mechanism"] = mech,
                ["likelihood"] = lik,
                ["likelihoodRaw"] = hz["likelihood"]!.DeepClone(),
                ["calibrationStatus"] = hz["calibrated"]!["status"]!.DeepClone(),
                ["etaS"] = etaS,
                ["distanceAheadM"] = hz["distanceAheadM"]?.DeepClone(),
                ["advice"] = hz["advice"]?.DeepClone(),
                ["cost"] = hz["cost"]?.DeepClone(),
                ["expectedCarrierExposureUsd"] = Math.Round(lik * cost),
                ["truckState"] = res["sentRequest"]?.DeepClone(),
                ["position"] = res["position"]?.DeepClone(),
                ["render"] = renderStatus,
            });

        var envelope = new JsonObject
        {
            ["event_id"] = $"roadahead-{caseId}",
            ["event_type"] = NotificationIngestor.EventType,
            ["schema_version"] = NotificationIngestor.SchemaVersion,
            ["produced_at"] = now,
            ["producer"] = "road-ahead",
            ["payload"] = new JsonObject
            {
                ["title"] = $"{vehicleId}: {MechanismLabel(mech)} risk {(etaS < 5 ? "now" : "in " + Eta(etaS))} on {hz["segment"]!["name"]!.GetValue<string>()}",
                ["body"] = $"{headline} {lik * 100:0}% likely ({hz["calibrated"]!["status"]!.GetValue<string>()}). " +
                           (firstAction is null ? "" : $"Recommended: {firstAction} ") + $"Carrier cost if it happens: ${cost:N0}.",
                ["severity"] = lik >= 0.6 ? "critical" : "warning",
                ["category"] = "road_ahead",
                ["vehicle_id"] = vehicleId,
                ["latitude"] = hz["position"]?["lat"]?.DeepClone(),
                ["longitude"] = hz["position"]?["lon"]?.DeepClone(),
                ["link"] = $"/vehicles/{Uri.EscapeDataString(vehicleId)}?case={Uri.EscapeDataString(caseId)}",
                ["case_id"] = caseId,
            },
        };
        var n = await notifications.HandleAsync(envelope.ToJsonString(), ct);
        ledger.Append(EvidenceKinds.NotificationDelivered, caseId, vehicleId, "terravision",
            $"Dispatcher inbox notified ({n.Status})", new JsonObject { ["notificationId"] = n.Notification?.Id, ["status"] = n.Status.ToString() });
        res["notifiedCaseId"] = caseId;
        return res;
    }

    // ------------------------------------------------------------------ cases

    public EvidenceRecord? Acknowledge(string caseId, string user, string? note)
    {
        var opening = ledger.List(caseId: caseId, limit: 1).FirstOrDefault();
        if (opening is null) return null;
        return ledger.Append(EvidenceKinds.Acknowledged, caseId, opening.VehicleId, user, $"{user} acknowledged the warning" +
            (string.IsNullOrWhiteSpace(note) ? "" : $": {note}"), new JsonObject { ["note"] = note });
    }

    /// <summary>
    /// Records what dispatch did and re-scores the road ahead with that change applied, so the record
    /// shows the risk before and after the decision.
    /// </summary>
    public async Task<(int Status, JsonObject Body)> RecordActionAsync(string caseId, CaseActionRequest a, CancellationToken ct)
    {
        if (!Actions.Contains(a.Action)) return (400, Error("action must be one of: " + string.Join(", ", Actions)));
        var entries = ledger.List(caseId: caseId, limit: int.MaxValue);
        var opening = entries.FirstOrDefault(e => e.Kind is EvidenceKinds.PredictionIssued or EvidenceKinds.PreTripAssessment);
        if (opening is null) return (404, Error("unknown case"));
        var vehicleId = opening.VehicleId!;
        var action = ledger.Append(EvidenceKinds.Action, caseId, vehicleId, a.User, $"{a.User}: {ActionLabel(a)}", new JsonObject
        {
            ["action"] = a.Action,
            ["note"] = a.Note,
            ["speedMph"] = a.SpeedMph,
            ["engineBrake"] = a.EngineBrake,
            ["routeId"] = a.RouteId,
        });

        // Apply the instruction to the trip plan so monitoring assumes it from now on.
        if (trips.ForVehicle(vehicleId) is { } trip)
        {
            trip = a.Action switch
            {
                "slow_down" when a.SpeedMph is > 0 => trip with { PlannedSpeedMph = a.SpeedMph.Value },
                "engine_brake" => trip with { EngineBrake = true },
                "reroute" when a.RouteId is not null => trip with { RouteId = a.RouteId },
                _ => trip,
            };
            trips.Set(trip);
        }

        // Residual risk: the same road ahead with the instruction applied.
        var before = opening.Data["likelihood"].Num();
        var beforeExposure = opening.Data["expectedCarrierExposureUsd"].Num();
        JsonObject? after = null;
        if (a.Action is not ("hold" or "no_action" or "driver_briefed"))
        {
            var overrides = new JsonObject();
            var driver = new JsonObject();
            if (a.SpeedMph is > 0) driver["speedMps"] = a.SpeedMph.Value * MphToMps;
            if (a.Action == "engine_brake" || a.EngineBrake == true) driver["usesEngineBrake"] = true;
            if (a.Action == "slow_down") driver["curveSpeedCompliance"] = 0.8;
            if (driver.Count > 0) overrides["driver"] = driver;
            if (a.Action == "chain_up")
            {
                // Chains roughly double traction on packed snow; model as a friction override on the snowy stretch.
                overrides["conditions"] = new JsonObject { ["surface"] = "wet" };
            }
            var (status, res) = opening.Kind == EvidenceKinds.PreTripAssessment
                ? await PreTripResidualAsync(opening, overrides, a.RouteId, ct)
                : await LiveAsync(vehicleId, overrides, render: false, ct);
            if (status == 200) after = res;
        }
        var segName = opening.Data["segment"]?["name"]?.GetValue<string>();
        var mech = opening.Data["mechanism"]?.GetValue<string>();
        double? afterLik = null;
        if (after is not null)
        {
            var hazards = (after["hazards"] as JsonArray ?? []).OfType<JsonObject>().ToList();
            var same = hazards.FirstOrDefault(h => h["mechanism"]?.GetValue<string>() == mech &&
                                                    (segName is null || h["segment"]?["name"]?.GetValue<string>() == segName));
            afterLik = same?["calibrated"]?["likelihood"].Num() ?? 0;
            var residual = ledger.Append(EvidenceKinds.ResidualRisk, caseId, vehicleId, "terravision",
                $"Re-assessed after the instruction: {Pct(before)} → {Pct(afterLik)}" + (mech is null ? "" : $" ({MechanismLabel(mech)})"),
                new JsonObject
                {
                    ["likelihoodBefore"] = before,
                    ["likelihoodAfter"] = afterLik,
                    ["expectedCarrierExposureBeforeUsd"] = beforeExposure,
                    ["expectedCarrierExposureAfterUsd"] = after["expectedCarrierExposureUsd"]?.DeepClone(),
                    ["hazardsAfter"] = HazardDigest(after),
                });
            return (200, new JsonObject { ["action"] = RecordJson(action), ["residual"] = RecordJson(residual), ["assessment"] = after });
        }
        return (200, new JsonObject { ["action"] = RecordJson(action) });
    }

    private async Task<(int, JsonObject)> PreTripResidualAsync(EvidenceRecord opening, JsonObject overrides, string? routeId, CancellationToken ct)
    {
        var req = opening.Data["request"]?.DeepClone() as JsonObject ?? new JsonObject();
        Merge(req, overrides);
        var route = routeId ?? opening.Data["trip"]?["routeId"]?.GetValue<string>() ?? "";
        var (status, res) = await engine.AssessAsync(route, req, ct);
        if (res is null || status != 200) return (status, res ?? Error("no result"));
        ApplyCalibration(res, route);
        return (200, res);
    }

    public JsonObject RecordOutcome(OutcomeRequest o)
    {
        var kind = o.Kind is "incident" or "near_miss" or "none" ? o.Kind : "near_miss";
        var matched = kind == "none" ? 0 : tracker.RecordOutcome(o.VehicleId, o.Mechanism, kind, o.RouteId, o.SegmentIndex);
        EvidenceRecord? rec = null;
        var caseId = o.CaseId ?? ledger.Cases(o.VehicleId, 1).FirstOrDefault(c => c.Status != "closed")?.CaseId;
        if (caseId is not null)
            rec = ledger.Append(EvidenceKinds.Outcome, caseId, o.VehicleId, o.Source ?? "dispatcher",
                $"Outcome: {kind.Replace('_', ' ')}" + (o.Mechanism is null ? "" : $" ({MechanismLabel(o.Mechanism)})") +
                (string.IsNullOrWhiteSpace(o.Note) ? "" : $" — {o.Note}"),
                new JsonObject { ["outcome"] = kind, ["mechanism"] = o.Mechanism, ["source"] = o.Source, ["note"] = o.Note });
        return new JsonObject { ["matchedPredictions"] = matched, ["caseId"] = caseId, ["entry"] = rec is null ? null : RecordJson(rec) };
    }

    /// <summary>Vendor-detected events become pilot outcomes: crashes are incidents, hard braking and FCW are near misses.</summary>
    public void OnVendorEvents(IEnumerable<VendorSafetyEvent> events)
    {
        foreach (var e in events)
        {
            if (e.IsCollision)
                RecordOutcome(new OutcomeRequest(e.VehicleId, "incident", null, null, $"{e.Vendor}:{e.Label}", e.DetailUrl));
            else if (e.MappedType is SafetyEventType.HarshBrake or SafetyEventType.ForwardCollisionRisk)
                tracker.RecordOutcome(e.VehicleId, "rear_end", "near_miss");
        }
    }

    // ------------------------------------------------------------------ calibration

    /// <summary>Adds calibrated likelihoods next to the physics scores, everywhere the engine reports one.</summary>
    public void ApplyCalibration(JsonObject res, string routeId)
    {
        var statuses = new HashSet<string>();
        foreach (var h in (res["hazards"] as JsonArray ?? []).OfType<JsonObject>())
        {
            var c = calibrator.Apply(h["mechanism"]!.GetValue<string>(), routeId, h["likelihood"].Num()!.Value);
            h["calibrated"] = new JsonObject { ["likelihood"] = Math.Round(c.Calibrated, 3), ["status"] = c.Status };
            statuses.Add(c.Status);
            var cost = h["cost"]?["carrierDirectTotal"].Num() ?? 0;
            h["expectedCarrierExposureUsd"] = Math.Round(c.Calibrated * cost);
        }
        foreach (var s in (res["segments"] as JsonArray ?? []).OfType<JsonObject>())
        {
            if (s["top"] is not JsonObject top) continue;
            var c = calibrator.Apply(top["type"]!.GetValue<string>(), routeId, top["likelihood"].Num()!.Value);
            top["calibrated"] = Math.Round(c.Calibrated, 3);
        }
        res["expectedCarrierExposureUsd"] = (res["hazards"] as JsonArray ?? []).Sum(h => h?["expectedCarrierExposureUsd"].Num() ?? 0);
        // Any incident in the window, from the calibrated per-segment values (the raw physics product saturates fast).
        res["crashLikelihoodRaw"] = res["crashLikelihood"]?.DeepClone();
        var none = 1.0;
        foreach (var s in (res["segments"] as JsonArray ?? []).OfType<JsonObject>())
            none *= 1 - (s["top"]?["calibrated"].Num() ?? 0);
        res["crashLikelihood"] = Math.Round(1 - none, 3);
        res["calibration"] = new JsonObject
        {
            ["status"] = statuses.Count == 0 ? "n/a" : statuses.Contains("uncalibrated") ? "uncalibrated" : statuses.Contains("provisional") ? "provisional" : "calibrated",
            ["observations"] = calibrator.Count,
            ["note"] = "Calibrated values are the chance of a near miss or worse on that stretch, fitted to resolved outcomes. " +
                       "Until enough outcomes exist they equal the physics score.",
        };
    }

    // ------------------------------------------------------------------ helpers

    private JsonObject BuildRequest(TripPlan trip, double? stationM, double speedMps, double? headwayS, bool fatigued)
    {
        var c = conditions.Get(trip.RouteId);
        var body = new JsonObject
        {
            ["truck"] = new JsonObject
            {
                ["cargo"] = trip.Cargo,
                ["loadFraction"] = trip.LoadFraction,
            },
            ["driver"] = new JsonObject
            {
                ["speedMps"] = Math.Round(Math.Clamp(speedMps, 3, 40), 2),
                ["usesEngineBrake"] = trip.EngineBrake,
            },
            ["conditions"] = new JsonObject
            {
                ["surface"] = c.Surface,
                ["aboveSnowLine"] = c.AboveSnowLine,
                ["night"] = c.Night,
            },
        };
        if (trip.CargoValueUsd is { } cv) body["truck"]!["cargoValueUsd"] = cv;
        if (trip.TruckValueUsd is { } tv) body["truck"]!["truckValueUsd"] = tv;
        if (headwayS is { } hw) body["driver"]!["headwayS"] = Math.Round(hw, 2);
        if (fatigued) body["driver"]!["fatigued"] = true;
        if (c.SnowLineFt is { } sl) body["conditions"]!["snowLineFt"] = sl;
        if (c.VisibilityM is { } vis) body["conditions"]!["visibilityM"] = vis;
        if (stationM is { } st) body["fromStationM"] = st;
        return body;
    }

    private static (string Headline, string? Mechanism, double? Likelihood) Summarise(JsonObject res)
    {
        var top = (res["hazards"] as JsonArray ?? []).OfType<JsonObject>()
            .OrderByDescending(h => h["calibrated"]?["likelihood"].Num() ?? 0).FirstOrDefault();
        if (top is null) return ("no hazards above threshold on this route", null, 0);
        return (top["headline"]?.GetValue<string>() ?? "", top["mechanism"]?.GetValue<string>(), top["calibrated"]?["likelihood"].Num());
    }

    private static JsonArray HazardDigest(JsonObject res) => new((res["hazards"] as JsonArray ?? []).OfType<JsonObject>().Select(h =>
        (JsonNode)new JsonObject
        {
            ["segment"] = h["segment"]?["name"]?.DeepClone(),
            ["mpStart"] = h["segment"]?["mpStart"]?.DeepClone(),
            ["mechanism"] = h["mechanism"]?.DeepClone(),
            ["likelihood"] = h["likelihood"]?.DeepClone(),
            ["calibrated"] = h["calibrated"]?.DeepClone(),
            ["headline"] = h["headline"]?.DeepClone(),
            ["advice"] = h["advice"]?["actions"]?.DeepClone(),
            ["carrierDirectTotal"] = h["cost"]?["carrierDirectTotal"]?.DeepClone(),
        }).ToArray());

    public static JsonObject TripJson(TripPlan t) => new()
    {
        ["tripId"] = t.TripId,
        ["vehicleId"] = t.VehicleId,
        ["routeId"] = t.RouteId,
        ["cargo"] = t.Cargo,
        ["loadFraction"] = t.LoadFraction,
        ["cargoValueUsd"] = t.CargoValueUsd,
        ["truckValueUsd"] = t.TruckValueUsd,
        ["plannedSpeedMph"] = t.PlannedSpeedMph,
        ["engineBrake"] = t.EngineBrake,
        ["driver"] = t.Driver,
        ["departAt"] = t.DepartAt,
        ["createdBy"] = t.CreatedBy,
        ["createdAt"] = t.CreatedAt,
        ["caseId"] = t.CaseId,
        ["fromMilepost"] = t.FromMilepost,
    };

    public static JsonObject RecordJson(EvidenceRecord r) => new()
    {
        ["seq"] = r.Seq,
        ["id"] = r.Id,
        ["at"] = r.At,
        ["kind"] = r.Kind,
        ["caseId"] = r.CaseId,
        ["vehicleId"] = r.VehicleId,
        ["actor"] = r.Actor,
        ["summary"] = r.Summary,
        ["data"] = r.Data.DeepClone(),
        ["prevHash"] = r.PrevHash,
        ["hash"] = r.Hash,
    };

    public static string MechanismLabel(string m) => m switch
    {
        "runaway" => "Brake fade / runaway",
        "rollover" => "Rollover",
        "run_off_road" => "Run-off-road",
        "jackknife" => "Jackknife",
        "rear_end" => "Rear-end",
        _ => m,
    };

    private static string ActionLabel(CaseActionRequest a) => a.Action switch
    {
        "slow_down" => a.SpeedMph is > 0 ? $"told the driver to hold {a.SpeedMph:0} mph or less" : "told the driver to slow down",
        "engine_brake" => "told the driver to use the engine brake and a low gear",
        "hold" => "held the truck",
        "reroute" => a.RouteId is null ? "rerouted the truck" : $"rerouted the truck via {a.RouteId}",
        "chain_up" => "told the driver to chain up",
        "driver_briefed" => "briefed the driver",
        "no_action" => "decided no action was needed",
        _ => a.Action,
    } + (string.IsNullOrWhiteSpace(a.Note) ? "" : $" ({a.Note})");

    private static string Pct(double? p) => p is null ? "n/a" : $"{p * 100:0}%";
    private static string Eta(double s) => s < 90 ? $"{s:0} s" : $"{s / 60:0} min";
    private static JsonObject Error(string msg) => new() { ["error"] = msg };

    private static void Merge(JsonObject target, JsonObject source)
    {
        foreach (var (k, v) in source)
        {
            if (v is JsonObject so && target[k] is JsonObject to) Merge(to, so);
            else target[k] = v?.DeepClone();
        }
    }
}
