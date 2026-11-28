namespace Terravision.Domain;

/// <summary>
/// Behavioural features for one vehicle over a rolling window. Rates are normalised by
/// exposure (distance or driving time) so short and long windows are comparable.
/// </summary>
public sealed record RiskFeatures
{
    public required string VehicleId { get; init; }
    public required DateTimeOffset AsOf { get; init; }
    public double WindowHours { get; init; }
    public double DistanceKm { get; init; }
    public double MovingHours { get; init; }

    public double HarshBrakesPer100Km { get; init; }
    public double HarshAccelsPer100Km { get; init; }
    public double HarshCornersPer100Km { get; init; }
    public double SpeedingFraction { get; init; }        // share of moving time over limit + tolerance
    public double SpeedStdDevMps { get; init; }

    public double VisionCoverageFraction { get; init; }  // share of moving time with dashcam analysis
    public double TailgatingFraction { get; init; }      // share of covered time with headway < threshold
    public double ForwardCollisionRisksPerHour { get; init; }
    public double MinTimeToCollisionS { get; init; }     // 0 = none observed
    public double VulnerableRoadUserEventsPerHour { get; init; }

    public double ContinuousDrivingHours { get; init; }  // since last break ≥ 30 min
    public double NightFraction { get; init; }           // share of moving time 00:00–05:00 local solar time

    /// <summary>Too little driving in the window for the score to mean anything.</summary>
    public bool InsufficientExposure => MovingHours < 0.1 && DistanceKm < 5;
}

public enum RiskBand
{
    Low,
    Moderate,
    High,
    Critical,
}

public sealed record RiskDriver(string Feature, double Value, double Contribution);

/// <summary>
/// Output of the risk model. <see cref="Probability"/> is the model's estimate that this
/// vehicle is involved in a collision or near-collision in the prediction horizon; it is only
/// a calibrated probability once the model has been fit against labelled incident history.
/// </summary>
public sealed record RiskAssessment(
    string VehicleId,
    DateTimeOffset AsOf,
    double Probability,
    int Score,
    RiskBand Band,
    IReadOnlyList<RiskDriver> Drivers,
    RiskFeatures Features,
    string ModelVersion,
    bool InsufficientData);
