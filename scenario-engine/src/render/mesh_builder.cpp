#include <algorithm>
#include <cmath>
#include <random>

#include <glm/gtc/matrix_transform.hpp>

#include "tv/render/mesh.hpp"

namespace tv::render {

using namespace tv::scenario;

namespace {

constexpr float kPi = 3.14159265f;

glm::vec4 rgb(int r, int g, int b, float a = 1) { return {r / 255.f, g / 255.f, b / 255.f, a}; }

uint8_t to8(float v) { return static_cast<uint8_t>(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); }

}  // namespace

// ------------------------------------------------------------------ MeshData primitives

uint32_t MeshData::add(const glm::vec3& p, const glm::vec3& n, const glm::vec4& c) {
    vertices.push_back({{p.x, p.y, p.z}, {n.x, n.y, n.z}, {to8(c.r), to8(c.g), to8(c.b), to8(c.a)}});
    return static_cast<uint32_t>(vertices.size() - 1);
}

void MeshData::quad(const glm::vec3& a, const glm::vec3& b, const glm::vec3& c, const glm::vec3& d, const glm::vec4& col) {
    glm::vec3 n = glm::cross(b - a, d - a);
    const float len = glm::length(n);
    n = len > 1e-9f ? n / len : glm::vec3(0, 0, 1);
    const uint32_t i0 = add(a, n, col), i1 = add(b, n, col), i2 = add(c, n, col), i3 = add(d, n, col);
    tri(i0, i1, i2);
    tri(i0, i2, i3);
}

void MeshData::box(const glm::mat4& m, const glm::vec3& mn, const glm::vec3& mx, const glm::vec4& col) {
    auto P = [&](float x, float y, float z) { return glm::vec3(m * glm::vec4(x, y, z, 1)); };
    const glm::vec3 c[8] = {P(mn.x, mn.y, mn.z), P(mx.x, mn.y, mn.z), P(mx.x, mx.y, mn.z), P(mn.x, mx.y, mn.z),
                            P(mn.x, mn.y, mx.z), P(mx.x, mn.y, mx.z), P(mx.x, mx.y, mx.z), P(mn.x, mx.y, mx.z)};
    const glm::vec4 top = col * glm::vec4(1.08f, 1.08f, 1.08f, 1), side = col, bottom = col * glm::vec4(0.6f, 0.6f, 0.6f, 1);
    quad(c[4], c[5], c[6], c[7], top);
    quad(c[0], c[3], c[2], c[1], bottom);
    quad(c[0], c[1], c[5], c[4], side);
    quad(c[1], c[2], c[6], c[5], side * glm::vec4(0.92f, 0.92f, 0.92f, 1));
    quad(c[2], c[3], c[7], c[6], side);
    quad(c[3], c[0], c[4], c[7], side * glm::vec4(0.92f, 0.92f, 0.92f, 1));
}

void MeshData::cylinder(const glm::mat4& m, const glm::vec3& center, float r, float len, int axis, int seg,
                        const glm::vec4& col) {
    auto local = [&](float a, float t) {
        glm::vec3 p = center;
        const float u = std::cos(a) * r, v = std::sin(a) * r;
        if (axis == 0) p += glm::vec3(t, u, v);
        else if (axis == 1) p += glm::vec3(u, t, v);
        else p += glm::vec3(u, v, t);
        return p;
    };
    const glm::mat3 nm = glm::mat3(m);
    for (int i = 0; i < seg; ++i) {
        const float a0 = 2 * kPi * i / seg, a1 = 2 * kPi * (i + 1) / seg;
        const glm::vec3 p0 = glm::vec3(m * glm::vec4(local(a0, -len / 2), 1)), p1 = glm::vec3(m * glm::vec4(local(a1, -len / 2), 1));
        const glm::vec3 p2 = glm::vec3(m * glm::vec4(local(a1, len / 2), 1)), p3 = glm::vec3(m * glm::vec4(local(a0, len / 2), 1));
        quad(p0, p1, p2, p3, col);
        // caps
        const glm::vec3 axisV(axis == 0, axis == 1, axis == 2);
        const glm::vec3 capA = glm::vec3(m * glm::vec4(center - axisV * (len / 2), 1));
        const glm::vec3 capB = glm::vec3(m * glm::vec4(center + axisV * (len / 2), 1));
        const glm::vec3 nA = glm::normalize(nm * -axisV), nB = glm::normalize(nm * axisV);
        const glm::vec4 capCol = col * glm::vec4(0.8f, 0.8f, 0.8f, 1);
        uint32_t a = add(capA, nA, capCol), b = add(p1, nA, capCol), c = add(p0, nA, capCol);
        tri(a, b, c);
        a = add(capB, nB, capCol), b = add(p3, nB, capCol), c = add(p2, nB, capCol);
        tri(a, b, c);
    }
}

void MeshData::cone(const glm::vec3& base, float r, float h, int seg, const glm::vec4& col) {
    const glm::vec3 apex = base + glm::vec3(0, 0, h);
    for (int i = 0; i < seg; ++i) {
        const float a0 = 2 * kPi * i / seg, a1 = 2 * kPi * (i + 1) / seg;
        const glm::vec3 p0 = base + glm::vec3(std::cos(a0) * r, std::sin(a0) * r, 0);
        const glm::vec3 p1 = base + glm::vec3(std::cos(a1) * r, std::sin(a1) * r, 0);
        const glm::vec3 mid = glm::normalize(glm::vec3(std::cos((a0 + a1) / 2), std::sin((a0 + a1) / 2), r / h));
        const uint32_t ia = add(p0, mid, col), ib = add(p1, mid, col), ic = add(apex, mid, col * glm::vec4(1.15f, 1.15f, 1.15f, 1));
        tri(ia, ib, ic);
    }
}

void MeshData::append(const MeshData& o) {
    const uint32_t base = static_cast<uint32_t>(vertices.size());
    vertices.insert(vertices.end(), o.vertices.begin(), o.vertices.end());
    for (uint32_t i : o.indices) indices.push_back(base + i);
}

// ------------------------------------------------------------------ terrain

namespace {

glm::vec3 terrainColor(const Scene& sc, double x, double y, double z, const glm::dvec3& n, const LookOptions& look,
                       double roadZ) {
    const double slope = 1 - n.z;  // 0 flat .. 1 vertical
    const double rel = z - roadZ;
    glm::vec3 grass(0.45f, 0.5f, 0.32f), dirt(0.47f, 0.42f, 0.33f), rock(0.48f, 0.47f, 0.46f), snow(0.93f, 0.95f, 0.98f);
    switch (sc.biome) {
        case Biome::Alpine: grass = {0.30f, 0.40f, 0.24f}; break;
        case Biome::Hills: grass = {0.42f, 0.52f, 0.28f}; break;
        case Biome::Plains: grass = {0.62f, 0.60f, 0.40f}; break;  // high-plains dry grass
        case Biome::Urban: grass = {0.45f, 0.50f, 0.36f}; break;
    }
    // Two scales of variation (fields / patches) so open ground doesn't read as a flat sheet.
    const double n1 = std::sin(x * 0.0071 + std::cos(y * 0.0053) * 2.1) * std::cos(y * 0.0067 - std::sin(x * 0.0049) * 1.7);
    const double n2 = std::sin(x * 0.043 + y * 0.029) * std::sin(y * 0.051 - x * 0.017);
    const float variation = static_cast<float>(0.86 + 0.12 * n1 + 0.06 * n2);
    glm::vec3 c = grass * variation;
    c = glm::mix(c, dirt * 1.05f, static_cast<float>(std::clamp((n1 - 0.55) * 1.5, 0.0, 0.35)));
    c = glm::mix(c, dirt, static_cast<float>(std::clamp((slope - 0.08) * 6, 0.0, 1.0)));
    c = glm::mix(c, rock, static_cast<float>(std::clamp((slope - 0.25) * 4, 0.0, 1.0)));
    bool snowy = look.surface == Surface::Snow || look.surface == Surface::Ice;
    if (sc.biome == Biome::Alpine && rel > 350) snowy = true;
    if (snowy) c = glm::mix(c, snow, static_cast<float>(std::clamp(0.85 - slope * 1.5, 0.0, 0.92)));
    if (sc.river && x > sc.river->x && x < sc.river->y && rel < -12) c = {0.16f, 0.30f, 0.38f};
    return c;
}

void terrainGrid(MeshData& m, const Scene& sc, const glm::dvec3& origin, glm::dvec2 lo, glm::dvec2 hi, double step,
                 float zOffset, const LookOptions& look, const std::vector<double>& roadZByRow,
                 glm::dvec2 holeLo = glm::dvec2(1e18), glm::dvec2 holeHi = glm::dvec2(-1e18)) {
    const int nx = static_cast<int>((hi.x - lo.x) / step) + 1, ny = static_cast<int>((hi.y - lo.y) / step) + 1;
    if (nx < 2 || ny < 2) return;
    const uint32_t base = static_cast<uint32_t>(m.vertices.size());
    const double roadZ = roadZByRow.empty() ? origin.z : roadZByRow[0];
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const double x = lo.x + i * step, y = lo.y + j * step;
            const double z = sc.terrain.heightAt(x, y);
            const glm::dvec3 n = sc.terrain.normalAt(x, y);
            const glm::vec3 col = terrainColor(sc, x, y, z, n, look, roadZ);
            m.add(glm::vec3(glm::dvec3(x, y, z + zOffset) - origin), glm::vec3(n), glm::vec4(col, 1));
        }
    for (int j = 0; j + 1 < ny; ++j)
        for (int i = 0; i + 1 < nx; ++i) {
            // Skip cells fully inside the hole (where a finer grid is drawn instead).
            const double cx0 = lo.x + i * step, cy0 = lo.y + j * step;
            if (cx0 >= holeLo.x && cx0 + step <= holeHi.x && cy0 >= holeLo.y && cy0 + step <= holeHi.y) continue;
            const uint32_t a = base + j * nx + i, b = a + 1, c = a + nx, d = c + 1;
            m.tri(a, b, d);
            m.tri(a, d, c);
        }
}

glm::vec4 asphalt(const LookOptions& look) {
    switch (look.surface) {
        case Surface::Dry: return rgb(70, 72, 76);
        case Surface::Wet: return rgb(38, 40, 44);
        case Surface::Snow: return rgb(200, 204, 210);
        case Surface::Ice: return rgb(112, 124, 136);
    }
    return rgb(70, 72, 76);
}

bool undivided(const Road& r) {
    return r.roadClass == RoadClass::RuralTwoLane || r.roadClass == RoadClass::UrbanArterial || r.roadClass == RoadClass::Ramp;
}

}  // namespace

