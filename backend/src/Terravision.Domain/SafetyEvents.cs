namespace Terravision.Domain;

public enum SafetyEventType
{
    HarshBrake,
    HarshAcceleration,
    HarshCornering,
    Speeding,
    Tailgating,
    ForwardCollisionRisk,
    VulnerableRoadUserInPath,
}

public enum EventSource
{
    Telematics,
    Vision,
    /// <summary>Detected by the telematics vendor's own hardware (e.g. Samsara or Motive camera AI).</summary>
    Vendor,
}

/// <summary>
/// A discrete risky-driving event. <see cref="Severity"/> is normalised to 0..1 so events of
/// different types can be compared; <see cref="Magnitude"/> keeps the raw measurement
/// (m/s², seconds of headway, TTC seconds…) for display and audit.
/// </summary>
public sealed record SafetyEvent(
    string VehicleId,
    SafetyEventType Type,
    EventSource Source,
    DateTimeOffset Timestamp,
    double Severity,
    double Magnitude,
    double? Latitude = null,
    double? Longitude = null);
