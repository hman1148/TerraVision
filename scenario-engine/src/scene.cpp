#include "tv/scenario/scene.hpp"
#include "tv/scenario/route.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <stdexcept>

#include <nlohmann/json.hpp>

#ifdef TV_WITH_GDAL
#include <gdal_priv.h>
#endif

namespace tv::scenario
{

    namespace
    {

        constexpr double kPi = 3.14159265358979323846;
        constexpr double kDeg = kPi / 180.0;

        // ------------------------------------------------------------------ noise

        double hash2(int x, int y, uint32_t seed)
        {
            uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + seed * 2246822519u;
            h = (h ^ (h >> 13)) * 1274126177u;
            h ^= h >> 16;
            return (h & 0xffffff) / double(0xffffff);
        }

        double valueNoise(double x, double y, uint32_t seed)
        {
            const int xi = static_cast<int>(std::floor(x)), yi = static_cast<int>(std::floor(y));
            const double fx = x - xi, fy = y - yi;
            const double u = fx * fx * (3 - 2 * fx), v = fy * fy * (3 - 2 * fy);
            const double a = hash2(xi, yi, seed), b = hash2(xi + 1, yi, seed), c = hash2(xi, yi + 1, seed),
                         d = hash2(xi + 1, yi + 1, seed);
            return (a + (b - a) * u) + ((c + (d - c) * u) - (a + (b - a) * u)) * v;
        }

        double fbm(double x, double y, uint32_t seed, int octaves, bool ridged = false)
        {
            double sum = 0, amp = 0.5, freq = 1, norm = 0;
            for (int i = 0; i < octaves; ++i)
            {
                double n = valueNoise(x * freq, y * freq, seed + i * 101);
                if (ridged)
                    n = 1 - std::abs(2 * n - 1);
                sum += amp * n;
                norm += amp;
                amp *= 0.5;
                freq *= 2.03;
            }
            return sum / norm; // 0..1
        }

        // ------------------------------------------------------------------ road proximity

        struct RoadSample
        {
            glm::dvec2 xy;
            double z, s;
            bool bridge;
        };

        std::vector<RoadSample> sampleRoad(const Road &road, double step)
        {
            std::vector<RoadSample> out;
            for (double s = 0; s <= road.length(); s += step)
            {
                const RoadPoint rp = road.at(s);
                out.push_back({{rp.p.x, rp.p.y}, rp.p.z, s, rp.bridge});
            }
            return out;
        }

        /** Nearest road sample to (x, y): coarse pass, then refine around the winner. */
        const RoadSample &nearest(const std::vector<RoadSample> &coarse, const std::vector<RoadSample> &fine, double fineStep,
                                  double coarseStep, double x, double y, double &dist)
        {
            size_t bi = 0;
            double bd = 1e18;
            const glm::dvec2 q(x, y);
            for (size_t i = 0; i < coarse.size(); ++i)
            {
                const double d = glm::dot(coarse[i].xy - q, coarse[i].xy - q);
                if (d < bd)
                {
                    bd = d;
                    bi = i;
                }
            }
            const size_t ratio = static_cast<size_t>(coarseStep / fineStep);
            const size_t center = bi * ratio;
            const size_t lo = center > ratio ? center - ratio : 0, hi = std::min(fine.size() - 1, center + ratio);
            size_t fi = lo;
            bd = 1e18;
            for (size_t i = lo; i <= hi; ++i)
            {
                const double d = glm::dot(fine[i].xy - q, fine[i].xy - q);
                if (d < bd)
                {
                    bd = d;
                    fi = i;
                }
            }
            dist = std::sqrt(bd);
            return fine[fi];
        }