StaticScene buildStaticScene(const Scene& sc, const glm::dvec3& origin, double fineRadius, const LookOptions& look) {
    StaticScene s;
    s.origin = origin;
    const Road& road = sc.road;

    // Terrain: a dense grid (6 m) around the action, a coarse grid for the rest of the map with a
    // hole under the dense grid.
    const glm::dvec2 c(origin);
    const glm::dvec2 tlo = sc.terrain.origin, thi = tlo + glm::dvec2(sc.terrain.width(), sc.terrain.depth());
    const double fr = std::min(fineRadius, 900.0);
    const glm::dvec2 flo = glm::max(tlo, c - fr), fhi = glm::min(thi, c + fr);
    const std::vector<double> rz{origin.z};
    terrainGrid(s.terrainFine, sc, origin, flo, fhi, std::min(6.0, sc.terrain.cell), -0.05f, look, rz);
    terrainGrid(s.terrainCoarse, sc, origin, tlo, thi, sc.terrain.cell * 2, -0.6f, look, rz, flo, fhi);

    // Water surface for rivers under bridges.
    if (sc.river) {
        const RoadPoint mid = road.at(road.length() / 2);
        double wz = 1e9;
        for (const auto& p : road.points)
            if (p.bridge) wz = std::min(wz, p.p.z);
        wz = (wz < 1e8 ? wz : mid.p.z) - 13.0;
        const glm::vec4 w = rgb(20, 40, 48);
        const glm::vec3 a(glm::dvec3(sc.river->x, tlo.y, wz) - origin), b(glm::dvec3(sc.river->y, tlo.y, wz) - origin),
            cc(glm::dvec3(sc.river->y, thi.y, wz) - origin), d(glm::dvec3(sc.river->x, thi.y, wz) - origin);
        s.water.quad(a, b, cc, d, w);
    }

    // Road surface, both directions: d in [-halfWidth, +halfWidth]. Each lane is split into strips
    // so the two wheel paths can be darker (tyre polish) without overlapping geometry.
    const double hw = road.halfWidth();
    const glm::vec4 surf = asphalt(look), shoulderCol = surf * glm::vec4(1.12f, 1.12f, 1.12f, 1);
    const glm::vec4 wheelPath = look.surface == Surface::Snow ? surf * glm::vec4(0.55f, 0.57f, 0.6f, 1)
                                                              : surf * glm::vec4(0.82f, 0.82f, 0.83f, 1);
    const double step = 2.0;
    const double lanes = road.lanesPerDirection * road.laneWidth;
    auto P = [&](double st, double d, double dz = 0) {
        return glm::vec3(road.surfacePoint(st, d) + glm::dvec3(0, 0, dz) - origin);
    };
    // Strip boundaries across the paved width.
    std::vector<std::pair<double, glm::vec4>> strips;  // (start d, colour) up to the next start
    strips.push_back({-hw, shoulderCol});
    {
        std::vector<double> edges{-lanes};
        for (int k = -road.lanesPerDirection; k < road.lanesPerDirection; ++k) {
            const double l0 = k * road.laneWidth, cl = l0 + road.laneWidth / 2;
            for (double e : {l0, cl - 1.15, cl - 0.55, cl + 0.55, cl + 1.15}) edges.push_back(e);
        }
        edges.push_back(lanes);
        std::sort(edges.begin(), edges.end());
        edges.erase(std::unique(edges.begin(), edges.end(), [](double a, double b) { return std::abs(a - b) < 1e-6; }), edges.end());
        for (size_t i = 0; i + 1 < edges.size(); ++i) {
            const double mid = (edges[i] + edges[i + 1]) / 2;
            const double inLane = std::fmod(std::fmod(mid, road.laneWidth) + road.laneWidth, road.laneWidth) - road.laneWidth / 2;
            const bool path = std::abs(std::abs(inLane) - 0.85) < 0.31;
            strips.push_back({edges[i], path ? wheelPath : surf});
        }
        strips.push_back({lanes, shoulderCol});
    }
    for (double st = 0; st + step <= road.length(); st += step) {
        const double s1 = st + step;
        for (size_t i = 0; i < strips.size(); ++i) {
            const double d0 = strips[i].first, d1 = i + 1 < strips.size() ? strips[i + 1].first : hw;
            if (d1 <= d0) continue;
            const double z = (std::abs(d0) >= lanes - 1e-6 && std::abs(d1) >= lanes - 1e-6) ? 0.04 : 0.05;
            s.road.quad(P(st, d0, z), P(s1, d0, z), P(s1, d1, z), P(st, d1, z), strips[i].second);
        }
        const RoadPoint rp = road.at(st);
        if (!rp.bridge) {
            // Gravel verge and embankment skirt so the road edge never floats over lower terrain.
            for (double side : {-1.0, 1.0}) {
                const glm::vec3 a = P(st, side * hw, 0.04), b = P(s1, side * hw, 0.04);
                const glm::vec3 a2 = P(st, side * (hw + 1.5), -0.25), b2 = P(s1, side * (hw + 1.5), -0.25);
                const glm::vec3 a3 = a2 - glm::vec3(0, 0, 3), b3 = b2 - glm::vec3(0, 0, 3);
                const glm::vec4 gravel = rgb(118, 110, 98), soil = rgb(96, 88, 74);
                if (side < 0) {
                    s.road.quad(a2, b2, b, a, gravel);
                    s.road.quad(a3, b3, b2, a2, soil);
                } else {
                    s.road.quad(a, b, b2, a2, gravel);
                    s.road.quad(a2, b2, b3, a3, soil);
                }
            }
        }
    }

    // Lane markings: dashed white between lanes, solid white edges, double yellow or a concrete
    // median barrier in the centre.
    const glm::vec4 white = look.surface == Surface::Snow ? rgb(230, 232, 236, 0.5f) : rgb(232, 232, 226);
    const glm::vec4 yellow = rgb(226, 176, 38);
    auto stripe = [&](double d, double w, double st, double len, const glm::vec4& col) {
        s.markings.quad(P(st, d - w / 2, 0.075), P(st + len, d - w / 2, 0.075), P(st + len, d + w / 2, 0.075),
                        P(st, d + w / 2, 0.075), col);
    };
    for (double st = 0; st + 3 <= road.length(); st += 3) {
        for (double side : {-1.0, 1.0}) {
            stripe(side * (lanes - 0.15), 0.15, st, 3, white);
            for (int k = 1; k < road.lanesPerDirection; ++k)
                if (std::fmod(st, 12.0) < 3) stripe(side * k * road.laneWidth, 0.15, st, 3, white);
        }
        if (undivided(road)) {
            stripe(0.12, 0.1, st, 3, yellow);
            stripe(-0.12, 0.1, st, 3, yellow);
        }
    }
    if (!undivided(road)) {
        // Jersey barrier: sloped profile.
        const glm::vec4 concrete = rgb(176, 174, 168);
        for (double st = 0; st + step <= road.length(); st += step) {
            const double s1 = st + step;
            const glm::vec3 a0 = P(st, -0.4, 0.05), a1 = P(st, -0.22, 0.3), a2 = P(st, -0.12, 0.85);
            const glm::vec3 b0 = P(s1, -0.4, 0.05), b1 = P(s1, -0.22, 0.3), b2 = P(s1, -0.12, 0.85);
            const glm::vec3 c0 = P(st, 0.4, 0.05), c1 = P(st, 0.22, 0.3), c2 = P(st, 0.12, 0.85);
            const glm::vec3 d0 = P(s1, 0.4, 0.05), d1 = P(s1, 0.22, 0.3), d2 = P(s1, 0.12, 0.85);
            s.structures.quad(a0, b0, b1, a1, concrete);
            s.structures.quad(a1, b1, b2, a2, concrete);
            s.structures.quad(a2, b2, d2, c2, concrete * glm::vec4(1.05f, 1.05f, 1.05f, 1));
            s.structures.quad(d0, c0, c1, d1, concrete);
            s.structures.quad(d1, c1, c2, d2, concrete);
        }
    }

    // W-beam guardrail on the outside of curves, on bridges, and along mountain roads.
    const glm::vec4 galv = rgb(170, 174, 178);
    for (double st = 0; st + step <= road.length(); st += step) {
        const RoadPoint rp = road.at(st);
        const bool curve = std::abs(rp.curvature) > 1.0 / 1500;
        if (!(rp.bridge || curve || sc.biome == Biome::Alpine)) continue;
        for (double side : {-1.0, 1.0}) {
            if (!rp.bridge && sc.biome != Biome::Alpine && (rp.curvature > 0) == (side > 0)) continue;  // outside only
            const double d = side * (hw - 0.3);
            const glm::vec3 a = P(st, d, 0.55), b = P(st + step, d, 0.55);
            const glm::vec3 up(0, 0, 0.32f);
            s.steel.quad(a, b, b + up, a + up, galv);
            if (std::fmod(st, 4.0) < step) {
                const glm::mat4 m = glm::rotate(glm::translate(glm::mat4(1), P(st, d + side * 0.12, 0.0)),
                                                static_cast<float>(rp.heading), {0, 0, 1});
                s.steel.box(m, {-0.06f, -0.06f, 0}, {0.06f, 0.06f, 0.9f}, rgb(140, 142, 146));
            }
        }
    }

    // Bridge: deck fascia, parapets and piers down to the ground.
    for (double st = 0; st + step <= road.length(); st += step) {
        if (!road.at(st).bridge) continue;
        const glm::vec4 concrete = rgb(168, 166, 160);
        for (double side : {-1.0, 1.0}) {
            const glm::vec3 a = P(st, side * hw, 0.04), b = P(st + step, side * hw, 0.04);
            const glm::vec3 down(0, 0, -1.8f), rail(0, 0, 0.9f);
            s.structures.quad(a + down, b + down, b, a, concrete);
            s.structures.quad(a, b, b + rail, a + rail, concrete * glm::vec4(1.05f, 1.05f, 1.05f, 1));
        }
        if (std::fmod(st, 36.0) < step) {
            const RoadPoint rp = road.at(st);
            for (double d : {-hw * 0.55, hw * 0.55}) {
                const glm::dvec3 top = road.surfacePoint(st, d);
                const double ground = std::min(sc.terrain.heightAt(top.x, top.y), top.z - 14.0);
                const glm::mat4 m = glm::rotate(glm::translate(glm::mat4(1), glm::vec3(top - origin)), static_cast<float>(rp.heading), {0, 0, 1});
                s.structures.box(m, {-0.9f, -1.1f, static_cast<float>(ground - top.z - 1)}, {0.9f, 1.1f, -1.8f}, concrete);
                s.structures.box(m, {-1.4f, -1.4f, -2.6f}, {1.4f, 1.4f, -1.8f}, concrete);  // pier cap
            }
        }
    }

    // Buildings: plain masses (windows are drawn by the shader) plus rooftop plant.
    std::mt19937 brng(1234);
    std::uniform_real_distribution<float> bu(0, 1);
    for (const auto& b : sc.buildings) {
        const double gz = sc.terrain.heightAt(b.center.x, b.center.y);
        if (glm::length(b.center - c) > fineRadius * 2.2) continue;
        const glm::mat4 m = glm::rotate(glm::translate(glm::mat4(1), glm::vec3(glm::dvec3(b.center, gz) - origin)),
                                        static_cast<float>(b.yaw), {0, 0, 1});
        const float w = static_cast<float>(b.width / 2), d = static_cast<float>(b.depth / 2), h = static_cast<float>(b.height);
        const glm::vec4 wall(b.color, 1);
        s.buildings.box(m, {-w, -d, -1.0f}, {w, d, h}, wall);
        s.buildings.box(m, {-w - 0.3f, -d - 0.3f, h}, {w + 0.3f, d + 0.3f, h + 1.0f}, wall * glm::vec4(0.82f, 0.82f, 0.82f, 1));  // parapet
        if (h > 6 && w > 5) {
            const int units = 1 + static_cast<int>(bu(brng) * 3);
            for (int k = 0; k < units; ++k) {
                const float ux = (bu(brng) - 0.5f) * w, uy = (bu(brng) - 0.5f) * d;
                const float us = 1.5f + bu(brng) * 2.5f;
                s.rooftop.box(m, {ux - us, uy - us * 0.7f, h + 1.0f}, {ux + us, uy + us * 0.7f, h + 1.0f + 1.2f + bu(brng) * 2.0f},
                              rgb(150, 152, 156));
            }
        }
    }

    // Trees: conifers on alpine ground, broadleaf elsewhere; size and colour vary per tree.
    const bool snowy = look.surface == Surface::Snow || look.surface == Surface::Ice;
    std::mt19937 trng(99);
    std::uniform_real_distribution<float> tu(0, 1);
    for (const auto& t : sc.trees) {
        if (glm::length(glm::dvec2(t.pos) - c) > fineRadius * 1.6) continue;
        const glm::vec3 base = glm::vec3(t.pos - origin);
        const float h = static_cast<float>(t.height) * (0.8f + 0.4f * tu(trng));
        const float hueShift = tu(trng);
        const bool conifer = sc.biome == Biome::Alpine || hueShift < 0.25f;
        if (conifer) {
            glm::vec4 leaf = glm::mix(rgb(30, 58, 38), rgb(52, 84, 50), hueShift);
            if (snowy) leaf = glm::mix(leaf, rgb(228, 234, 238), 0.35f);
            s.conifers.box(glm::translate(glm::mat4(1), base), {-0.2f, -0.2f, 0}, {0.2f, 0.2f, h * 0.3f}, rgb(78, 58, 42));
            for (int tier = 0; tier < 3; ++tier) {
                const float z = h * (0.18f + 0.24f * tier), r = h * (0.3f - 0.07f * tier), th = h * (0.5f - 0.08f * tier);
                s.conifers.cone(base + glm::vec3(0, 0, z), r, th, 9, leaf * (0.9f + 0.08f * tier));
            }
        } else {
            glm::vec4 leaf = glm::mix(rgb(58, 88, 40), rgb(96, 112, 52), hueShift);
            if (snowy) leaf = rgb(110, 98, 86);  // bare in winter
            s.broadleaf.box(glm::translate(glm::mat4(1), base), {-0.25f, -0.25f, 0}, {0.25f, 0.25f, h * 0.5f}, rgb(84, 64, 48));
            // Crown: a cluster of squashed boxes rotated at random reads as foliage once shaded.
            for (int k = 0; k < 4; ++k) {
                const glm::vec3 off((tu(trng) - 0.5f) * h * 0.35f, (tu(trng) - 0.5f) * h * 0.35f, h * (0.55f + 0.2f * tu(trng)));
                const float r = h * (0.18f + 0.1f * tu(trng));
                const glm::mat4 m = glm::rotate(glm::rotate(glm::translate(glm::mat4(1), base + off), tu(trng) * 3.f, {0, 0, 1}),
                                                0.6f, {1, 0, 0});
                s.broadleaf.box(m, glm::vec3(-r), glm::vec3(r), leaf * (0.85f + 0.3f * tu(trng)));
            }
        }
    }
    return s;
}

