using System.Net;
using System.Text.Json.Nodes;
using Terravision.Application.Telematics;
using Terravision.Domain;
using Xunit;
using static Terravision.Tests.TestData;

namespace Terravision.Tests;

/// <summary>Serves canned responses by path prefix and records every request URI.</summary>
internal sealed class FakeHttp : HttpMessageHandler
{
    public List<Uri> Requests { get; } = new();
    public Func<HttpRequestMessage, HttpResponseMessage> Respond { get; set; } = _ => new HttpResponseMessage(HttpStatusCode.NotFound);

    protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken ct)
    {
        Requests.Add(request.RequestUri!);
        return Task.FromResult(Respond(request));
    }

    public static HttpResponseMessage Json(string body, HttpStatusCode code = HttpStatusCode.OK) =>
        new(code) { Content = new StringContent(body, System.Text.Encoding.UTF8, "application/json") };
}

public class TelematicsTests
{
    private const string StatsPage1 = """
        {
          "data": [
            { "id": "281474977075805", "name": "Truck 201",
              "gps": [ { "time": "2026-11-20T14:00:00Z", "latitude": 39.68, "longitude": -105.93, "headingDegrees": 265,
                         "speedMilesPerHour": 50, "isEcuSpeed": false } ],
              "ecuSpeedMph": [ { "time": "2026-11-20T14:00:01Z", "value": 52 } ] },
            { "id": "281474977075806", "name": "Truck 202",
              "gps": [ { "time": "2026-11-20T14:00:00Z", "latitude": 39.60, "longitude": -106.10, "speedMilesPerHour": 30 } ] }
          ],
          "pagination": { "endCursor": "cursor-1", "hasNextPage": true }
        }
        """;

    private const string StatsPage2 = """
        { "data": [ { "id": "281474977075805", "name": "Truck 201",
                      "gps": [ { "time": "2026-11-20T14:00:05Z", "latitude": 39.679, "longitude": -105.94, "speedMilesPerHour": 51 } ] } ],
          "pagination": { "endCursor": "cursor-2", "hasNextPage": false } }
        """;

    private const string Safety = """
        { "data": [
            { "id": "se-1", "asset": { "id": "281474977075805", "name": "Truck 201" }, "startMs": 1795442400000,
              "location": { "latitude": 39.67, "longitude": -105.95 }, "behaviorLabels": [ { "label": "Braking", "source": "automated" } ],
              "maxAccelerationGForce": 0.52, "inboxEventUrl": "https://cloud.samsara.com/x" },
            { "id": "se-2", "asset": { "id": "281474977075806" }, "createdAtTime": "2026-11-20T14:01:00Z",
              "behaviorLabels": [ { "label": "Crash", "source": "automated" } ] },
            { "id": "se-3", "asset": { "id": "281474977075806" }, "createdAtTime": "2026-11-20T14:02:00Z",
              "behaviorLabels": [ { "label": "ForwardCollisionWarning", "source": "automated" } ] }
          ],
          "pagination": { "endCursor": "s-1", "hasNextPage": false } }
        """;

    [Fact]
    public void StatsFeedMapsToSiUnitsPrefersEcuSpeedAndNormalisesNames()
    {
        var (pts, cursor, more) = SamsaraMapper.MapStatsFeed(JsonNode.Parse(StatsPage1), new VehicleIdMap());
        Assert.Equal(2, pts.Count);
        Assert.Equal("cursor-1", cursor);
        Assert.True(more);
        var a = pts.Single(p => p.VehicleId == "truck-201");
        Assert.Equal(52 * 0.44704, a.SpeedMps, 6);  // ECU reading 1 s away wins over GPS 50 mph
        Assert.Equal(265.0, a.HeadingDeg!.Value, 3);
        Assert.Equal(30 * 0.44704, pts.Single(p => p.VehicleId == "truck-202").SpeedMps, 6);
    }

    [Fact]
    public void ExplicitVehicleMapWinsOverNames()
    {
        var map = new VehicleIdMap([new("samsara:281474977075805", "unit-77")]);
        var (pts, _, _) = SamsaraMapper.MapStatsFeed(JsonNode.Parse(StatsPage1), map);
        Assert.Contains(pts, p => p.VehicleId == "unit-77");
        Assert.Equal("truck-201", VehicleIdMap.Normalise("  Truck 201 "));
        Assert.Equal("truck-201", VehicleIdMap.Normalise("TRUCK_201"));
    }

    [Fact]
    public void SafetyStreamMapsLabelsAndCollisions()
    {
        var (events, cursor, _) = SamsaraMapper.MapSafetyStream(JsonNode.Parse(Safety), new VehicleIdMap());
        Assert.Equal("s-1", cursor);
        Assert.Equal(3, events.Count);
        Assert.Equal(SafetyEventType.HarshBrake, events[0].MappedType);
        Assert.False(events[0].IsCollision);
        Assert.Equal(0.52, events[0].MaxAccelerationG!.Value, 3);
        Assert.True(events[1].IsCollision);
        Assert.Null(events[1].MappedType);
        Assert.Equal(SafetyEventType.ForwardCollisionRisk, events[2].MappedType);
        Assert.False(events[2].IsCollision);  // a warning is a near miss, not a crash
    }