        /**
         * Terrain shaped around the road: the ground meets the road's elevation at the edge of the paved
         * area (cut and fill), then blends into biome-specific relief. This is what makes a synthetic
         * mountain road sit in a valley instead of floating over random hills.
         */
        Heightfield terrainAroundRoad(const Road &road, Biome biome, double margin, double cell, uint32_t seed,
                                      std::optional<glm::dvec2> riverX)
        {
            glm::dvec2 lo(1e18), hi(-1e18);
            for (const auto &p : road.points)
            {
                lo = glm::min(lo, glm::dvec2(p.p));
                hi = glm::max(hi, glm::dvec2(p.p));
            }
            lo -= margin;
            hi += margin;
            Heightfield h;
            h.cell = cell;
            h.origin = lo;
            h.nx = static_cast<int>((hi.x - lo.x) / cell) + 1;
            h.ny = static_cast<int>((hi.y - lo.y) / cell) + 1;
            h.z.resize(static_cast<size_t>(h.nx) * h.ny);

            const double fineStep = 4, coarseStep = 64;
            const auto fine = sampleRoad(road, fineStep);
            const auto coarse = sampleRoad(road, coarseStep);
            const double paved = road.halfWidth() + 2;

            for (int j = 0; j < h.ny; ++j)
            {
                for (int i = 0; i < h.nx; ++i)
                {
                    const double x = lo.x + i * cell, y = lo.y + j * cell;
                    double dist;
                    const RoadSample &rs = nearest(coarse, fine, fineStep, coarseStep, x, y, dist);
                    const double off = std::max(0.0, dist - paved);
                    // Relief fades to zero over the first ~35 m beyond the paved edge so the ground meets the
                    // road at its own elevation (cut and fill) instead of poking through the pavement.
                    const double fade = std::clamp(off / 35.0, 0.0, 1.0);
                    const double edge = fade * fade * (3 - 2 * fade);
                    double relief = 0;
                    switch (biome)
                    {
                    case Biome::Alpine:
                        relief = off * 0.38 + 420 * fbm(x / 1400, y / 1400, seed, 6, true) * std::min(1.0, off / 600) +
                                 12 * fbm(x / 90, y / 90, seed + 7, 3) * edge;
                        break;
                    case Biome::Hills:
                        relief = 55 * (fbm(x / 900, y / 900, seed, 5) - 0.45) * std::min(1.0, off / 150) + off * 0.04 +
                                 4 * fbm(x / 60, y / 60, seed + 3, 2) * edge;
                        break;
                    case Biome::Plains:
                        relief = 8 * (fbm(x / 1500, y / 1500, seed, 4) - 0.5) * std::min(1.0, off / 120) +
                                 1.5 * fbm(x / 80, y / 80, seed + 5, 2) * edge;
                        break;
                    case Biome::Urban:
                        relief = 1.5 * (fbm(x / 1200, y / 1200, seed, 3) - 0.5) * std::min(1.0, off / 40);
                        break;
                    }
                    relief = edge * relief + (1 - edge) * std::min(relief, 0.0); // near the road: cuts only, never mounds
                    double zt = rs.z - 0.4 + relief;
                    if (rs.bridge)
                    {
                        // Under a bridge the ground drops away (river or lower road).
                        const double drop = 14 * std::exp(-std::pow(off / 220, 2));
                        zt = rs.z - 0.4 - drop + relief * 0.5;
                        if (dist < paved)
                            zt = rs.z - 14;
                    }
                    if (riverX && x > riverX->x && x < riverX->y)
                        zt = std::min(zt, rs.z - 15.0);
                    h.z[static_cast<size_t>(j) * h.nx + i] = static_cast<float>(zt);
                }
            }
            return h;
        }

        void scatterTrees(Scene &sc, int count, uint32_t seed, double minRoadDist, double maxSlope)
        {
            std::mt19937 rng(seed);
            std::uniform_real_distribution<double> ux(0, sc.terrain.width()), uy(0, sc.terrain.depth()), uh(6, 16);
            const auto fine = sampleRoad(sc.road, 8);
            const auto coarse = sampleRoad(sc.road, 64);
            int placed = 0, tries = 0;
            while (placed < count && tries++ < count * 20)
            {
                const double x = sc.terrain.origin.x + ux(rng), y = sc.terrain.origin.y + uy(rng);
                double dist;
                nearest(coarse, fine, 8, 64, x, y, dist);
                if (dist < minRoadDist)
                    continue;
                if (sc.river && x > sc.river->x - 20 && x < sc.river->y + 20)
                    continue;
                const glm::dvec3 n = sc.terrain.normalAt(x, y);
                if (n.z < std::cos(maxSlope * kDeg))
                    continue;
                // Clump trees using low-frequency noise so they form stands, not a uniform sprinkle.
                if (fbm(x / 400, y / 400, seed + 11, 3) < 0.48)
                    continue;
                const double z = sc.terrain.heightAt(x, y);
                if (sc.biome == Biome::Alpine && z > sc.road.points.front().p.z + 380)
                    continue; // treeline
                sc.trees.push_back({{x, y, z}, uh(rng)});
                ++placed;
            }
        }

