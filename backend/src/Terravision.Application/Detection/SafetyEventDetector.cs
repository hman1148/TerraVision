using Terravision.Domain;

namespace Terravision.Application.Detection;

/// <summary>Per-vehicle state carried between samples. Not thread-safe; owned by VehicleState.</summary>
public sealed class DetectorState
{
    internal TelemetryPoint? LastPoint;
    internal DateTimeOffset? SpeedingSince;
    internal bool SpeedingEmitted;
    internal double SpeedingPeakExcess;
    internal DateTimeOffset? TailgatingSince;
    internal bool TailgatingEmitted;
    internal double TailgatingMinHeadway = double.MaxValue;
    internal readonly Dictionary<SafetyEventType, DateTimeOffset> LastEmitted = new();
}

/// <summary>
/// Turns ordered telematics samples and vision observations into discrete safety events.
/// Uses device-reported acceleration when present and falls back to differentiating speed
/// (longitudinal) and heading × speed (lateral) on short sample gaps.
/// </summary>
public sealed class SafetyEventDetector(DetectionOptions options)
{
    private readonly DetectionOptions _o = options;

    public IEnumerable<SafetyEvent> Process(TelemetryPoint p, DetectorState s)
    {
        var events = new List<SafetyEvent>();
        var prev = s.LastPoint;
        var dt = prev is null ? 0 : (p.Timestamp - prev.Timestamp).TotalSeconds;
        var shortGap = prev is not null && dt > 0 && dt <= _o.MaxDerivedAccelGapS;

        var aLong = p.AccelLongitudinalMps2 ?? (shortGap ? (p.SpeedMps - prev!.SpeedMps) / dt : (double?)null);
        double? aLat = p.AccelLateralMps2;
        if (aLat is null && shortGap && p.HeadingDeg is { } h1 && prev!.HeadingDeg is { } h0)
        {
            var dPsi = NormalizeDeg(h1 - h0) * Math.PI / 180.0;
            aLat = 0.5 * (p.SpeedMps + prev.SpeedMps) * dPsi / dt;
        }

        if (aLong is { } al)
        {
            if (al <= -_o.HarshBrakeMps2)
                Emit(events, s, p, SafetyEventType.HarshBrake, Severity(-al, _o.HarshBrakeMps2), al);
            else if (al >= _o.HarshAccelerationMps2)
                Emit(events, s, p, SafetyEventType.HarshAcceleration, Severity(al, _o.HarshAccelerationMps2), al);
        }
        if (aLat is { } at && Math.Abs(at) >= _o.HarshCorneringMps2 && p.SpeedMps >= _o.MovingSpeedMps)
            Emit(events, s, p, SafetyEventType.HarshCornering, Severity(Math.Abs(at), _o.HarshCorneringMps2), at);

        DetectSpeeding(p, s, events);
        s.LastPoint = p;
        return events;
    }

    public IEnumerable<SafetyEvent> Process(VisionObservation v, DetectorState s)
    {
        var events = new List<SafetyEvent>();
        var tsPoint = new TelemetryPoint(v.VehicleId, v.Timestamp, double.NaN, double.NaN, v.VehicleSpeedMps);

        if (v.TimeToCollisionS is > 0 and var ttc && ttc < _o.ForwardCollisionTtcS)
            Emit(events, s, tsPoint, SafetyEventType.ForwardCollisionRisk,
                 Math.Clamp(1 - ttc / _o.ForwardCollisionTtcS * 0.5, 0.5, 1), ttc, location: false);

        if (v.VulnerableRoadUserInPath && v.VehicleSpeedMps >= _o.MovingSpeedMps)
            Emit(events, s, tsPoint, SafetyEventType.VulnerableRoadUserInPath,
                 Math.Clamp(v.VehicleSpeedMps / 20.0, 0.5, 1), v.VehicleSpeedMps, location: false);

        // Tailgating: sustained short headway at speed. Emitted once per episode.
        var close = v.HeadwayS is > 0 and var hw && hw < _o.TailgatingHeadwayS
                    && v.VehicleSpeedMps >= _o.TailgatingMinSpeedMps;
        if (close)
        {
            s.TailgatingSince ??= v.Timestamp;
            s.TailgatingMinHeadway = Math.Min(s.TailgatingMinHeadway, v.HeadwayS!.Value);
            if (!s.TailgatingEmitted && (v.Timestamp - s.TailgatingSince.Value).TotalSeconds >= _o.TailgatingMinDurationS)
            {
                Emit(events, s, tsPoint, SafetyEventType.Tailgating,
                     Severity(_o.TailgatingHeadwayS / Math.Max(s.TailgatingMinHeadway, 0.1), 1.0),
                     s.TailgatingMinHeadway, location: false, bypassCooldown: true);
                s.TailgatingEmitted = true;
            }
        }
        else
        {
            s.TailgatingSince = null;
            s.TailgatingEmitted = false;
            s.TailgatingMinHeadway = double.MaxValue;
        }
        return events;
    }

    private void DetectSpeeding(TelemetryPoint p, DetectorState s, List<SafetyEvent> events)
    {
        var over = p.PostedSpeedLimitMps is { } limit && p.SpeedMps > limit + _o.SpeedingToleranceMps;
        if (!over)
        {
            s.SpeedingSince = null;
            s.SpeedingEmitted = false;
            s.SpeedingPeakExcess = 0;
            return;
        }
        var excess = p.SpeedMps - p.PostedSpeedLimitMps!.Value;
        s.SpeedingSince ??= p.Timestamp;
        s.SpeedingPeakExcess = Math.Max(s.SpeedingPeakExcess, excess);
        if (!s.SpeedingEmitted && (p.Timestamp - s.SpeedingSince.Value).TotalSeconds >= _o.SpeedingMinDurationS)
        {
            // 5 mph over → 0.5, 15+ mph over → 1.0
            var sev = Math.Clamp(0.5 + (s.SpeedingPeakExcess - _o.SpeedingToleranceMps) / (4 * _o.SpeedingToleranceMps), 0.5, 1);
            Emit(events, s, p, SafetyEventType.Speeding, sev, s.SpeedingPeakExcess, bypassCooldown: true);
            s.SpeedingEmitted = true;
        }
    }

    private void Emit(List<SafetyEvent> events, DetectorState s, TelemetryPoint p, SafetyEventType type,
                      double severity, double magnitude, bool location = true, bool bypassCooldown = false)
    {
        if (!bypassCooldown && s.LastEmitted.TryGetValue(type, out var last)
            && (p.Timestamp - last).TotalSeconds < _o.EventCooldownS)
            return;
        s.LastEmitted[type] = p.Timestamp;
        var source = type is SafetyEventType.Tailgating or SafetyEventType.ForwardCollisionRisk
                         or SafetyEventType.VulnerableRoadUserInPath
            ? EventSource.Vision
            : EventSource.Telematics;
        events.Add(new SafetyEvent(p.VehicleId, type, source, p.Timestamp, severity, magnitude,
            location ? p.Latitude : null, location ? p.Longitude : null));
    }

    /// <summary>0.5 at the threshold, rising linearly to 1.0 at twice the threshold.</summary>
    private static double Severity(double value, double threshold) =>
        Math.Clamp(0.5 * value / threshold, 0.5, 1.0);

    private static double NormalizeDeg(double d)
    {
        d %= 360;
        if (d > 180) d -= 360;
        if (d < -180) d += 360;
        return d;
    }
}
