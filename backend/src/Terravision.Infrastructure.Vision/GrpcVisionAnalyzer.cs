using Google.Protobuf;
using Grpc.Core;
using Microsoft.Extensions.DependencyInjection;
using Microsoft.Extensions.Logging;
using Terravision.Application;
using Terravision.Domain;
using Terravision.Vision.V1;

namespace Terravision.Infrastructure.Vision;

public sealed class VisionClientOptions
{
    public Uri Endpoint { get; set; } = new("http://localhost:50051");
    public TimeSpan Deadline { get; set; } = TimeSpan.FromSeconds(2);
}

/// <summary>
/// Calls the C++/CUDA vision service. The server keeps short-lived tracker state per vehicle to
/// estimate time-to-collision across frames, so with more than one vision replica, route by
/// vehicle id (consistent hashing at the load balancer, or one AnalyzeStream per vehicle).
/// </summary>
public sealed class GrpcVisionAnalyzer(
    VisionService.VisionServiceClient client,
    VisionClientOptions options,
    ILogger<GrpcVisionAnalyzer> log) : IVisionAnalyzer
{
    public bool IsEnabled => true;

    public async Task<VisionAnalysisResult?> AnalyzeAsync(VehicleFrame frame, CancellationToken ct)
    {
        var request = new FrameRequest
        {
            VehicleId = frame.VehicleId,
            CapturedAtUnixMs = frame.CapturedAt.ToUnixTimeMilliseconds(),
            Image = ByteString.CopyFrom(frame.Image.Span),
            VehicleSpeedMps = frame.VehicleSpeedMps,
            Sequence = frame.Sequence,
        };
        if (frame.FocalLengthPx is not null || frame.MountHeightM is not null)
        {
            request.Camera = new CameraModel
            {
                FocalLengthPx = frame.FocalLengthPx ?? 0,
                MountHeightM = frame.MountHeightM ?? 0,
            };
        }

        FrameAnalysis r;
        try
        {
            r = await client.AnalyzeFrameAsync(request, deadline: DateTime.UtcNow + options.Deadline, cancellationToken: ct);
        }
        catch (RpcException ex) when (ex.StatusCode is StatusCode.Unavailable or StatusCode.DeadlineExceeded)
        {
            log.LogWarning(ex, "Vision service unavailable for {VehicleId}", frame.VehicleId);
            return null;
        }

        if (!string.IsNullOrEmpty(r.Error))
        {
            log.LogWarning("Vision service rejected frame for {VehicleId}: {Error}", frame.VehicleId, r.Error);
            return null;
        }

        var lead = r.LeadVehicle;
        var obs = new VisionObservation(
            frame.VehicleId,
            DateTimeOffset.FromUnixTimeMilliseconds(r.CapturedAtUnixMs),
            frame.VehicleSpeedMps,
            lead?.Present ?? false,
            lead is { Present: true, DistanceM: > 0 } ? lead.DistanceM : null,
            lead is { Present: true, TtcS: > 0 } ? lead.TtcS : null,
            lead is { Present: true, HeadwayS: > 0 } ? lead.HeadwayS : null,
            r.VulnerableRoadUserInPath,
            r.Detections.Count,
            r.ModelVersion);

        var detections = r.Detections.Select(d => new DetectedObject(
            ClassName(d.ObjectClass), d.Confidence, d.Box.X1, d.Box.Y1, d.Box.X2, d.Box.Y2, d.TrackId, d.InEgoLane)).ToList();

        return new VisionAnalysisResult(obs, detections, r.InferenceMs);
    }

    private static string ClassName(ObjectClass c) => c switch
    {
        ObjectClass.Car => "car",
        ObjectClass.Truck => "truck",
        ObjectClass.Bus => "bus",
        ObjectClass.Motorcycle => "motorcycle",
        ObjectClass.Bicycle => "bicycle",
        ObjectClass.Person => "person",
        ObjectClass.TrafficLight => "traffic_light",
        ObjectClass.StopSign => "stop_sign",
        ObjectClass.Debris => "debris",
        ObjectClass.Animal => "animal",
        _ => "unknown",
    };
}

public static class VisionServiceCollectionExtensions
{
    public static IServiceCollection AddGrpcVisionAnalyzer(this IServiceCollection services, VisionClientOptions options)
    {
        services.AddSingleton(options);
        services.AddGrpcClient<VisionService.VisionServiceClient>(o => o.Address = options.Endpoint);
        services.AddSingleton<IVisionAnalyzer, GrpcVisionAnalyzer>();
        return services;
    }
}