        void cityBlocks(Scene &sc, glm::dvec2 center, double radius, uint32_t seed)
        {
            std::mt19937 rng(seed);
            std::uniform_real_distribution<double> u(0, 1);
            const auto fine = sampleRoad(sc.road, 4);
            const auto coarse = sampleRoad(sc.road, 64);
            const double block = 90, street = 18;
            const glm::vec3 palette[] = {{0.62f, 0.64f, 0.68f}, {0.55f, 0.6f, 0.66f}, {0.7f, 0.68f, 0.62f}, {0.45f, 0.52f, 0.6f}, {0.66f, 0.6f, 0.55f}, {0.5f, 0.56f, 0.58f}};
            for (double bx = center.x - radius; bx < center.x + radius; bx += block)
            {
                for (double by = center.y - radius; by < center.y + radius; by += block)
                {
                    // 2x2 buildings per block.
                    for (int qi = 0; qi < 2; ++qi)
                    {
                        for (int qj = 0; qj < 2; ++qj)
                        {
                            const double w = (block - street) / 2 - 4;
                            const glm::dvec2 c(bx + street / 2 + w / 2 + 2 + qi * (w + 4), by + street / 2 + w / 2 + 2 + qj * (w + 4));
                            double dist;
                            nearest(coarse, fine, 4, 64, c.x, c.y, dist);
                            if (dist < sc.road.halfWidth() + w * 0.75 + 6)
                                continue;
                            const double rc = glm::length(c - center) / radius;
                            if (rc > 1)
                                continue;
                            const double tall = std::pow(std::max(0.0, 1 - rc), 1.6);
                            Building b;
                            b.center = c;
                            b.width = w * (0.8 + 0.2 * u(rng));
                            b.depth = w * (0.8 + 0.2 * u(rng));
                            b.height = 9 + 140 * tall * (0.4 + 0.6 * u(rng)) + 6 * u(rng);
                            b.color = palette[static_cast<int>(u(rng) * 6) % 6];
                            sc.buildings.push_back(b);
                        }
                    }
                }
            }
        }

        // ------------------------------------------------------------------ elevation profiles

        /** Piecewise-linear grade profile: {station, grade} breakpoints, integrated from z0. */
        std::function<double(double)> gradeProfile(double z0, std::vector<std::pair<double, double>> breaks)
        {
            return [z0, breaks](double s)
            {
                double z = z0, prevS = 0, g = breaks.empty() ? 0 : breaks[0].second;
                for (const auto &[bs, bg] : breaks)
                {
                    if (s <= bs)
                        break;
                    z += g * (bs - prevS);
                    prevS = bs;
                    g = bg;
                }
                // Smooth vertical curves: blend grades over ~150 m around breakpoints.
                return z + g * (s - prevS);
            };
        }

        /** Crest: rises at +g to the top at sTop then falls at -g, with a parabolic vertical curve of length L. */
        std::function<double(double)> crestProfile(double z0, double sTop, double g, double L)
        {
            return [=](double s)
            {
                const double a = sTop - L / 2, b = sTop + L / 2;
                if (s <= a)
                    return z0 + g * s;
                const double za = z0 + g * a;
                if (s >= b)
                    return za + g * L / 2 - g * (s - b); // symmetric
                const double x = s - a;
                return za + g * x - g * x * x / L;
            };
        }

        void markBridge(Road &road, double s0, double s1)
        {
            for (auto &p : road.points)
                p.bridge = p.s >= s0 && p.s <= s1;
        }

        // ------------------------------------------------------------------ the showcase corridors