// ------------------------------------------------------------------ vehicles

namespace {
void wheel(MeshData& m, const glm::vec3& c, float r, float w) {
    const glm::mat4 I(1);
    m.cylinder(I, c, r, w, 1, 16, rgb(22, 22, 24));                                   // tyre
    m.cylinder(I, c + glm::vec3(0, c.y > 0 ? w * 0.52f : -w * 0.52f, 0), r * 0.55f, 0.04f, 1, 12, rgb(196, 198, 202));  // hub
}
}  // namespace

MeshData tractorPaint() {
    MeshData m;
    const glm::mat4 I(1);
    const glm::vec4 cab = rgb(12, 99, 124);  // TerraVision aqua-blue fleet livery
    m.box(I, {0.9f, -1.25f, 1.05f}, {2.45f, 1.25f, 3.7f}, cab);                       // sleeper
    m.box(I, {2.45f, -1.25f, 1.05f}, {4.15f, 1.25f, 3.35f}, cab);                     // cab
    m.box(I, {2.6f, -1.2f, 3.35f}, {4.0f, 1.2f, 3.5f}, cab);                          // cab roof
    m.box(I, {1.0f, -1.26f, 3.7f}, {2.45f, 1.26f, 4.0f}, cab);                        // roof fairing
    // Sloped hood: a stack of slightly shorter boxes approximates the curve.
    for (int i = 0; i < 4; ++i) {
        const float z0 = 1.05f + i * 0.33f, z1 = z0 + 0.34f;
        const float x1 = 5.75f - i * 0.18f - (i == 3 ? 0.25f : 0.f);
        const float hw = 1.15f - i * 0.05f;
        m.box(I, {4.15f, -hw, z0}, {x1, hw, z1}, cab);
    }
    for (float y : {-1.0f, 1.0f})  // fenders
        m.box(I, {4.35f, y > 0 ? 0.95f : -1.3f, 0.95f}, {5.45f, y > 0 ? 1.3f : -0.95f, 1.35f}, cab);
    // Side fairings between the axles.
    for (float y : {-1.0f, 1.0f})
        m.box(I, {0.7f, y > 0 ? 1.22f : -1.32f, 0.6f}, {3.9f, y > 0 ? 1.32f : -1.22f, 1.05f}, cab * glm::vec4(0.9f, 0.9f, 0.9f, 1));
    return m;
}

