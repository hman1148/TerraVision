using Terravision.Domain;

namespace Terravision.Application.Models;

public sealed record ModelOutput(double Probability, double LogOdds, IReadOnlyList<RiskDriver> Drivers);

/// <summary>
/// Scores a feature vector. Implementations must return per-feature contributions so every
/// score can be explained to a safety manager or driver coach.
/// </summary>
public interface IRiskModel
{
    string Version { get; }

    /// <summary>Log-odds of a driver with all-zero (clean) features; used to scale the 0–100 score.</summary>
    double BaselineLogOdds { get; }

    ModelOutput Predict(RiskFeatures features);
}
