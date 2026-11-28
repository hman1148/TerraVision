#include <gtest/gtest.h>

#include <cmath>

#include "tv/scenario/route.hpp"
#include "tv/scenario/scenario_json.hpp"

using namespace tv::scenario;

namespace {

AheadRequest loadedVan(double mph, bool engineBrake, Surface surface = Surface::Dry) {
    AheadRequest q;
    q.base.truck = {CargoType::DryVan, 1.0, 120'000, 165'000};
    q.base.driver.speedMps = mph * kMphToMps;
    q.base.driver.usesEngineBrake = engineBrake;
    q.base.driver.curveSpeedCompliance = 0.6;
    q.base.leadHardBrakeRatePerHour = 0.3;
    q.conditions.surface = surface;
    q.lookaheadM = 30'000;
    return q;
}

}  // namespace

TEST(Routes, ProfilesMatchPublishedElevations) {
    const auto r = loadRoute("i70-wb-eisenhower-vail");
    // West portal 11,158 ft (published); our profile integrates grades from Georgetown.
    const double westPortal = r->stationAtMilepost(212.7);
    ASSERT_GT(westPortal, 0);
    EXPECT_NEAR(r->elevationAt(westPortal) / 0.3048, 11'158, 300);
    // Silverthorne (exit 205) ~8,780 ft after the 7% Straight Creek descent.
    EXPECT_NEAR(r->elevationAt(r->stationAtMilepost(205)) / 0.3048, 8'780, 350);
    const auto g = loadRoute("i5-nb-grapevine");
    // 2,613 ft of descent over the first 11.6 miles (published).
    const double drop = g->elevationAt(0) - g->elevationAt(g->stationAtMilepost(11.5));
    EXPECT_NEAR(drop / 0.3048, 2'613, 250);
}

TEST(Routes, MilepostsAndLocationRoundTrip) {
    const auto r = loadRoute("i70-wb-eisenhower-vail");
    const double s = r->stationAtMilepost(209.0);
    EXPECT_NEAR(r->milepostAt(s), 209.0, 1e-6);
    const glm::dvec2 ll = r->latLonAt(s);
    const RouteFix f = locateOnRoute(*r, ll.x, ll.y);
    EXPECT_NEAR(f.stationM, s, 50);
    EXPECT_LT(f.offsetM, 5);
    EXPECT_EQ(r->position(209.0), "MP 209.0");
    EXPECT_EQ(loadRoute("i5-nb-grapevine")->position(6.5), "mile 6.5 past Tejon Summit");
}

TEST(RoadAhead, StraightCreekRunawayWithoutEngineBrakeAndAdviceFixesIt) {
    const auto r = loadRoute("i70-wb-eisenhower-vail");
    AheadRequest q = loadedVan(60, false, Surface::Wet);
    q.fromStationM = r->stationAtMilepost(216);
    const AheadResult a = assessRoadAhead(*r, q);
    ASSERT_FALSE(a.hazards.empty());
    const Hazard& h = a.hazards.front();
    EXPECT_EQ(h.segment.top.type, IncidentType::Runaway);
    EXPECT_EQ(h.segment.name, "Straight Creek descent");
    EXPECT_GT(h.segment.brakeTempPeakC, 450);
    EXPECT_GT(h.distanceAheadM, 0);
    EXPECT_NE(h.headline.find("7% downgrade"), std::string::npos);
    EXPECT_NE(h.headline.find("MP 212.7"), std::string::npos);
    // The advice has to actually work when re-scored.
    EXPECT_TRUE(h.advice.engineBrake || h.advice.maxSpeedMph > 0);
    EXPECT_LT(h.advice.likelihoodAfter, 0.15);
    AheadRequest fixed = q;
    fixed.base.driver.usesEngineBrake = fixed.base.driver.usesEngineBrake || h.advice.engineBrake;
    if (h.advice.maxSpeedMph > 0) fixed.base.driver.speedMps = h.advice.maxSpeedMph * kMphToMps;
    const AheadResult b = assessRoadAhead(*r, fixed);
    for (const auto& hz : b.hazards) EXPECT_NE(hz.segment.name, "Straight Creek descent");
}

TEST(RoadAhead, EngineBrakeAndSlowSpeedKeepTheDescentClear) {
    const auto r = loadRoute("i5-nb-grapevine");
    AheadRequest q = loadedVan(45, true);
    const AheadResult a = assessRoadAhead(*r, q);
    for (const auto& s : a.segments) EXPECT_LT(s.brakeTempPeakC, 400) << s.name;
    EXPECT_TRUE(a.hazards.empty());
}

TEST(RoadAhead, BrakeHeatCarriesIntoTheNextSegment) {
    const auto r = loadRoute("i70-wb-eisenhower-vail");
    AheadRequest q = loadedVan(55, false);
    q.fromStationM = r->stationAtMilepost(212.7);
    const AheadResult a = assessRoadAhead(*r, q);
    ASSERT_GE(a.segments.size(), 2u);
    EXPECT_NEAR(a.segments[1].brakeTempInC, a.segments[0].brakeTempPeakC, 60);
}

TEST(RoadAhead, HazmatTunnelAndChainLawCompliance) {
    const auto r = loadRoute("i70-wb-eisenhower-vail");
    AheadRequest q = loadedVan(50, true);
    q.base.truck.cargo = CargoType::HazmatTanker;
    q.conditions.snowLineM = 10'000 * 0.3048;
    q.lookaheadM = 80'000;
    const AheadResult a = assessRoadAhead(*r, q);
    bool tunnel = false, chains = false;
    for (const auto& c : a.compliance) {
        tunnel |= c.code == "hazmat_tunnel";
        chains |= c.code == "chain_law";
    }
    EXPECT_TRUE(tunnel);
    EXPECT_TRUE(chains);
    // The tunnel itself is always dry.
    for (const auto& s : a.segments)
        if (s.name.find("Tunnel (westbound bore)") != std::string::npos) EXPECT_EQ(s.surface, Surface::Dry);
}

TEST(RoadAhead, HazardsCarryARenderableScene) {
    const auto r = loadRoute("i5-nb-grapevine");
    AheadRequest q = loadedVan(60, false);
    const AheadResult a = assessRoadAhead(*r, q);
    ASSERT_FALSE(a.hazards.empty());
    const Hazard& h = a.hazards.front();
    const auto scene = loadScene(h.sceneId);
    ASSERT_TRUE(scene);
    EXPECT_GT(scene->road.length(), 4000);
    ScenarioInput in = scene->defaults;
    in.truck = q.base.truck;
    in.driver = q.base.driver;
    in.startStationM = h.sceneStartStationM;
    in.horizonM = 5800;
    in.initialBrakeTempC = h.sceneInitialBrakeTempC;
    const ScenarioResult pr = predict(scene->road, in);
    EXPECT_EQ(pr.mostLikely.type, IncidentType::Runaway);
    EXPECT_FALSE(pr.actors.empty());
}

TEST(RoadAhead, JsonRoundTrip) {
    const auto r = loadRoute("i80-wb-donner");
    const nlohmann::json body = {{"fromMilepost", 9.0},
                                 {"truck", {{"cargo", "empty"}}},
                                 {"driver", {{"speedMps", 22.0}, {"brakesInCurves", true}}},
                                 {"conditions", {{"surface", "wet"}, {"snowLineFt", 6000}, {"aboveSnowLine", "snow"}}}};
    const AheadRequest q = parseAheadRequest(body, *r);
    EXPECT_NEAR(r->milepostAt(q.fromStationM), 9.0, 0.01);
    EXPECT_NEAR(q.conditions.snowLineM, 6000 * 0.3048, 1e-6);
    const auto j = aheadToJson(*r, assessRoadAhead(*r, q), q);
    ASSERT_FALSE(j["hazards"].empty());
    EXPECT_EQ(j["hazards"][0]["mechanism"], "jackknife");
    EXPECT_TRUE(j["hazards"][0]["smoothBraking"].get<bool>());
}

TEST(RoadAhead, LiveTruckArrivesWithBrakesHeatedByTheRoadBehindIt) {
    const auto r = loadRoute("i5-nb-grapevine");
    AheadRequest q = loadedVan(60, false);
    q.fromStationM = r->stationAtMilepost(9.5);  // three miles down Grapevine Hill
    q.lookaheadM = 8000;
    const AheadResult cold = assessRoadAhead(*r, q);
    q.warmupM = 8000;
    const AheadResult warm = assessRoadAhead(*r, q);
    EXPECT_NEAR(cold.brakeTempNowC, 60, 1e-6);
    EXPECT_GT(warm.brakeTempNowC, 300);
    ASSERT_FALSE(warm.hazards.empty());
    EXPECT_EQ(warm.hazards.front().segment.top.type, IncidentType::Runaway);
    EXPECT_GT(warm.hazards.front().segment.top.likelihood, cold.hazards.empty() ? 0.0 : cold.hazards.front().segment.top.likelihood);
}
