using System.Collections.Concurrent;
using Microsoft.AspNetCore.SignalR;
using Terravision.Application;
using Terravision.Application.State;
using Terravision.Domain;

namespace Terravision.Api;

/// <summary>One row of the fleet board: score plus where the truck is and what needs attention.</summary>
public sealed record FleetVehicleSummary(
    string VehicleId,
    int Score,
    RiskBand Band,
    double Probability,
    bool InsufficientData,
    IReadOnlyList<RiskDriver> TopDrivers,
    DateTimeOffset AsOf,
    DateTimeOffset? LastSeen,
    double? Latitude,
    double? Longitude,
    double? SpeedMps,
    int OpenAlerts,
    int EventsLastHour,
    string ModelVersion);

public sealed class FleetSummaryFactory(IVehicleStateStore store, IAlertBook alerts)
{
    public FleetVehicleSummary Create(RiskAssessment a)
    {
        TelemetryPoint? last = null;
        var eventsLastHour = 0;
        if (store.Find(a.VehicleId) is { } s)
        {
            lock (s.Gate)
            {
                last = s.Points.Count > 0 ? s.Points[^1] : null;
                var from = a.AsOf.AddHours(-1);
                eventsLastHour = s.Events.Count(e => e.Timestamp >= from && e.Timestamp <= a.AsOf);
            }
        }
        return new FleetVehicleSummary(a.VehicleId, a.Score, a.Band, a.Probability, a.InsufficientData,
            a.Drivers.Take(3).ToList(), a.AsOf, last?.Timestamp, last?.Latitude, last?.Longitude, last?.SpeedMps,
            alerts.OpenCount(a.VehicleId), eventsLastHour, a.ModelVersion);
    }
}

/// <summary>Live channel for dashboards. Clients only listen; all writes go through the REST API.</summary>
public sealed class FleetHub : Hub;

public static class FleetHubEvents
{
    public const string AssessmentUpdated = "assessmentUpdated";
    public const string EventsDetected = "eventsDetected";
    public const string AlertRaised = "alertRaised";
    public const string AlertUpdated = "alertUpdated";
    public const string FrameAnalyzed = "frameAnalyzed";
    public const string NotificationReceived = "notificationReceived";
    public const string NotificationsRead = "notificationsRead";
    public const string RoadAheadUpdated = "roadAheadUpdated";
    public const string CaseUpdated = "caseUpdated";
}

/// <summary>Shared by the Kafka consumer and the REST endpoint: validate, store, push.</summary>
public sealed class DispatchNotificationHandler(NotificationIngestor ingestor, IHubContext<FleetHub> hub,
                                                ILogger<DispatchNotificationHandler> log) : IDispatchNotificationHandler
{
    public async Task<NotificationIngestResult> HandleAsync(string json, CancellationToken ct)
    {
        var result = ingestor.Ingest(json);
        if (result.Status == NotificationIngestStatus.Accepted)
        {
            log.LogInformation("Notification {Id} ({Severity}): {Title}", result.Notification!.Id,
                result.Notification.Severity, result.Notification.Title);
            await hub.Clients.All.SendAsync(FleetHubEvents.NotificationReceived, result.Notification, ct);
        }
        return result;
    }
}

public sealed class SignalRFleetNotifier(IHubContext<FleetHub> hub, FleetSummaryFactory summaries,
                                         ILogger<SignalRFleetNotifier> log) : IFleetNotifier
{
    public async Task AssessmentUpdatedAsync(RiskAssessment assessment, CancellationToken ct)
    {
        try
        {
            await hub.Clients.All.SendAsync(FleetHubEvents.AssessmentUpdated, summaries.Create(assessment), ct);
        }
        catch (Exception ex) when (ex is not OperationCanceledException)
        {
            log.LogWarning(ex, "Failed to push assessment for {VehicleId}", assessment.VehicleId);
        }
    }
}

