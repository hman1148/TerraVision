using System.ComponentModel.DataAnnotations;
using System.Text.Json;
using System.Text.Json.Serialization;
using Microsoft.AspNetCore.Mvc;
using Microsoft.Extensions.Options;
using Terravision.Application.State;
using Terravision.Application.Telematics;
using Terravision.Application.Weather;
using Terravision.Domain;

namespace Terravision.Api;

public static class IntegrationHosting
{
    /// <summary>Register one configured vendor connection; the shared poller discovers it through DI.</summary>
    public static IServiceCollection AddTelematicsSource<T>(
        this IServiceCollection services, Func<IServiceProvider, T> factory) where T : class, ITelematicsSource
    {
        services.AddSingleton<ITelematicsSource>(factory);
        return services;
    }

    public static IServiceCollection AddTerravisionIntegrations(this IServiceCollection services, IConfiguration config)
    {
        services.AddControllers().AddJsonOptions(o =>
        {
            o.JsonSerializerOptions.Converters.Add(new JsonStringEnumConverter());
        });
        services.AddOptions<WeatherOptions>().Bind(config.GetSection("Terravision:Weather"))
            .Validate(o => o.CacheSeconds > 0 && o.MaxObservationAgeSeconds > 0 &&
                o.MaxPositionAgeSeconds > 0 && double.IsFinite(o.MatchRadiusM) && o.MatchRadiusM > 0,
                "Weather cache/freshness intervals and match radius must be positive.")
            .Validate(o => Uri.TryCreate(o.BaseUrl, UriKind.Absolute, out var uri) &&
                uri.Scheme is "http" or "https", "Weather BaseUrl must be an absolute HTTP(S) URL.")
            .ValidateOnStart();
        services.AddSingleton(sp => sp.GetRequiredService<IOptions<WeatherOptions>>().Value);
        services.AddHttpClient("weather", (sp, http) =>
        {
            http.BaseAddress = new Uri(sp.GetRequiredService<WeatherOptions>().BaseUrl.TrimEnd('/') + "/");
            http.Timeout = TimeSpan.FromSeconds(10);
        });
        services.AddSingleton<IWeatherProvider>(sp =>
            new OpenMeteoWeatherProvider(sp.GetRequiredService<IHttpClientFactory>().CreateClient("weather")));
        services.AddSingleton<TelematicsWeatherBook>();
        services.AddSingleton<VehicleWeatherService>();

        var options = config.GetSection("Terravision:Telematics").Get<TelematicsOptions>() ?? new();
        services.AddSingleton(new VehicleIdMap(options.VehicleMap));
        services.AddSingleton<TelematicsStatusBoard>();
        services.AddHttpClient("telematics", http => http.Timeout = TimeSpan.FromSeconds(20));
        if (options.Samsara is { ApiToken.Length: > 0 } samsara)
            services.AddTelematicsSource(sp => new SamsaraSource(
                sp.GetRequiredService<IHttpClientFactory>().CreateClient("telematics"), samsara,
                sp.GetRequiredService<VehicleIdMap>(), sp.GetRequiredService<TimeProvider>()));
        if (options.Motive is { ApiKey.Length: > 0 } motive)
            services.AddTelematicsSource(sp => new MotiveSource(
                sp.GetRequiredService<IHttpClientFactory>().CreateClient("telematics"), motive,
                sp.GetRequiredService<VehicleIdMap>()));
        // Empty source collections do no work; additional plugins need no Program.cs switches.
        services.AddHostedService<TelematicsPollingService>();
        return services;
    }
}

[ApiController]
[Route("api/v1/vehicles/{vehicleId}/weather")]
public sealed class VehicleWeatherController(
    IVehicleStateStore vehicles, VehicleWeatherService weather, TelematicsWeatherBook onboard,
    ILogger<VehicleWeatherController> log) : ControllerBase
{
    [HttpGet]
    public async Task<ActionResult<VehicleWeather>> Get(string vehicleId, CancellationToken ct)
    {
        TelemetryPoint? last;
        var state = vehicles.Find(vehicleId);
        if (state is null) return NotFound(new { error = "unknown vehicle" });
        lock (state.Gate) last = state.Points.LastOrDefault();
        if (last is null) return NotFound(new { error = "no position for this truck yet" });
        var result = await weather.ResolveAsync(last, ct);
        foreach (var warning in result.Warnings) log.LogWarning("Weather for {VehicleId}: {Warning}", vehicleId, warning);
        return Ok(result);
    }

    [HttpPost("observations")]
    public ActionResult<WeatherObservation> Post(string vehicleId, WeatherObservation observation)
    {
        if (vehicles.Find(vehicleId) is null) return NotFound(new { error = "unknown vehicle" });
        try { onboard.Ingest(vehicleId, observation); }
        catch (ValidationException ex)
        {
            log.LogWarning("Rejected onboard weather for {VehicleId}: {Error}", vehicleId, ex.Message);
            return BadRequest(new { error = ex.Message });
        }
        return Accepted(value: observation);
    }
}

public static class WeatherScenarioJson
{
    public static JsonSerializerOptions Options { get; } = CreateOptions();

    private static JsonSerializerOptions CreateOptions()
    {
        var options = new JsonSerializerOptions(JsonSerializerDefaults.Web)
        {
            DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull,
        };
        options.Converters.Add(new JsonStringEnumConverter(JsonNamingPolicy.CamelCase));
        return options;
    }
}
