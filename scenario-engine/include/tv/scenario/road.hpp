#pragma once

#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "tv/scenario/types.hpp"

namespace tv::scenario {

/** A sample along the road centreline. World frame: local ENU metres (x east, y north, z up). */
struct RoadPoint {
    double s = 0;            // station: distance along the road, m
    glm::dvec3 p{0};         // centreline position
    double heading = 0;      // radians, 0 = +x (east), counter-clockwise
    double grade = 0;        // dz/ds (0.06 = 6% uphill in the direction of travel)
    double curvature = 0;    // 1/m, + = turning left
    double superelevation = 0;
    bool bridge = false;     // deck above terrain (not carved into it)
};

/** Travel direction is increasing station. */
class Road {
public:
    std::string name;
    RoadClass roadClass = RoadClass::RuralInterstate;
    double laneWidth = 3.7;
    int lanesPerDirection = 2;
    double shoulder = 3.0;
    double speedLimitMps = 65 * kMphToMps;

    std::vector<RoadPoint> points;   // evenly spaced (see spacing())

    double length() const { return points.empty() ? 0 : points.back().s; }
    double spacing() const { return points.size() < 2 ? 1 : points[1].s - points[0].s; }

    /** Linearly interpolated sample at station s (clamped to the road). */
    RoadPoint at(double s) const;

    /** Unit vector pointing to the left of travel at station s (horizontal). */
    glm::dvec3 left(double s) const;

    /** World position at station s, lateral offset d (+ left), on the road surface. */
    glm::dvec3 surfacePoint(double s, double d) const;

    /** Half width of paved surface in the travel direction (lanes + shoulder). */
    double halfWidth() const { return lanesPerDirection * laneWidth + shoulder; }

    /** Minimum curve radius within [s0, s1], m (infinity on tangents). */
    double minRadius(double s0, double s1) const;
};

/**
 * Builds a road from horizontal control points (smoothed with a centripetal Catmull-Rom spline,
 * resampled every `spacing` metres) and an elevation function z(s). Grade and curvature are derived
 * from the resampled geometry, and curves get superelevation up to `maxSuperelevation`.
 */
Road buildRoad(const std::string& name, const std::vector<glm::dvec2>& control,
               const std::function<double(double s)>& elevation, double spacing = 2.0,
               double maxSuperelevation = 0.06);

}  // namespace tv::scenario