MeshData tractorTrim() {
    MeshData m;
    const glm::mat4 I(1);
    const glm::vec4 dark = rgb(26, 28, 31), chrome = rgb(200, 204, 208), glass = rgb(28, 40, 50), white = rgb(232, 234, 236);
    m.box(I, {-1.7f, -0.5f, 0.55f}, {5.5f, 0.5f, 1.0f}, dark);                        // frame
    m.box(I, {5.72f, -1.15f, 0.65f}, {5.95f, 1.15f, 1.15f}, chrome);                  // bumper
    m.box(I, {5.55f, -0.85f, 1.25f}, {5.78f, 0.85f, 2.1f}, chrome);                   // grille
    m.box(I, {4.12f, -1.12f, 2.35f}, {4.22f, 1.12f, 3.25f}, glass);                   // windshield
    m.box(I, {2.7f, -1.27f, 2.3f}, {4.0f, 1.27f, 3.15f}, glass);                      // side windows
    m.box(I, {0.9f, -1.27f, 1.55f}, {4.15f, 1.27f, 1.68f}, white);                    // livery stripe
    for (float y : {-1.0f, 1.0f}) {
        m.box(I, {3.9f, y * 1.45f - 0.05f, 2.2f}, {4.0f, y * 1.45f + 0.05f, 3.0f}, chrome);  // mirror
        m.box(I, {3.95f, y * 1.25f, 2.6f}, {4.0f, y * 1.45f, 2.65f}, chrome);              // mirror arm
        m.cylinder(I, {0.75f, y * 1.0f, 2.6f}, 0.11f, 3.2f, 2, 10, chrome);               // exhaust stacks
        m.box(I, {1.9f, y > 0 ? 1.12f : -1.42f, 0.85f}, {3.4f, y > 0 ? 1.42f : -1.12f, 1.4f}, chrome);  // fuel tanks
        m.box(I, {-1.75f, y > 0 ? 0.85f : -1.2f, 0.25f}, {-1.7f, y > 0 ? 1.2f : -0.85f, 0.9f}, dark);   // mud flaps
    }
    m.box(I, {-0.3f, -0.85f, 1.12f}, {0.95f, 0.85f, 1.28f}, dark);                    // fifth wheel
    for (float x : {4.9f, 0.0f, -1.33f})
        for (float y : {-1.06f, 1.06f}) wheel(m, {x, y, 0.52f}, 0.52f, 0.32f);
    return m;
}

