#include <gtest/gtest.h>

#include "tv/scenario/cost.hpp"

using namespace tv::scenario;

namespace {
ScenarioResult incident(IncidentType t, double impactMph, Severity sev, double likelihood = 0.5) {
    ScenarioResult r;
    r.mostLikely.type = t;
    r.impactSpeedMps = impactMph * kMphToMps;
    r.severity = sev;
    r.crashLikelihood = likelihood;
    return r;
}

double lineValue(const CostEstimate& e, const std::string& key) {
    for (const auto& l : e.carrierDirect)
        if (l.key == key) return l.expected;
    return -1;
}
}  // namespace

TEST(Cost, SocietalUsesFmcsa2023FiguresWeightedBySeverity) {
    const auto e = estimateCost(incident(IncidentType::RearEnd, 30, {0.1, 0.5, 0.4}), {});
    EXPECT_NEAR(e.societal.expected, 0.1 * 15'230'414 + 0.5 * 326'810 + 0.4 * 49'398, 1);
    EXPECT_NE(e.societal.source.find("FMCSA"), std::string::npos);
}

TEST(Cost, HazmatRolloverAddsRemediationAndTotalsAddUp) {
    TruckConfig tanker{CargoType::HazmatTanker, 1.0, 40'000, 180'000};
    const auto e = estimateCost(incident(IncidentType::Rollover, 40, {0.06, 0.55, 0.39}, 0.8), tanker);
    EXPECT_GT(lineValue(e, "hazmat_cleanup"), 1e6);
    EXPECT_LT(lineValue(e, "fuel_spill"), 0);
    double sum = 0;
    for (const auto& l : e.carrierDirect) {
        sum += l.expected;
        EXPECT_LE(l.low, l.expected);
        EXPECT_GE(l.high, l.expected);
        EXPECT_FALSE(l.source.empty());
    }
    EXPECT_NEAR(e.carrierDirectTotal, sum, 1e-6);
    EXPECT_NEAR(e.expectedCarrierExposure, 0.8 * sum, 1e-6);
}

TEST(Cost, EmptyTrailerHasNoCargoLossAndReeferSpoilsMore) {
    const auto empty = estimateCost(incident(IncidentType::Jackknife, 40, {0, 0.3, 0.7}), {CargoType::Empty, 0, 0, 150'000});
    EXPECT_EQ(lineValue(empty, "cargo_loss"), 0);
    const auto van = estimateCost(incident(IncidentType::Jackknife, 40, {0, 0.3, 0.7}), {CargoType::DryVan, 1, 100'000});
    const auto reefer = estimateCost(incident(IncidentType::Jackknife, 40, {0, 0.3, 0.7}), {CargoType::Reefer, 1, 100'000});
    EXPECT_GT(lineValue(reefer, "cargo_loss"), lineValue(van, "cargo_loss"));
}

TEST(Cost, NoIncidentMeansNoCost) {
    const auto e = estimateCost(incident(IncidentType::None, 0, {0, 0, 1}), {});
    EXPECT_TRUE(e.carrierDirect.empty());
    EXPECT_EQ(e.carrierDirectTotal, 0);
}

TEST(Severity, FasterRearEndsAreMoreSevere) {
    const TruckConfig t;
    const Severity slow = severityFor(IncidentType::RearEnd, 10 * kMphToMps, t);
    const Severity fast = severityFor(IncidentType::RearEnd, 55 * kMphToMps, t);
    EXPECT_GT(fast.pFatal, slow.pFatal * 5);
    EXPECT_NEAR(fast.pFatal + fast.pInjury + fast.pPropertyOnly, 1, 1e-9);
}
