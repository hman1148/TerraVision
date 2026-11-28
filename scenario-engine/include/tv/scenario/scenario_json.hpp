#pragma once

#include <nlohmann/json.hpp>

#include "tv/scenario/cost.hpp"
#include "tv/scenario/scene.hpp"

namespace tv::scenario {

struct ScenarioRequest {
    std::string corridorId;
    ScenarioInput input;
    CostInputs cost;
};

/**
 * Request JSON (all fields optional except corridorId; anything omitted uses the corridor defaults):
 * { corridorId, startStationM, horizonM,
 *   conditions: { surface, visibilityM, night, friction },
 *   truck: { cargo, loadFraction, cargoValueUsd, truckValueUsd },
 *   driver: { speedMps, headwayS, curveSpeedCompliance, perceptionReactionS, fatigued, distracted,
 *             usesEngineBrake, brakesInCurves },
 *   traffic: [ { kind: "stopped_queue"|"lead_hard_brake", stationM, sightDistanceM, likelihood } ],
 *   cost: { downtimeUsdPerDay, recoveryMultiplier } }
 */
ScenarioRequest parseRequest(const nlohmann::json& j, const Scene& scene);

nlohmann::json inputToJson(const ScenarioInput& in);
nlohmann::json sceneSummary(const Scene& scene);
/** Centreline as lat/lon with station, elevation, grade and curvature every `stepM` metres. */
nlohmann::json sceneGeometry(const Scene& scene, double stepM);
nlohmann::json resultToJson(const Scene& scene, const ScenarioRequest& req, const ScenarioResult& r,
                            const CostEstimate& cost);

/** Stable hash of a request, for caching renders. */
std::string requestKey(const ScenarioRequest& req);

}  // namespace tv::scenario

#include "tv/scenario/route.hpp"

namespace tv::scenario {

nlohmann::json routeSummary(const Route& route);
/** Segments plus the profile (lat/lon, milepost, elevation, grade) every `stepM` metres. */
nlohmann::json routeDetail(const Route& route, double stepM);

/**
 * Road-ahead request JSON:
 * { routeId, fromStationM | fromMilepost | position: {lat, lon}, lookaheadM,
 *   conditions: { surface, snowLineFt | snowLineM, aboveSnowLine, visibilityM, night },
 *   truck: {...}, driver: {...}, initialBrakeTempC, cost: {...} }      (truck/driver as in parseRequest)
 */
AheadRequest parseAheadRequest(const nlohmann::json& j, const Route& route);
nlohmann::json aheadToJson(const Route& route, const AheadResult& r, const AheadRequest& req);

}  // namespace tv::scenario