        Scene mountainDowngrade()
        {
            Scene sc;
            sc.id = "mountain-downgrade";
            sc.name = "Mountain pass downgrade";
            sc.description = "Loaded 80,000 lb van descending 7 km at 6% without the engine brake, into a 170 m curve at the bottom.";
            sc.lat0 = 41.28;
            sc.lon0 = -111.02;
            sc.biome = Biome::Alpine;
            const std::vector<AlignmentElement> al = {{1200, 0, 0}, {0, 900, 25}, {1500, 0, 0}, {0, 700, -35}, {1800, 0, 0}, {0, 1100, 20}, {2100, 0, 0}, {0, 170, -75}, {900, 0, 0}};
            // 6% from 0.5 km to 8.1 km; the sharp curve sits at the bottom (~7.8-8.0 km), where runaways end.
            sc.road = buildRoadFromAlignment("Mountain pass (synthetic)", {0, 0}, 0.2, al,
                                             gradeProfile(2300, {{0, -0.02}, {500, -0.06}, {8100, -0.01}}));
            sc.road.roadClass = RoadClass::RuralInterstate;
            sc.road.speedLimitMps = 55 * kMphToMps;
            sc.terrain = terrainAroundRoad(sc.road, sc.biome, 1600, 12, 17, std::nullopt);
            scatterTrees(sc, 3500, 5, 25, 32);

            auto &in = sc.defaults;
            in.startStationM = 200;
            in.horizonM = 9500;
            in.truck = {CargoType::DryVan, 1.0, 120'000, 165'000};
            in.driver.speedMps = 60 * kMphToMps;
            in.driver.curveSpeedCompliance = 0.25;
            in.driver.usesEngineBrake = false;
            in.leadHardBrakeRatePerHour = 0.2;
            return sc;
        }

        Scene icyBridgeCurve()
        {
            Scene sc;
            sc.id = "icy-bridge-curve";
            sc.name = "Icy bridge curve";
            sc.description = "Black ice on a curved bridge over a river; loaded van at 55 mph.";
            sc.lat0 = 41.59;
            sc.lon0 = -109.22;
            sc.biome = Biome::Plains;
            const std::vector<AlignmentElement> al = {{1800, 0, 0}, {0, 380, 55}, {1500, 0, 0}};
            sc.road = buildRoadFromAlignment("I-80 bridge curve (synthetic)", {0, 0}, 0.0, al, gradeProfile(1900, {{0, 0.0}}));
            markBridge(sc.road, 1780, 2250);
            const RoadPoint mid = sc.road.at(2000);
            sc.river = glm::dvec2(mid.p.x - 70, mid.p.x + 70);
            sc.terrain = terrainAroundRoad(sc.road, sc.biome, 1500, 10, 23, sc.river);
            scatterTrees(sc, 600, 9, 30, 20);

            auto &in = sc.defaults;
            in.startStationM = 600;
            in.horizonM = 3000;
            in.conditions.surface = Surface::Ice;
            in.conditions.night = true;
            in.truck = {CargoType::DryVan, 0.9, 90'000, 150'000};
            in.driver.speedMps = 55 * kMphToMps;
            in.driver.curveSpeedCompliance = 0.2;
            return sc;
        }

        Scene tankerRamp()
        {
            Scene sc;
            sc.id = "tanker-ramp-rollover";
            sc.name = "Interchange ramp, hazmat tanker";
            sc.description = "Loaded gasoline tanker takes a 60 m loop ramp at 40 mph where 25 mph is advised.";
            sc.lat0 = 40.76;
            sc.lon0 = -111.95;
            sc.biome = Biome::Urban;
            const std::vector<AlignmentElement> al = {{900, 0, 0}, {0, 60, -250}, {700, 0, 0}};
            sc.road = buildRoadFromAlignment("Loop ramp (synthetic)", {0, 0}, 0.0, al,
                                             gradeProfile(1290, {{0, 0.0}, {900, 0.035}, {1160, 0.0}}));
            sc.road.roadClass = RoadClass::Ramp;
            sc.road.lanesPerDirection = 1;
            sc.road.speedLimitMps = 25 * kMphToMps;
            sc.terrain = terrainAroundRoad(sc.road, Biome::Plains, 1200, 10, 31, std::nullopt);
            cityBlocks(sc, {sc.road.at(1050).p.x + 600, sc.road.at(1050).p.y - 500}, 700, 4);
            scatterTrees(sc, 400, 13, 30, 20);

            auto &in = sc.defaults;
            in.startStationM = 300;
            in.horizonM = 1500;
            in.truck = {CargoType::HazmatTanker, 1.0, 45'000, 180'000};
            in.driver.speedMps = 40 * kMphToMps;
            in.driver.curveSpeedCompliance = 0.15;
            return sc;
        }

