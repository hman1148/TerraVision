using System.Collections.Concurrent;
using Terravision.Application.Detection;
using Terravision.Domain;

namespace Terravision.Application.State;

/// <summary>
/// Rolling in-memory window for one vehicle. All access goes through <see cref="Gate"/>;
/// the service layer takes the lock, so callers see a consistent window.
/// </summary>
public sealed class VehicleState(string vehicleId)
{
    public string VehicleId { get; } = vehicleId;
    public object Gate { get; } = new();

    public List<TelemetryPoint> Points { get; } = new();
    public List<VisionObservation> Vision { get; } = new();
    public List<SafetyEvent> Events { get; } = new();
    public DetectorState Detector { get; } = new();
    public RiskAssessment? LastAssessment { get; set; }

    public void Prune(DateTimeOffset cutoff)
    {
        Points.RemoveAll(p => p.Timestamp < cutoff);
        Vision.RemoveAll(v => v.Timestamp < cutoff);
        Events.RemoveAll(e => e.Timestamp < cutoff);
    }
}

/// <summary>
/// Hot per-vehicle state. The in-memory store suits a single API instance; for horizontal
/// scale, partition vehicles across instances by consumer group (e.g. Kafka key = vehicle id)
/// so each vehicle's state lives in exactly one process.
/// </summary>
public interface IVehicleStateStore
{
    VehicleState GetOrAdd(string vehicleId);
    VehicleState? Find(string vehicleId);
    IReadOnlyCollection<VehicleState> All();
}

public sealed class InMemoryVehicleStateStore : IVehicleStateStore
{
    private readonly ConcurrentDictionary<string, VehicleState> _states = new(StringComparer.Ordinal);

    public VehicleState GetOrAdd(string vehicleId) => _states.GetOrAdd(vehicleId, id => new VehicleState(id));
    public VehicleState? Find(string vehicleId) => _states.TryGetValue(vehicleId, out var s) ? s : null;
    public IReadOnlyCollection<VehicleState> All() => _states.Values.ToList();
}