MeshData tractorLights() {
    MeshData m;
    const glm::mat4 I(1);
    for (float y : {-0.95f, 0.95f}) m.box(I, {5.7f, y - 0.18f, 1.35f}, {5.82f, y + 0.18f, 1.55f}, rgb(255, 246, 222));  // headlights
    for (int i = -2; i <= 2; ++i) m.box(I, {3.95f, i * 0.3f - 0.06f, 3.5f}, {4.05f, i * 0.3f + 0.06f, 3.56f}, rgb(255, 170, 40));  // cab markers
    return m;
}

MeshData trailerMesh(CargoType cargo) {
    MeshData m;
    const glm::mat4 I(1);
    const glm::vec4 dark = rgb(26, 28, 31), white = rgb(236, 238, 240), stripe = rgb(12, 99, 124), grey = rgb(150, 154, 158);
    const float len = 16.15f;
    if (cargo == CargoType::Tanker || cargo == CargoType::HazmatTanker) {
        const glm::vec4 steel = rgb(206, 210, 214);
        m.cylinder(I, {-len / 2 - 0.4f, 0, 2.3f}, 1.12f, len - 1.4f, 0, 28, steel);
        for (int k = 0; k < 4; ++k) m.cylinder(I, {-2.5f - k * 3.6f, 0, 2.3f}, 1.16f, 0.12f, 0, 28, grey);  // rings
        m.box(I, {-len + 1.2f, -0.6f, 3.35f}, {-1.4f, 0.6f, 3.5f}, grey);           // top walkway
        m.box(I, {-len + 0.3f, -0.5f, 1.0f}, {-0.5f, 0.5f, 1.25f}, dark);
        if (cargo == CargoType::HazmatTanker) {
            const glm::vec4 red = rgb(205, 40, 36);
            for (float y : {-1.14f, 1.14f})
                m.box(glm::rotate(glm::translate(I, {-len / 2, y, 2.3f}), kPi / 4, {1, 0, 0}), {-0.02f, -0.33f, -0.33f},
                      {0.02f, 0.33f, 0.33f}, red);
        }
    } else if (cargo == CargoType::Flatbed) {
        m.box(I, {-len, -1.3f, 1.2f}, {0.4f, 1.3f, 1.45f}, rgb(64, 60, 56));
        for (int k = 0; k < 3; ++k) {
            const float x0 = -len + 1.2f + k * 4.9f;
            m.box(I, {x0, -1.12f, 1.45f}, {x0 + 4.4f, 1.12f, 2.35f + 0.15f * k}, rgb(142, 116, 78));  // lumber bundles
            for (float sx : {x0 + 1.0f, x0 + 3.4f}) m.box(I, {sx, -1.15f, 1.45f}, {sx + 0.05f, 1.15f, 2.5f + 0.15f * k}, rgb(220, 160, 30));  // straps
        }
    } else {
        const glm::vec4 body = white;
        m.box(I, {-len, -1.3f, 1.25f}, {0.4f, 1.3f, 4.1f}, body);
        m.box(I, {-len + 0.5f, -1.31f, 3.55f}, {-0.6f, 1.31f, 3.8f}, stripe);
        for (int k = 1; k < 16; ++k) m.box(I, {-k * 1.0f - 0.02f, -1.315f, 1.3f}, {-k * 1.0f + 0.02f, 1.315f, 4.05f}, rgb(214, 216, 220));  // panel seams
        m.box(I, {-len - 0.02f, -1.28f, 1.3f}, {-len + 0.02f, 1.28f, 4.05f}, rgb(200, 202, 206));  // rear doors
        if (cargo == CargoType::Reefer) m.box(I, {0.4f, -1.0f, 2.5f}, {1.0f, 1.0f, 3.9f}, grey);
        for (float y : {-1.0f, 1.0f})  // side skirts
            m.box(I, {-len + 4.5f, y > 0 ? 1.22f : -1.28f, 0.45f}, {-3.2f, y > 0 ? 1.28f : -1.22f, 1.25f}, rgb(210, 212, 216));
    }
    m.box(I, {-len, -1.2f, 0.95f}, {0.4f, 1.2f, 1.25f}, dark);   // floor / chassis
    m.box(I, {-2.9f, -0.9f, 0.1f}, {-2.7f, 0.9f, 1.0f}, dark);   // landing gear
    m.box(I, {-len - 0.05f, -1.25f, 0.55f}, {-len + 0.2f, 1.25f, 0.75f}, rgb(200, 30, 30));  // underride guard (red)
    for (float x : {-len + 1.6f, -len + 2.85f})
        for (float y : {-1.06f, 1.06f}) wheel(m, {x, y, 0.52f}, 0.52f, 0.32f);
    return m;
}

