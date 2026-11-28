using System.Text.Json.Nodes;
using Terravision.Application.Calibration;
using Terravision.Application.Evidence;
using Xunit;
using static Terravision.Tests.TestData;

namespace Terravision.Tests;

public class EvidenceTests
{
    [Fact]
    public void ChainVerifiesAndCasesProgress()
    {
        var clock = new FixedClock(T0);
        var l = new EvidenceLedger(clock);
        l.Append(EvidenceKinds.PredictionIssued, "c1", "truck-201", "terravision", "Runaway risk on Straight Creek",
            new JsonObject { ["mechanism"] = "runaway", ["likelihood"] = 0.82, ["expectedCarrierExposureUsd"] = 300000 });
        clock.Now = T0.AddMinutes(1);
        l.Append(EvidenceKinds.Acknowledged, "c1", "truck-201", "maria", "maria acknowledged");
        var c = Assert.Single(l.Cases());
        Assert.Equal("acknowledged", c.Status);
        Assert.Equal("runaway", c.Mechanism);
        Assert.Equal(0.82, c.Likelihood!.Value, 3);
        l.Append(EvidenceKinds.Action, "c1", "truck-201", "maria", "slow down", new JsonObject { ["action"] = "slow_down" });
        Assert.Equal("actioned", l.Cases()[0].Status);
        l.Append(EvidenceKinds.Outcome, "c1", "truck-201", "maria", "none", new JsonObject { ["outcome"] = "none" });
        Assert.Equal("closed", l.Cases()[0].Status);
        var v = l.Verify();
        Assert.True(v.Ok);
        Assert.Equal(4L, v.Count);
        var packet = l.CasePacket("c1", T0.AddHours(1))!;
        Assert.Equal(4, packet["entries"]!.AsArray().Count);
        Assert.True(packet["chain"]!["verified"]!.GetValue<bool>());
    }