        Scene downtownQueue()
        {
            Scene sc;
            sc.id = "downtown-signal-queue";
            sc.name = "Downtown signal queue in rain";
            sc.description = "Distracted driver at 40 mph in rain; cars stopped at a signal just past a bend lined with buildings.";
            sc.lat0 = 39.745;
            sc.lon0 = -104.99;
            sc.biome = Biome::Urban;
            const std::vector<AlignmentElement> al = {{1300, 0, 0}, {0, 260, 28}, {900, 0, 0}};
            sc.road = buildRoadFromAlignment("Downtown arterial (synthetic)", {0, 0}, 0.0, al, gradeProfile(1600, {{0, 0.0}}));
            sc.road.roadClass = RoadClass::UrbanArterial;
            sc.road.speedLimitMps = 35 * kMphToMps;
            sc.road.shoulder = 1.0;
            sc.terrain = terrainAroundRoad(sc.road, sc.biome, 900, 10, 41, std::nullopt);
            cityBlocks(sc, {sc.road.at(1500).p.x, sc.road.at(1500).p.y}, 900, 8);

            auto &in = sc.defaults;
            in.startStationM = 300;
            in.horizonM = 2000;
            in.conditions.surface = Surface::Wet;
            in.conditions.visibilityM = 400;
            in.truck = {CargoType::Reefer, 0.8, 60'000, 170'000};
            in.driver.speedMps = 40 * kMphToMps;
            in.driver.headwayS = 1.0;
            in.driver.distracted = true;
            in.driver.curveSpeedCompliance = 0.3;
            in.traffic.push_back({TrafficHazard::Kind::StoppedQueue, 1560, 75, 0.9});
            return sc;
        }

        Scene fogCrest()
        {
            Scene sc;
            sc.id = "fog-hill-crest";
            sc.name = "Two-lane hill crest in fog";
            sc.description = "Farm equipment stopped 80 m beyond a crest; fog limits visibility to about 70 m.";
            sc.lat0 = 40.42;
            sc.lon0 = -104.70;
            sc.biome = Biome::Hills;
            const std::vector<AlignmentElement> al = {{1400, 0, 0}, {0, 900, -12}, {1600, 0, 0}};
            sc.road = buildRoadFromAlignment("County road (synthetic)", {0, 0}, 0.6, al, crestProfile(1500, 1500, 0.05, 320));
            sc.road.roadClass = RoadClass::RuralTwoLane;
            sc.road.lanesPerDirection = 1;
            sc.road.shoulder = 1.2;
            sc.road.speedLimitMps = 55 * kMphToMps;
            sc.terrain = terrainAroundRoad(sc.road, sc.biome, 1300, 10, 53, std::nullopt);
            scatterTrees(sc, 2000, 17, 22, 28);

            auto &in = sc.defaults;
            in.startStationM = 500;
            in.horizonM = 2000;
            in.conditions.visibilityM = 70;
            in.truck = {CargoType::Flatbed, 1.0, 70'000, 150'000};
            in.driver.speedMps = 55 * kMphToMps;
            in.driver.curveSpeedCompliance = 0.5;
            in.traffic.push_back({TrafficHazard::Kind::StoppedQueue, 1580, 95, 0.8});
            return sc;
        }

        Scene workZone()
        {
            Scene sc;
            sc.id = "work-zone-tailgating";
            sc.name = "Interstate work zone in rain";
            sc.description = "Tailgating at 1.0 s in rain; the car ahead brakes hard for a work-zone queue.";
            sc.lat0 = 39.90;
            sc.lon0 = -104.98;
            sc.biome = Biome::Plains;
            const std::vector<AlignmentElement> al = {{2500, 0, 0}, {0, 2500, 10}, {2500, 0, 0}};
            sc.road = buildRoadFromAlignment("I-25 work zone (synthetic)", {0, 0}, 1.4, al,
                                             gradeProfile(1600, {{0, 0.005}, {2500, -0.01}}));
            sc.road.roadClass = RoadClass::UrbanInterstate;
            sc.road.lanesPerDirection = 3;
            sc.terrain = terrainAroundRoad(sc.road, sc.biome, 1200, 12, 61, std::nullopt);
            scatterTrees(sc, 500, 19, 40, 20);

            auto &in = sc.defaults;
            in.startStationM = 1500;
            in.horizonM = 3500;
            in.conditions.surface = Surface::Wet;
            in.conditions.visibilityM = 600;
            in.truck = {CargoType::DryVan, 0.9, 110'000, 160'000};
            in.driver.speedMps = 65 * kMphToMps;
            in.driver.headwayS = 1.0;
            in.traffic.push_back({TrafficHazard::Kind::LeadHardBrake, 3600, 1e9, 0.75});
            return sc;
        }

