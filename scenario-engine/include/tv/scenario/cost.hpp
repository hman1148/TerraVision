#pragma once

#include <string>
#include <vector>

#include "tv/scenario/physics.hpp"

namespace tv::scenario {

/** Carrier-specific inputs. Defaults are assumptions to be replaced with the fleet's own numbers. */
struct CostInputs {
    double downtimeUsdPerDay = 1'200;   // assumption: lost revenue + rental while the unit is out
    double recoveryMultiplier = 1.0;    // regional towing/recovery price level
};

struct CostLine {
    std::string key;         // truck_damage, cargo_loss, ...
    std::string label;
    double low = 0, expected = 0, high = 0;
    std::string basis;       // how it was computed
    std::string source;      // citation, or "assumption"
};

struct CostEstimate {
    std::vector<CostLine> carrierDirect;     // if the incident happens
    double carrierDirectTotal = 0;
    CostLine societal;                       // FMCSA comprehensive cost, severity-weighted
    double expectedCarrierExposure = 0;      // crash likelihood x carrier direct total
    double expectedSocietalExposure = 0;
    std::vector<std::string> notes;
};

/**
 * FMCSA comprehensive cost per large-truck crash in 2023 dollars (Crash Cost Methodology 2025,
 * Table 3). Comprehensive = economic costs plus quality-adjusted life years; societal, not what the
 * carrier pays.
 */
struct FmcsaCrashCosts {
    static constexpr double kNonInjury = 49'398;
    static constexpr double kInjury = 326'810;
    static constexpr double kFatal = 15'230'414;
};

CostEstimate estimateCost(const ScenarioResult& result, const TruckConfig& truck, const CostInputs& inputs = {});

}  // namespace tv::scenario
