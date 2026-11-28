using Terravision.Application;
using Terravision.Application.Features;
using Terravision.Application.Models;
using Terravision.Domain;
using Xunit;
using static Terravision.Tests.TestData;

namespace Terravision.Tests;

public class FeatureBuilderTests
{
    private readonly FeatureBuilder _fb = new(new DetectionOptions(), new RiskOptions { WindowHours = 12 });

    [Fact]
    public void ExposureIsIntegratedFromSpeed()
    {
        var pts = Cruise("t1", T0, 3601, 25);   // one hour at 25 m/s = 90 km
        var f = _fb.Build("t1", pts[^1].Timestamp, pts, [], []);
        Assert.Equal(90.0, f.DistanceKm, 3);
        Assert.Equal(1.0, f.MovingHours, 3);
        Assert.Equal(0.0, f.SpeedingFraction, 6);
        Assert.False(f.InsufficientExposure);
    }

    [Fact]
    public void SpeedingFractionCountsOnlyTimeOverTolerance()
    {
        var pts = Cruise("t1", T0, 1800, Limit65 + 4)                       // 30 min ~9 mph over
            .Concat(Cruise("t1", T0.AddSeconds(1800), 1801, Limit65)).ToList(); // 30 min at limit
        var f = _fb.Build("t1", pts[^1].Timestamp, pts, [], []);
        Assert.InRange(f.SpeedingFraction, 0.49, 0.51);
    }

    [Fact]
    public void ThirtyMinuteBreakResetsContinuousDriving()
    {
        var pts = Cruise("t1", T0, 3 * 3600, 25)
            .Concat(Cruise("t1", T0.AddHours(3), 31 * 60, 0))                  // 31 min parked
            .Concat(Cruise("t1", T0.AddHours(3).AddMinutes(31), 3600, 25)).ToList();
        var f = _fb.Build("t1", pts[^1].Timestamp, pts, [], []);
        Assert.InRange(f.ContinuousDrivingHours, 0.99, 1.01);
        Assert.InRange(f.MovingHours, 3.99, 4.01);
    }

    [Fact]
    public void LongDataGapDoesNotCountAsDriving()
    {
        var pts = Cruise("t1", T0, 600, 25).Concat(Cruise("t1", T0.AddHours(2), 600, 25)).ToList();
        var f = _fb.Build("t1", pts[^1].Timestamp, pts, [], []);
        Assert.InRange(f.MovingHours, 0.33, 0.34);
        Assert.InRange(f.ContinuousDrivingHours, 0.16, 0.17);   // the 2 h gap counts as a break
    }

    [Fact]
    public void TailgatingFractionIsShareOfVisionCoveredTime()
    {
        var pts = Cruise("t1", T0, 601, 27);
        var vision = Enumerable.Range(0, 600)
            .Select(i => Frame("t1", T0.AddSeconds(i), 27, headway: i < 150 ? 0.7 : 2.5))
            .ToList();
        var f = _fb.Build("t1", pts[^1].Timestamp, pts, vision, []);
        Assert.InRange(f.TailgatingFraction, 0.24, 0.26);
        Assert.InRange(f.VisionCoverageFraction, 0.99, 1.0);
    }

    [Fact]
    public void NightIsDetectedFromLocalSolarTime()
    {
        // 09:00 UTC at −105° ≈ 02:00 local solar time.
        var night = new DateTimeOffset(2026, 11, 20, 9, 0, 0, TimeSpan.Zero);
        var pts = Cruise("t1", night, 1801, 25);
        var f = _fb.Build("t1", pts[^1].Timestamp, pts, [], []);
        Assert.InRange(f.NightFraction, 0.99, 1.0);
    }
}

public class LogisticRiskModelTests
{
    private readonly LogisticRiskModel _model = new();

    private static RiskFeatures Clean() => new() { VehicleId = "t", AsOf = T0, MovingHours = 2, DistanceKm = 180 };

    [Fact]
    public void CleanWindowScoresAtBaselineWithNoDrivers()
    {
        var o = _model.Predict(Clean());
        Assert.Equal(_model.BaselineLogOdds, o.LogOdds, 9);
        Assert.Empty(o.Drivers);
    }

    [Fact]
    public void EachRiskyBehaviourIncreasesRisk()
    {
        var baseline = _model.Predict(Clean()).Probability;
        var variants = new RiskFeatures[]
        {
            Clean() with { HarshBrakesPer100Km = 3 },
            Clean() with { HarshAccelsPer100Km = 3 },
            Clean() with { HarshCornersPer100Km = 3 },
            Clean() with { SpeedingFraction = 0.2 },
            Clean() with { TailgatingFraction = 0.2 },
            Clean() with { ForwardCollisionRisksPerHour = 1 },
            Clean() with { MinTimeToCollisionS = 1.0 },
            Clean() with { VulnerableRoadUserEventsPerHour = 1 },
            Clean() with { ContinuousDrivingHours = 10 },
            Clean() with { NightFraction = 0.5 },
        };
        foreach (var v in variants)
            Assert.True(_model.Predict(v).Probability > baseline, $"expected higher risk for {v}");
    }

    [Fact]
    public void DriversAreRankedByContribution()
    {
        var o = _model.Predict(Clean() with { TailgatingFraction = 0.5, HarshBrakesPer100Km = 0.5 });
        Assert.Equal("tailgating_fraction", o.Drivers[0].Feature);
        Assert.True(o.Drivers[0].Contribution >= o.Drivers[1].Contribution);
    }

    [Fact]
    public void ShortShiftsAreNotPenalised()
    {
        var o = _model.Predict(Clean() with { ContinuousDrivingHours = 6 });
        Assert.DoesNotContain(o.Drivers, d => d.Feature == "continuous_driving_hours");
    }
}