MeshData trailerLights() {
    MeshData m;
    const glm::mat4 I(1);
    const float len = 16.15f;
    for (float y : {-1.05f, 1.05f}) m.box(I, {-len - 0.08f, y - 0.15f, 1.15f}, {-len - 0.02f, y + 0.15f, 1.3f}, rgb(255, 40, 30));
    for (int k = 0; k < 5; ++k)
        for (float y : {-1.32f, 1.32f}) m.box(I, {-2.0f - k * 3.4f, y - 0.01f, 1.32f}, {-1.92f - k * 3.4f, y + 0.01f, 1.4f}, rgb(255, 170, 40));
    return m;
}

MeshData carMesh(const glm::vec4& color) {
    MeshData m;
    const glm::mat4 I(1);
    m.box(I, {-2.3f, -0.9f, 0.32f}, {2.3f, 0.9f, 0.92f}, color);
    m.box(I, {1.4f, -0.86f, 0.92f}, {2.25f, 0.86f, 1.0f}, color);                     // hood slope
    m.box(I, {-1.35f, -0.8f, 0.92f}, {0.95f, 0.8f, 1.46f}, color * glm::vec4(0.96f, 0.96f, 0.96f, 1));
    m.box(I, {-1.3f, -0.82f, 0.98f}, {0.9f, 0.82f, 1.4f}, rgb(30, 40, 50));           // glass band
    m.box(I, {-2.35f, -0.92f, 0.3f}, {2.35f, 0.92f, 0.42f}, rgb(30, 30, 32));          // bumpers / sills
    for (float x : {-1.45f, 1.45f})
        for (float y : {-0.84f, 0.84f}) wheel(m, {x, y, 0.33f}, 0.33f, 0.22f);
    return m;
}

