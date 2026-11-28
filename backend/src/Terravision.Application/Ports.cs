using Terravision.Domain;

namespace Terravision.Application;

/// <summary>Port to the C++/CUDA vision service. Implemented over gRPC in Terravision.Infrastructure.Vision.</summary>
public interface IVisionAnalyzer
{
    bool IsEnabled { get; }

    /// <summary>Returns null when the frame could not be analysed (bad image, service error).</summary>
    Task<VisionAnalysisResult?> AnalyzeAsync(VehicleFrame frame, CancellationToken ct);
}

public sealed record DetectedObject(string Class, float Confidence, float X1, float Y1, float X2, float Y2,
                                    int TrackId, bool InEgoLane);

public sealed record VisionAnalysisResult(VisionObservation Observation, IReadOnlyList<DetectedObject> Detections,
                                          float InferenceMs);

/// <summary>Used when no vision endpoint is configured; telematics-only scoring still works.</summary>
public sealed class DisabledVisionAnalyzer : IVisionAnalyzer
{
    public bool IsEnabled => false;
    public Task<VisionAnalysisResult?> AnalyzeAsync(VehicleFrame frame, CancellationToken ct) =>
        Task.FromResult<VisionAnalysisResult?>(null);
}

public sealed record RiskAlert(
    string Id,
    string VehicleId,
    DateTimeOffset RaisedAt,
    RiskBand PreviousBand,
    RiskBand Band,
    int Score,
    IReadOnlyList<RiskDriver> TopDrivers);

/// <summary>Destination for band escalations (dispatch notifications, SNS, Slack, etc.).</summary>
public interface IAlertSink
{
    Task PublishAsync(RiskAlert alert, CancellationToken ct);
}

/// <summary>Push channel to connected dashboards (SignalR in the API). Implementations must not throw.</summary>
public interface IFleetNotifier
{
    Task AssessmentUpdatedAsync(RiskAssessment assessment, CancellationToken ct);
}

public sealed class NullFleetNotifier : IFleetNotifier
{
    public static readonly NullFleetNotifier Instance = new();
    public Task AssessmentUpdatedAsync(RiskAssessment assessment, CancellationToken ct) => Task.CompletedTask;
}

public enum AlertStatus
{
    Open,
    Acknowledged,
}

public sealed record AlertRecord(
    RiskAlert Alert,
    AlertStatus Status,
    string? AcknowledgedBy = null,
    DateTimeOffset? AcknowledgedAt = null,
    string? Note = null);

public interface IAlertBook
{
    AlertRecord Add(RiskAlert alert);
    IReadOnlyList<AlertRecord> List(AlertStatus? status = null, string? vehicleId = null, int limit = 200);
    AlertRecord? Acknowledge(string alertId, string user, string? note, DateTimeOffset at);
    int OpenCount(string vehicleId);
}

/// <summary>Bounded in-memory alert history (newest first). Swap for a database table in production.</summary>
public sealed class InMemoryAlertBook(int capacity = 5000) : IAlertBook
{
    private readonly LinkedList<AlertRecord> _items = new();
    private readonly object _gate = new();

    public AlertRecord Add(RiskAlert alert)
    {
        var rec = new AlertRecord(alert, AlertStatus.Open);
        lock (_gate)
        {
            _items.AddFirst(rec);
            while (_items.Count > capacity) _items.RemoveLast();
        }
        return rec;
    }

    public IReadOnlyList<AlertRecord> List(AlertStatus? status = null, string? vehicleId = null, int limit = 200)
    {
        lock (_gate)
            return _items.Where(r => (status is null || r.Status == status)
                                     && (vehicleId is null || r.Alert.VehicleId == vehicleId))
                         .Take(limit).ToList();
    }

    public AlertRecord? Acknowledge(string alertId, string user, string? note, DateTimeOffset at)
    {
        lock (_gate)
        {
            for (var node = _items.First; node is not null; node = node.Next)
            {
                if (node.Value.Alert.Id != alertId) continue;
                if (node.Value.Status == AlertStatus.Acknowledged) return node.Value;
                node.Value = node.Value with { Status = AlertStatus.Acknowledged, AcknowledgedBy = user, AcknowledgedAt = at, Note = note };
                return node.Value;
            }
        }
        return null;
    }

    public int OpenCount(string vehicleId)
    {
        lock (_gate) return _items.Count(r => r.Status == AlertStatus.Open && r.Alert.VehicleId == vehicleId);
    }
}
