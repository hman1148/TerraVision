using Terravision.Application;
using Xunit;
using static Terravision.Tests.TestData;

namespace Terravision.Tests;

public class NotificationTests
{
    private static (NotificationIngestor Ingestor, InMemoryNotificationBook Book, FixedClock Clock) Setup()
    {
        var book = new InMemoryNotificationBook(capacity: 3);
        var clock = new FixedClock(T0);
        return (new NotificationIngestor(book, clock), book, clock);
    }

    private static string Message(string id, string title = "Road closed", string severity = "critical",
                                  string type = "dispatch.notification", int version = 1, string extra = "") => $$"""
        {
          "event_id": "{{id}}",
          "event_type": "{{type}}",
          "schema_version": {{version}},
          "produced_at": "2026-11-20T13:55:00Z",
          "producer": "weather-agent",
          "payload": {
            "title": "{{title}}",
            "body": "I-80 westbound closed at Parleys Summit after a jackknife.",
            "severity": "{{severity}}",
            "category": "road_closure",
            "vehicle_id": "truck-101",
            "latitude": 40.76,
            "longitude": -111.62{{extra}}
          }
        }
        """;

    [Fact]
    public void ValidEnvelopeIsAcceptedWithAllFields()
    {
        var (ing, book, _) = Setup();
        var r = ing.Ingest(Message("e1"));
        Assert.Equal(NotificationIngestStatus.Accepted, r.Status);
        var n = r.Notification!;
        Assert.Equal("e1", n.Id);
        Assert.Equal(NotificationSeverity.Critical, n.Severity);
        Assert.Equal("truck-101", n.VehicleId);
        Assert.Equal("weather-agent", n.Producer);
        Assert.False(n.Read);
        Assert.Equal(1, book.UnreadCount());
    }

    [Fact]
    public void RedeliveredMessageIsIdempotent()
    {
        var (ing, book, _) = Setup();
        ing.Ingest(Message("e1"));
        Assert.Equal(NotificationIngestStatus.Duplicate, ing.Ingest(Message("e1")).Status);
        Assert.Single(book.List());
    }

    [Fact]
    public void BadMessagesAreRejectedWithAReason()
    {
        var (ing, book, _) = Setup();
        Assert.Equal(NotificationIngestStatus.Invalid, ing.Ingest("{not json").Status);
        Assert.Equal(NotificationIngestStatus.Invalid, ing.Ingest(Message("e2", type: "telemetry.raw")).Status);
        Assert.Equal(NotificationIngestStatus.Invalid, ing.Ingest(Message("e3", version: 2)).Status);
        Assert.Equal(NotificationIngestStatus.Invalid, ing.Ingest(Message("e4", title: " ")).Status);
        Assert.Equal(NotificationIngestStatus.Invalid, ing.Ingest(Message("e5", severity: "apocalyptic")).Status);
        var js = ing.Ingest(Message("e6", extra: ",\n\"link\": \"javascript:alert(1)\""));
        Assert.Equal(NotificationIngestStatus.Invalid, js.Status);
        Assert.Contains(new[] { js.Error! }, e => e.Contains("link"));
        Assert.Empty(book.List());
    }

    [Fact]
    public void ExpiredNotificationsAreDropped()
    {
        var (ing, book, _) = Setup();
        var r = ing.Ingest(Message("e1", extra: ",\n\"expires_at\": \"2026-11-20T13:59:00Z\""));   // clock is 14:00
        Assert.Equal(NotificationIngestStatus.Expired, r.Status);
        Assert.Empty(book.List());
    }

    [Fact]
    public void InboxIsNewestFirstBoundedAndTracksReads()
    {
        var book = new InMemoryNotificationBook(capacity: 3);
        DispatchNotification N(string id, int minute) => new(id, id, null, NotificationSeverity.Info, null, null, null, null,
            null, T0.AddMinutes(minute), T0, "test", false);
        book.TryAdd(N("a", 1));
        book.TryAdd(N("c", 3));
        book.TryAdd(N("b", 2));                       // late arrival slots between c and a
        Assert.Equal("c,b,a", string.Join(",", book.List().Select(n => n.Id)));

        book.TryAdd(N("d", 4));                       // capacity 3: oldest (a) evicted
        Assert.Equal("d", book.List()[0].Id);
        Assert.Equal(3, book.List().Count);
        Assert.False(book.TryAdd(N("a", 1)));         // evicted id still deduped

        Assert.True(book.MarkRead("c")!.Read);
        Assert.Equal(2, book.UnreadCount());
        Assert.Equal(2, book.MarkAllRead());
        Assert.Empty(book.List(unreadOnly: true));
        Assert.Null(book.MarkRead("zzz"));
    }
}