MeshData carLights() {
    MeshData m;
    const glm::mat4 I(1);
    for (float y : {-0.65f, 0.65f}) {
        m.box(I, {2.28f, y - 0.16f, 0.66f}, {2.33f, y + 0.16f, 0.78f}, rgb(255, 246, 222));
        m.box(I, {-2.33f, y - 0.18f, 0.7f}, {-2.28f, y + 0.18f, 0.82f}, rgb(255, 30, 24));
    }
    return m;
}

MeshData markerMesh(float radius) {
    MeshData m;
    const int seg = 48;
    const glm::vec4 ring = rgb(229, 72, 77, 0.55f), fill = rgb(229, 72, 77, 0.18f);
    const uint32_t center = m.add({0, 0, 0.25f}, {0, 0, 1}, fill);
    for (int i = 0; i < seg; ++i) {
        const float a0 = 2 * kPi * i / seg, a1 = 2 * kPi * (i + 1) / seg;
        const glm::vec3 p0(std::cos(a0) * radius, std::sin(a0) * radius, 0.25f), p1(std::cos(a1) * radius, std::sin(a1) * radius, 0.25f);
        m.tri(center, m.add(p0, {0, 0, 1}, fill), m.add(p1, {0, 0, 1}, fill));
        const glm::vec3 q0 = p0 * 0.9f + glm::vec3(0, 0, 0.025f), q1 = p1 * 0.9f + glm::vec3(0, 0, 0.025f);
        m.quad(q0, q1, p1 + glm::vec3(0, 0, 0.01f), p0 + glm::vec3(0, 0, 0.01f), ring);
    }
    m.cylinder(glm::mat4(1), {0, 0, 18}, 0.35f, 36, 2, 12, rgb(229, 72, 77, 0.16f));
    return m;
}

