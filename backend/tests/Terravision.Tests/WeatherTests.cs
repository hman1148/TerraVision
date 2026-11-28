using System.ComponentModel.DataAnnotations;
using System.Net;
using System.Text.Json;
using System.Text.Json.Nodes;
using Microsoft.AspNetCore.Mvc;
using Microsoft.AspNetCore.SignalR;
using Microsoft.Extensions.Logging.Abstractions;
using Terravision.Api;
using Terravision.Application;
using Terravision.Application.Calibration;
using Terravision.Application.Detection;
using Terravision.Application.Evidence;
using Terravision.Application.Features;
using Terravision.Application.Models;
using Terravision.Application.RoadAhead;
using Terravision.Application.State;
using Terravision.Application.Telematics;
using Terravision.Application.Weather;
using Terravision.Domain;
using Xunit;
using static Terravision.Tests.TestData;

namespace Terravision.Tests;

public class WeatherTests
{
    private sealed class Provider : IWeatherProvider
    {
        public string Name => "model";
        public int Calls;
        public bool Fail;
        public WeatherObservation Observation = new("model", T0, Lat, Lon, RoadSurface.Wet, 1000, true);
        public Task<WeatherObservation> GetCurrentAsync(double latitude, double longitude, CancellationToken ct)
        {
            Calls++;
            ct.ThrowIfCancellationRequested();
            if (Fail) throw new HttpRequestException("upstream unavailable");
            return Task.FromResult(Observation with { Latitude = latitude, Longitude = longitude });
        }
    }

    private static TelemetryPoint Position => new("truck-201", T0, Lat, Lon, 25);

    [Fact]
    public async Task OnboardFieldsWinAndModelFillsMissingFieldsWithProvenance()
    {
        var clock = new FixedClock(T0);
        var options = new WeatherOptions { Enabled = true };
        var book = new TelematicsWeatherBook(clock, options);
        book.Ingest(Position.VehicleId, new("cab", T0, Lat, Lon, RoadSurface.Ice));
        book.Ingest(Position.VehicleId, new("cab", T0.AddSeconds(-1), Lat, Lon, RoadSurface.Dry));
        var result = await new VehicleWeatherService(new Provider(), book, options, clock).ResolveAsync(Position, default);
        Assert.Equal(RoadSurface.Ice, result.Conditions.Surface);
        Assert.Equal(1000, result.Conditions.VisibilityM);
        Assert.True(result.Conditions.Night);
        Assert.Equal("cab", result.FieldSources["surface"]);
        Assert.Equal("model", result.FieldSources["visibilityM"]);
        Assert.Equal(2, result.Observations.Count);
        Assert.Empty(result.Warnings);
    }

    [Fact]
    public async Task CacheExpiresAndDoesNotFollowTruckToAnotherLocation()
    {
        var clock = new FixedClock(T0);
        var options = new WeatherOptions { Enabled = true };
        var provider = new Provider();
        var service = new VehicleWeatherService(provider, new(clock, options), options, clock);
        await service.ResolveAsync(Position, default);
        await service.ResolveAsync(Position, default);
        Assert.Equal(1, provider.Calls);
        clock.Now = T0.AddSeconds(options.CacheSeconds);
        await service.ResolveAsync(Position with { Timestamp = clock.Now }, default);
        Assert.Equal(2, provider.Calls);
        await service.ResolveAsync(Position with { Timestamp = clock.Now, Latitude = Lat + 0.1 }, default);
        Assert.Equal(3, provider.Calls);
    }

    [Fact]
    public async Task StaleAndDistantOnboardReadingsAreExcludedAndProviderFailureIsExplicit()
    {
        var clock = new FixedClock(T0);
        var options = new WeatherOptions { Enabled = true, MaxObservationAgeSeconds = 60 };
        var book = new TelematicsWeatherBook(clock, options);
        book.Ingest(Position.VehicleId, new("distant", T0, Lat + 1, Lon, RoadSurface.Ice));
        book.Ingest(Position.VehicleId, new("stale", T0, Lat, Lon, RoadSurface.Snow));
        clock.Now = T0.AddSeconds(61);
        var result = await new VehicleWeatherService(new Provider { Fail = true }, book, options, clock)
            .ResolveAsync(Position with { Timestamp = clock.Now }, default);
        Assert.Null(result.Conditions.Surface);
        Assert.Empty(result.Observations);
        Assert.Contains(result.Warnings, w => w.Contains("distant"));
        Assert.Contains(result.Warnings, w => w.Contains("stale"));
        Assert.Contains(result.Warnings, w => w.Contains("upstream unavailable"));
    }

