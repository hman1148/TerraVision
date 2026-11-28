#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "tv/scenario/physics.hpp"
#include "tv/scenario/road.hpp"

namespace tv::scenario {

/** Regular elevation grid in the scene's local ENU frame. */
struct Heightfield {
    int nx = 0, ny = 0;
    double cell = 10;
    glm::dvec2 origin{0};       // world position of sample (0,0)
    std::vector<float> z;       // row-major, ny rows of nx

    double heightAt(double x, double y) const;  // bilinear, clamped at the edges
    glm::dvec3 normalAt(double x, double y) const;
    double width() const { return (nx - 1) * cell; }
    double depth() const { return (ny - 1) * cell; }
};

/** A road alignment element: straight tangent or circular arc (+ angle = turn left). */
struct AlignmentElement {
    double lengthM = 0;        // tangent length; ignored for arcs
    double radiusM = 0;        // 0 = tangent
    double deltaDeg = 0;       // arc angle, + left / - right
};

Road buildRoadFromAlignment(const std::string& name, glm::dvec2 start, double startHeadingRad,
                            const std::vector<AlignmentElement>& elements,
                            const std::function<double(double)>& elevation, double spacing = 2.0);

enum class Biome { Alpine, Plains, Hills, Urban };

struct Building {
    glm::dvec2 center{0};
    double width = 20, depth = 20, height = 20, yaw = 0;
    glm::vec3 color{0.6f};
};

struct Tree {
    glm::dvec3 pos{0};
    double height = 10;
};

struct Scene {
    std::string id, name, description;
    std::string terrainSource = "synthetic";   // "synthetic" | "usgs-3dep" | ...
    double lat0 = 0, lon0 = 0;                 // geo anchor of the local origin
    Biome biome = Biome::Plains;
    Heightfield terrain;
    Road road;
    std::vector<Building> buildings;
    std::vector<Tree> trees;
    std::optional<glm::dvec2> river;           // x-range of a river channel under a bridge (for colouring)
    ScenarioInput defaults;                    // conditions, truck, driver and traffic for the showcase

    glm::dvec2 toLatLon(const glm::dvec3& p) const;
    /** Height of the ground (road surface on the paved area, terrain elsewhere). */
    double groundAt(double x, double y) const;
};

/** A scene with generated terrain (and trees) shaped around an existing road. */
Scene sceneAroundRoad(std::string id, std::string name, std::string description, Road road, Biome biome, double lat0,
                      double lon0, uint32_t seed, int treeCount);

/** Showcase corridors: ids, in display order. */
std::vector<std::string> corridorIds();

/** Build (or return the cached) scene for a corridor id or a route scene id ("route:<route>:<station>"). Throws std::out_of_range for unknown ids. */
std::shared_ptr<const Scene> loadScene(const std::string& id);

/** Snap actor poses to the ground (terrain off-road, road surface on it, bridge deck on bridges). */
void groundActors(const Scene& scene, std::vector<ActorTrack>& actors);

// ------------------------------------------------------------------ real-world data loaders

/**
 * Elevation from a GeoTIFF (e.g. USGS 3DEP 1/3 arc-second) via GDAL, resampled to the scene grid
 * around (lat0, lon0). Only available when built with TV_WITH_GDAL.
 */
bool loadGeoTiffTerrain(const std::string& path, Scene& scene, double extentM, double cellM, std::string& error);

/**
 * Building footprints from an OpenStreetMap GeoJSON export (Overpass "building" ways as Polygons).
 * Height from `height`, else `building:levels` x 3.2 m, else 10 m. Returns the number loaded.
 */
int loadOsmBuildings(const std::string& path, Scene& scene, std::string& error);

}  // namespace tv::scenario
