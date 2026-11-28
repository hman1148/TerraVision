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
