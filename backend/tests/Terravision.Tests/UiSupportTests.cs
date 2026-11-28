using Terravision.Application;
using Terravision.Domain;
using Xunit;
using static Terravision.Tests.TestData;

namespace Terravision.Tests;

public class UiSupportTests
{
    [Fact]
    public void HistoryRisesWhenRiskyDrivingStarts()
    {
        var (svc, _, _) = Service();
        // 2 h clean, then 2 h with a harsh brake every 100 s.
        svc.IngestTelemetry(Cruise("t1", T0, 2 * 3600, 25));
        var risky = new List<TelemetryPoint>();
        for (var i = 0; i < 2 * 3600; i++)
            risky.Add(new TelemetryPoint("t1", T0.AddHours(2).AddSeconds(i), Lat, Lon, i % 100 == 99 ? 19 : 25));
        svc.IngestTelemetry(risky);

        var h = svc.History("t1", hours: 12, stepMinutes: 30);
        Assert.Equal(8, h.Count);                                 // 4 h of data in 30-min steps
        Assert.Equal(0, h[3].Score);                              // t = 2 h: still clean
        Assert.True(h[^1].Score > h[4].Score, "score should keep rising as harsh brakes accumulate");
        Assert.True(h.Zip(h.Skip(1)).All(p => p.First.At < p.Second.At));
    }

    [Fact]
    public void TrackIsDownsampledAndEndsAtLatestPoint()
    {
        var (svc, _, _) = Service();
        svc.IngestTelemetry(Cruise("t1", T0, 601, 25));
        var track = svc.Track("t1", stepSeconds: 60);
        Assert.Equal(11, track.Count);
        Assert.Equal(T0.AddSeconds(600), track[^1].At);
        Assert.Equal(T0.AddSeconds(600), svc.LastPosition("t1")!.At);
        Assert.Empty(svc.Track("unknown"));
    }

    [Fact]
    public void FleetEventsSpanVehiclesNewestFirst()
    {
        var (svc, _, _) = Service();
        svc.IngestTelemetry(new[] { new TelemetryPoint("a", T0, Lat, Lon, 20, AccelLongitudinalMps2: -5) });
        svc.IngestTelemetry(new[] { new TelemetryPoint("b", T0.AddSeconds(5), Lat, Lon, 20, AccelLongitudinalMps2: -5) });
        var events = svc.FleetEvents(null, 10);
        Assert.Equal(2, events.Count);
        Assert.Equal("b", events[0].VehicleId);
        Assert.Single(svc.FleetEvents(T0.AddSeconds(1), 10));
    }

    [Fact]
    public void AlertBookAcknowledgesOnceAndCountsOpen()
    {
        var book = new InMemoryAlertBook(capacity: 3);
        RiskAlert Alert(string id, string v) => new(id, v, T0, RiskBand.Low, RiskBand.High, 60, []);
        book.Add(Alert("1", "t1"));
        book.Add(Alert("2", "t1"));
        Assert.Equal(2, book.OpenCount("t1"));

        var ack = book.Acknowledge("1", "dispatcher", "called driver", T0.AddMinutes(5));
        Assert.Equal(AlertStatus.Acknowledged, ack!.Status);
        Assert.Equal("dispatcher", ack.AcknowledgedBy);
        Assert.Equal(1, book.OpenCount("t1"));
        Assert.Equal("dispatcher", book.Acknowledge("1", "someone-else", null, T0.AddMinutes(9))!.AcknowledgedBy);
        Assert.Null(book.Acknowledge("missing", "x", null, T0));

        book.Add(Alert("3", "t2"));
        book.Add(Alert("4", "t2"));                               // capacity 3: oldest ("1") drops
        Assert.Equal(3, book.List().Count);
        Assert.Equal("4", book.List()[0].Alert.Id);
        Assert.Single(book.List(AlertStatus.Open, "t1"));
    }
}