    [Fact]
    public async Task SourceFollowsCursorAcrossPagesAndPolls()
    {
        var http = new FakeHttp();
        http.Respond = r => r.RequestUri!.AbsolutePath switch
        {
            "/fleet/vehicles/stats/feed" when !r.RequestUri.Query.Contains("after=") => FakeHttp.Json(StatsPage1),
            "/fleet/vehicles/stats/feed" when r.RequestUri.Query.Contains("after=cursor-1") => FakeHttp.Json(StatsPage2),
            "/fleet/vehicles/stats/feed" => FakeHttp.Json("""{"data":[],"pagination":{"endCursor":"cursor-2","hasNextPage":false}}"""),
            "/safety-events/stream" => FakeHttp.Json(Safety),
            _ => new HttpResponseMessage(HttpStatusCode.NotFound),
        };
        var src = new SamsaraSource(new HttpClient(http), new SamsaraOptions { ApiToken = "t", BaseUrl = "https://mock.local" },
            new VehicleIdMap(), new FixedClock(T0));
        var b1 = await src.PollAsync(default);
        Assert.Equal(3, b1.Points.Count);
        Assert.Equal(3, b1.SafetyEvents.Count);
        var b2 = await src.PollAsync(default);
        Assert.Empty(b2.Points);
        Assert.Empty(b2.SafetyEvents);  // safety stream is on a slower interval
        Assert.True(http.Requests.Last(u => u.AbsolutePath.EndsWith("feed")).Query.Contains("after=cursor-2"));
        Assert.True(http.Requests.All(u => !u.AbsolutePath.EndsWith("feed") || u.Query.Contains("types=gps,ecuSpeedMph,engineStates")));
    }

    [Fact]
    public async Task RateLimitAndMissingSafetyScopeAreHandled()
    {
        var http = new FakeHttp { Respond = _ => new HttpResponseMessage((HttpStatusCode)429) };
        var src = new SamsaraSource(new HttpClient(http), new SamsaraOptions { ApiToken = "t", BaseUrl = "https://mock.local" },
            new VehicleIdMap(), new FixedClock(T0));
        var threw = false;
        try
        {
            await src.PollAsync(default);
        }
        catch (TelematicsRateLimitedException)
        {
            threw = true;
        }
        Assert.True(threw);

        // Token without "Read Safety Events": positions still flow.
        http.Respond = r => r.RequestUri!.AbsolutePath == "/safety-events/stream"
            ? new HttpResponseMessage(HttpStatusCode.Forbidden)
            : FakeHttp.Json(StatsPage2);
        var b = await src.PollAsync(default);
        Assert.Single(b.Points);
        Assert.Empty(b.SafetyEvents);
    }

    [Fact]
    public async Task MotiveMapsLocationsAndSkipsStaleFixes()
    {
        const string page = """
            { "vehicles": [
                { "vehicle": { "id": 1001, "number": "Truck 203",
                               "current_location": { "lat": 34.88, "lon": -118.90, "bearing": 350, "speed": 55, "located_at": "2026-11-20T14:00:00Z" } } },
                { "vehicle": { "id": 1002, "number": "Truck 204", "current_location": null } } ],
              "pagination": { "per_page": 100, "page_no": 1, "total": 2 } }
            """;
        var http = new FakeHttp { Respond = _ => FakeHttp.Json(page) };
        var src = new MotiveSource(new HttpClient(http), new MotiveOptions { ApiKey = "k", BaseUrl = "https://mock.local" }, new VehicleIdMap());
        var b1 = await src.PollAsync(default);
        var p = Assert.Single(b1.Points);
        Assert.Equal("truck-203", p.VehicleId);
        Assert.Equal(55 * 0.44704, p.SpeedMps, 6);
        Assert.Empty((await src.PollAsync(default)).Points);  // same located_at: nothing new
    }

    [Fact]
    public void StatusBoardReportsLagAndFailures()
    {
        var clock = new FixedClock(T0.AddSeconds(30));
        var board = new TelematicsStatusBoard(clock);
        board.Register("samsara", "samsara");
        board.Success("samsara", new TelematicsBatch([new TelemetryPoint("truck-201", T0, 39.6, -106, 20)], []));
        board.Failure("samsara", "timeout");
        var s = Assert.Single(board.Snapshot());
        Assert.Equal(1L, s.PointsIngested);
        Assert.Equal(30.0, s.DataLagSeconds!.Value, 3);
        Assert.Equal("timeout", s.LastError);
        Assert.Equal(1, s.ConsecutiveFailures);
    }
}
