using System.Text.Json;
using System.Text.Json.Serialization;
using Microsoft.AspNetCore.SignalR;
using Terravision.Api;
using Terravision.Application;
using Terravision.Application.Detection;
using Terravision.Application.Features;
using Terravision.Application.Calibration;
using Terravision.Application.Evidence;
using Terravision.Application.Models;
using Terravision.Application.RoadAhead;
using Terravision.Application.Telematics;
using Terravision.Application.State;
using Terravision.Domain;
#if VISION_GRPC
using Terravision.Infrastructure.Vision;
#endif
#if KAFKA
using Terravision.Infrastructure.Kafka;
#endif

var builder = WebApplication.CreateBuilder(args);
var config = builder.Configuration;

var detection = config.GetSection("Terravision:Detection").Get<DetectionOptions>() ?? new DetectionOptions();
var risk = config.GetSection("Terravision:Risk").Get<RiskOptions>() ?? new RiskOptions();

builder.Services.ConfigureHttpJsonOptions(o =>
{
    o.SerializerOptions.Converters.Add(new JsonStringEnumConverter());
    o.SerializerOptions.NumberHandling = JsonNumberHandling.AllowNamedFloatingPointLiterals;
});
builder.Services.AddSignalR().AddJsonProtocol(o =>
{
    o.PayloadSerializerOptions.Converters.Add(new JsonStringEnumConverter());
    o.PayloadSerializerOptions.NumberHandling = JsonNumberHandling.AllowNamedFloatingPointLiterals;
});

// Only needed when the UI is served from another origin without a proxy (see web/dispatch-ui/proxy.conf.json).
var uiOrigins = config.GetSection("Terravision:Ui:Origins").Get<string[]>() ?? [];
builder.Services.AddCors(o => o.AddDefaultPolicy(p =>
    p.WithOrigins(uiOrigins).AllowAnyHeader().AllowAnyMethod().AllowCredentials()));

builder.Services.AddSingleton(detection);
builder.Services.AddSingleton(risk);
builder.Services.AddSingleton(TimeProvider.System);
builder.Services.AddSingleton<IVehicleStateStore, InMemoryVehicleStateStore>();
builder.Services.AddSingleton<SafetyEventDetector>();
builder.Services.AddSingleton<FeatureBuilder>();
builder.Services.AddSingleton<IRiskModel>(_ => new LogisticRiskModel());
builder.Services.AddSingleton<IAlertBook, InMemoryAlertBook>(_ => new InMemoryAlertBook());
builder.Services.AddSingleton<IAlertSink, DispatchAlertSink>();
builder.Services.AddSingleton<FleetSummaryFactory>();
builder.Services.AddSingleton<IFleetNotifier, SignalRFleetNotifier>();
builder.Services.AddSingleton<FrameStore>(_ => new FrameStore());
builder.Services.AddSingleton<RiskService>();
builder.Services.AddSingleton<INotificationBook>(_ => new InMemoryNotificationBook());
builder.Services.AddSingleton<NotificationIngestor>();
builder.Services.AddSingleton<IDispatchNotificationHandler, DispatchNotificationHandler>();

var kafka = config.GetSection("Terravision:Kafka");
#if KAFKA
if (!string.IsNullOrWhiteSpace(kafka["BootstrapServers"]))
    builder.Services.AddKafkaNotifications(kafka.Get<KafkaNotificationOptions>()!);
#else
if (!string.IsNullOrWhiteSpace(kafka["BootstrapServers"]))
    Console.Error.WriteLine("Terravision:Kafka:BootstrapServers is set but this build has no Kafka consumer (EnableKafka=false).");
#endif
builder.Services.AddHostedService<FleetScoringWorker>();

var visionEndpoint = config["Terravision:Vision:Endpoint"];
#if VISION_GRPC
if (!string.IsNullOrWhiteSpace(visionEndpoint))
    builder.Services.AddGrpcVisionAnalyzer(new VisionClientOptions { Endpoint = new Uri(visionEndpoint) });
