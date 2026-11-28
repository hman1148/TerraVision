using Terravision.Domain;

namespace Terravision.Application.Models;

/// <summary>
/// Transparent logistic baseline: logit(p) = b0 + Σ wᵢ·φᵢ(x), where φ applies a saturating
/// transform (log1p for event rates, hinges for TTC and hours-of-service) so one extreme
/// feature cannot dominate.
///
/// IMPORTANT: the default weights are hand-set priors that encode the *direction* and rough
/// relative importance of each behaviour as reported in fleet-safety literature. They are not
/// fit to data, so the probability is not calibrated. Replace them by fitting this same model
/// (or a gradient-boosted model behind <see cref="IRiskModel"/>) on the fleet's own labelled
/// history: claims, DOT-reportable crashes and coached near-misses.
/// </summary>
public sealed class LogisticRiskModel : IRiskModel
{
    public sealed record Weights
    {
        public double Intercept { get; init; } = -5.0;           // ≈0.7% for a clean window
        public double HarshBrake { get; init; } = 0.60;          // per log1p(events / 100 km)
        public double HarshAcceleration { get; init; } = 0.20;
        public double HarshCornering { get; init; } = 0.45;
        public double Speeding { get; init; } = 2.0;             // per unit fraction of moving time
        public double SpeedVariability { get; init; } = 0.03;    // per m/s std-dev
        public double Tailgating { get; init; } = 2.5;           // per unit fraction of covered time
        public double ForwardCollision { get; init; } = 0.90;    // per log1p(events / hour)
        public double LowTtc { get; init; } = 1.0;               // hinge: (3 s − minTTC)/3 s
        public double VulnerableRoadUser { get; init; } = 0.50;  // per log1p(events / hour)
        public double LongShift { get; init; } = 0.35;           // per hour beyond 8 h continuous
        public double Night { get; init; } = 0.60;               // per unit fraction of moving time
    }

    private readonly Weights _w;

    public LogisticRiskModel(Weights? weights = null, string version = "logistic-baseline-0.1-uncalibrated")
    {
        _w = weights ?? new Weights();
        Version = version;
    }

    public string Version { get; }
    public double BaselineLogOdds => _w.Intercept;

    public ModelOutput Predict(RiskFeatures f)
    {
        var terms = new (string Name, double Value, double Contribution)[]
        {
            ("harsh_brakes_per_100km", f.HarshBrakesPer100Km, _w.HarshBrake * Math.Log(1 + f.HarshBrakesPer100Km)),
            ("harsh_accels_per_100km", f.HarshAccelsPer100Km, _w.HarshAcceleration * Math.Log(1 + f.HarshAccelsPer100Km)),
            ("harsh_corners_per_100km", f.HarshCornersPer100Km, _w.HarshCornering * Math.Log(1 + f.HarshCornersPer100Km)),
            ("speeding_fraction", f.SpeedingFraction, _w.Speeding * f.SpeedingFraction),
            ("speed_stddev_mps", f.SpeedStdDevMps, _w.SpeedVariability * f.SpeedStdDevMps),
            ("tailgating_fraction", f.TailgatingFraction, _w.Tailgating * f.TailgatingFraction),
            ("forward_collision_risks_per_hour", f.ForwardCollisionRisksPerHour,
                _w.ForwardCollision * Math.Log(1 + f.ForwardCollisionRisksPerHour)),
            ("min_time_to_collision_s", f.MinTimeToCollisionS,
                f.MinTimeToCollisionS > 0 ? _w.LowTtc * Math.Max(0, 3.0 - f.MinTimeToCollisionS) / 3.0 : 0),
            ("vru_events_per_hour", f.VulnerableRoadUserEventsPerHour,
                _w.VulnerableRoadUser * Math.Log(1 + f.VulnerableRoadUserEventsPerHour)),
            ("continuous_driving_hours", f.ContinuousDrivingHours, _w.LongShift * Math.Max(0, f.ContinuousDrivingHours - 8)),
            ("night_fraction", f.NightFraction, _w.Night * f.NightFraction),
        };

        var z = _w.Intercept + terms.Sum(t => t.Contribution);
        var drivers = terms
            .Where(t => t.Contribution > 1e-9)
            .OrderByDescending(t => t.Contribution)
            .Select(t => new RiskDriver(t.Name, t.Value, Math.Round(t.Contribution, 4)))
            .ToList();
        return new ModelOutput(1.0 / (1.0 + Math.Exp(-z)), z, drivers);
    }
}
