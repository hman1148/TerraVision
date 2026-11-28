#pragma once

// Long-haul routes over mountain passes, and "road ahead" risk for a truck on them.
//
// A Route is a sequence of segments (milepost range, grade, curvature, tunnels, escape ramps, hazmat
// rules) taken from published sources. The engine builds a road profile from it and scores each
// segment ahead of the truck with the same demand-vs-capacity physics as the showcase corridors,
// carrying brake temperature from one segment to the next (a long climb cools the brakes; a long
// descent heats them for the next one). Profiles are approximate: grades and lengths come from
// DOT documents and published references, not from surveyed alignments (see `sources`).

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "tv/scenario/cost.hpp"
#include "tv/scenario/physics.hpp"
#include "tv/scenario/road.hpp"
#include "tv/scenario/scene.hpp"

namespace tv::scenario {

struct RouteSegment {
    std::string name;
    std::string highway;          // "I-70 WB", "US-6 WB", ...
    double mpStart = 0, mpEnd = 0; // mileposts (or miles from the route's reference point; see Route::milepostLabel)
    double grade = 0;             // mean grade in the direction of travel (-0.07 = 7% downhill)
    double maxGrade = 0;          // steepest pitch, if steeper than the mean (signed like grade); 0 = uniform
    double curveRadiusM = 0;      // typical curve radius; 0 = essentially straight
    int curves = 0;
    double curveDeltaDeg = 25;    // deflection of each curve
    bool tunnel = false;          // dry pavement regardless of weather
    bool hazmatProhibited = false;
    bool chainStation = false;
    bool brakeCheckArea = false;
    std::vector<double> escapeRampsMp;
    double truckSpeedLimitMph = 0;   // posted truck limit or advisory, 0 = none recorded
    double queueLikelihood = 0;      // chance of stopped traffic near the end of the segment (metering, exits, chain-ups)
    std::string notes;
    glm::dvec2 endLatLon{0};         // approximate (lat, lon) at the end of the segment
    double lengthM() const;
};

struct Route {
    std::string id, name, region, highway, direction;
    std::string milepostLabel = "MP";          // position prefix: "MP" or "mile"
    std::string milepostSuffix;                // e.g. "past Tejon Summit" when there are no usable mileposts
    std::string summary;
    std::vector<std::string> sources;
    std::string vertical;                      // who this route matters to, e.g. "hazmat-tanker"
    std::string hazmatAlternativeId;           // route hazmat loads must take instead, if any
    double startElevationM = 0;
    glm::dvec2 startLatLon{0};
    std::vector<RouteSegment> segments;

    // Derived (buildRoute)
    std::vector<double> segStartM;             // station where each segment begins
    std::shared_ptr<const Road> road;

    double length() const { return road ? road->length() : 0; }
    int segmentAt(double stationM) const;
    double milepostAt(double stationM) const;
    double stationAtMilepost(double mp) const;
    glm::dvec2 latLonAt(double stationM) const;
    double elevationAt(double stationM) const;
    /** "MP 212.7" or "mile 6.5 past Tejon Summit". */
    std::string position(double milepost) const;
};

std::vector<std::string> routeIds();
/** Built and cached. Throws std::out_of_range for unknown ids. */
std::shared_ptr<const Route> loadRoute(const std::string& id);

/** Nearest station to a GPS position; offsetM is the distance from the route line. */
struct RouteFix {
    double stationM = 0, offsetM = 1e9, milepost = 0;
    int segment = 0;
};
RouteFix locateOnRoute(const Route& route, double lat, double lon);

/** Weather along the route: one surface below the snow line and another above it. */
struct RouteConditions {
    Surface surface = Surface::Dry;
    double snowLineM = 0;                  // 0 = no snow line
    Surface aboveSnowLine = Surface::Snow;
    double visibilityM = 10000;
    bool night = false;
};

struct AheadRequest {
    double fromStationM = 0;
    double lookaheadM = 40'000;
    /** Road already driven before fromStationM to warm the brakes up from (live trucks): 0 = start cold. */
    double warmupM = 0;
    ScenarioInput base;                    // truck, driver (speed, headway, engine brake, ...)
    RouteConditions conditions;
    CostInputs cost;
};

struct SegmentRisk {
    int index = 0;
    std::string name, highway;
    double startStationM = 0, endStationM = 0, mpStart = 0, mpEnd = 0;
    double grade = 0, maxGrade = 0, minRadiusM = 0, elevationStartM = 0, elevationEndM = 0;
    Surface surface = Surface::Dry;
    double brakeTempInC = 0, brakeTempPeakC = 0;
    double plannedSpeedMps = 0;
    MechanismScore top;                    // most likely mechanism on this segment
    std::vector<MechanismScore> mechanisms;
    double crashLikelihood = 0;
};

struct Advice {
    double maxSpeedMph = 0;                // 0 = no safe speed found below the current one
    bool engineBrake = false;              // needs the engine brake on
    bool smoothBraking = false;            // needs braking finished before curves
    double likelihoodAfter = 0;
    std::vector<std::string> actions;      // dispatcher-facing steps, most important first
};

struct Hazard {
    SegmentRisk segment;                   // the first segment of the hazard
    int lastSegmentIndex = 0;              // hazards continuing over adjacent segments are merged
    double endMilepost = 0;
    double peakLikelihood = 0;
    double distanceAheadM = 0;             // from the truck to the segment start (0 = already on it)
    double peakDistanceAheadM = 0;         // to where the mechanism peaks
    double etaS = 0;                       // to the segment start at the expected speed
    double peakMilepost = 0;
    std::string headline;                  // one-sentence dispatcher summary
    Advice advice;
    CostEstimate cost;
    Severity severity;
    std::string sceneId;                   // 3D scene for /predict and the renderer
    double sceneStartStationM = 0;         // where the truck enters that scene
    double sceneInitialBrakeTempC = 60;
};

struct Compliance {
    std::string code;                      // "hazmat_tunnel", "chain_law", "truck_speed"
    std::string message;
    double milepost = 0;
};

struct AheadResult {
    double fromStationM = 0, fromMilepost = 0, toStationM = 0;
    std::vector<SegmentRisk> segments;     // every segment in the window, in order
    std::vector<Hazard> hazards;           // segments worth a dispatcher's attention, soonest first
    std::vector<Compliance> compliance;
    double crashLikelihood = 0;            // any incident in the window
    double brakeTempNowC = 0;              // estimated brake temperature at the start of the window
    double expectedCarrierExposureUsd = 0; // sum over hazards of likelihood x carrier direct cost
    std::vector<std::string> notes;
};

/** Hazards are segments whose top mechanism reaches `hazardThreshold`. */
AheadResult assessRoadAhead(const Route& route, const AheadRequest& req, double hazardThreshold = 0.15);

/** Scene id for the stretch of route around a station: "route:<routeId>:<metres>". */
std::string routeSceneId(const std::string& routeId, double centreStationM);
/** Builds the 3D scene for a route scene id (alpine terrain shaped around the real profile). */
std::shared_ptr<const Scene> loadRouteScene(const std::string& sceneId);
bool isRouteSceneId(const std::string& id);

const char* mechanismPhrase(IncidentType t);

}  // namespace tv::scenario