else
    builder.Services.AddSingleton<IVisionAnalyzer, DisabledVisionAnalyzer>();
#else
if (!string.IsNullOrWhiteSpace(visionEndpoint))
    Console.Error.WriteLine("Terravision:Vision:Endpoint is set but this build has no gRPC client (EnableVisionGrpc=false).");
builder.Services.AddSingleton<IVisionAnalyzer, DisabledVisionAnalyzer>();
#endif

var scenarioOptions = config.GetSection("Terravision:Scenario").Get<ScenarioOptions>() ?? new ScenarioOptions();
var scenariosEnabled = !string.IsNullOrWhiteSpace(scenarioOptions.Endpoint);
// Always registered (endpoints check `scenariosEnabled`), so handler parameters bind as services.
builder.Services.AddSingleton(scenarioOptions);
builder.Services.AddSingleton(sp => new ScenarioClient(new HttpClient
{
    BaseAddress = new Uri(scenariosEnabled ? scenarioOptions.Endpoint : "http://scenario-service.disabled"),
    Timeout = TimeSpan.FromSeconds(30),
}));
builder.Services.AddSingleton<CorridorMatcher>();
builder.Services.AddSingleton<VehicleProfileBook>();
builder.Services.AddSingleton<VehicleScenarioService>();

// Road ahead on mountain routes, evidence ledger, calibration (pilot loop).
var dataDir = config["Terravision:Data:Directory"] is { Length: > 0 } dd ? dd : Path.Combine(builder.Environment.ContentRootPath, "data");
builder.Services.AddSingleton<IRoadAheadEngine, HttpRoadAheadEngine>();
builder.Services.AddSingleton<RouteMatcher>();
builder.Services.AddSingleton<TripBook>();
builder.Services.AddSingleton<RouteConditionsBook>();
builder.Services.AddSingleton(config.GetSection("Terravision:RoadAhead").Get<RoadAheadOptions>() ?? new RoadAheadOptions());
builder.Services.AddSingleton<IEvidenceLedger>(sp =>
{
    var ledger = new EvidenceLedger(sp.GetRequiredService<TimeProvider>(), Path.Combine(dataDir, "evidence.jsonl"));
    if (ledger.LoadWarning is { } w) Console.Error.WriteLine("WARNING: " + w);
    return ledger;
});
builder.Services.AddSingleton(_ => new Calibrator(Path.Combine(dataDir, "calibration.jsonl")));
builder.Services.AddSingleton<PredictionTracker>();
builder.Services.AddSingleton<RoadAheadService>();
if (scenariosEnabled) builder.Services.AddHostedService<RoadAheadWorker>();

// Telematics: vendor-neutral sources polled into the same pipeline as POST /telemetry.
var telematics = config.GetSection("Terravision:Telematics").Get<TelematicsOptions>() ?? new TelematicsOptions();
builder.Services.AddSingleton(new VehicleIdMap(telematics.VehicleMap));
builder.Services.AddSingleton<TelematicsStatusBoard>();
var anySource = false;
if (telematics.Samsara is { ApiToken.Length: > 0 } samsara)
{
    anySource = true;
    builder.Services.AddSingleton<ITelematicsSource>(sp => new SamsaraSource(new HttpClient { Timeout = TimeSpan.FromSeconds(20) },
        samsara, sp.GetRequiredService<VehicleIdMap>(), sp.GetRequiredService<TimeProvider>()));
}
if (telematics.Motive is { ApiKey.Length: > 0 } motive)
{
    anySource = true;
    builder.Services.AddSingleton<ITelematicsSource>(sp => new MotiveSource(new HttpClient { Timeout = TimeSpan.FromSeconds(20) },
        motive, sp.GetRequiredService<VehicleIdMap>()));
}
if (anySource) builder.Services.AddHostedService<TelematicsPollingService>();

var app = builder.Build();
if (uiOrigins.Length > 0) app.UseCors();

// Production: the built Angular app can be copied into wwwroot and served from here.
app.UseDefaultFiles();
app.UseStaticFiles();