    [Fact]
    public async Task DisabledWeatherMakesNoExternalCallsButStillUsesOnboardConditions()
    {
        var clock = new FixedClock(T0);
        var options = new WeatherOptions();
        var book = new TelematicsWeatherBook(clock, options);
        book.Ingest(Position.VehicleId, new("cab", T0, Lat, Lon, RoadSurface.Snow, 200, false));
        var provider = new Provider();
        var result = await new VehicleWeatherService(provider, book, options, clock).ResolveAsync(Position, default);
        Assert.Equal(0, provider.Calls);
        Assert.Equal(RoadSurface.Snow, result.Conditions.Surface);
        Assert.False(result.Conditions.Night);
    }

    [Fact]
    public async Task StalePositionNeverRequestsCurrentWeatherAndCancellationPropagates()
    {
        var clock = new FixedClock(T0);
        var options = new WeatherOptions { Enabled = true };
        var provider = new Provider();
        var service = new VehicleWeatherService(provider, new(clock, options), options, clock);
        var stale = await service.ResolveAsync(Position with { Timestamp = T0.AddHours(-1) }, default);
        Assert.Equal(0, provider.Calls);
        Assert.Contains(stale.Warnings, w => w.Contains("position"));
        using var cancellation = new CancellationTokenSource();
        cancellation.Cancel();
        await Assert.ThrowsAnyAsync<OperationCanceledException>(() => service.ResolveAsync(Position, cancellation.Token));
    }

    [Theory]
    [InlineData(66, RoadSurface.Ice)]
    [InlineData(75, RoadSurface.Snow)]
    [InlineData(61, RoadSurface.Wet)]
    public async Task OpenMeteoMapsWeatherCodesAndConvertsIntervalPrecipitationToHourlyRate(int code, RoadSurface surface)
    {
        var handler = new FakeHttp
        {
            Respond = _ => FakeHttp.Json($$$"""
                {"current":{"time":{{{T0.ToUnixTimeSeconds()}}},"interval":900,"temperature_2m":-2,
                 "weather_code":{{{code}}},"precipitation":0.5,"visibility":1234,"is_day":0,"wind_speed_10m":8}}
                """),
        };
        var provider = new OpenMeteoWeatherProvider(new HttpClient(handler) { BaseAddress = new("https://weather.invalid/") });
        var observation = await provider.GetCurrentAsync(Lat, Lon, default);
        Assert.Equal(surface, observation.Surface);
        Assert.Equal(2, observation.PrecipitationMmPerHour);
        Assert.Equal(8, observation.WindMps);
        Assert.Equal(1234, observation.VisibilityM);
        Assert.True(observation.Night);
        Assert.Equal(T0, observation.ObservedAt);
        Assert.Contains("wind_speed_unit=ms", Assert.Single(handler.Requests).Query);
    }

    [Fact]
    public async Task MalformedWeatherAndHttpFailuresAreNotClearWeather()
    {
        var handler = new FakeHttp { Respond = _ => FakeHttp.Json("{}") };
        var provider = new OpenMeteoWeatherProvider(new HttpClient(handler) { BaseAddress = new("https://weather.invalid/") });
        await Assert.ThrowsAsync<ValidationException>(() => provider.GetCurrentAsync(Lat, Lon, default));
        handler.Respond = _ => FakeHttp.Json("{}", HttpStatusCode.TooManyRequests);
        await Assert.ThrowsAsync<HttpRequestException>(() => provider.GetCurrentAsync(Lat, Lon, default));
        var options = new WeatherOptions { Enabled = true };
        var clock = new FixedClock(T0);
        var result = await new VehicleWeatherService(new Provider { Observation = new("model", T0.AddHours(-1), Lat, Lon, RoadSurface.Dry) },
            new(clock, options), options, clock).ResolveAsync(Position, default);
        Assert.Null(result.Conditions.Surface);
        Assert.Contains(result.Warnings, w => w.Contains("stale"));
    }

    [Fact]
    public void MvcRejectsInvalidObservationsAndJsonRequiresLocationAndTimestamp()
    {
        var options = new WeatherOptions();
        var clock = new FixedClock(T0);
        var book = new TelematicsWeatherBook(clock, options);
        var store = new InMemoryVehicleStateStore();
        store.GetOrAdd(Position.VehicleId).Points.Add(Position);
        var controller = new VehicleWeatherController(store, new(new Provider(), book, options, clock),
            book, NullLogger<VehicleWeatherController>.Instance);
        Assert.IsType<BadRequestObjectResult>(controller.Post(Position.VehicleId,
            new("cab", T0, Lat, Lon, VisibilityM: double.NaN)).Result);
        Assert.IsType<BadRequestObjectResult>(controller.Post(Position.VehicleId,
            new("cab", T0.AddHours(1), Lat, Lon, RoadSurface.Wet)).Result);
        Assert.IsType<BadRequestObjectResult>(controller.Post(Position.VehicleId,
            new("cab", T0.AddHours(-1), Lat, Lon, RoadSurface.Wet)).Result);
        Assert.IsType<AcceptedResult>(controller.Post(Position.VehicleId,
            new("cab", T0, Lat, Lon, RoadSurface.Wet)).Result);
        Assert.Throws<JsonException>(() => JsonSerializer.Deserialize<WeatherObservation>(
            """{"source":"cab","surface":"Wet"}""", new JsonSerializerOptions(JsonSerializerDefaults.Web)
            { Converters = { new System.Text.Json.Serialization.JsonStringEnumConverter() } }));
    }

