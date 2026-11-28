using Terravision.Application;
using Terravision.Application.Detection;
using Terravision.Application.Features;
using Terravision.Application.Models;
using Terravision.Application.State;
using Terravision.Domain;

namespace Terravision.Tests;

internal sealed class FixedClock(DateTimeOffset now) : TimeProvider
{
    public DateTimeOffset Now { get; set; } = now;
    public override DateTimeOffset GetUtcNow() => Now;
}

internal sealed class RecordingAlertSink : IAlertSink
{
    public List<RiskAlert> Alerts { get; } = new();
    public Task PublishAsync(RiskAlert alert, CancellationToken ct)
    {
        Alerts.Add(alert);
        return Task.CompletedTask;
    }
}

internal static class TestData
{
    // 14:00 UTC at -104.99° is ~07:00 local solar time in Denver: daytime.
    public static readonly DateTimeOffset T0 = new(2026, 11, 20, 14, 0, 0, TimeSpan.Zero);
    public const double Lon = -104.99, Lat = 39.74;
    public const double Mph65 = 29.06, Limit65 = 29.06;

    /// <summary>Steady 1 Hz cruise: <paramref name="seconds"/> samples at <paramref name="speed"/>.</summary>
    public static List<TelemetryPoint> Cruise(string vehicle, DateTimeOffset start, int seconds, double speed,
                                              double? limit = Limit65, double heading = 90)
    {
        var pts = new List<TelemetryPoint>(seconds);
        for (var i = 0; i < seconds; i++)
            pts.Add(new TelemetryPoint(vehicle, start.AddSeconds(i), Lat, Lon, speed, heading, PostedSpeedLimitMps: limit));
        return pts;
    }

    public static VisionObservation Frame(string vehicle, DateTimeOffset at, double speed, double? headway,
                                          double? ttc = null, bool vru = false) =>
        new(vehicle, at, speed, headway is not null, headway is { } h ? h * speed : null, ttc, headway, vru, 1, "test");

    public static (RiskService Svc, RecordingAlertSink Alerts, FixedClock Clock) Service(RiskOptions? risk = null)
    {
        var detection = new DetectionOptions();
        risk ??= new RiskOptions();
        var alerts = new RecordingAlertSink();
        var clock = new FixedClock(T0.AddDays(1));
        var svc = new RiskService(new InMemoryVehicleStateStore(), new SafetyEventDetector(detection),
            new FeatureBuilder(detection, risk), new LogisticRiskModel(), alerts, risk, clock);
        return (svc, alerts, clock);
    }
}