var api = app.MapGroup("/api/v1");
var hub = app.Services.GetRequiredService<IHubContext<FleetHub>>();
var webJson = new JsonSerializerOptions(JsonSerializerDefaults.Web);

app.MapGet("/health", (IVisionAnalyzer vision) => Results.Ok(new { status = "ok", vision = vision.IsEnabled, scenarios = scenariosEnabled }));
app.MapHub<FleetHub>("/hubs/fleet");

// ---------------------------------------------------------------- ingestion

api.MapPost("/telemetry", async (TelemetryBatch batch, RiskService svc, CancellationToken ct) =>
{
    if (batch.Points is not { Count: > 0 }) return Results.BadRequest(new { error = "points is required" });
    if (batch.Points.Count > 10_000) return Results.BadRequest(new { error = "max 10000 points per batch" });
    var r = svc.IngestTelemetry(batch.Points);
    if (r.Events.Count > 0) await hub.Clients.All.SendAsync(FleetHubEvents.EventsDetected, r.Events, ct);
    return Results.Ok(new { accepted = r.Accepted, rejected = r.Rejected, events = r.Events });
});

// Raw dashcam frame → C++/CUDA vision service → events. Multipart: image, capturedAt, speedMps,
// sequence?, focalLengthPx?, mountHeightM?
api.MapPost("/vehicles/{vehicleId}/frames", async (string vehicleId, HttpRequest req, IVisionAnalyzer vision,
                                                  RiskService svc, FrameStore frames, CancellationToken ct) =>
{
    if (!vision.IsEnabled)
        return Results.Problem("Vision service is not configured (Terravision:Vision:Endpoint).", statusCode: 503);
    var (form, image, error) = await ReadFrameForm(req, ct);
    if (error is not null) return error;

    var frame = new VehicleFrame(
        vehicleId,
        DateTimeOffset.TryParse(form!["capturedAt"], out var at) ? at : DateTimeOffset.UtcNow,
        image!.Bytes,
        double.TryParse(form["speedMps"], out var v) ? v : 0,
        ulong.TryParse(form["sequence"], out var seq) ? seq : 0,
        double.TryParse(form["focalLengthPx"], out var f) ? f : null,
        double.TryParse(form["mountHeightM"], out var h) ? h : null);

    var result = await vision.AnalyzeAsync(frame, ct);
    if (result is null) return Results.Problem("Frame could not be analysed.", statusCode: 502);

    var stored = await StoreFrame(vehicleId, image, result.Observation, result.Detections, result.InferenceMs, svc, frames, hub, ct);
    return Results.Ok(stored);
}).DisableAntiforgery();

// Frame already analysed at the edge (e.g. the C++ service running on an in-cab GPU such as a Jetson).
// Multipart: image + "analysis" JSON { capturedAt, speedMps, leadVehiclePresent, leadDistanceM,
// timeToCollisionS, headwayS, vulnerableRoadUserInPath, modelVersion, inferenceMs, detections[] }.
api.MapPost("/vehicles/{vehicleId}/frames/analyzed", async (string vehicleId, HttpRequest req, RiskService svc,
                                                           FrameStore frames, CancellationToken ct) =>
{
    var (form, image, error) = await ReadFrameForm(req, ct);
    if (error is not null) return error;
    EdgeAnalysis? a;
    try
    {
        a = JsonSerializer.Deserialize<EdgeAnalysis>(form!["analysis"].ToString(), webJson);
    }
    catch (JsonException ex)
    {
        return Results.BadRequest(new { error = "invalid analysis JSON: " + ex.Message });
    }
    if (a is null) return Results.BadRequest(new { error = "analysis is required" });

    var obs = new VisionObservation(vehicleId, a.CapturedAt, a.SpeedMps, a.LeadVehiclePresent, a.LeadDistanceM,
        a.TimeToCollisionS, a.HeadwayS, a.VulnerableRoadUserInPath, a.Detections?.Count ?? 0, a.ModelVersion ?? "edge");
    var stored = await StoreFrame(vehicleId, image!, obs, a.Detections ?? [], a.InferenceMs, svc, frames, hub, ct);
    return Results.Ok(stored);
}).DisableAntiforgery();

