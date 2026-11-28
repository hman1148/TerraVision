using System.Collections.Concurrent;
using System.ComponentModel.DataAnnotations;
using System.Text.Json.Serialization;
using Terravision.Domain;

namespace Terravision.Application.Weather;

public enum RoadSurface { Dry, Wet, Snow, Ice }

/// <summary>SI units. Null means unavailable, never a clear-weather assumption.</summary>
public sealed record WeatherObservation(
    [property: JsonRequired] string Source,
    [property: JsonRequired] DateTimeOffset ObservedAt,
    [property: JsonRequired] double Latitude,
    [property: JsonRequired] double Longitude,
    RoadSurface? Surface = null,
    double? VisibilityM = null,
    bool? Night = null,
    double? TemperatureC = null,
    double? PrecipitationMmPerHour = null,
    double? WindMps = null)
{
    public void Validate()
    {
        if (string.IsNullOrWhiteSpace(Source) || Source.Length > 100)
            throw new ValidationException("source is required (max 100 characters)");
        if (ObservedAt == default) throw new ValidationException("observedAt is required");
        if (!double.IsFinite(Latitude) || Latitude is < -90 or > 90 ||
            !double.IsFinite(Longitude) || Longitude is < -180 or > 180)
            throw new ValidationException("valid latitude and longitude are required");
        if (Surface is { } surface && !Enum.IsDefined(surface))
            throw new ValidationException("unknown road surface");
        if (VisibilityM is { } visibility && (!double.IsFinite(visibility) || visibility <= 0) ||
            TemperatureC is { } temperature && !double.IsFinite(temperature) ||
            PrecipitationMmPerHour is { } precipitation && (!double.IsFinite(precipitation) || precipitation < 0) ||
            WindMps is { } wind && (!double.IsFinite(wind) || wind < 0))
            throw new ValidationException("weather measurements must be finite and visibility positive; precipitation and wind nonnegative");
        if (Surface is null && VisibilityM is null && Night is null && TemperatureC is null &&
            PrecipitationMmPerHour is null && WindMps is null)
            throw new ValidationException("at least one weather measurement is required");
    }
}

/// <summary>Matches tv::scenario::Conditions JSON; omitted fields retain scene defaults.</summary>
public sealed record ScenarioWeatherConditions(RoadSurface? Surface, double? VisibilityM, bool? Night);

public sealed record VehicleWeather(
    ScenarioWeatherConditions Conditions,
    IReadOnlyList<WeatherObservation> Observations,
    IReadOnlyDictionary<string, string> FieldSources,
    IReadOnlyList<string> Warnings);

public interface IWeatherProvider
{
    string Name { get; }
    Task<WeatherObservation> GetCurrentAsync(double latitude, double longitude, CancellationToken ct);
}

public sealed class WeatherOptions
{
    public bool Enabled { get; set; }
    public string BaseUrl { get; set; } = "https://api.open-meteo.com/";
    public int CacheSeconds { get; set; } = 300;
    public int MaxObservationAgeSeconds { get; set; } = 1800;
    public int MaxPositionAgeSeconds { get; set; } = 300;
    public double MatchRadiusM { get; set; } = 5000;
}

/// <summary>Latest onboard observation per vehicle/source. Old polls cannot overwrite newer data.</summary>
public sealed class TelematicsWeatherBook(TimeProvider clock, WeatherOptions options)
{
    private readonly ConcurrentDictionary<string, ConcurrentDictionary<string, WeatherObservation>> _vehicles = new();

    public void Ingest(string vehicleId, WeatherObservation observation)
    {
        if (string.IsNullOrWhiteSpace(vehicleId)) throw new ValidationException("vehicleId is required");
        observation.Validate();
        var age = (clock.GetUtcNow() - observation.ObservedAt).TotalSeconds;
        if (age < -60 || age > options.MaxObservationAgeSeconds)
            throw new ValidationException("weather observation is stale or more than 60 seconds in the future");
        var sources = _vehicles.GetOrAdd(vehicleId, _ => new(StringComparer.Ordinal));
        sources.AddOrUpdate(observation.Source, observation,
            (_, old) => observation.ObservedAt > old.ObservedAt ? observation : old);
    }

    public IReadOnlyList<WeatherObservation> ForVehicle(string vehicleId) =>
        _vehicles.TryGetValue(vehicleId, out var sources)
            ? sources.Values.OrderByDescending(o => o.ObservedAt).ThenBy(o => o.Source, StringComparer.Ordinal).ToList()
            : [];
}

