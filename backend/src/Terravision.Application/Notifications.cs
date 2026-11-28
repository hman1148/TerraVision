using System.Text.Json;
using System.Text.Json.Serialization;

namespace Terravision.Application;

/// <summary>
/// Envelope shared by every TerraVision Kafka message (same fields as the fleet-agent design):
/// consumers dedupe on <see cref="EventId"/> and reject unknown types or schema versions.
/// </summary>
public sealed record EventEnvelope<T>(
    [property: JsonPropertyName("event_id")] string EventId,
    [property: JsonPropertyName("event_type")] string EventType,
    [property: JsonPropertyName("schema_version")] int SchemaVersion,
    [property: JsonPropertyName("produced_at")] DateTimeOffset ProducedAt,
    [property: JsonPropertyName("producer")] string Producer,
    [property: JsonPropertyName("payload")] T Payload);

public enum NotificationSeverity
{
    Info,
    Warning,
    Critical,
}

/// <summary>Payload of a "dispatch.notification" event: something a dispatcher should see now.</summary>
public sealed record DispatchNotificationPayload(
    [property: JsonPropertyName("title")] string Title,
    [property: JsonPropertyName("body")] string? Body,
    [property: JsonPropertyName("severity")] NotificationSeverity Severity,
    [property: JsonPropertyName("category")] string? Category = null,
    [property: JsonPropertyName("vehicle_id")] string? VehicleId = null,
    [property: JsonPropertyName("latitude")] double? Latitude = null,
    [property: JsonPropertyName("longitude")] double? Longitude = null,
    [property: JsonPropertyName("link")] string? Link = null,
    [property: JsonPropertyName("expires_at")] DateTimeOffset? ExpiresAt = null,
    [property: JsonPropertyName("case_id")] string? CaseId = null);

/// <summary>A notification as the UI sees it.</summary>
public sealed record DispatchNotification(
    string Id,
    string Title,
    string? Body,
    NotificationSeverity Severity,
    string? Category,
    string? VehicleId,
    double? Latitude,
    double? Longitude,
    string? Link,
    DateTimeOffset ProducedAt,
    DateTimeOffset ReceivedAt,
    string Producer,
    bool Read,
    string? CaseId = null);

public enum NotificationIngestStatus
{
    Accepted,
    Duplicate,
    Invalid,
    Expired,
}

public sealed record NotificationIngestResult(NotificationIngestStatus Status, DispatchNotification? Notification, string? Error = null);

public interface INotificationBook
{
    /// <summary>Adds unless the id is already present. Returns false for duplicates.</summary>
    bool TryAdd(DispatchNotification n);
    IReadOnlyList<DispatchNotification> List(bool unreadOnly = false, int limit = 100);
    DispatchNotification? MarkRead(string id);
    int MarkAllRead();
    int UnreadCount();
}

/// <summary>Bounded, newest-first inbox. Remembers recently evicted ids too, so replays stay idempotent.</summary>
public sealed class InMemoryNotificationBook(int capacity = 1000) : INotificationBook
{
    private readonly LinkedList<DispatchNotification> _items = new();
    private readonly HashSet<string> _seen = new(StringComparer.Ordinal);
    private readonly Queue<string> _seenOrder = new();
    private readonly object _gate = new();

    public bool TryAdd(DispatchNotification n)
    {
        lock (_gate)
        {
            if (!_seen.Add(n.Id)) return false;
            _seenOrder.Enqueue(n.Id);
            while (_seenOrder.Count > capacity * 10) _seen.Remove(_seenOrder.Dequeue());

            // Keep newest-first by produced time; late messages slot into place.
            var node = _items.First;
            while (node is not null && node.Value.ProducedAt > n.ProducedAt) node = node.Next;
            if (node is null) _items.AddLast(n);
            else _items.AddBefore(node, n);
            while (_items.Count > capacity) _items.RemoveLast();
            return true;
        }
    }

    public IReadOnlyList<DispatchNotification> List(bool unreadOnly = false, int limit = 100)
    {
        lock (_gate) return _items.Where(n => !unreadOnly || !n.Read).Take(limit).ToList();
    }