// Vision observations produced elsewhere without imagery (e.g. batch reprocessing of stored video).
api.MapPost("/vision-observations", async (VisionObservation obs, RiskService svc, CancellationToken ct) =>
{
    var events = svc.IngestVision(obs);
    if (events.Count > 0) await hub.Clients.All.SendAsync(FleetHubEvents.EventsDetected, events, ct);
    return Results.Ok(new { events });
});

// ---------------------------------------------------------------- fleet & vehicles

api.MapGet("/fleet/risk", async (int? top, RiskService svc, CancellationToken ct) =>
    Results.Ok(await svc.AssessFleetAsync(Math.Clamp(top ?? 25, 1, 500), ct)));

api.MapGet("/fleet/overview", async (RiskService svc, FleetSummaryFactory summaries, CancellationToken ct) =>
    Results.Ok((await svc.AssessFleetAsync(int.MaxValue, ct)).Select(summaries.Create)));

api.MapGet("/events", (DateTimeOffset? since, int? limit, RiskService svc) =>
    Results.Ok(svc.FleetEvents(since, Math.Clamp(limit ?? 2000, 1, 10_000))));

api.MapGet("/vehicles/{vehicleId}/risk", async (string vehicleId, RiskService svc, CancellationToken ct) =>
    await svc.AssessAsync(vehicleId, ct) is { } a ? Results.Ok(a) : Results.NotFound());

api.MapGet("/vehicles/{vehicleId}/history", (string vehicleId, double? hours, int? stepMinutes, RiskService svc) =>
    Results.Ok(svc.History(vehicleId, Math.Clamp(hours ?? 12, 1, 24), Math.Clamp(stepMinutes ?? 15, 1, 120))));

api.MapGet("/vehicles/{vehicleId}/track", (string vehicleId, int? stepSeconds, RiskService svc) =>
    Results.Ok(svc.Track(vehicleId, Math.Clamp(stepSeconds ?? 30, 1, 600))));

api.MapGet("/vehicles/{vehicleId}/events", (string vehicleId, DateTimeOffset? since, RiskService svc) =>
    Results.Ok(svc.Events(vehicleId, since)));

api.MapGet("/vehicles/{vehicleId}/frames", (string vehicleId, FrameStore frames) =>
    Results.Ok(frames.ForVehicle(vehicleId)));

api.MapGet("/frames/{frameId}", (string frameId, FrameStore frames) =>
    frames.Get(frameId) is { } f ? Results.Ok(f) : Results.NotFound());

api.MapGet("/frames/{frameId}/image", (string frameId, FrameStore frames) =>
    frames.Get(frameId) is { } f ? Results.File(f.Image, f.ContentType) : Results.NotFound());

// ---------------------------------------------------------------- alerts

api.MapGet("/alerts", (AlertStatus? status, string? vehicleId, int? limit, IAlertBook book) =>
    Results.Ok(book.List(status, vehicleId, Math.Clamp(limit ?? 200, 1, 2000))));

api.MapPost("/alerts/{alertId}/acknowledge", async (string alertId, AcknowledgeRequest body, IAlertBook book,
                                                   TimeProvider clock, CancellationToken ct) =>
{
    if (string.IsNullOrWhiteSpace(body.User)) return Results.BadRequest(new { error = "user is required" });
    var rec = book.Acknowledge(alertId, body.User.Trim(), body.Note, clock.GetUtcNow());
    if (rec is null) return Results.NotFound();
    await hub.Clients.All.SendAsync(FleetHubEvents.AlertUpdated, rec, ct);
    return Results.Ok(rec);
});

// ---------------------------------------------------------------- dispatcher notifications

api.MapGet("/notifications", (bool? unreadOnly, int? limit, INotificationBook book) =>
    Results.Ok(new { unread = book.UnreadCount(), items = book.List(unreadOnly ?? false, Math.Clamp(limit ?? 100, 1, 1000)) }));

