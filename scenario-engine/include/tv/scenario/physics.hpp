#pragma once

#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "tv/scenario/road.hpp"
#include "tv/scenario/types.hpp"

namespace tv::scenario {

struct Conditions {
    Surface surface = Surface::Dry;
    double visibilityM = 10000;   // fog / heavy rain / snow squalls
    bool night = false;
    double frictionOverride = 0;  // >0 to use a measured value instead of the surface table
    double friction() const { return frictionOverride > 0 ? frictionOverride : frictionFor(surface); }
};

struct TruckConfig {
    CargoType cargo = CargoType::DryVan;
    double loadFraction = 1.0;         // 0 = empty trailer, 1 = loaded to legal gross
    double cargoValueUsd = 100'000;
    double truckValueUsd = 165'000;
    double lengthM = 21.9;             // 53 ft trailer + tractor

    double grossMassKg() const;        // 15 t empty to 36.3 t (80,000 lb) loaded
    /** Static rollover threshold in g. Loaded US tractor-semitrailers commonly sit near 0.35 g, up to
     *  ~0.5 g for low, dense loads (UMTRI; Ervin & Mathew 1988); empty units are well above that. */
    double rolloverThresholdG() const;
    /** Fraction of tyre friction a combination achieves in a straight-line emergency stop. 0.55 on dry
     *  asphalt reproduces ~340 ft of braking from 65 mph for a loaded tractor-trailer. */
    double brakeEfficiency() const;
    bool hazmat() const { return cargo == CargoType::HazmatTanker; }
};

struct DriverBehavior {
    double speedMps = 29;              // cruising speed the driver holds
    double headwayS = 3.0;             // time gap to the vehicle ahead
    double curveSpeedCompliance = 0.6; // 1 = slows fully for curves, 0 = ignores them
    double perceptionReactionS = 1.5;  // plus ~0.5 s air-brake lag, added by the model
    bool fatigued = false;             // +0.5 s reaction
    bool distracted = false;           // +1.0 s reaction
    bool usesEngineBrake = true;       // on long downgrades
    bool brakesInCurves = false;       // late braking on curve entry (jackknife precursor)
};

/** A traffic hazard ahead: stopped queue (work zone, signal, crash) or a vehicle braking hard. */
struct TrafficHazard {
    enum class Kind { StoppedQueue, LeadHardBrake } kind = Kind::StoppedQueue;
    double stationM = 0;               // for StoppedQueue: tail of the queue
    double sightDistanceM = 1e9;       // geometric sight limit (crest, curve, buildings)
    double likelihood = 1.0;           // chance the hazard is present when the truck arrives
};

struct ScenarioInput {
    double startStationM = 0;
    double horizonM = 8000;
    Conditions conditions;
    TruckConfig truck;
    DriverBehavior driver;
    std::vector<TrafficHazard> traffic;
    double leadHardBrakeRatePerHour = 0.5;  // background chance of a sudden stop ahead
    double initialBrakeTempC = 60;          // brake drum temperature at startStationM (carried in from earlier grades)
};

struct MechanismScore {
    IncidentType type = IncidentType::None;
    double likelihood = 0;   // 0..1 over the horizon (physics-based score, see README)
    double stationM = 0;     // where it peaks
    double demandRatio = 0;  // demand / capacity at the peak (>1 = beyond the physical limit)
    double speedAtEventMps = 0;
    std::string reason;
};

struct Pose {
    double t = 0;
    glm::dvec3 pos{0};       // tractor reference point (rear axle centre) on the ground
    double yaw = 0;          // tractor heading, rad
    double pitch = 0;
    double roll = 0;         // rad, + = rolling to the right
    double trailerYaw = 0;   // absolute trailer heading, rad
    double trailerRoll = 0;
    double speedMps = 0;
};

struct ActorTrack {
    std::string kind;        // "truck" | "car"
    std::vector<Pose> poses;
};

struct Severity {
    double pFatal = 0, pInjury = 0, pPropertyOnly = 1;
};

struct ScenarioResult {
    std::vector<MechanismScore> mechanisms;  // all five, most likely first
    MechanismScore mostLikely;
    double crashLikelihood = 0;              // any incident over the horizon
    double impactSpeedMps = 0;
    double timeToEventS = 0;                 // from the start station at planned speed
    Severity severity;
    std::vector<ActorTrack> actors;          // [0] = the truck
    double eventTimeS = 0;                   // index into the tracks
    glm::dvec3 eventPos{0};
    std::vector<std::string> notes;
};

/** Speed and brake temperature every 10 m from in.startStationM over the horizon. */
struct BrakeProfile {
    std::vector<double> stationM, speedMps, tempC;
    double tempAt(double s) const;
    double speedAt(double s) const;
};
BrakeProfile brakeProfile(const Road& road, const ScenarioInput& in);

/** Planned speed along the road: driver speed reduced on curves according to compliance. */
double plannedSpeed(const Road& road, const ScenarioInput& in, double s);

/** Effective deceleration available (m/s^2) on a given grade with this truck and surface. */
double brakingDecel(const ScenarioInput& in, double grade);

/** Score all mechanisms along the horizon and pick the most likely (no trajectory). Fast. */
ScenarioResult evaluate(const Road& road, const ScenarioInput& in);

/** evaluate() plus a simulated trajectory and severity for the most likely incident. */
ScenarioResult predict(const Road& road, const ScenarioInput& in);

/** Severity given incident type and speed (illustrative curves, not fitted to crash data). */
Severity severityFor(IncidentType type, double impactSpeedMps, const TruckConfig& truck);

/** Simulate the motion of the truck (and other actors) for a given incident. */
std::vector<ActorTrack> simulate(const Road& road, const ScenarioInput& in, const MechanismScore& m,
                                 double& eventTimeOut, double& impactSpeedOut, double fps = 30.0);

}  // namespace tv::scenario