    [Fact]
    public async Task ScenarioSendsTypedCppConditionsAndPreservesDispatcherAndWhatIfOverrides()
    {
        JsonNode? sent = null;
        var handler = new FakeHttp
        {
            Respond = request =>
            {
                if (request.RequestUri!.AbsolutePath == "/corridors")
                    return FakeHttp.Json("""[{"id":"r1","name":"test"}]""");
                if (request.RequestUri.AbsolutePath.Contains("geometry"))
                    return FakeHttp.Json($$"""{"points":[{"s":10,"lat":{{Lat}},"lon":{{Lon}}}]}""");
                sent = JsonNode.Parse(request.Content!.ReadAsStringAsync().GetAwaiter().GetResult());
                return FakeHttp.Json("""{"mostLikely":{"type":"none"}}""");
            },
        };
        var client = new ScenarioClient(new HttpClient(handler) { BaseAddress = new("https://scenario.invalid") });
        var store = new InMemoryVehicleStateStore();
        store.GetOrAdd(Position.VehicleId).Points.Add(Position);
        var (risk, _, clock) = Service();
        clock.Now = T0;
        var options = new WeatherOptions();
        var book = new TelematicsWeatherBook(clock, options);
        book.Ingest(Position.VehicleId, new("cab", T0, Lat, Lon, RoadSurface.Ice, 500, true));
        var service = new VehicleScenarioService(client, new(client, new(), NullLogger<CorridorMatcher>.Instance),
            store, risk, new InboxHandler(new(new InMemoryNotificationBook(), clock)),
            new VehicleProfileBook(), new(new Provider(), book, options, clock), NullLogger<VehicleScenarioService>.Instance);
        var first = await service.PredictAsync(Position.VehicleId, null, false, default);
        Assert.Equal(200, first.Status);
        Assert.Equal("ice", sent!["conditions"]!["surface"]!.GetValue<string>());
        Assert.Equal(500, sent["conditions"]!["visibilityM"]!.GetValue<double>());
        Assert.True(sent["conditions"]!["night"]!.GetValue<bool>());
        Assert.NotNull(first.Body["weather"]?["fieldSources"]);
        service.SetConditions("r1", new("wet", null, false));
        await service.PredictAsync(Position.VehicleId, new JsonObject
        {
            ["conditions"] = new JsonObject { ["surface"] = "snow" },
        }, true, default);
        Assert.Equal("snow", sent!["conditions"]!["surface"]!.GetValue<string>());
        Assert.Equal(500, sent["conditions"]!["visibilityM"]!.GetValue<double>());
        Assert.False(sent["conditions"]!["night"]!.GetValue<bool>());
        Assert.True(sent["render"]!.GetValue<bool>());
    }

    private sealed class OnboardWeatherPlugin(TelematicsBatch first) : ITelematicsSource
    {
        private int _polls;
        public string Name => "cab-sensors";
        public string Vendor => "test-plugin";
        public TimeSpan MinInterval => TimeSpan.FromMilliseconds(20);
        public Task<TelematicsBatch> PollAsync(CancellationToken ct) =>
            Task.FromResult(Interlocked.Increment(ref _polls) == 1 ? first : new TelematicsBatch([], []));
    }

    private sealed class NullHub : IHubContext<FleetHub>
    {
        public IHubClients Clients { get; } = new NullClients();
        public IGroupManager Groups { get; } = new NullClients();
    }

    private sealed class NullClients : IHubClients, IClientProxy, IGroupManager
    {
        public IClientProxy All => this;
        public IClientProxy AllExcept(IReadOnlyList<string> excludedConnectionIds) => this;
        public IClientProxy Client(string connectionId) => this;
        public IClientProxy Clients(IReadOnlyList<string> connectionIds) => this;
        public IClientProxy Group(string groupName) => this;
        public IClientProxy GroupExcept(string groupName, IReadOnlyList<string> excludedConnectionIds) => this;
        public IClientProxy Groups(IReadOnlyList<string> groupNames) => this;
        public IClientProxy User(string userId) => this;
        public IClientProxy Users(IReadOnlyList<string> userIds) => this;
        public Task SendCoreAsync(string method, object?[] args, CancellationToken ct = default) => Task.CompletedTask;
        public Task AddToGroupAsync(string connectionId, string groupName, CancellationToken ct = default) => Task.CompletedTask;
        public Task RemoveFromGroupAsync(string connectionId, string groupName, CancellationToken ct = default) => Task.CompletedTask;
    }

