using Terravision.Domain;
using Xunit;
using static Terravision.Tests.TestData;

namespace Terravision.Tests;

public class RiskServiceTests
{
    /// <summary>Two hours of driving with a harsh brake every ~5 km and frequent tailgating.</summary>
    private static (List<TelemetryPoint> Points, List<VisionObservation> Vision) RiskyShift(string id)
    {
        var pts = new List<TelemetryPoint>();
        var vision = new List<VisionObservation>();
        for (var i = 0; i < 2 * 3600; i++)
        {
            var t = T0.AddSeconds(i);
            var speed = i % 200 == 199 ? 22.0 : Limit65 + 3;       // −7 m/s² brake every 200 s, ~7 mph over
            pts.Add(new TelemetryPoint(id, t, Lat, Lon, speed, 90, PostedSpeedLimitMps: Limit65));
            var tailgating = i % 600 < 240;
            vision.Add(Frame(id, t, speed, headway: tailgating ? 0.6 : 2.4, ttc: i % 900 == 0 ? 1.4 : null));
        }
        return (pts, vision);
    }

    [Fact]
    public async Task RiskyDriverScoresHigherAndRaisesOneAlert()
    {
        var (svc, alerts, _) = Service();
        svc.IngestTelemetry(Cruise("clean", T0, 2 * 3600, 27));

        var (pts, vision) = RiskyShift("risky");
        svc.IngestTelemetry(pts);
        foreach (var v in vision) svc.IngestVision(v);

        var clean = await svc.AssessAsync("clean");
        var risky = await svc.AssessAsync("risky");
        Assert.NotNull(clean);
        Assert.NotNull(risky);
        Assert.Equal(RiskBand.Low, clean!.Band);
        Assert.Equal(0, clean.Score);
        Assert.True(risky!.Score > 50, $"risky score was {risky.Score}");
        Assert.True(risky.Band >= RiskBand.High);
        Assert.Contains(risky.Drivers, d => d.Feature == "tailgating_fraction");
        Assert.Contains(risky.Drivers, d => d.Feature == "harsh_brakes_per_100km");

        var alert = Assert.Single(alerts.Alerts);
        Assert.Equal("risky", alert.VehicleId);

        await svc.AssessAsync("risky");                 // unchanged band → no duplicate alert
        Assert.Single(alerts.Alerts);

        var fleet = await svc.AssessFleetAsync(10);
        Assert.Equal("risky", fleet[0].VehicleId);
    }

    [Fact]
    public void LateDuplicateAndInvalidPointsAreRejected()
    {
        var (svc, _, _) = Service();
        var pts = Cruise("t1", T0, 10, 25);
        Assert.Equal(10, svc.IngestTelemetry(pts).Accepted);

        var r = svc.IngestTelemetry(new[]
        {
            pts[3],                                                        // duplicate / late
            pts[^1] with { Timestamp = T0.AddSeconds(20), SpeedMps = 500 }, // sensor fault
            pts[^1] with { Timestamp = T0.AddSeconds(21) },                 // good
        });
        Assert.Equal(1, r.Accepted);
        Assert.Equal(2, r.Rejected);
    }

    [Fact]
    public async Task UnknownVehicleReturnsNullAndTinyWindowIsFlagged()
    {
        var (svc, alerts, _) = Service();
        Assert.Null(await svc.AssessAsync("nope"));

        svc.IngestTelemetry(Cruise("t1", T0, 30, 25));
        var a = await svc.AssessAsync("t1");
        Assert.True(a!.InsufficientData);
        Assert.Empty(alerts.Alerts);
    }

    [Fact]
    public void RetentionIsRelativeToNewestDataNotWallClock()
    {
        var (svc, _, clock) = Service();
        clock.Now = T0.AddYears(1);                       // replaying year-old data must not be pruned
        svc.IngestTelemetry(new[] { new TelemetryPoint("t1", T0, Lat, Lon, 20, AccelLongitudinalMps2: -5) });
        svc.IngestTelemetry(Cruise("t1", T0.AddSeconds(1), 60, 20));
        Assert.Single(svc.Events("t1"));

        svc.IngestTelemetry(Cruise("t1", T0.AddHours(25), 2, 20));   // now the brake is > 24 h older than newest data
        Assert.Empty(svc.Events("t1"));
    }
}