/// <summary>Records escalations in the alert book, pushes them to dashboards and logs them.</summary>
public sealed class DispatchAlertSink(IAlertBook book, IHubContext<FleetHub> hub, IServiceProvider services,
                                      ILogger<DispatchAlertSink> log) : IAlertSink
{
    public async Task PublishAsync(RiskAlert alert, CancellationToken ct)
    {
        var rec = book.Add(alert);
        // Escalation: ask the scenario engine what is most likely to happen next (in the background;
        // rendering can take a while on CPU-only nodes).
        if (!string.IsNullOrWhiteSpace(services.GetService<ScenarioOptions>()?.Endpoint) &&
            services.GetService<VehicleScenarioService>() is { } scenarios)
        {
            _ = Task.Run(async () =>
            {
                try
                {
                    await scenarios.NotifyPredictionAsync(alert.VehicleId, CancellationToken.None);
                }
                catch (Exception ex)
                {
                    log.LogWarning(ex, "Scenario prediction for {VehicleId} failed", alert.VehicleId);
                }
            }, CancellationToken.None);
        }
        log.LogWarning("RISK ESCALATION {VehicleId}: {Previous} -> {Band} (score {Score}); drivers: {Drivers}",
            alert.VehicleId, alert.PreviousBand, alert.Band, alert.Score,
            string.Join(", ", alert.TopDrivers.Select(d => $"{d.Feature}={d.Value:0.##}")));
        await hub.Clients.All.SendAsync(FleetHubEvents.AlertRaised, rec, ct);
    }
}

public sealed record StoredFrame(
    string Id,
    string VehicleId,
    DateTimeOffset CapturedAt,
    string ContentType,
    VisionObservation Observation,
    IReadOnlyList<DetectedObject> Detections,
    float InferenceMs,
    IReadOnlyList<SafetyEvent> Events)
{
    [System.Text.Json.Serialization.JsonIgnore]
    public byte[] Image { get; init; } = [];
}

/// <summary>Keeps the most recent analysed frames per vehicle for review. Production: S3 + metadata table.</summary>
public sealed class FrameStore(int perVehicle = 25)
{
    private readonly ConcurrentDictionary<string, LinkedList<StoredFrame>> _byVehicle = new();
    private readonly ConcurrentDictionary<string, StoredFrame> _byId = new();

    public StoredFrame Add(StoredFrame f)
    {
        var list = _byVehicle.GetOrAdd(f.VehicleId, _ => new LinkedList<StoredFrame>());
        lock (list)
        {
            list.AddFirst(f);
            while (list.Count > perVehicle)
            {
                _byId.TryRemove(list.Last!.Value.Id, out _);
                list.RemoveLast();
            }
        }
        _byId[f.Id] = f;
        return f;
    }

    public IReadOnlyList<StoredFrame> ForVehicle(string vehicleId)
    {
        if (!_byVehicle.TryGetValue(vehicleId, out var list)) return Array.Empty<StoredFrame>();
        lock (list) return list.ToList();
    }

    public StoredFrame? Get(string id) => _byId.TryGetValue(id, out var f) ? f : null;
}

/// <summary>Re-scores the whole fleet periodically so escalations alert even without API reads.</summary>
public sealed class FleetScoringWorker(RiskService svc, IConfiguration config, IServiceProvider services,
                                       ILogger<FleetScoringWorker> log) : BackgroundService
{
    protected override async Task ExecuteAsync(CancellationToken ct)
    {
        var period = TimeSpan.FromSeconds(config.GetValue("Terravision:Risk:ScoringIntervalSeconds", 60));
        using var timer = new PeriodicTimer(period);
        while (await timer.WaitForNextTickAsync(ct))
        {
            try
            {
                var fleet = await svc.AssessFleetAsync(int.MaxValue, ct);
                // High-risk trucks: keep asking the scenario engine about the road ahead (deduplicated
                // per truck inside the service), so a prediction fires as a truck approaches a hazard.
                if (!string.IsNullOrWhiteSpace(services.GetService<ScenarioOptions>()?.Endpoint) &&
                    services.GetService<VehicleScenarioService>() is { } scenarios)
                {
                    foreach (var a in fleet.Where(a => a.Band >= RiskBand.High && !a.InsufficientData))
                        await scenarios.NotifyPredictionAsync(a.VehicleId, ct);
                }
            }
            catch (Exception ex) when (ex is not OperationCanceledException)
            {
                log.LogError(ex, "Fleet scoring pass failed");
            }
        }
    }
}
