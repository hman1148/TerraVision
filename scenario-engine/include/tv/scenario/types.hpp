#pragma once

#include <array>
#include <stdexcept>
#include <string>

namespace tv::scenario {

constexpr double kG = 9.80665;
constexpr double kMphToMps = 0.44704;

enum class Surface { Dry, Wet, Snow, Ice };

/**
 * Peak tyre-road friction used for braking and cornering. Mid-range values from published
 * ranges: dry asphalt ~0.75 (sliding) to 0.8-0.9 (peak); wet asphalt 0.45-0.6; packed snow
 * 0.2-0.33; ice ~0.10 (SAE 960959). Truck tyres achieve less than car tyres, which the truck
 * model accounts for with a separate brake-efficiency factor.
 */
inline double frictionFor(Surface s) {
    switch (s) {
        case Surface::Dry: return 0.75;
        case Surface::Wet: return 0.50;
        case Surface::Snow: return 0.25;
        case Surface::Ice: return 0.10;
    }
    return 0.75;
}

enum class CargoType { DryVan, Reefer, Flatbed, Tanker, HazmatTanker, Empty };

enum class IncidentType { None, RearEnd, Rollover, RunOffRoad, Jackknife, Runaway };

constexpr std::array<IncidentType, 5> kIncidentTypes = {
    IncidentType::RearEnd, IncidentType::Rollover, IncidentType::RunOffRoad,
    IncidentType::Jackknife, IncidentType::Runaway};

enum class RoadClass { RuralInterstate, UrbanInterstate, UrbanArterial, RuralTwoLane, Ramp };

// ------------------------------------------------------------------ string conversions (JSON, CSV)

inline const char* toString(Surface s) {
    switch (s) {
        case Surface::Dry: return "dry";
        case Surface::Wet: return "wet";
        case Surface::Snow: return "snow";
        case Surface::Ice: return "ice";
    }
    return "dry";
}

inline Surface surfaceFrom(const std::string& v) {
    if (v == "dry") return Surface::Dry;
    if (v == "wet") return Surface::Wet;
    if (v == "snow") return Surface::Snow;
    if (v == "ice") return Surface::Ice;
    throw std::invalid_argument("unknown surface: " + v);
}

inline const char* toString(CargoType c) {
    switch (c) {
        case CargoType::DryVan: return "dry_van";
        case CargoType::Reefer: return "reefer";
        case CargoType::Flatbed: return "flatbed";
        case CargoType::Tanker: return "tanker";
        case CargoType::HazmatTanker: return "hazmat_tanker";
        case CargoType::Empty: return "empty";
    }
    return "dry_van";
}

inline CargoType cargoFrom(const std::string& v) {
    if (v == "dry_van") return CargoType::DryVan;
    if (v == "reefer") return CargoType::Reefer;
    if (v == "flatbed") return CargoType::Flatbed;
    if (v == "tanker") return CargoType::Tanker;
    if (v == "hazmat_tanker") return CargoType::HazmatTanker;
    if (v == "empty") return CargoType::Empty;
    throw std::invalid_argument("unknown cargo type: " + v);
}

inline const char* toString(IncidentType t) {
    switch (t) {
        case IncidentType::None: return "none";
        case IncidentType::RearEnd: return "rear_end";
        case IncidentType::Rollover: return "rollover";
        case IncidentType::RunOffRoad: return "run_off_road";
        case IncidentType::Jackknife: return "jackknife";
        case IncidentType::Runaway: return "runaway";
    }
    return "none";
}

inline const char* toString(RoadClass r) {
    switch (r) {
        case RoadClass::RuralInterstate: return "rural_interstate";
        case RoadClass::UrbanInterstate: return "urban_interstate";
        case RoadClass::UrbanArterial: return "urban_arterial";
        case RoadClass::RuralTwoLane: return "rural_two_lane";
        case RoadClass::Ramp: return "ramp";
    }
    return "rural_interstate";
}

}  // namespace tv::scenario