        Scene snowJackknife()
        {
            Scene sc;
            sc.id = "snow-downhill-jackknife";
            sc.name = "Snowy downhill curve, empty trailer";
            sc.description = "Empty trailer on packed snow; driver brakes inside a 260 m curve on a 4% downgrade.";
            sc.lat0 = 39.68;
            sc.lon0 = -105.92;
            sc.biome = Biome::Alpine;
            const std::vector<AlignmentElement> al = {{1500, 0, 0}, {0, 260, 50}, {1200, 0, 0}};
            sc.road = buildRoadFromAlignment("Mountain highway (synthetic)", {0, 0}, -0.4, al,
                                             gradeProfile(3200, {{0, -0.04}}));
            sc.road.speedLimitMps = 50 * kMphToMps;
            sc.terrain = terrainAroundRoad(sc.road, sc.biome, 1400, 12, 71, std::nullopt);
            scatterTrees(sc, 3000, 23, 25, 32);

            auto &in = sc.defaults;
            in.startStationM = 400;
            in.horizonM = 2500;
            in.conditions.surface = Surface::Snow;
            in.truck = {CargoType::Empty, 0.0, 0, 150'000};
            in.driver.speedMps = 50 * kMphToMps;
            in.driver.curveSpeedCompliance = 0.3;
            in.driver.brakesInCurves = true;
            return sc;
        }

    } // namespace

    // ------------------------------------------------------------------ Heightfield

    double Heightfield::heightAt(double x, double y) const
    {
        const double fx = std::clamp((x - origin.x) / cell, 0.0, nx - 1.001);
        const double fy = std::clamp((y - origin.y) / cell, 0.0, ny - 1.001);
        const int i = static_cast<int>(fx), j = static_cast<int>(fy);
        const double u = fx - i, v = fy - j;
        auto at = [&](int a, int b)
        { return static_cast<double>(z[static_cast<size_t>(b) * nx + a]); };
        return (at(i, j) * (1 - u) + at(i + 1, j) * u) * (1 - v) + (at(i, j + 1) * (1 - u) + at(i + 1, j + 1) * u) * v;
    }

    glm::dvec3 Heightfield::normalAt(double x, double y) const
    {
        const double e = cell;
        const double dx = heightAt(x + e, y) - heightAt(x - e, y);
        const double dy = heightAt(x, y + e) - heightAt(x, y - e);
        return glm::normalize(glm::dvec3(-dx, -dy, 2 * e));
    }

    // ------------------------------------------------------------------ alignment

    Road buildRoadFromAlignment(const std::string &name, glm::dvec2 start, double heading,
                                const std::vector<AlignmentElement> &elements, const std::function<double(double)> &elevation,
                                double spacing)
    {
        std::vector<glm::dvec2> xy{start};
        glm::dvec2 p = start;
        double h = heading;
        for (const auto &e : elements)
        {
            if (e.radiusM <= 0)
            {
                const int n = std::max(1, static_cast<int>(e.lengthM / spacing));
                for (int k = 1; k <= n; ++k)
                    xy.push_back(p + glm::dvec2(std::cos(h), std::sin(h)) * (e.lengthM * k / n));
                p = xy.back();
            }
            else
            {
                const double delta = e.deltaDeg * kDeg;
                const double len = std::abs(delta) * e.radiusM;
                const int n = std::max(2, static_cast<int>(len / spacing));
                const double sign = delta > 0 ? 1 : -1;
                const glm::dvec2 c = p + glm::dvec2(-std::sin(h), std::cos(h)) * (e.radiusM * sign);
                const double a0 = std::atan2(p.y - c.y, p.x - c.x);
                for (int k = 1; k <= n; ++k)
                {
                    const double a = a0 + delta * k / n;
                    xy.push_back(c + glm::dvec2(std::cos(a), std::sin(a)) * e.radiusM);
                }
                p = xy.back();
                h += delta;
            }
        }
        // Reuse the generic builder's resampling and derived quantities (spline through dense points is exact enough).
        std::vector<glm::dvec2> thin;
        for (size_t i = 0; i < xy.size(); i += 5)
            thin.push_back(xy[i]);
        if (thin.back() != xy.back())
            thin.push_back(xy.back());
        return buildRoad(name, thin, elevation, spacing);
    }