    public DispatchNotification? MarkRead(string id)
    {
        lock (_gate)
        {
            for (var node = _items.First; node is not null; node = node.Next)
            {
                if (node.Value.Id != id) continue;
                node.Value = node.Value with { Read = true };
                return node.Value;
            }
            return null;
        }
    }

    public int MarkAllRead()
    {
        lock (_gate)
        {
            var count = 0;
            for (var node = _items.First; node is not null; node = node.Next)
            {
                if (node.Value.Read) continue;
                node.Value = node.Value with { Read = true };
                count++;
            }
            return count;
        }
    }

    public int UnreadCount()
    {
        lock (_gate) return _items.Count(n => !n.Read);
    }
}

/// <summary>
/// Validates and stores "dispatch.notification" envelopes from any transport (Kafka, REST).
/// Transport-independent so it can be tested without a broker.
/// </summary>
public sealed class NotificationIngestor(INotificationBook book, TimeProvider clock)
{
    public const string EventType = "dispatch.notification";
    public const int SchemaVersion = 1;

    private static readonly JsonSerializerOptions Json = new(JsonSerializerDefaults.Web)
    {
        Converters = { new JsonStringEnumConverter(JsonNamingPolicy.CamelCase) },
    };

    public NotificationIngestResult Ingest(string json)
    {
        EventEnvelope<DispatchNotificationPayload>? env;
        try
        {
            env = JsonSerializer.Deserialize<EventEnvelope<DispatchNotificationPayload>>(json, Json);
        }
        catch (JsonException ex)
        {
            return new(NotificationIngestStatus.Invalid, null, "malformed JSON: " + ex.Message);
        }
        return env is null ? new(NotificationIngestStatus.Invalid, null, "empty message") : Ingest(env);
    }

    public NotificationIngestResult Ingest(EventEnvelope<DispatchNotificationPayload> env)
    {
        if (string.IsNullOrWhiteSpace(env.EventId)) return Invalid("event_id is required");
        if (env.EventType != EventType) return Invalid($"event_type must be '{EventType}'");
        if (env.SchemaVersion != SchemaVersion) return Invalid($"unsupported schema_version {env.SchemaVersion}");
        if (env.Payload is null) return Invalid("payload is required");
        var p = env.Payload;
        if (string.IsNullOrWhiteSpace(p.Title)) return Invalid("payload.title is required");
        if (p.Title.Length > 200 || p.Body?.Length > 4000) return Invalid("title or body too long");
        if (p.Link is not null && !IsSafeLink(p.Link)) return Invalid("payload.link must be a relative path or an http(s) URL");

        var now = clock.GetUtcNow();
        if (p.ExpiresAt is { } exp && exp <= now) return new(NotificationIngestStatus.Expired, null);

        var n = new DispatchNotification(env.EventId, p.Title.Trim(), p.Body?.Trim(), p.Severity, p.Category, p.VehicleId,
            p.Latitude, p.Longitude, p.Link, env.ProducedAt, now, env.Producer ?? "unknown", Read: false,
            CaseId: p.CaseId is { Length: > 0 and <= 120 } c ? c : null);
        return book.TryAdd(n)
            ? new(NotificationIngestStatus.Accepted, n)
            : new(NotificationIngestStatus.Duplicate, null);
    }

    private static NotificationIngestResult Invalid(string error) => new(NotificationIngestStatus.Invalid, null, error);

    // The UI renders the link; refuse javascript: and other schemes.
    private static bool IsSafeLink(string link) =>
        link.StartsWith('/') && !link.StartsWith("//")
        || Uri.TryCreate(link, UriKind.Absolute, out var u) && (u.Scheme == Uri.UriSchemeHttps || u.Scheme == Uri.UriSchemeHttp);
}

/// <summary>Implemented by the API: ingest a raw message and push accepted notifications to dashboards.</summary>
public interface IDispatchNotificationHandler
{
    Task<NotificationIngestResult> HandleAsync(string json, CancellationToken ct);
}
