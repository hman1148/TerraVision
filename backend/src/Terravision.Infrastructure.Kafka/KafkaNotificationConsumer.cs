using System.Text;
using Confluent.Kafka;
using Microsoft.Extensions.DependencyInjection;
using Microsoft.Extensions.Hosting;
using Microsoft.Extensions.Logging;
using Terravision.Application;

namespace Terravision.Infrastructure.Kafka;

public sealed class KafkaNotificationOptions
{
    public string BootstrapServers { get; set; } = "localhost:9092";
    public string Topic { get; set; } = "terravision.notifications";

    /// <summary>
    /// Every API instance must see every notification (each holds its own SignalR clients), so the
    /// default group id is unique per host. With a SignalR backplane (Redis / Azure SignalR),
    /// set one shared group id instead so each message is pushed once.
    /// </summary>
    public string? GroupId { get; set; }

    /// <summary>Where unparseable or invalid messages go. Empty disables the dead-letter topic.</summary>
    public string? DeadLetterTopic { get; set; }

    /// <summary>"Latest": a restarted API doesn't replay old notifications to dispatchers.</summary>
    public string AutoOffsetReset { get; set; } = "Latest";

    public string? SecurityProtocol { get; set; }   // e.g. SaslSsl for Amazon MSK with IAM/SCRAM
    public string? SaslMechanism { get; set; }
    public string? SaslUsername { get; set; }
    public string? SaslPassword { get; set; }
}

/// <summary>
/// Consumes "dispatch.notification" events and hands them to the API, which stores them and pushes
/// them to the UI over SignalR. At-least-once: offsets are committed after handling, and the
/// handler is idempotent on event_id, so redeliveries never duplicate a notification.
/// </summary>
public sealed class KafkaNotificationConsumer(
    KafkaNotificationOptions options,
    IDispatchNotificationHandler handler,
    ILogger<KafkaNotificationConsumer> log) : BackgroundService
{
    protected override Task ExecuteAsync(CancellationToken ct) =>
        // Consume() blocks, so run the loop on its own thread rather than a thread-pool continuation.
        Task.Factory.StartNew(() => RunAsync(ct), ct, TaskCreationOptions.LongRunning, TaskScheduler.Default).Unwrap();

    private async Task RunAsync(CancellationToken ct)
    {
        var dlqTopic = options.DeadLetterTopic ?? options.Topic + ".dlq";
        var config = new ConsumerConfig
        {
            BootstrapServers = options.BootstrapServers,
            GroupId = options.GroupId ?? $"terravision-api-{Environment.MachineName}",
            EnableAutoCommit = false,
            AutoOffsetReset = Enum.Parse<AutoOffsetReset>(options.AutoOffsetReset, ignoreCase: true),
            AllowAutoCreateTopics = false,
        };
        ApplySecurity(config);

        using var consumer = new ConsumerBuilder<string?, string>(config)
            .SetErrorHandler((_, e) => log.LogWarning("Kafka error: {Reason}", e.Reason))
            .Build();
        using var dlq = string.IsNullOrEmpty(dlqTopic)
            ? null
            : new ProducerBuilder<string?, string>(ApplySecurity(new ProducerConfig { BootstrapServers = options.BootstrapServers })).Build();

        consumer.Subscribe(options.Topic);
        log.LogInformation("Consuming dispatch notifications from {Topic} as group {Group}", options.Topic, config.GroupId);

        while (!ct.IsCancellationRequested)
        {
            ConsumeResult<string?, string>? cr;
            try
            {
                cr = consumer.Consume(ct);
            }
            catch (OperationCanceledException)
            {
                break;
            }
            catch (ConsumeException ex)
            {
                log.LogWarning(ex, "Kafka consume failed: {Reason}", ex.Error.Reason);
                await Task.Delay(TimeSpan.FromSeconds(2), ct).ContinueWith(_ => { }, CancellationToken.None);
                continue;
            }
            if (cr?.Message?.Value is null) continue;

            try
            {
                var result = await handler.HandleAsync(cr.Message.Value, ct);
                if (result.Status == NotificationIngestStatus.Invalid)
                {
                    log.LogWarning("Rejected notification at {TopicPartitionOffset}: {Error}", cr.TopicPartitionOffset, result.Error);
                    if (dlq is not null)
                    {
                        await dlq.ProduceAsync(dlqTopic, new Message<string?, string>
                        {
                            Key = cr.Message.Key,
                            Value = cr.Message.Value,
                            Headers = new Headers
                            {
                                { "tv-error", Encoding.UTF8.GetBytes(result.Error ?? "invalid") },
                                { "tv-source", Encoding.UTF8.GetBytes(cr.TopicPartitionOffset.ToString()) },
                            },
                        }, ct);
                    }
                }
                consumer.Commit(cr);
            }
            catch (OperationCanceledException)
            {
                break;
            }
            catch (Exception ex)
            {
                // Not committed: the message is redelivered after restart/rebalance. Pause briefly so
                // a persistent failure (e.g. SignalR down) does not spin.
                log.LogError(ex, "Handling notification at {TopicPartitionOffset} failed", cr.TopicPartitionOffset);
                await Task.Delay(TimeSpan.FromSeconds(1), ct).ContinueWith(_ => { }, CancellationToken.None);
            }
        }

        consumer.Close();
    }

    private T ApplySecurity<T>(T config) where T : ClientConfig
    {
        if (options.SecurityProtocol is { } sp) config.SecurityProtocol = Enum.Parse<SecurityProtocol>(sp, true);
        if (options.SaslMechanism is { } sm) config.SaslMechanism = Enum.Parse<SaslMechanism>(sm, true);
        if (options.SaslUsername is { } u) config.SaslUsername = u;
        if (options.SaslPassword is { } p) config.SaslPassword = p;
        return config;
    }
}

public static class KafkaServiceCollectionExtensions
{
    public static IServiceCollection AddKafkaNotifications(this IServiceCollection services, KafkaNotificationOptions options)
    {
        services.AddSingleton(options);
        services.AddHostedService<KafkaNotificationConsumer>();
        return services;
    }
}
