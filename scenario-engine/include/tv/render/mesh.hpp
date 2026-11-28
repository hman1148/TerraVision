#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "tv/scenario/physics.hpp"
#include "tv/scenario/scene.hpp"

namespace tv::render {

struct Vertex {
    float pos[3];
    float normal[3];
    uint8_t color[4];   // sRGB + alpha
};

struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;

    uint32_t add(const glm::vec3& p, const glm::vec3& n, const glm::vec4& c);
    void tri(uint32_t a, uint32_t b, uint32_t c) { indices.insert(indices.end(), {a, b, c}); }
    void quad(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d, const glm::vec4& col);
    /** Box from local min/max, transformed by `m`. */
    void box(const glm::mat4& m, const glm::vec3& mn, const glm::vec3& mx, const glm::vec4& col);
    /** Cylinder along local axis (x: 0, y: 1, z: 2), transformed by `m`. */
    void cylinder(const glm::mat4& m, const glm::vec3& center, float radius, float length, int axis, int segments,
                  const glm::vec4& col);
    void cone(const glm::vec3& base, float radius, float height, int segments, const glm::vec4& col);
    void append(const MeshData& other);
    bool empty() const { return indices.empty(); }
};

/** Everything static in a scene, relative to `origin` (keeps float precision near the action). */
struct StaticScene {
    glm::dvec3 origin{0};
    MeshData terrainFine, terrainCoarse, road, markings, structures, steel, buildings, rooftop, conifers, broadleaf, water;
};

struct LookOptions {
    tv::scenario::Surface surface = tv::scenario::Surface::Dry;
    bool night = false;
};

StaticScene buildStaticScene(const tv::scenario::Scene& scene, const glm::dvec3& origin, double fineRadiusM,
                             const LookOptions& look);

/** Vehicle models in local coordinates: x forward, y left, z up; origin at the rear axle on the ground. */
/** Painted body panels of the tractor (cab, hood, fairings). */
MeshData tractorPaint();
/** Everything else on the tractor: chassis, chrome, glass, tyres. */
MeshData tractorTrim();
/** Head, marker and tail lights (drawn emissive). */
MeshData tractorLights();
/** Origin at the kingpin; the trailer extends toward -x. */
MeshData trailerMesh(tv::scenario::CargoType cargo);
MeshData trailerLights();
MeshData carMesh(const glm::vec4& color);
MeshData carLights();

MeshData markerMesh(float radius);
/** Soft contact shadow under a vehicle body spanning local x in [x0, x1]. */
MeshData shadowQuad(float x0, float x1, float halfWidth);          // translucent ground disc + beam
MeshData skyDome(const glm::vec3& horizon, const glm::vec3& zenith, const glm::vec3& ground);
/** Ribbon along a path (world coordinates minus origin), for the predicted trajectory. */
MeshData pathRibbon(const std::vector<glm::vec3>& pts, float width, const glm::vec4& color);

/** Hitch (fifth wheel) position relative to the tractor origin. */
constexpr float kHitchX = 0.35f;
constexpr float kHitchZ = 1.25f;

}  // namespace tv::render
