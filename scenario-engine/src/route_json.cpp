#include <algorithm>
#include <cmath>

#include "tv/scenario/scenario_json.hpp"

namespace tv::scenario {

using nlohmann::json;

namespace {

constexpr double kFt = 0.3048;

template <typename T>
void opt(const json& j, const char* key, T& out) {
    if (j.contains(key) && !j[key].is_null()) out = j[key].get<T>();
}

double r1(double v) { return std::round(v * 10) / 10; }
double r3(double v) { return std::round(v * 1000) / 1000; }

json mechanismJson(const MechanismScore& m) {
    return {{"type", toString(m.type)},          {"likelihood", r3(m.likelihood)}, {"stationM", std::round(m.stationM)},
            {"demandRatio", r3(m.demandRatio)}, {"speedMps", r1(m.speedAtEventMps)}, {"reason", m.reason}};
}

json costJson(const CostEstimate& c) {
    json lines = json::array();
    for (const auto& l : c.carrierDirect)
        lines.push_back({{"key", l.key}, {"label", l.label}, {"low", std::round(l.low)}, {"expected", std::round(l.expected)},
                         {"high", std::round(l.high)}, {"basis", l.basis}, {"source", l.source}});
    return {{"carrierDirect", lines},
            {"carrierDirectTotal", std::round(c.carrierDirectTotal)},
            {"societal", {{"label", c.societal.label}, {"expected", std::round(c.societal.expected)}, {"source", c.societal.source}}},
            {"expectedCarrierExposure", std::round(c.expectedCarrierExposure)},
            {"expectedSocietalExposure", std::round(c.expectedSocietalExposure)}};
}

json segmentRiskJson(const Route& route, const SegmentRisk& s) {
    const auto& sg = route.segments[s.index];
    json mechs = json::array();
    for (const auto& m : s.mechanisms) mechs.push_back(mechanismJson(m));
    return {{"index", s.index},
            {"name", s.name},
            {"highway", s.highway},
            {"startStationM", std::round(s.startStationM)},
            {"endStationM", std::round(s.endStationM)},
            {"mpStart", r1(s.mpStart)},
            {"mpEnd", r1(s.mpEnd)},
            {"gradePct", r1(s.grade * 100)},
            {"maxGradePct", r1(s.maxGrade * 100)},
            {"minRadiusM", s.minRadiusM > 1e6 ? json(nullptr) : json(std::round(s.minRadiusM))},
            {"elevationStartFt", std::round(s.elevationStartM / kFt)},
            {"elevationEndFt", std::round(s.elevationEndM / kFt)},
            {"surface", toString(s.surface)},
            {"brakeTempInC", std::round(s.brakeTempInC)},
            {"brakeTempPeakC", std::round(s.brakeTempPeakC)},
            {"plannedSpeedMph", r1(s.plannedSpeedMps / kMphToMps)},
            {"top", mechanismJson(s.top)},
            {"mechanisms", mechs},
            {"crashLikelihood", r3(s.crashLikelihood)},
            {"tunnel", sg.tunnel},
            {"escapeRampsMp", sg.escapeRampsMp},
            {"chainStation", sg.chainStation},
            {"truckSpeedLimitMph", sg.truckSpeedLimitMph > 0 ? json(sg.truckSpeedLimitMph) : json(nullptr)},
            {"notes", sg.notes}};
}

}  // namespace

json routeSummary(const Route& r) {
    return {{"id", r.id},
            {"name", r.name},
            {"region", r.region},
            {"highway", r.highway},
            {"direction", r.direction},
            {"vertical", r.vertical},
            {"milepostLabel", r.milepostLabel},
            {"milepostSuffix", r.milepostSuffix},
            {"summary", r.summary},
            {"lengthMi", r1(r.length() / 1609.344)},
            {"segments", r.segments.size()},
            {"hazmatAlternativeId", r.hazmatAlternativeId.empty() ? json(nullptr) : json(r.hazmatAlternativeId)},
            {"sources", r.sources},
            {"start", {{"lat", r.startLatLon.x}, {"lon", r.startLatLon.y}}},
            {"end", {{"lat", r.segments.back().endLatLon.x}, {"lon", r.segments.back().endLatLon.y}}}};
}

json routeDetail(const Route& r, double stepM) {
    json out = routeSummary(r);
    json segs = json::array();
    for (size_t i = 0; i < r.segments.size(); ++i) {
        const auto& s = r.segments[i];
        segs.push_back({{"index", i},
                        {"name", s.name},
                        {"highway", s.highway},
                        {"mpStart", s.mpStart},
                        {"mpEnd", s.mpEnd},
                        {"startStationM", std::round(r.segStartM[i])},
                        {"lengthM", std::round(s.lengthM())},
                        {"gradePct", r1(s.grade * 100)},
                        {"maxGradePct", r1((s.maxGrade != 0 ? s.maxGrade : s.grade) * 100)},
                        {"curveRadiusM", s.curveRadiusM > 0 ? json(s.curveRadiusM) : json(nullptr)},
                        {"tunnel", s.tunnel},
                        {"hazmatProhibited", s.hazmatProhibited},
                        {"chainStation", s.chainStation},
                        {"brakeCheckArea", s.brakeCheckArea},
                        {"escapeRampsMp", s.escapeRampsMp},
                        {"truckSpeedLimitMph", s.truckSpeedLimitMph > 0 ? json(s.truckSpeedLimitMph) : json(nullptr)},
                        {"notes", s.notes},
                        {"end", {{"lat", s.endLatLon.x}, {"lon", s.endLatLon.y}}}});
    }
    out["segmentList"] = segs;
    json profile = json::array();
    for (double s = 0; s <= r.length(); s += stepM) {
        const glm::dvec2 ll = r.latLonAt(s);
        const RoadPoint p = r.road->at(s);
        profile.push_back({{"stationM", std::round(s)},
                           {"lat", ll.x},
                           {"lon", ll.y},
                           {"mp", r1(r.milepostAt(s))},
                           {"elevationFt", std::round(p.p.z / kFt)},
                           {"gradePct", r1(p.grade * 100)}});
    }
    out["profile"] = profile;
    return out;
}

AheadRequest parseAheadRequest(const json& j, const Route& route) {
    AheadRequest q;
    // Reuse the corridor request parser for truck/driver/cost by giving it a minimal scene.
    Scene dummy;
    dummy.id = route.id;
    dummy.road = *route.road;
    dummy.defaults.truck = {CargoType::DryVan, 1.0, 120'000, 165'000};
    dummy.defaults.driver.speedMps = 60 * kMphToMps;
    dummy.defaults.driver.curveSpeedCompliance = 0.6;
    dummy.defaults.leadHardBrakeRatePerHour = 0.3;
    json sub = json::object();
    for (const char* k : {"truck", "driver", "cost", "initialBrakeTempC", "leadHardBrakeRatePerHour"})
        if (j.contains(k)) sub[k] = j[k];
    const ScenarioRequest base = parseRequest(sub, dummy);
    q.base = base.input;
    q.cost = base.cost;

    if (j.contains("position") && j["position"].is_object()) {
        const RouteFix f = locateOnRoute(route, j["position"].value("lat", 0.0), j["position"].value("lon", 0.0));
        q.fromStationM = f.stationM;
    }
    if (j.contains("fromMilepost") && !j["fromMilepost"].is_null()) {
        const double st = route.stationAtMilepost(j["fromMilepost"].get<double>());
        if (st >= 0) q.fromStationM = st;
    }
    opt(j, "fromStationM", q.fromStationM);
    opt(j, "lookaheadM", q.lookaheadM);
    opt(j, "warmupM", q.warmupM);
    q.warmupM = std::clamp(q.warmupM, 0.0, 30'000.0);
    q.fromStationM = std::clamp(q.fromStationM, 0.0, std::max(0.0, route.length() - 50));
    q.lookaheadM = std::clamp(q.lookaheadM, 500.0, 200'000.0);
    if (j.contains("conditions")) {
        const auto& c = j["conditions"];
        if (c.contains("surface")) q.conditions.surface = surfaceFrom(c["surface"].get<std::string>());
        if (c.contains("aboveSnowLine")) q.conditions.aboveSnowLine = surfaceFrom(c["aboveSnowLine"].get<std::string>());
        if (c.contains("snowLineFt") && !c["snowLineFt"].is_null()) q.conditions.snowLineM = c["snowLineFt"].get<double>() * kFt;
        opt(c, "snowLineM", q.conditions.snowLineM);
        opt(c, "visibilityM", q.conditions.visibilityM);
        opt(c, "night", q.conditions.night);
        q.conditions.visibilityM = std::clamp(q.conditions.visibilityM, 10.0, 20'000.0);
    }
    return q;
}

json aheadToJson(const Route& route, const AheadResult& r, const AheadRequest& req) {
    json segs = json::array();
    for (const auto& s : r.segments) segs.push_back(segmentRiskJson(route, s));
    json hz = json::array();
    for (const auto& h : r.hazards) {
        json adv = {{"maxSpeedMph", h.advice.maxSpeedMph > 0 ? json(h.advice.maxSpeedMph) : json(nullptr)},
                    {"engineBrake", h.advice.engineBrake},
                    {"likelihoodAfter", r3(h.advice.likelihoodAfter)},
                    {"actions", h.advice.actions}};
        const glm::dvec2 ll = route.latLonAt(h.segment.top.stationM);
        hz.push_back({{"segment", segmentRiskJson(route, h.segment)},
                      {"mechanism", toString(h.segment.top.type)},
                      {"likelihood", r3(std::max(h.segment.top.likelihood, h.peakLikelihood))},
                      {"endMilepost", r1(h.endMilepost)},
                      {"lastSegmentIndex", h.lastSegmentIndex},
                      {"smoothBraking", h.advice.smoothBraking},
                      {"distanceAheadM", std::round(h.distanceAheadM)},
                      {"distanceAheadMi", r1(h.distanceAheadM / 1609.344)},
                      {"peakDistanceAheadM", std::round(h.peakDistanceAheadM)},
                      {"etaS", std::round(h.etaS)},
                      {"peakMilepost", r1(h.peakMilepost)},
                      {"position", {{"lat", ll.x}, {"lon", ll.y}}},
                      {"headline", h.headline},
                      {"advice", adv},
                      {"severity", {{"pFatal", r3(h.severity.pFatal)}, {"pInjury", r3(h.severity.pInjury)},
                                    {"pPropertyOnly", r3(h.severity.pPropertyOnly)}}},
                      {"cost", costJson(h.cost)},
                      {"scene", {{"sceneId", h.sceneId},
                                 {"startStationM", std::round(h.sceneStartStationM)},
                                 {"initialBrakeTempC", std::round(h.sceneInitialBrakeTempC)},
                                 {"surface", toString(h.segment.surface)}}}});
    }
    json comp = json::array();
    for (const auto& c : r.compliance) comp.push_back({{"code", c.code}, {"message", c.message}, {"milepost", r1(c.milepost)}});
    const glm::dvec2 at = route.latLonAt(r.fromStationM);
    return {{"routeId", route.id},
            {"routeName", route.name},
            {"milepostLabel", route.milepostLabel},
            {"milepostSuffix", route.milepostSuffix},
            {"fromPosition", route.position(r.fromMilepost)},
            {"fromStationM", std::round(r.fromStationM)},
            {"fromMilepost", r1(r.fromMilepost)},
            {"toStationM", std::round(r.toStationM)},
            {"toMilepost", r1(route.milepostAt(r.toStationM))},
            {"position", {{"lat", at.x}, {"lon", at.y}}},
            {"input", inputToJson(req.base)},
            {"conditions", {{"surface", toString(req.conditions.surface)},
                            {"snowLineFt", req.conditions.snowLineM > 0 ? json(std::round(req.conditions.snowLineM / kFt)) : json(nullptr)},
                            {"aboveSnowLine", toString(req.conditions.aboveSnowLine)},
                            {"visibilityM", req.conditions.visibilityM},
                            {"night", req.conditions.night}}},
            {"segments", segs},
            {"hazards", hz},
            {"compliance", comp},
            {"crashLikelihood", r3(r.crashLikelihood)},
            {"brakeTempNowC", std::round(r.brakeTempNowC)},
            {"expectedCarrierExposureUsd", std::round(r.expectedCarrierExposureUsd)},
            {"notes", r.notes}};
}

}  // namespace tv::scenario