public sealed class VehicleWeatherService(
    IWeatherProvider provider, TelematicsWeatherBook onboard, WeatherOptions options, TimeProvider clock)
{
    private sealed class CacheEntry
    {
        public readonly SemaphoreSlim Gate = new(1, 1);
        public WeatherObservation? Observation;
        public DateTimeOffset FetchedAt;
    }

    private readonly ConcurrentDictionary<string, CacheEntry> _cache = new();

    public async Task<VehicleWeather> ResolveAsync(TelemetryPoint position, CancellationToken ct)
    {
        var warnings = new List<string>();
        var observations = new List<WeatherObservation>();
        var now = clock.GetUtcNow();
        var positionAge = (now - position.Timestamp).TotalSeconds;
        if (!double.IsFinite(position.Latitude) || position.Latitude is < -90 or > 90 ||
            !double.IsFinite(position.Longitude) || position.Longitude is < -180 or > 180 ||
            positionAge < -60 || positionAge > options.MaxPositionAgeSeconds)
            return new(new(null, null, null), [], new Dictionary<string, string>(),
                ["Truck position is invalid or stale; location weather was not requested. Scene defaults apply unless overridden."]);

        foreach (var observation in onboard.ForVehicle(position.VehicleId))
        {
            if (Usable(observation, position, now)) observations.Add(observation);
            else warnings.Add($"Ignored stale or distant onboard weather from {observation.Source}.");
        }

        if (options.Enabled)
        {
            var entry = _cache.GetOrAdd(position.VehicleId, _ => new());
            await entry.Gate.WaitAsync(ct);
            try
            {
                if (entry.Observation is null || now - entry.FetchedAt >= TimeSpan.FromSeconds(options.CacheSeconds) ||
                    !Usable(entry.Observation, position, now))
                {
                    var observation = await provider.GetCurrentAsync(position.Latitude, position.Longitude, ct);
                    observation.Validate();
                    if (!Usable(observation, position, clock.GetUtcNow()))
                        throw new ValidationException("weather provider returned stale or distant observations");
                    entry.Observation = observation;
                    entry.FetchedAt = clock.GetUtcNow();
                }
                observations.Add(entry.Observation);
            }
            catch (Exception ex) when (ex is HttpRequestException or System.Text.Json.JsonException or ValidationException ||
                                       ex is OperationCanceledException && !ct.IsCancellationRequested)
            {
                warnings.Add($"Location weather unavailable ({provider.Name}): {ex.Message}");
            }
            finally
            {
                entry.Gate.Release();
            }
        }

        // Onboard observations are ordered newest first; the location model fills only missing fields.
        var sources = new Dictionary<string, string>();
        T? Select<T>(string field, Func<WeatherObservation, T?> value) where T : struct
        {
            foreach (var observation in observations)
                if (value(observation) is { } found)
                {
                    sources[field] = observation.Source;
                    return found;
                }
            return null;
        }
        var conditions = new ScenarioWeatherConditions(
            Select("surface", o => o.Surface),
            Select("visibilityM", o => o.VisibilityM),
            Select("night", o => o.Night));
        if (conditions.Surface is null || conditions.VisibilityM is null || conditions.Night is null)
            warnings.Add("Some scenario weather fields are unavailable; scene defaults apply to missing fields unless overridden.");
        return new(conditions, observations, sources, warnings);
    }

    private bool Usable(WeatherObservation observation, TelemetryPoint position, DateTimeOffset now)
    {
        var age = (now - observation.ObservedAt).TotalSeconds;
        return age >= -60 && age <= options.MaxObservationAgeSeconds &&
            DistanceM(observation.Latitude, observation.Longitude, position.Latitude, position.Longitude) <= options.MatchRadiusM;
    }

    private static double DistanceM(double lat1, double lon1, double lat2, double lon2)
    {
        var dLat = (lat2 - lat1) * Math.PI / 180;
        var dLon = (lon2 - lon1) * Math.PI / 180;
        var a = Math.Pow(Math.Sin(dLat / 2), 2) + Math.Cos(lat1 * Math.PI / 180) *
            Math.Cos(lat2 * Math.PI / 180) * Math.Pow(Math.Sin(dLon / 2), 2);
        return 2 * 6_371_000 * Math.Asin(Math.Sqrt(Math.Clamp(a, 0, 1)));
    }
}
