using Terravision.Domain;

namespace Terravision.Application.Features;

/// <summary>
/// Computes exposure-normalised behavioural features from one vehicle's rolling window.
/// Pure function of its inputs (no clock, no I/O) so it is easy to test and to reuse for
/// offline training-set generation from historical telematics.
/// </summary>
public sealed class FeatureBuilder(DetectionOptions detection, RiskOptions risk)
{
    public RiskFeatures Build(
        string vehicleId,
        DateTimeOffset asOf,
        IReadOnlyList<TelemetryPoint> points,
        IReadOnlyList<VisionObservation> vision,
        IReadOnlyList<SafetyEvent> events)
    {
        var from = asOf.AddHours(-risk.WindowHours);
        var pts = points.Where(p => p.Timestamp >= from && p.Timestamp <= asOf).OrderBy(p => p.Timestamp).ToList();

        double distanceM = 0, movingS = 0, speedingS = 0, nightS = 0;
        double continuousS = 0, stoppedRunS = 0;
        double speedSum = 0, speedSqSum = 0;
        int speedN = 0;
        var breakS = risk.BreakMinDurationMinutes * 60;

        for (var i = 1; i < pts.Count; i++)
        {
            var a = pts[i - 1];
            var b = pts[i];
            var dt = (b.Timestamp - a.Timestamp).TotalSeconds;
            if (dt <= 0) continue;
            if (dt > detection.MaxSampleGapS)
            {
                // A gap is either the device being off (engine off = rest) or lost signal.
                stoppedRunS += dt;
                if (stoppedRunS >= breakS) continuousS = 0;
                continue;
            }

            var v = 0.5 * (a.SpeedMps + b.SpeedMps);
            if (v < detection.MovingSpeedMps)
            {
                stoppedRunS += dt;
                if (stoppedRunS >= breakS) continuousS = 0;
                continue;
            }

            stoppedRunS = 0;
            movingS += dt;
            continuousS += dt;
            distanceM += v * dt;
            speedSum += v;
            speedSqSum += v * v;
            speedN++;
            if (b.PostedSpeedLimitMps is { } limit && v > limit + detection.SpeedingToleranceMps) speedingS += dt;
            if (IsNight(b)) nightS += dt;
        }

        // Vision coverage: each frame stands for the time until the next frame, capped.
        var obs = vision.Where(o => o.Timestamp >= from && o.Timestamp <= asOf).OrderBy(o => o.Timestamp).ToList();
        double coveredS = 0, tailgatingS = 0;
        double minTtc = 0;
        for (var i = 0; i < obs.Count; i++)
        {
            var o = obs[i];
            if (o.TimeToCollisionS is > 0 and var ttc && (minTtc == 0 || ttc < minTtc)) minTtc = ttc;
            if (o.VehicleSpeedMps < detection.MovingSpeedMps) continue;
            var span = i + 1 < obs.Count
                ? Math.Min((obs[i + 1].Timestamp - o.Timestamp).TotalSeconds, detection.MaxVisionSampleGapS)
                : Math.Min(1.0, detection.MaxVisionSampleGapS);
            coveredS += span;
            if (o.HeadwayS is > 0 and var hw && hw < detection.TailgatingHeadwayS
                && o.VehicleSpeedMps >= detection.TailgatingMinSpeedMps)
                tailgatingS += span;
        }

        var evs = events.Where(e => e.Timestamp >= from && e.Timestamp <= asOf).ToList();
        int Count(SafetyEventType t) => evs.Count(e => e.Type == t);

        var distanceKm = distanceM / 1000.0;
        var movingH = movingS / 3600.0;
        var rateKm = Math.Max(distanceKm, risk.MinDistanceForRatesKm);
        var rateH = Math.Max(movingH, 0.25);
        var mean = speedN > 0 ? speedSum / speedN : 0;

        return new RiskFeatures
        {
            VehicleId = vehicleId,
            AsOf = asOf,
            WindowHours = risk.WindowHours,
            DistanceKm = distanceKm,
            MovingHours = movingH,
            HarshBrakesPer100Km = 100 * Count(SafetyEventType.HarshBrake) / rateKm,
            HarshAccelsPer100Km = 100 * Count(SafetyEventType.HarshAcceleration) / rateKm,
            HarshCornersPer100Km = 100 * Count(SafetyEventType.HarshCornering) / rateKm,
            SpeedingFraction = movingS > 0 ? speedingS / movingS : 0,
            SpeedStdDevMps = speedN > 1 ? Math.Sqrt(Math.Max(0, speedSqSum / speedN - mean * mean)) : 0,
            VisionCoverageFraction = movingS > 0 ? Math.Min(1, coveredS / movingS) : 0,
            TailgatingFraction = coveredS > 0 ? tailgatingS / coveredS : 0,
            ForwardCollisionRisksPerHour = Count(SafetyEventType.ForwardCollisionRisk) / rateH,
            MinTimeToCollisionS = minTtc,
            VulnerableRoadUserEventsPerHour = Count(SafetyEventType.VulnerableRoadUserInPath) / rateH,
            ContinuousDrivingHours = continuousS / 3600.0,
            NightFraction = movingS > 0 ? nightS / movingS : 0,
        };
    }

    /// <summary>
    /// 00:00–05:00 local mean solar time, estimated from longitude. Avoids a time-zone lookup and
    /// is what matters for circadian fatigue anyway (within ~30 min of civil time in most places).
    /// </summary>
    private static bool IsNight(TelemetryPoint p)
    {
        if (double.IsNaN(p.Longitude)) return false;
        var solar = p.Timestamp.UtcDateTime.TimeOfDay.TotalHours + p.Longitude / 15.0;
        solar = ((solar % 24) + 24) % 24;
        return solar < 5.0;
    }
}
