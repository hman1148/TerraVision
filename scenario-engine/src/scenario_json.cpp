#include "tv/scenario/scenario_json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>

namespace tv::scenario {

using nlohmann::json;

namespace {

template <typename T>
void opt(const json& j, const char* key, T& out) {
    if (j.contains(key) && !j[key].is_null()) out = j[key].get<T>();
}

const char* kindName(TrafficHazard::Kind k) {
    return k == TrafficHazard::Kind::StoppedQueue ? "stopped_queue" : "lead_hard_brake";
}

json severityJson(const Severity& s) {
    return {{"pFatal", s.pFatal}, {"pInjury", s.pInjury}, {"pPropertyOnly", s.pPropertyOnly}};
}

json costLineJson(const CostLine& l) {
    return {{"key", l.key},   {"label", l.label},   {"low", std::round(l.low)}, {"expected", std::round(l.expected)},
            {"high", std::round(l.high)}, {"basis", l.basis}, {"source", l.source}};
}

std::string incidentLabel(IncidentType t) {
    switch (t) {
        case IncidentType::None: return "No likely incident";
        case IncidentType::RearEnd: return "Rear-end collision";
        case IncidentType::Rollover: return "Rollover";
        case IncidentType::RunOffRoad: return "Run-off-road";
        case IncidentType::Jackknife: return "Jackknife";
        case IncidentType::Runaway: return "Runaway on downgrade";
    }
    return "";
}

}  // namespace

ScenarioRequest parseRequest(const json& j, const Scene& scene) {
    ScenarioRequest r;
    r.corridorId = scene.id;
    r.input = scene.defaults;
    auto& in = r.input;
    opt(j, "startStationM", in.startStationM);
    opt(j, "horizonM", in.horizonM);
    opt(j, "leadHardBrakeRatePerHour", in.leadHardBrakeRatePerHour);
    opt(j, "initialBrakeTempC", in.initialBrakeTempC);
    in.initialBrakeTempC = std::clamp(in.initialBrakeTempC, 0.0, 900.0);
    in.startStationM = std::clamp(in.startStationM, 0.0, std::max(0.0, scene.road.length() - 100));
    in.horizonM = std::clamp(in.horizonM, 200.0, 20'000.0);

    if (j.contains("conditions")) {
        const auto& c = j["conditions"];
        if (c.contains("surface")) in.conditions.surface = surfaceFrom(c["surface"].get<std::string>());
        opt(c, "visibilityM", in.conditions.visibilityM);
        opt(c, "night", in.conditions.night);
        opt(c, "friction", in.conditions.frictionOverride);
        in.conditions.visibilityM = std::clamp(in.conditions.visibilityM, 10.0, 20'000.0);
        in.conditions.frictionOverride = std::clamp(in.conditions.frictionOverride, 0.0, 1.2);
    }
    if (j.contains("truck")) {
        const auto& t = j["truck"];
        if (t.contains("cargo")) in.truck.cargo = cargoFrom(t["cargo"].get<std::string>());
        opt(t, "loadFraction", in.truck.loadFraction);
        opt(t, "cargoValueUsd", in.truck.cargoValueUsd);
        opt(t, "truckValueUsd", in.truck.truckValueUsd);
        in.truck.loadFraction = std::clamp(in.truck.loadFraction, 0.0, 1.0);
        in.truck.cargoValueUsd = std::clamp(in.truck.cargoValueUsd, 0.0, 50e6);
        in.truck.truckValueUsd = std::clamp(in.truck.truckValueUsd, 0.0, 2e6);
    }
    if (j.contains("driver")) {
        const auto& d = j["driver"];
        opt(d, "speedMps", in.driver.speedMps);
        opt(d, "headwayS", in.driver.headwayS);
        opt(d, "curveSpeedCompliance", in.driver.curveSpeedCompliance);
        opt(d, "perceptionReactionS", in.driver.perceptionReactionS);
        opt(d, "fatigued", in.driver.fatigued);
        opt(d, "distracted", in.driver.distracted);
        opt(d, "usesEngineBrake", in.driver.usesEngineBrake);
        opt(d, "brakesInCurves", in.driver.brakesInCurves);
        in.driver.speedMps = std::clamp(in.driver.speedMps, 2.0, 45.0);
        in.driver.headwayS = std::clamp(in.driver.headwayS, 0.2, 15.0);
        in.driver.perceptionReactionS = std::clamp(in.driver.perceptionReactionS, 0.5, 4.0);
    }
    if (j.contains("traffic") && j["traffic"].is_array()) {
        in.traffic.clear();
        for (const auto& t : j["traffic"]) {
            TrafficHazard h;
            h.kind = t.value("kind", "stopped_queue") == "lead_hard_brake" ? TrafficHazard::Kind::LeadHardBrake
                                                                          : TrafficHazard::Kind::StoppedQueue;
            opt(t, "stationM", h.stationM);
            opt(t, "sightDistanceM", h.sightDistanceM);
            opt(t, "likelihood", h.likelihood);
            h.likelihood = std::clamp(h.likelihood, 0.0, 1.0);
            in.traffic.push_back(h);
        }
    }
    if (j.contains("cost")) {
        opt(j["cost"], "downtimeUsdPerDay", r.cost.downtimeUsdPerDay);
        opt(j["cost"], "recoveryMultiplier", r.cost.recoveryMultiplier);
    }
    return r;
}

json inputToJson(const ScenarioInput& in) {
    json traffic = json::array();
    for (const auto& h : in.traffic)
        traffic.push_back({{"kind", kindName(h.kind)},
                           {"stationM", h.stationM},
                           {"sightDistanceM", h.sightDistanceM > 1e8 ? json(nullptr) : json(h.sightDistanceM)},
                           {"likelihood", h.likelihood}});
    return {{"startStationM", in.startStationM},
            {"horizonM", in.horizonM},
            {"leadHardBrakeRatePerHour", in.leadHardBrakeRatePerHour},
            {"initialBrakeTempC", in.initialBrakeTempC},
            {"conditions",
             {{"surface", toString(in.conditions.surface)},
              {"visibilityM", in.conditions.visibilityM},
              {"night", in.conditions.night},
              {"friction", in.conditions.friction()}}},
            {"truck",
             {{"cargo", toString(in.truck.cargo)},
              {"loadFraction", in.truck.loadFraction},
              {"cargoValueUsd", in.truck.cargoValueUsd},
              {"truckValueUsd", in.truck.truckValueUsd},
              {"grossMassKg", in.truck.grossMassKg()},
              {"rolloverThresholdG", in.truck.rolloverThresholdG()}}},
            {"driver",
             {{"speedMps", in.driver.speedMps},
              {"headwayS", in.driver.headwayS},
              {"curveSpeedCompliance", in.driver.curveSpeedCompliance},
              {"perceptionReactionS", in.driver.perceptionReactionS},
              {"fatigued", in.driver.fatigued},
              {"distracted", in.driver.distracted},
              {"usesEngineBrake", in.driver.usesEngineBrake},
              {"brakesInCurves", in.driver.brakesInCurves}}},
            {"traffic", traffic}};
}

json sceneSummary(const Scene& sc) {
    const glm::dvec2 start = sc.toLatLon(sc.road.points.front().p);
    const glm::dvec2 end = sc.toLatLon(sc.road.points.back().p);
    return {{"id", sc.id},
            {"name", sc.name},
            {"description", sc.description},
            {"terrainSource", sc.terrainSource},
            {"roadName", sc.road.name},
            {"roadClass", toString(sc.road.roadClass)},
            {"lengthM", sc.road.length()},
            {"speedLimitMps", sc.road.speedLimitMps},
            {"start", {{"lat", start.x}, {"lon", start.y}}},
            {"end", {{"lat", end.x}, {"lon", end.y}}},
            {"defaults", inputToJson(sc.defaults)}};
}

json sceneGeometry(const Scene& sc, double step) {
    json pts = json::array();
    for (double s = 0; s <= sc.road.length(); s += step) {
        const RoadPoint rp = sc.road.at(s);
        const glm::dvec2 ll = sc.toLatLon(rp.p);
        pts.push_back({{"s", s}, {"lat", ll.x}, {"lon", ll.y}, {"z", rp.p.z}, {"grade", rp.grade},
                       {"curvature", rp.curvature}, {"headingDeg", rp.heading * 180 / 3.14159265358979}});
    }
    return {{"id", sc.id}, {"points", pts}};
}

json resultToJson(const Scene& sc, const ScenarioRequest& req, const ScenarioResult& r, const CostEstimate& cost) {
    json mechs = json::array();
    for (const auto& m : r.mechanisms) {
        const glm::dvec2 ll = sc.toLatLon(sc.road.at(m.stationM).p);
        mechs.push_back({{"type", toString(m.type)},
                         {"label", incidentLabel(m.type)},
                         {"likelihood", m.likelihood},
                         {"stationM", m.stationM},
                         {"demandRatio", m.demandRatio},
                         {"speedMps", m.speedAtEventMps},
                         {"reason", m.reason},
                         {"location", {{"lat", ll.x}, {"lon", ll.y}}}});
    }
    json lines = json::array();
    for (const auto& l : cost.carrierDirect) lines.push_back(costLineJson(l));

    // Path preview for the map: truck positions every ~0.5 s.
    json path = json::array();
    if (!r.actors.empty()) {
        const auto& poses = r.actors[0].poses;
        for (size_t i = 0; i < poses.size(); i += 15) {
            const glm::dvec2 ll = sc.toLatLon(poses[i].pos);
            path.push_back({{"t", poses[i].t}, {"lat", ll.x}, {"lon", ll.y}, {"speedMps", poses[i].speedMps}});
        }
    }
    const glm::dvec2 ev = sc.toLatLon(r.eventPos);
    return {{"corridor", sceneSummary(sc)},
            {"input", inputToJson(req.input)},
            {"mostLikely",
             {{"type", toString(r.mostLikely.type)},
              {"label", incidentLabel(r.mostLikely.type)},
              {"likelihood", r.mostLikely.likelihood},
              {"stationM", r.mostLikely.stationM},
              {"reason", r.mostLikely.reason},
              {"location", {{"lat", ev.x}, {"lon", ev.y}}}}},
            {"mechanisms", mechs},
            {"crashLikelihood", r.crashLikelihood},
            {"timeToEventS", r.timeToEventS},
            {"distanceToEventM", r.mostLikely.stationM - req.input.startStationM},
            {"impactSpeedMps", r.impactSpeedMps},
            {"severity", severityJson(r.severity)},
            {"cost",
             {{"carrierDirect", lines},
              {"carrierDirectTotal", std::round(cost.carrierDirectTotal)},
              {"societal", cost.carrierDirect.empty() && cost.societal.key.empty() ? json(nullptr) : costLineJson(cost.societal)},
              {"expectedCarrierExposure", std::round(cost.expectedCarrierExposure)},
              {"expectedSocietalExposure", std::round(cost.expectedSocietalExposure)},
              {"notes", cost.notes}}},
            {"path", path},
            {"notes", r.notes}};
}

std::string requestKey(const ScenarioRequest& req) {
    const std::string s = req.corridorId + "|" + inputToJson(req.input).dump() + "|" +
                          std::to_string(req.cost.downtimeUsdPerDay) + "|" + std::to_string(req.cost.recoveryMultiplier);
    char buf[17];
    std::snprintf(buf, sizeof buf, "%016zx", std::hash<std::string>{}(s));
    return buf;
}

}  // namespace tv::scenario
