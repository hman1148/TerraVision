#include "tv/scenario/dataset.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <random>

#include "tv/scenario/cost.hpp"
#include "tv/scenario/scene.hpp"

namespace tv::scenario {

namespace {

struct Sampler {
    std::mt19937 rng;
    explicit Sampler(uint32_t seed) : rng(seed) {}
    double u(double a = 0, double b = 1) { return std::uniform_real_distribution<double>(a, b)(rng); }
    double n(double m, double sd) { return std::normal_distribution<double>(m, sd)(rng); }
    bool p(double prob) { return u() < prob; }
    double logU(double a, double b) { return std::exp(u(std::log(a), std::log(b))); }
    template <typename T>
    T pick(std::initializer_list<std::pair<T, double>> items) {
        double r = u(), acc = 0;
        for (const auto& [v, w] : items) {
            acc += w;
            if (r <= acc) return v;
        }
        return items.begin()->first;
    }
};

Road randomRoad(Sampler& s, double& longestDowngradeM, double& steepestDowngrade) {
    std::vector<AlignmentElement> el;
    el.push_back({s.u(400, 2500), 0, 0});
    const int curves = static_cast<int>(s.u(1, 4));
    for (int i = 0; i < curves; ++i) {
        el.push_back({0, s.logU(45, 2500), (s.p(0.5) ? 1 : -1) * s.u(15, 110)});
        el.push_back({s.u(200, 2000), 0, 0});
    }
    // Grade: mostly gentle; a share of long mountain descents.
    const bool mountain = s.p(0.22);
    const double g = mountain ? -s.u(0.03, 0.08) : s.n(0, 0.015);
    const double gradeLen = mountain ? s.u(1500, 9000) : 1e9;
    const double z0 = 1500;
    longestDowngradeM = g < -0.03 ? std::min(gradeLen, 1e5) : 0;
    steepestDowngrade = std::max(0.0, -g);
    return buildRoadFromAlignment("synthetic", {0, 0}, 0, el, [=](double st) {
        return st < gradeLen ? z0 + g * st : z0 + g * gradeLen;
    }, 4.0);
}

}  // namespace

DatasetSummary writeDataset(std::ostream& out, const DatasetOptions& opt) {
    Sampler s(opt.seed);
    DatasetSummary sum;
    out << std::fixed << std::setprecision(4);
    out << "surface,friction,visibility_m,night,cargo,load_fraction,gross_mass_kg,rollover_threshold_g,"
           "speed_mph,headway_s,curve_compliance,fatigued,distracted,engine_brake,brakes_in_curves,"
           "min_radius_m,max_planned_lateral_g,steepest_downgrade_pct,downgrade_length_m,"
           "queue_ahead,queue_sight_m,lead_brake_hazard,"
           "outcome,impact_speed_mph,severity,carrier_cost_usd,societal_cost_usd\n";

    for (int row = 0; row < opt.count; ++row) {
        double dgLen, dgSteep;
        const Road road = randomRoad(s, dgLen, dgSteep);

        ScenarioInput in;
        in.startStationM = 0;
        in.horizonM = std::min(road.length() - 10, 9000.0);
        in.conditions.surface = s.pick<Surface>({{Surface::Dry, 0.55}, {Surface::Wet, 0.25}, {Surface::Snow, 0.12}, {Surface::Ice, 0.08}});
        in.conditions.visibilityM = s.p(0.1) ? s.u(40, 300) : 10'000;
        in.conditions.night = s.p(0.3);
        in.truck.cargo = s.pick<CargoType>({{CargoType::DryVan, 0.4}, {CargoType::Reefer, 0.15}, {CargoType::Flatbed, 0.12},
                                            {CargoType::Tanker, 0.08}, {CargoType::HazmatTanker, 0.05}, {CargoType::Empty, 0.2}});
        in.truck.loadFraction = in.truck.cargo == CargoType::Empty ? 0 : s.u(0.3, 1.0);
        in.truck.cargoValueUsd = in.truck.cargo == CargoType::Empty ? 0 : s.logU(15'000, 400'000);
        in.truck.truckValueUsd = s.u(80'000, 200'000);
        in.driver.speedMps = s.u(40, 75) * kMphToMps;
        in.driver.headwayS = std::clamp(std::exp(s.n(std::log(2.5), 0.5)), 0.5, 8.0);
        in.driver.curveSpeedCompliance = s.u(0, 1);
        in.driver.fatigued = s.p(0.15);
        in.driver.distracted = s.p(0.12);
        in.driver.usesEngineBrake = s.p(0.8);
        in.driver.brakesInCurves = s.p(0.15);
        const bool queue = s.p(0.3);
        const double queueSight = s.u(50, 600);
        if (queue) in.traffic.push_back({TrafficHazard::Kind::StoppedQueue, s.u(500, in.horizonM), queueSight, 1.0});
        const bool leadBrake = s.p(0.2);
        if (leadBrake) in.traffic.push_back({TrafficHazard::Kind::LeadHardBrake, s.u(300, in.horizonM), 1e9, 1.0});

        // Features the planner would compute before the trip.
        double minR = 1e9, maxLat = 0;
        for (double st = 0; st < in.horizonM; st += 20) {
            const RoadPoint rp = road.at(st);
            const double k = std::abs(rp.curvature);
            if (k > 1e-5) minR = std::min(minR, 1 / k);
            const double v = plannedSpeed(road, in, st);
            maxLat = std::max(maxLat, (v * v * k - kG * rp.superelevation) / kG);
        }

        // The "actual" world: perturb what nobody measures exactly, then realise the outcome.
        ScenarioInput actual = in;
        actual.conditions.frictionOverride = std::clamp(in.conditions.friction() * s.n(1, 0.12), 0.05, 1.0);
        actual.driver.perceptionReactionS = std::clamp(in.driver.perceptionReactionS * std::exp(s.n(0, 0.25)), 0.7, 4.0);
        actual.driver.speedMps = std::max(5.0, in.driver.speedMps + s.n(0, 1.5));
        actual.driver.curveSpeedCompliance = std::clamp(in.driver.curveSpeedCompliance + s.n(0, 0.15), 0.0, 1.0);
        for (auto& t : actual.traffic) t.sightDistanceM = std::max(20.0, t.sightDistanceM * std::exp(s.n(0, 0.2)));
        const ScenarioResult r = evaluate(road, actual);

        // Each mechanism fires with its likelihood; the earliest along the road is the outcome.
        IncidentType outcome = IncidentType::None;
        double first = 1e18, speed = 0;
        for (const auto& m : r.mechanisms) {
            if (m.likelihood > 0.01 && s.p(m.likelihood) && m.stationM < first) {
                first = m.stationM;
                outcome = m.type;
                speed = m.speedAtEventMps;
                if (m.type == IncidentType::RearEnd && m.demandRatio > 1)
                    speed *= std::sqrt(std::max(0.05, 1 - 1 / m.demandRatio));  // impact after partial braking
            }
        }

        std::string severity = "none";
        double carrier = 0, societal = 0;
        if (outcome != IncidentType::None) {
            const Severity sev = severityFor(outcome, speed, in.truck);
            const double d = s.u();
            severity = d < sev.pFatal ? "fatal" : d < sev.pFatal + sev.pInjury ? "injury" : "property_only";
            ScenarioResult realised = r;
            realised.mostLikely.type = outcome;
            realised.impactSpeedMps = speed;
            realised.severity = {severity == "fatal" ? 1.0 : 0, severity == "injury" ? 1.0 : 0,
                                 severity == "property_only" ? 1.0 : 0};
            realised.crashLikelihood = 1;
            const CostEstimate c = estimateCost(realised, in.truck);
            carrier = c.carrierDirectTotal;
            societal = c.societal.expected;
        }

        out << toString(in.conditions.surface) << ',' << in.conditions.friction() << ',' << in.conditions.visibilityM << ','
            << in.conditions.night << ',' << toString(in.truck.cargo) << ',' << in.truck.loadFraction << ','
            << in.truck.grossMassKg() << ',' << in.truck.rolloverThresholdG() << ',' << in.driver.speedMps / kMphToMps << ','
            << in.driver.headwayS << ',' << in.driver.curveSpeedCompliance << ',' << in.driver.fatigued << ','
            << in.driver.distracted << ',' << in.driver.usesEngineBrake << ',' << in.driver.brakesInCurves << ','
            << std::min(minR, 1e5) << ',' << maxLat << ',' << dgSteep * 100 << ',' << dgLen << ',' << queue << ','
            << (queue ? queueSight : 0) << ',' << leadBrake << ',' << toString(outcome) << ',' << speed / kMphToMps << ','
            << severity << ',' << std::round(carrier) << ',' << std::round(societal) << '\n';
        sum.rows++;
        sum.byOutcome[static_cast<int>(outcome)]++;
    }
    return sum;
}

}  // namespace tv::scenario
