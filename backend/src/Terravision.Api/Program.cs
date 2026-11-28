using System.Text.Json.Serialization;
using Terravision.Api;
using Terravision.Application;
using Terravision.Application.Detection;
using Terravision.Application.Features;
using Terravision.Application.Models;
using Terravision.Application.State;
using Terravision.Domain;
#if VISION_GRPC
using Terravision.Infrastructure.Vision;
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

builder.Services.AddSingleton(detection);
builder.Services.AddSingleton(risk);
builder.Services.AddSingleton(TimeProvider.System);
builder.Services.AddSingleton<IVehicleStateStore, InMemoryVehicleStateStore>();
builder.Services.AddSingleton<SafetyEventDetector>();
builder.Services.AddSingleton<FeatureBuilder>();
builder.Services.AddSingleton<IRiskModel>(_ => new LogisticRiskModel());
builder.Services.AddSingleton<IAlertSink, LoggingAlertSink>();
builder.Services.AddSingleton<RiskService>();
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

var app = builder.Build();
var api = app.MapGroup("/api/v1");

app.MapGet("/health", (IVisionAnalyzer vision) => Results.Ok(new { status = "ok", vision = vision.IsEnabled }));

// Batch telematics ingestion. Points may span vehicles; each vehicle's points are applied in time order.
api.MapPost("/telemetry", (TelemetryBatch batch, RiskService svc) =>
{
    if (batch.Points is not { Count: > 0 }) return Results.BadRequest(new { error = "points is required" });
    if (batch.Points.Count > 10_000) return Results.BadRequest(new { error = "max 10000 points per batch" });
    var r = svc.IngestTelemetry(batch.Points);
    return Results.Ok(new { accepted = r.Accepted, rejected = r.Rejected, events = r.Events });
});

// Dashcam frame (multipart/form-data: image, capturedAt, speedMps, sequence?, focalLengthPx?, mountHeightM?).
api.MapPost("/vehicles/{vehicleId}/frames", async (string vehicleId, HttpRequest req, IVisionAnalyzer vision,
                                                  RiskService svc, CancellationToken ct) =>
{
    if (!vision.IsEnabled)
        return Results.Problem("Vision service is not configured (Terravision:Vision:Endpoint).", statusCode: 503);
    if (!req.HasFormContentType) return Results.BadRequest(new { error = "expected multipart/form-data" });

    var form = await req.ReadFormAsync(ct);
    var file = form.Files.GetFile("image");
    if (file is null || file.Length == 0) return Results.BadRequest(new { error = "image is required" });
    if (file.Length > 8 * 1024 * 1024) return Results.BadRequest(new { error = "image exceeds 8 MB" });

    using var ms = new MemoryStream((int)file.Length);
    await file.CopyToAsync(ms, ct);

    var frame = new VehicleFrame(
        vehicleId,
        DateTimeOffset.TryParse(form["capturedAt"], out var at) ? at : DateTimeOffset.UtcNow,
        ms.ToArray(),
        double.TryParse(form["speedMps"], out var v) ? v : 0,
        ulong.TryParse(form["sequence"], out var seq) ? seq : 0,
        double.TryParse(form["focalLengthPx"], out var f) ? f : null,
        double.TryParse(form["mountHeightM"], out var h) ? h : null);

    var result = await vision.AnalyzeAsync(frame, ct);
    if (result is null) return Results.Problem("Frame could not be analysed.", statusCode: 502);

    var events = svc.IngestVision(result.Observation);
    return Results.Ok(new { observation = result.Observation, detections = result.Detections, result.InferenceMs, events });
}).DisableAntiforgery();

// Vision observations produced elsewhere (e.g. batch reprocessing of stored video).
api.MapPost("/vision-observations", (VisionObservation obs, RiskService svc) =>
    Results.Ok(new { events = svc.IngestVision(obs) }));

api.MapGet("/vehicles/{vehicleId}/risk", async (string vehicleId, RiskService svc, CancellationToken ct) =>
    await svc.AssessAsync(vehicleId, ct) is { } a ? Results.Ok(a) : Results.NotFound());

api.MapGet("/vehicles/{vehicleId}/events", (string vehicleId, DateTimeOffset? since, RiskService svc) =>
    Results.Ok(svc.Events(vehicleId, since)));

api.MapGet("/fleet/risk", async (int? top, RiskService svc, CancellationToken ct) =>
    Results.Ok(await svc.AssessFleetAsync(Math.Clamp(top ?? 25, 1, 500), ct)));

app.Run();

public sealed record TelemetryBatch(List<TelemetryPoint> Points);

public partial class Program;