    [Fact]
    public async Task PluginWeatherFlowsThroughPollerIntoScenarioConditions()
    {
        var clock = new FixedClock(T0);
        var store = new InMemoryVehicleStateStore();
        var detection = new DetectionOptions();
        var riskOptions = new RiskOptions();
        var risk = new RiskService(store, new SafetyEventDetector(detection), new FeatureBuilder(detection, riskOptions),
            new LogisticRiskModel(), new RecordingAlertSink(), riskOptions, clock);
        var calibrator = new Calibrator();
        var engine = new FakeEngine();
        var roadAhead = new RoadAheadService(engine, new RouteMatcher(engine), new TripBook(), new RouteConditionsBook(),
            new VehicleProfileBook(), store, new EvidenceLedger(clock), calibrator, new PredictionTracker(calibrator, clock),
            new InboxHandler(new NotificationIngestor(new InMemoryNotificationBook(), clock)), new RoadAheadOptions(), clock);
        var options = new WeatherOptions();
        var book = new TelematicsWeatherBook(clock, options);
        var board = new TelematicsStatusBoard(clock);

        // One plugin poll carries the truck position, a valid cab reading, and a stale reading that must be rejected
        // without dropping the rest of the batch.
        var plugin = new OnboardWeatherPlugin(new TelematicsBatch([Position], [])
        {
            Weather =
            [
                new(Position.VehicleId, new("cab-sensors", T0, Lat, Lon, RoadSurface.Snow, 350, false, -6)),
                new(Position.VehicleId, new("cab-sensors", T0.AddHours(-2), Lat, Lon, RoadSurface.Dry)),
            ],
        });
        var poller = new TelematicsPollingService([plugin], board, risk, roadAhead, book, new NullHub(),
            NullLogger<TelematicsPollingService>.Instance);
        await poller.StartAsync(default);
        try
        {
            var deadline = DateTime.UtcNow.AddSeconds(5);
            while (DateTime.UtcNow < deadline &&
                   (book.ForVehicle(Position.VehicleId).Count == 0 || store.Find(Position.VehicleId) is null ||
                    board.Snapshot().Single().LastSuccessAt is null))
                await Task.Delay(10);
        }
        finally
        {
            await poller.StopAsync(default);
        }

        var onboard = Assert.Single(book.ForVehicle(Position.VehicleId));
        Assert.Equal(RoadSurface.Snow, onboard.Surface);
        Assert.Equal(1, board.Snapshot().Single().PointsIngested);

        JsonNode? sent = null;
        var handler = new FakeHttp
        {
            Respond = request =>
            {
                if (request.RequestUri!.AbsolutePath == "/corridors")
                    return FakeHttp.Json("""[{"id":"r1","name":"test"}]""");
                if (request.RequestUri.AbsolutePath.Contains("geometry"))
                    return FakeHttp.Json($$"""{"points":[{"s":10,"lat":{{Lat}},"lon":{{Lon}}}]}""");
                sent = JsonNode.Parse(request.Content!.ReadAsStringAsync().GetAwaiter().GetResult());
                return FakeHttp.Json("""{"mostLikely":{"type":"none"}}""");
            },
        };
        var client = new ScenarioClient(new HttpClient(handler) { BaseAddress = new("https://scenario.invalid") });
        var provider = new Provider();
        var scenarios = new VehicleScenarioService(client, new(client, new(), NullLogger<CorridorMatcher>.Instance),
            store, risk, new InboxHandler(new(new InMemoryNotificationBook(), clock)), new VehicleProfileBook(),
            new(provider, book, options, clock), NullLogger<VehicleScenarioService>.Instance);

        var result = await scenarios.PredictAsync(Position.VehicleId, null, false, default);

        Assert.Equal(200, result.Status);
        Assert.Equal(0, provider.Calls);
        Assert.Equal("snow", sent!["conditions"]!["surface"]!.GetValue<string>());
        Assert.Equal(350, sent["conditions"]!["visibilityM"]!.GetValue<double>());
        Assert.False(sent["conditions"]!["night"]!.GetValue<bool>());
        Assert.Equal("cab-sensors", result.Body["weather"]!["fieldSources"]!["surface"]!.GetValue<string>());
    }
}