    [Fact]
    public void EditingTheFileAfterTheFactBreaksTheChain()
    {
        var path = Path.Combine(Path.GetTempPath(), $"tv-evidence-{Guid.NewGuid():N}.jsonl");
        try
        {
            var l = new EvidenceLedger(new FixedClock(T0), path);
            l.Append(EvidenceKinds.PredictionIssued, "c1", "truck-201", "terravision", "Runaway risk 82%", new JsonObject { ["likelihood"] = 0.82 });
            l.Append(EvidenceKinds.Acknowledged, "c1", "truck-201", "maria", "maria acknowledged");
            l.Append(EvidenceKinds.Action, "c1", "truck-201", "maria", "told the driver to hold 35 mph");
            Assert.True(new EvidenceLedger(new FixedClock(T0), path).Verify().Ok);  // reload: intact

            var lines = File.ReadAllLines(path);
            lines[0] = lines[0].Replace("0.82", "0.12");  // someone "softens" the original warning
            File.WriteAllLines(path, lines);
            var v = new EvidenceLedger(new FixedClock(T0), path).Verify();
            Assert.False(v.Ok);
            Assert.Equal(1L, v.BrokenAtSeq!.Value);

            File.WriteAllLines(path, lines.Where((_, i) => i != 1));  // or deletes the acknowledgement
            Assert.False(new EvidenceLedger(new FixedClock(T0), path).Verify().Ok);
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public void HashIgnoresPropertyOrder()
    {
        var a = new JsonObject { ["x"] = 1, ["y"] = new JsonObject { ["b"] = 2, ["a"] = 3 } };
        var b = new JsonObject { ["y"] = new JsonObject { ["a"] = 3, ["b"] = 2 }, ["x"] = 1 };
        Assert.Equal(EvidenceLedger.Canonical(a), EvidenceLedger.Canonical(b));
    }
}

public class CalibrationTests
{
    private static List<CalibrationObservation> Simulated(int n, Func<double, double> truth, string mech = "runaway", string? route = null,
                                                          int seed = 3)
    {
        var rng = new Random(seed);
        return Enumerable.Range(0, n).Select(_ =>
        {
            var raw = Math.Pow(rng.NextDouble(), 1.5);
            return new CalibrationObservation(mech, route, 0, raw, rng.NextDouble() < truth(raw), T0, "simulated");
        }).ToList();
    }

    [Fact]
    public void WithoutDataThePhysicsScorePassesThrough()
    {
        var c = new Calibrator();
        var v = c.Apply("runaway", "i70", 0.7);
        Assert.Equal("uncalibrated", v.Status);
        Assert.Equal(0.7, v.Calibrated, 6);
        c.Add(Simulated(20, p => p));
        Assert.Equal("uncalibrated", c.Apply("runaway", null, 0.7).Status);  // 20 observations isn't enough
    }

    [Fact]
    public void OverconfidentPhysicsIsPulledTowardObservedRates()
    {
        var c = new Calibrator();
        // The physics overstates risk: real near-miss-or-worse rate is 40% of the score.
        c.Add(Simulated(4000, p => 0.4 * p));
        var f = c.Fits()["runaway"];
        Assert.Equal("calibrated", f.Status);
        Assert.True(f.BrierCalibrated < f.BrierRaw, $"{f.BrierCalibrated} vs {f.BrierRaw}");
        var at08 = c.Apply("runaway", null, 0.8).Calibrated;
        Assert.InRange(at08, 0.22, 0.42);  // truth 0.32
        // A saturated physics score still maps to the observed ceiling, not to ~100%.
        Assert.InRange(c.Apply("runaway", null, 0.999).Calibrated, 0.28, 0.52);  // truth 0.40
        foreach (var bin in f.Bins.Where(b => b.Count > 200))
            Assert.True(Math.Abs(bin.MeanCalibrated - bin.ObservedRate) < 0.08, $"bin {bin.From}: {bin.MeanCalibrated} vs {bin.ObservedRate}");
    }

    [Fact]
    public void WellCalibratedPhysicsIsLeftAlone()
    {
        var c = new Calibrator();
        c.Add(Simulated(4000, p => p, "rollover"));
        var f = c.Fits()["rollover"];
        Assert.InRange(f.A, 0.8, 1.25);
        Assert.InRange(f.B, 0.7, 1.35);
        Assert.InRange(f.C, -0.35, 0.35);
        Assert.InRange(c.Apply("rollover", null, 0.5).Calibrated, 0.42, 0.58);
    }

    [Fact]
    public void RouteOffsetsCaptureCorridorSpecificRisk()
    {
        var c = new Calibrator();
        c.Add(Simulated(3000, p => p * 0.5, route: "i5-nb-grapevine", seed: 1));
        c.Add(Simulated(3000, p => Math.Min(1, p * 0.9), route: "i70-wb-eisenhower-vail", seed: 2));
        var grapevine = c.Apply("runaway", "i5-nb-grapevine", 0.6).Calibrated;
        var i70 = c.Apply("runaway", "i70-wb-eisenhower-vail", 0.6).Calibrated;
        Assert.True(i70 > grapevine + 0.1, $"{i70} vs {grapevine}");
    }

    [Fact]
    public void TrackerResolvesPassesIntoObservations()
    {
        var clock = new FixedClock(T0);
        var cal = new Calibrator();
        var t = new PredictionTracker(cal, clock);
        t.Expect("truck-201", "i70", 4, "runaway", 0.8, segmentEndStationM: 30_000, window: TimeSpan.FromHours(1));
        t.Expect("truck-201", "i70", 4, "rollover", 0.05, 30_000, TimeSpan.FromHours(1));
        t.Expect("truck-201", "i70", 5, "runaway", 0.6, 34_000, TimeSpan.FromHours(1));
        // Updated score before entering keeps the latest; after entering it's frozen.
        t.Expect("truck-201", "i70", 4, "runaway", 0.85, 30_000, TimeSpan.FromHours(1));
        t.Expect("truck-201", "i70", 4, "runaway", 0.10, 30_000, TimeSpan.FromHours(1), truckAlreadyOnSegment: true);
        Assert.Equal(1, t.RecordOutcome("truck-201", "runaway", "near_miss", segment: 4));  // e.g. runaway-ramp use
        Assert.Equal(2, t.Advance("truck-201", "i70", 30_500));                            // cleared segment 4
        var obs = cal.Observations();
        Assert.Contains(obs, o => o.Mechanism == "runaway" && o.Occurred && Math.Abs(o.Predicted - 0.85) < 1e-9 && o.OutcomeKind == "near_miss");
        Assert.Contains(obs, o => o.Mechanism == "rollover" && !o.Occurred && o.OutcomeKind == "none");
        clock.Now = T0.AddHours(2);
        Assert.Equal(1, t.ExpireStale());  // segment 5 never reached within the window
        Assert.Equal(0, t.OpenCount);
    }
}