    // ------------------------------------------------------------------ Scene

    glm::dvec2 Scene::toLatLon(const glm::dvec3 &p) const
    {
        const double lat = lat0 + p.y / 111'320.0;
        const double lon = lon0 + p.x / (111'320.0 * std::cos(lat0 * kDeg));
        return {lat, lon};
    }

    double Scene::groundAt(double x, double y) const
    {
        // On (or very near) the paved area, use the road surface; elsewhere the terrain.
        double best = 1e18, bestS = 0;
        for (size_t i = 0; i < road.points.size(); i += 5)
        {
            const auto &rp = road.points[i];
            const double d = glm::length(glm::dvec2(rp.p) - glm::dvec2(x, y));
            if (d < best)
            {
                best = d;
                bestS = rp.s;
            }
        }
        for (double s = std::max(0.0, bestS - 12); s <= std::min(road.length(), bestS + 12); s += 1)
        {
            const double d = glm::length(glm::dvec2(road.at(s).p) - glm::dvec2(x, y));
            if (d < best)
            {
                best = d;
                bestS = s;
            }
        }
        const RoadPoint rp = road.at(bestS);
        if (best <= road.halfWidth() + 0.5)
            return rp.p.z;
        if (rp.bridge && best < road.halfWidth() + 6)
            return rp.p.z; // stays on the deck edge
        return terrain.heightAt(x, y);
    }

    void groundActors(const Scene &scene, std::vector<ActorTrack> &actors)
    {
        for (auto &a : actors)
            for (auto &p : a.poses)
                p.pos.z = scene.groundAt(p.pos.x, p.pos.y);
    }

    std::vector<std::string> corridorIds()
    {
        return {"mountain-downgrade", "icy-bridge-curve", "tanker-ramp-rollover", "downtown-signal-queue",
                "fog-hill-crest", "work-zone-tailgating", "snow-downhill-jackknife"};
    }

    Scene sceneAroundRoad(std::string id, std::string name, std::string description, Road road, Biome biome, double lat0,
                          double lon0, uint32_t seed, int treeCount)
    {
        Scene sc;
        sc.id = std::move(id);
        sc.name = std::move(name);
        sc.description = std::move(description);
        sc.lat0 = lat0;
        sc.lon0 = lon0;
        sc.biome = biome;
        sc.road = std::move(road);
        sc.terrain = terrainAroundRoad(sc.road, sc.biome, 1400, 12, seed, std::nullopt);
        scatterTrees(sc, treeCount, seed + 7, 25, 32);
        return sc;
    }

    std::shared_ptr<const Scene> loadScene(const std::string &id)
    {
        if (isRouteSceneId(id))
            return loadRouteScene(id);
        static std::mutex mu;
        static std::map<std::string, std::shared_ptr<const Scene>> cache;
        std::lock_guard<std::mutex> lk(mu);
        if (auto it = cache.find(id); it != cache.end())
            return it->second;
        Scene sc;
        if (id == "mountain-downgrade")
            sc = mountainDowngrade();
        else if (id == "icy-bridge-curve")
            sc = icyBridgeCurve();
        else if (id == "tanker-ramp-rollover")
            sc = tankerRamp();
        else if (id == "downtown-signal-queue")
            sc = downtownQueue();
        else if (id == "fog-hill-crest")
            sc = fogCrest();
        else if (id == "work-zone-tailgating")
            sc = workZone();
        else if (id == "snow-downhill-jackknife")
            sc = snowJackknife();
        else
            throw std::out_of_range("unknown corridor: " + id);
        auto ptr = std::make_shared<const Scene>(std::move(sc));
        cache[id] = ptr;
        return ptr;
    }

    // ------------------------------------------------------------------ real-world loaders

    bool loadGeoTiffTerrain(const std::string &path, Scene &scene, double extentM, double cellM, std::string &error)
    {
#ifdef TV_WITH_GDAL
        GDALAllRegister();
        std::unique_ptr<GDALDataset> ds(static_cast<GDALDataset *>(GDALOpen(path.c_str(), GA_ReadOnly)));
        if (!ds)
        {
            error = "cannot open " + path;
            return false;
        }
        double gt[6];
        if (ds->GetGeoTransform(gt) != CE_None)
        {
            error = "no geotransform in " + path;
            return false;
        }
        GDALRasterBand *band = ds->GetRasterBand(1);
        const int w = ds->GetRasterXSize(), hgt = ds->GetRasterYSize();
        std::vector<float> src(static_cast<size_t>(w) * hgt);
        if (band->RasterIO(GF_Read, 0, 0, w, hgt, src.data(), w, hgt, GDT_Float32, 0, 0) != CE_None)
        {
            error = "failed to read raster";
            return false;
        }
        // Assumes a geographic (lon/lat) raster such as USGS 3DEP; resample onto the local ENU grid.
        Heightfield h;
        h.cell = cellM;
        h.origin = {-extentM / 2, -extentM / 2};
        h.nx = h.ny = static_cast<int>(extentM / cellM) + 1;
        h.z.resize(static_cast<size_t>(h.nx) * h.ny);
        for (int j = 0; j < h.ny; ++j)
            for (int i = 0; i < h.nx; ++i)
            {
                const glm::dvec2 ll = scene.toLatLon({h.origin.x + i * cellM, h.origin.y + j * cellM, 0});
                const double px = (ll.y - gt[0]) / gt[1], py = (ll.x - gt[3]) / gt[5];
                const int ix = std::clamp(static_cast<int>(px), 0, w - 1), iy = std::clamp(static_cast<int>(py), 0, hgt - 1);
                h.z[static_cast<size_t>(j) * h.nx + i] = src[static_cast<size_t>(iy) * w + ix];
            }
        scene.terrain = std::move(h);
        scene.terrainSource = "geotiff:" + path;
        return true;
#else
        (void)path;
        (void)scene;
        (void)extentM;
        (void)cellM;
        error = "built without GDAL (configure with -DTV_WITH_GDAL=ON)";
        return false;
#endif
    }

    int loadOsmBuildings(const std::string &path, Scene &scene, std::string &error)
    {
        std::ifstream f(path);
        if (!f)
        {
            error = "cannot open " + path;
            return 0;
        }
        nlohmann::json j;
        try
        {
            f >> j;
        }
        catch (const std::exception &e)
        {
            error = std::string("invalid GeoJSON: ") + e.what();
            return 0;
        }
        const double mPerDegLat = 111'320.0, mPerDegLon = 111'320.0 * std::cos(scene.lat0 * kDeg);
        int n = 0;
        for (const auto &feat : j.value("features", nlohmann::json::array()))
        {
            const auto &g = feat["geometry"];
            if (g.value("type", "") != "Polygon")
                continue;
            const auto &ring = g["coordinates"][0];
            glm::dvec2 lo(1e18), hi(-1e18);
            for (const auto &c : ring)
            {
                const glm::dvec2 p((c[0].get<double>() - scene.lon0) * mPerDegLon, (c[1].get<double>() - scene.lat0) * mPerDegLat);
                lo = glm::min(lo, p);
                hi = glm::max(hi, p);
            }
            const auto &props = feat.value("properties", nlohmann::json::object());
            double height = 10;
            auto num = [](const nlohmann::json &v)
            {
                return v.is_number() ? v.get<double>() : v.is_string() ? std::atof(v.get<std::string>().c_str())
                                                                       : 0.0;
            };
            if (props.contains("height"))
                height = num(props["height"]);
            else if (props.contains("building:levels"))
                height = num(props["building:levels"]) * 3.2;
            Building b;
            b.center = (lo + hi) * 0.5;
            b.width = std::max(3.0, hi.x - lo.x);
            b.depth = std::max(3.0, hi.y - lo.y);
            b.height = std::max(3.0, height);
            b.color = {0.62f, 0.63f, 0.66f};
            scene.buildings.push_back(b); // axis-aligned bounding box of the footprint
            ++n;
        }
        return n;
    }

} // namespace tv::scenario
