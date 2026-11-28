using System.ComponentModel.DataAnnotations;
using System.Net.Http.Json;
using System.Text.Json.Serialization;

namespace Terravision.Application.Weather;

/// <summary>Open-Meteo current conditions are modeled, not measured road-surface observations.</summary>
public sealed class OpenMeteoWeatherProvider(HttpClient http) : IWeatherProvider
{
    public string Name => "open-meteo";

    public async Task<WeatherObservation> GetCurrentAsync(double latitude, double longitude, CancellationToken ct)
    {
        var path = FormattableString.Invariant(
            $"v1/forecast?latitude={latitude}&longitude={longitude}&current=temperature_2m,precipitation,weather_code,visibility,is_day,wind_speed_10m&wind_speed_unit=ms&temperature_unit=celsius&precipitation_unit=mm&timezone=UTC&timeformat=unixtime");
        var response = await http.GetFromJsonAsync<Response>(path, ct);
        var current = response?.Current ?? throw new ValidationException("Open-Meteo response has no current conditions");
        if (current.Time is null || current.Interval is null or <= 0)
            throw new ValidationException("Open-Meteo current time and positive interval are required");
        if (current.IsDay is not null and not (0 or 1))
            throw new ValidationException("Open-Meteo is_day must be 0 or 1");
        DateTimeOffset observedAt;
        try { observedAt = DateTimeOffset.FromUnixTimeSeconds(current.Time.Value); }
        catch (ArgumentOutOfRangeException ex) { throw new ValidationException("Invalid Open-Meteo timestamp", ex); }
        var precipitation = current.Precipitation * 3600 / current.Interval.Value;
        var observation = new WeatherObservation(Name, observedAt, latitude, longitude,
            InferSurface(current.WeatherCode, precipitation), current.Visibility,
            current.IsDay is { } day ? day == 0 : null, current.Temperature, precipitation, current.Wind);
        observation.Validate();
        return observation;
    }

    private static RoadSurface? InferSurface(int? code, double? precipitation) => code switch
    {
        56 or 57 or 66 or 67 => RoadSurface.Ice,
        71 or 73 or 75 or 77 or 85 or 86 => RoadSurface.Snow,
        51 or 53 or 55 or 61 or 63 or 65 or 80 or 81 or 82 or 95 or 96 or 99 => RoadSurface.Wet,
        _ when precipitation > 0 => RoadSurface.Wet,
        0 or 1 or 2 or 3 or 45 or 48 when precipitation == 0 => RoadSurface.Dry,
        _ => null,
    };

    private sealed record Response([property: JsonPropertyName("current")] CurrentConditions? Current);
    private sealed record CurrentConditions(
        [property: JsonPropertyName("time")] long? Time,
        [property: JsonPropertyName("interval")] int? Interval,
        [property: JsonPropertyName("temperature_2m")] double? Temperature,
        [property: JsonPropertyName("precipitation")] double? Precipitation,
        [property: JsonPropertyName("weather_code")] int? WeatherCode,
        [property: JsonPropertyName("visibility")] double? Visibility,
        [property: JsonPropertyName("is_day")] int? IsDay,
        [property: JsonPropertyName("wind_speed_10m")] double? Wind);
}
