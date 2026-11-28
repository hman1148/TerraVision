#include "tv/scenario/cost.hpp"

#include <algorithm>
#include <cmath>

namespace tv::scenario
{

    namespace
    {

        constexpr const char *kFmcsa =
            "FMCSA Crash Cost Methodology 2025, Table 3 (2023 dollars): large truck $49,398 non-injury, "
            "$326,810 injury, $15,230,414 fatal";
        constexpr const char *kAssumption = "assumption (configurable)";

        struct TypeFactors
        {
            double truckDamage; // fraction of truck value
            double cargoLoss;   // fraction of cargo value
            double recoveryUsd; // towing, heavy recovery, scene work
            double downtimeDays;
        };

        TypeFactors factorsFor(IncidentType t, double impactMps)
        {
            const double mphv = impactMps / kMphToMps;
            switch (t)
            {
            case IncidentType::RearEnd:
                return {std::clamp(0.08 + 0.008 * mphv, 0.08, 0.6), std::clamp(0.02 + 0.003 * mphv, 0.02, 0.25), 6'000, 7};
            case IncidentType::Rollover:
                return {0.85, 0.75, 45'000, 30};
            case IncidentType::RunOffRoad:
                return {std::clamp(0.2 + 0.006 * mphv, 0.2, 0.7), 0.35, 25'000, 14};
            case IncidentType::Jackknife:
                return {0.35, 0.25, 18'000, 12};
            case IncidentType::Runaway:
                return {0.95, 0.85, 60'000, 45};
            case IncidentType::None:
                return {0, 0, 0, 0};
            }
            return {0, 0, 0, 0};
        }

        CostLine line(std::string key, std::string label, double expected, double lowF, double highF, std::string basis,
                      std::string source)
        {
            return {std::move(key), std::move(label), expected * lowF, expected, expected * highF, std::move(basis),
                    std::move(source)};
        }

    } // namespace

    CostEstimate estimateCost(const ScenarioResult &r, const TruckConfig &truck, const CostInputs &in)
    {
        CostEstimate e;
        const IncidentType type = r.mostLikely.type;
        if (type == IncidentType::None)
        {
            e.notes.push_back("No likely incident on this stretch, so no cost is attached.");
            return e;
        }
        const TypeFactors f = factorsFor(type, r.impactSpeedMps);

        e.carrierDirect.push_back(line("truck_damage", "Truck damage", truck.truckValueUsd * f.truckDamage, 0.6, 1.25,
                                       "truck value x damage share for this kind of crash and impact speed", kAssumption));

        double cargoShare = f.cargoLoss;
        if (truck.cargo == CargoType::Reefer)
            cargoShare = std::min(1.0, cargoShare + 0.2); // spoils once the unit stops
        const double cargo = truck.cargo == CargoType::Empty ? 0 : truck.cargoValueUsd * cargoShare;
        e.carrierDirect.push_back(line("cargo_loss", "Cargo loss", cargo, 0.5, 1.3,
                                       "cargo value x loss share (refrigerated loads spoil when the unit stops)", kAssumption));

        const bool spillProne = type != IncidentType::RearEnd;
        if (truck.hazmat() && spillProne)
        {
            e.carrierDirect.push_back(line("hazmat_cleanup", "Hazmat cleanup and remediation", 1'500'000, 0.6, 1.7,
                                           "chemical release: remediation, monitoring and legal costs",
                                           "insurance-industry estimate of $1M-$2.5M+ per chemical spill"));
        }
        else if (spillProne)
        {
            e.carrierDirect.push_back(line("fuel_spill", "Fuel spill cleanup", 15'000, 0.5, 3.0,
                                           "diesel release from ruptured saddle tanks",
                                           "Heavy Duty Trucking: average fuel-spill incident about $15,000"));
        }

        e.carrierDirect.push_back(line("recovery", "Towing and recovery", f.recoveryUsd * in.recoveryMultiplier, 0.6, 1.8,
                                       "heavy recovery, scene work, storage", kAssumption));
        e.carrierDirect.push_back(line("downtime", "Downtime", f.downtimeDays * in.downtimeUsdPerDay, 0.6, 1.6,
                                       std::to_string(static_cast<int>(f.downtimeDays)) + " days out of service", kAssumption));

        for (const auto &l : e.carrierDirect)
            e.carrierDirectTotal += l.expected;

        const Severity &s = r.severity;
        const double societal =
            s.pPropertyOnly * FmcsaCrashCosts::kNonInjury + s.pInjury * FmcsaCrashCosts::kInjury + s.pFatal * FmcsaCrashCosts::kFatal;
        e.societal = line("societal", "Injury, fatality and delay (societal)", societal, 0.5, 2.0,
                          "severity-weighted FMCSA comprehensive crash cost", kFmcsa);

        e.expectedCarrierExposure = r.crashLikelihood * e.carrierDirectTotal;
        e.expectedSocietalExposure = r.crashLikelihood * societal;
        e.notes.push_back("Carrier costs assume the incident happens. Exposure multiplies them by the likelihood.");
        e.notes.push_back(
            "Societal cost is FMCSA's comprehensive figure (medical, productivity, quality of life, delay); liability "
            "settlements are a share of it, not the whole.");
        return e;
    }

} // namespace tv::scenario
