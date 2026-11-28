#include <gtest/gtest.h>

#include <cmath>
#include <sstream>

#include "tv/scenario/dataset.hpp"
#include "tv/scenario/physics.hpp"
#include "tv/scenario/scene.hpp"
#include "tv/scenario/scenario_json.hpp"

using namespace tv::scenario;

namespace {

Road flat(double length = 4000) {
    return buildRoadFromAlignment("flat", {0, 0}, 0, {{length, 0, 0}}, [](double) { return 100.0; });
}

Road curve(double radius, double deltaDeg, double grade = 0) {
    return buildRoadFromAlignment("curve", {0, 0}, 0, {{800, 0, 0}, {0, radius, deltaDeg}, {800, 0, 0}},
                                  [grade](double s) { return 1000 + grade * s; });
}

ScenarioInput base(double mph) {
    ScenarioInput in;
    in.horizonM = 3000;
    in.driver.speedMps = mph * kMphToMps;
    in.driver.curveSpeedCompliance = 0;
    in.leadHardBrakeRatePerHour = 0;
    return in;
}

const MechanismScore& find(const ScenarioResult& r, IncidentType t) {
    for (const auto& m : r.mechanisms)
        if (m.type == t) return m;
    throw std::logic_error("missing mechanism");
}

}  // namespace

TEST(WeatherIntegration, TypedConditionsFromBackendAffectPhysicsAndKeepMissingDefaults) {
    Scene scene;
    scene.id = "weather-contract";
    scene.road = flat();
    scene.defaults.conditions.visibilityM = 9000;
    const auto dry = parseRequest({{"conditions", {{"surface", "dry"}}}}, scene);
    const auto ice = parseRequest({{"conditions", {{"surface", "ice"}, {"visibilityM", 500}, {"night", true}}}}, scene);
    EXPECT_DOUBLE_EQ(dry.input.conditions.visibilityM, 9000);
    EXPECT_EQ(ice.input.conditions.surface, Surface::Ice);
    EXPECT_DOUBLE_EQ(ice.input.conditions.visibilityM, 500);
    EXPECT_TRUE(ice.input.conditions.night);
    EXPECT_LT(brakingDecel(ice.input, 0), brakingDecel(dry.input, 0));
}

TEST(Road, AlignmentArcHasRequestedRadius) {
    const Road r = curve(250, 60);
    EXPECT_NEAR(r.minRadius(900, 1000), 250, 15);
    EXPECT_GT(r.minRadius(0, 700), 5000);  // tangent
    EXPECT_NEAR(r.length(), 800 + 250 * 60 * 3.14159265 / 180 + 800, 10);
}

