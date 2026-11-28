namespace Terravision.Application;

/// <summary>
/// Thresholds for turning raw signals into safety events. Defaults are set for Class 7–8
/// trucks, which brake and corner well below passenger-car limits; tune per fleet and vehicle
/// class. Bound from configuration section "Terravision:Detection".
/// </summary>
public sealed class DetectionOptions
{
    public const double G = 9.80665;

    public double HarshBrakeMps2 { get; set; } = 0.30 * G;
    public double HarshAccelerationMps2 { get; set; } = 0.20 * G;
    public double HarshCorneringMps2 { get; set; } = 0.30 * G;

    public double SpeedingToleranceMps { get; set; } = 2.2352;   // 5 mph over the posted limit
    public double SpeedingMinDurationS { get; set; } = 30;

    public double TailgatingHeadwayS { get; set; } = 1.0;
    public double TailgatingMinDurationS { get; set; } = 5;
    public double TailgatingMinSpeedMps { get; set; } = 15.6;    // ~35 mph

    public double ForwardCollisionTtcS { get; set; } = 2.5;

    public double EventCooldownS { get; set; } = 10;             // one event per type per window
    public double MovingSpeedMps { get; set; } = 2.0;
    public double MaxSampleGapS { get; set; } = 30;              // never integrate across bigger gaps
    public double MaxDerivedAccelGapS { get; set; } = 5;         // derive accel from speed only on short gaps
    public double MaxVisionSampleGapS { get; set; } = 2;         // one frame "covers" at most this long
}

/// <summary>Bound from configuration section "Terravision:Risk".</summary>
public sealed class RiskOptions
{
    public double WindowHours { get; set; } = 12;
    public double RetentionHours { get; set; } = 24;
    public double BreakMinDurationMinutes { get; set; } = 30;    // FMCSA 30-minute break rule
    public double MinDistanceForRatesKm { get; set; } = 5;       // floor on rate denominators
}
