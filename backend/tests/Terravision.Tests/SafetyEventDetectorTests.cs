using Terravision.Application;
using Terravision.Application.Detection;
using Terravision.Domain;
using Xunit;
using static Terravision.Tests.TestData;

namespace Terravision.Tests;

public class SafetyEventDetectorTests
{
    private readonly SafetyEventDetector _detector = new(new DetectionOptions());

    private List<SafetyEvent> Run(IEnumerable<TelemetryPoint> pts, DetectorState? s = null)
    {
        s ??= new DetectorState();
        return pts.SelectMany(p => _detector.Process(p, s)).ToList();
    }

    [Fact]
    public void HarshBrakeIsDerivedFromSpeedWhenNoAccelerometer()
    {
        var pts = Cruise("t1", T0, 5, 25);
        pts.Add(pts[^1] with { Timestamp = T0.AddSeconds(5), SpeedMps = 21 });   // −4 m/s² ≈ 0.41 g
        var events = Run(pts);
        var e = Assert.Single(events);
        Assert.Equal(SafetyEventType.HarshBrake, e.Type);
        Assert.Equal(-4.0, e.Magnitude, 6);
        Assert.InRange(e.Severity, 0.5, 1.0);
    }

    [Fact]
    public void AccelerometerTakesPrecedenceAndCooldownSuppressesRepeats()
    {
        var s = new DetectorState();
        var p = new TelemetryPoint("t1", T0, Lat, Lon, 20, AccelLongitudinalMps2: -3.5);
        Assert.Single(Run(new[] { p }, s));
        Assert.Empty(Run(new[] { p with { Timestamp = T0.AddSeconds(4) } }, s));
        Assert.Single(Run(new[] { p with { Timestamp = T0.AddSeconds(15) } }, s));
    }

    [Fact]
    public void GentleDecelerationIsNotAnEvent()
    {
        var pts = Cruise("t1", T0, 3, 25);
        pts.Add(pts[^1] with { Timestamp = T0.AddSeconds(3), SpeedMps = 23.5 });  // −1.5 m/s²
        Assert.Empty(Run(pts));
    }

    [Fact]
    public void HarshCorneringIsDerivedFromHeadingRate()
    {
        // 15 m/s turning 12°/s → a_lat = v·ω ≈ 3.14 m/s² (0.32 g)
        var pts = Enumerable.Range(0, 4)
            .Select(i => new TelemetryPoint("t1", T0.AddSeconds(i), Lat, Lon, 15, HeadingDeg: 350 + 12 * i))
            .ToList();   // crosses 360° to check wrap-around
        var e = Assert.Single(Run(pts));
        Assert.Equal(SafetyEventType.HarshCornering, e.Type);
    }

    [Fact]
    public void SpeedingFiresOnceAfterSustainedDuration()
    {
        var events = Run(Cruise("t1", T0, 90, Limit65 + 5));   // ~11 mph over for 90 s
        var e = Assert.Single(events);
        Assert.Equal(SafetyEventType.Speeding, e.Type);
        Assert.Equal(T0.AddSeconds(30), e.Timestamp);
    }

    [Fact]
    public void ShortSpeedingBurstIsIgnored()
    {
        var pts = Cruise("t1", T0, 20, Limit65 + 5).Concat(Cruise("t1", T0.AddSeconds(20), 60, Limit65)).ToList();
        // (the abrupt 5 m/s drop in this synthetic data is itself a harsh brake, correctly)
        Assert.DoesNotContain(Run(pts), e => e.Type == SafetyEventType.Speeding);
    }

    [Fact]
    public void TailgatingRequiresSustainedShortHeadwayAtSpeed()
    {
        var s = new DetectorState();
        var events = Enumerable.Range(0, 10)
            .SelectMany(i => _detector.Process(Frame("t1", T0.AddSeconds(i), 27, headway: 0.6), s))
            .ToList();
        var e = Assert.Single(events);
        Assert.Equal(SafetyEventType.Tailgating, e.Type);
        Assert.Equal(EventSource.Vision, e.Source);
        Assert.Equal(0.6, e.Magnitude, 6);

        // Same headway in slow traffic is not tailgating.
        var slow = new DetectorState();
        Assert.Empty(Enumerable.Range(0, 10)
            .SelectMany(i => _detector.Process(Frame("t2", T0.AddSeconds(i), 8, headway: 0.6), slow)));
    }

    [Fact]
    public void ForwardCollisionRiskFiresBelowTtcThreshold()
    {
        var s = new DetectorState();
        Assert.Empty(_detector.Process(Frame("t1", T0, 25, headway: 2.0, ttc: 4.0), s));
        var e = Assert.Single(_detector.Process(Frame("t1", T0.AddSeconds(1), 25, headway: 1.5, ttc: 1.2), s));
        Assert.Equal(SafetyEventType.ForwardCollisionRisk, e.Type);
        Assert.True(e.Severity > 0.7);
    }
}