TEST(Truck, ThresholdsAndBrakingMatchPublishedFigures) {
    TruckConfig loaded{CargoType::DryVan, 1.0};
    TruckConfig empty{CargoType::Empty, 0.0};
    EXPECT_NEAR(loaded.rolloverThresholdG(), 0.35, 1e-9);  // typical loaded van
    EXPECT_GT(empty.rolloverThresholdG(), 0.5);
    EXPECT_NEAR(loaded.grossMassKg(), 36'287, 1);          // 80,000 lb

    // Braking distance (after brakes apply) from 65 mph on dry asphalt: published guidance ranges
    // from ~340 ft (fleet-safety tables) to 525 ft (Utah DOT / FMCSA). Model should sit in that band.
    ScenarioInput in;
    in.truck = loaded;
    const double v = 65 * kMphToMps;
    const double feet = v * v / (2 * brakingDecel(in, 0)) / 0.3048;
    EXPECT_GT(feet, 320);
    EXPECT_LT(feet, 530);

    in.conditions.surface = Surface::Ice;
    EXPECT_GT(v * v / (2 * brakingDecel(in, 0)), 4 * v * v / (2 * brakingDecel(ScenarioInput{}, 0)));
}

TEST(Mechanisms, LoopRampRollsTankerAtSpeedButNotAtAdvisorySpeed) {
    const Road ramp = curve(60, -200);
    ScenarioInput in = base(40);
    in.truck = {CargoType::HazmatTanker, 1.0};
    const ScenarioResult fast = evaluate(ramp, in);
    EXPECT_EQ(fast.mostLikely.type, IncidentType::Rollover);
    EXPECT_GT(fast.mostLikely.likelihood, 0.8);

    in.driver.speedMps = 22 * kMphToMps;
    EXPECT_LT(find(evaluate(ramp, in), IncidentType::Rollover).likelihood, 0.1);
}

TEST(Mechanisms, IceTurnsACurveIntoASlideThatDryRoadWouldNotCause) {
    const Road r = curve(380, 50);
    ScenarioInput in = base(55);
    const ScenarioResult dry = evaluate(r, in);
    EXPECT_LT(dry.crashLikelihood, 0.1);

    in.conditions.surface = Surface::Ice;
    const ScenarioResult ice = evaluate(r, in);
    EXPECT_EQ(ice.mostLikely.type, IncidentType::RunOffRoad);
    EXPECT_GT(ice.mostLikely.likelihood, 0.9);
}

TEST(Mechanisms, EmptyTrailerBrakingInSnowyCurveJackknifes) {
    const Road r = curve(260, 50, -0.04);
    ScenarioInput in = base(50);
    in.conditions.surface = Surface::Snow;
    in.truck = {CargoType::Empty, 0};
    in.driver.brakesInCurves = true;
    EXPECT_EQ(evaluate(r, in).mostLikely.type, IncidentType::Jackknife);
}

TEST(Mechanisms, RearEndDependsOnSightDistance) {
    const Road r = flat();
    ScenarioInput in = base(55);
    in.traffic.push_back({TrafficHazard::Kind::StoppedQueue, 2000, 600, 1.0});
    EXPECT_LT(find(evaluate(r, in), IncidentType::RearEnd).likelihood, 0.05);
    in.traffic[0].sightDistanceM = 70;  // fog / crest
    const ScenarioResult res = evaluate(r, in);
    const auto& m = find(res, IncidentType::RearEnd);
    EXPECT_GT(m.likelihood, 0.7);
    EXPECT_GT(m.demandRatio, 1.5);
}

TEST(Mechanisms, EngineBrakePreventsRunawayOnLongDowngrade) {
    const Road r = buildRoadFromAlignment("descent", {0, 0}, 0, {{8000, 0, 0}, {0, 170, -70}, {500, 0, 0}},
                                          [](double s) { return 2500 - 0.06 * std::min(s, 8000.0); });
    ScenarioInput in = base(60);
    in.horizonM = 9000;
    in.driver.usesEngineBrake = false;
    const double without = find(evaluate(r, in), IncidentType::Runaway).likelihood;
    in.driver.usesEngineBrake = true;
    const double with = find(evaluate(r, in), IncidentType::Runaway).likelihood;
    EXPECT_GT(without, 0.6);
    EXPECT_LT(with, 0.1);
}

TEST(Trajectory, RolloverEndsOnItsSide) {
    const Road ramp = curve(60, -200);
    ScenarioInput in = base(40);
    in.truck = {CargoType::Tanker, 1.0};
    const ScenarioResult r = predict(ramp, in);
    ASSERT_FALSE(r.actors.empty());
    const Pose& last = r.actors[0].poses.back();
    EXPECT_NEAR(std::abs(last.roll), 3.14159265 / 2, 0.05);
    EXPECT_LT(last.speedMps, 0.1);
    EXPECT_GT(r.impactSpeedMps, 10);
}

TEST(Trajectory, RearEndHitsQueueAndPushesTheCar) {
    const Road r = flat();
    ScenarioInput in = base(55);
    in.traffic.push_back({TrafficHazard::Kind::StoppedQueue, 2000, 70, 1.0});
    const ScenarioResult res = predict(r, in);
    ASSERT_EQ(res.mostLikely.type, IncidentType::RearEnd);
    ASSERT_GE(res.actors.size(), 2u);
    EXPECT_GT(res.impactSpeedMps, 5);
    const auto& car = res.actors[1].poses;
    EXPECT_GT(glm::length(car.back().pos - car.front().pos), 5) << "struck car should be shoved forward";
    // Truck never passes through the car: its front stays behind the car's final position.
    EXPECT_LT(res.actors[0].poses.back().pos.x + 6.5, car.back().pos.x + 3);
}

TEST(Trajectory, StopsInTimeWhenQueueVisibleEarly) {
    const Road r = flat();
    ScenarioInput in = base(45);
    in.traffic.push_back({TrafficHazard::Kind::StoppedQueue, 2000, 400, 1.0});
    in.leadHardBrakeRatePerHour = 0;
    const ScenarioResult res = evaluate(r, in);
    MechanismScore m = find(res, IncidentType::RearEnd);
    double tEvent = 0, impact = 0;
    simulate(r, in, m, tEvent, impact);
    EXPECT_EQ(impact, 0);
}

TEST(Scenes, AllShowcaseCorridorsPredictTheirDesignedIncident) {
    const std::pair<const char*, IncidentType> expected[] = {
        {"mountain-downgrade", IncidentType::Runaway},     {"icy-bridge-curve", IncidentType::RunOffRoad},
        {"tanker-ramp-rollover", IncidentType::Rollover},  {"downtown-signal-queue", IncidentType::RearEnd},
        {"fog-hill-crest", IncidentType::RearEnd},         {"work-zone-tailgating", IncidentType::RearEnd},
        {"snow-downhill-jackknife", IncidentType::Jackknife}};
    for (const auto& [id, type] : expected) {
        const auto sc = loadScene(id);
        const ScenarioResult r = evaluate(sc->road, sc->defaults);
        EXPECT_EQ(r.mostLikely.type, type) << id;
        // Terrain must cover the road, and the road must sit on the ground.
        const RoadPoint mid = sc->road.at(sc->road.length() / 2);
        EXPECT_NEAR(sc->groundAt(mid.p.x, mid.p.y), mid.p.z, 0.01) << id;
    }
}

TEST(Dataset, WritesHeaderAndVariedOutcomes) {
    std::ostringstream out;
    const DatasetSummary s = writeDataset(out, {400, 3});
    EXPECT_EQ(s.rows, 400);
    const std::string csv = out.str();
    EXPECT_EQ(csv.rfind("surface,friction,", 0), 0u);
    EXPECT_EQ(std::count(csv.begin(), csv.end(), '\n'), 401);
    int kinds = 0;
    for (int n : s.byOutcome) kinds += n > 0;
    EXPECT_GE(kinds, 4) << "dataset should contain several outcome classes";
    EXPECT_GT(s.byOutcome[0], 50) << "most trips should end without an incident";
}
