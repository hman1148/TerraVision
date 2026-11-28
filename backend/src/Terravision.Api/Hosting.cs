using Terravision.Application;

namespace Terravision.Api;

/// <summary>Placeholder sink: logs escalations. Swap for SNS / Samsara alerts / dispatch integration.</summary>
public sealed class LoggingAlertSink(ILogger<LoggingAlertSink> log) : IAlertSink
{
    public Task PublishAsync(RiskAlert alert, CancellationToken ct)
    {
        log.LogWarning("RISK ESCALATION {VehicleId}: {Previous} -> {Band} (score {Score}); drivers: {Drivers}",
            alert.VehicleId, alert.PreviousBand, alert.Band, alert.Score,
            string.Join(", ", alert.TopDrivers.Select(d => $"{d.Feature}={d.Value:0.##}")));
        return Task.CompletedTask;
    }
}

/// <summary>Re-scores the whole fleet periodically so escalations alert even without API reads.</summary>
public sealed class FleetScoringWorker(RiskService svc, IConfiguration config, ILogger<FleetScoringWorker> log)
    : BackgroundService
{
    protected override async Task ExecuteAsync(CancellationToken ct)
    {
        var period = TimeSpan.FromSeconds(config.GetValue("Terravision:Risk:ScoringIntervalSeconds", 60));
        using var timer = new PeriodicTimer(period);
        while (await timer.WaitForNextTickAsync(ct))
        {
            try
            {
                await svc.AssessFleetAsync(int.MaxValue, ct);
            }
            catch (Exception ex) when (ex is not OperationCanceledException)
            {
                log.LogError(ex, "Fleet scoring pass failed");
            }
        }
    }
}