MeshData shadowQuad(float x0, float x1, float halfWidth) {
    MeshData m;
    // Soft-edged dark quad: an inner opaque-ish core and a fading rim.
    const glm::vec4 core(0, 0, 0, 0.45f), rim(0, 0, 0, 0.0f);
    const float r = 0.9f, z = 0.06f;
    const glm::vec3 a(x0, -halfWidth, z), b(x1, -halfWidth, z), c(x1, halfWidth, z), d(x0, halfWidth, z);
    const glm::vec3 A(x0 - r, -halfWidth - r, z), B(x1 + r, -halfWidth - r, z), C(x1 + r, halfWidth + r, z), D(x0 - r, halfWidth + r, z);
    const glm::vec3 up(0, 0, 1);
    const uint32_t ia = m.add(a, up, core), ib = m.add(b, up, core), ic = m.add(c, up, core), id = m.add(d, up, core);
    const uint32_t iA = m.add(A, up, rim), iB = m.add(B, up, rim), iC = m.add(C, up, rim), iD = m.add(D, up, rim);
    m.tri(ia, ib, ic);
    m.tri(ia, ic, id);
    const uint32_t in[4] = {ia, ib, ic, id}, out[4] = {iA, iB, iC, iD};
    for (int k = 0; k < 4; ++k) {
        const int n = (k + 1) % 4;
        m.tri(in[k], out[k], out[n]);
        m.tri(in[k], out[n], in[n]);
    }
    return m;
}

MeshData skyDome(const glm::vec3& horizon, const glm::vec3& zenith, const glm::vec3& ground) {
    MeshData m;
    const int seg = 48, rings = 16;
    const float r = 1.0f;  // scaled by the model matrix
    for (int j = 0; j <= rings; ++j) {
        const float el = -0.25f + 1.25f * j / rings;  // from slightly below the horizon to the zenith
        const float phi = el * kPi / 2;
        const glm::vec3 col = el < 0 ? glm::mix(horizon, ground, std::min(1.f, -el * 4)) : glm::mix(horizon, zenith, std::pow(el, 0.6f));
        for (int i = 0; i <= seg; ++i) {
            const float th = 2 * kPi * i / seg;
            const glm::vec3 p(std::cos(th) * std::cos(phi) * r, std::sin(th) * std::cos(phi) * r, std::sin(phi) * r);
            m.add(p, -p, glm::vec4(col, 1));
        }
    }
    for (int j = 0; j < rings; ++j)
        for (int i = 0; i < seg; ++i) {
            const uint32_t a = j * (seg + 1) + i, b = a + 1, c = a + seg + 1, d = c + 1;
            m.tri(a, b, d);
            m.tri(a, d, c);
        }
    return m;
}

MeshData pathRibbon(const std::vector<glm::vec3>& pts, float width, const glm::vec4& color) {
    MeshData m;
    for (size_t i = 0; i + 1 < pts.size(); ++i) {
        glm::vec3 dir = pts[i + 1] - pts[i];
        dir.z = 0;
        if (glm::length(dir) < 1e-3f) continue;
        dir = glm::normalize(dir);
        const glm::vec3 side(-dir.y * width / 2, dir.x * width / 2, 0), up(0, 0, 0.15f);
        // Fade in along the path.
        glm::vec4 c = color;
        c.a *= static_cast<float>(i) / pts.size() * 0.7f + 0.3f;
        m.quad(pts[i] - side + up, pts[i + 1] - side + up, pts[i + 1] + side + up, pts[i] + side + up, c);
    }
    return m;
}

}  // namespace tv::render