// Same envelope as the Kafka topic, for producers that can't reach Kafka and for local testing.
api.MapPost("/notifications", async (HttpRequest req, IDispatchNotificationHandler handler, CancellationToken ct) =>
{
    using var reader = new StreamReader(req.Body);
    var r = await handler.HandleAsync(await reader.ReadToEndAsync(ct), ct);
    return r.Status switch
    {
        NotificationIngestStatus.Accepted => Results.Accepted(value: r.Notification),
        NotificationIngestStatus.Duplicate => Results.Ok(new { status = "duplicate" }),
        NotificationIngestStatus.Expired => Results.Ok(new { status = "expired" }),
        _ => Results.BadRequest(new { error = r.Error }),
    };
});

api.MapPost("/notifications/{id}/read", async (string id, INotificationBook book, CancellationToken ct) =>
{
    if (book.MarkRead(id) is not { } n) return Results.NotFound();
    await hub.Clients.All.SendAsync(FleetHubEvents.NotificationsRead, new[] { id }, ct);
    return Results.Ok(n);
});

api.MapPost("/notifications/read-all", async (INotificationBook book, CancellationToken ct) =>
{
    var count = book.MarkAllRead();
    await hub.Clients.All.SendAsync(FleetHubEvents.NotificationsRead, Array.Empty<string>(), ct);
    return Results.Ok(new { marked = count });
});

api.MapScenarioEndpoints(scenariosEnabled);
api.MapRoadAheadEndpoints(scenariosEnabled);

app.MapFallbackToFile("index.html");
app.Run();

static async Task<(IFormCollection? Form, UploadedImage? Image, IResult? Error)> ReadFrameForm(HttpRequest req, CancellationToken ct)
{
    if (!req.HasFormContentType) return (null, null, Results.BadRequest(new { error = "expected multipart/form-data" }));
    var form = await req.ReadFormAsync(ct);
    var file = form.Files.GetFile("image");
    if (file is null || file.Length == 0) return (form, null, Results.BadRequest(new { error = "image is required" }));
    if (file.Length > 8 * 1024 * 1024) return (form, null, Results.BadRequest(new { error = "image exceeds 8 MB" }));
    var contentType = file.ContentType is "image/png" or "image/jpeg" ? file.ContentType : "image/jpeg";
    using var ms = new MemoryStream((int)file.Length);
    await file.CopyToAsync(ms, ct);
    return (form, new UploadedImage(ms.ToArray(), contentType), null);
}

static async Task<StoredFrame> StoreFrame(string vehicleId, UploadedImage image, VisionObservation obs,
    IReadOnlyList<DetectedObject> detections, float inferenceMs, RiskService svc, FrameStore frames,
    IHubContext<FleetHub> hub, CancellationToken ct)
{
    var events = svc.IngestVision(obs);
    var stored = frames.Add(new StoredFrame(Guid.NewGuid().ToString("N"), vehicleId, obs.Timestamp, image.ContentType,
        obs, detections, inferenceMs, events) { Image = image.Bytes });
    await hub.Clients.All.SendAsync(FleetHubEvents.FrameAnalyzed, stored, ct);
    if (events.Count > 0) await hub.Clients.All.SendAsync(FleetHubEvents.EventsDetected, events, ct);
    return stored;
}

public sealed record TelemetryBatch(List<TelemetryPoint> Points);
public sealed record AcknowledgeRequest(string User, string? Note);
public sealed record UploadedImage(byte[] Bytes, string ContentType);
public sealed record EdgeAnalysis(
    DateTimeOffset CapturedAt,
    double SpeedMps,
    bool LeadVehiclePresent,
    double? LeadDistanceM,
    double? TimeToCollisionS,
    double? HeadwayS,
    bool VulnerableRoadUserInPath,
    string? ModelVersion,
    float InferenceMs,
    List<DetectedObject>? Detections);

public partial class Program;
