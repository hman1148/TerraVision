namespace Terravision.Domain;

/// <summary>
/// One telematics sample from a vehicle gateway (e.g. Samsara, Motive, Geotab).
/// Units are SI throughout; adapters convert vendor units at the edge.
/// </summary>
public sealed record TelemetryPoint(
    string VehicleId,
    DateTimeOffset Timestamp,
    double Latitude,
    double Longitude,
    double SpeedMps,
    double? HeadingDeg = null,
    double? AccelLongitudinalMps2 = null, // + forward, − braking
    double? AccelLateralMps2 = null,
    double? PostedSpeedLimitMps = null,
    string? DriverId = null);

/// <summary>Analysis of one road-facing dashcam frame, as returned by the vision service.</summary>
public sealed record VisionObservation(
    string VehicleId,
    DateTimeOffset Timestamp,
    double VehicleSpeedMps,
    bool LeadVehiclePresent,
    double? LeadDistanceM,
    double? TimeToCollisionS,
    double? HeadwayS,
    bool VulnerableRoadUserInPath,
    int DetectionCount,
    string ModelVersion);

/// <summary>A dashcam frame to send to the vision service.</summary>
public sealed record VehicleFrame(
    string VehicleId,
    DateTimeOffset CapturedAt,
    ReadOnlyMemory<byte> Image,
    double VehicleSpeedMps,
    ulong Sequence = 0,
    double? FocalLengthPx = null,
    double? MountHeightM = null);
