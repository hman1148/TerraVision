#include <gtest/gtest.h>

#include <cmath>

#include "tv/vision/lead_tracker.hpp"

using namespace tv::vision;

namespace {
constexpr int W = 1280, H = 720;

// A car of real width 1.8 m, centred in our lane, at distance d (pinhole, focal f).
Detection carAt(double d, double f, const CameraModel& cam) {
    Detection det;
    det.cls = ObjectClass::Car;
    det.confidence = 0.9f;
    const float wpx = static_cast<float>(f * 1.8 / d);
    const float yb = static_cast<float>(cam.horizonYFrac * H + f * cam.mountHeightM / d);
    det.box = {W / 2.f - wpx / 2, yb - wpx * 0.8f, W / 2.f + wpx / 2, yb};
    det.inEgoLane = true;
    return det;
}
}  // namespace

TEST(EgoLane, CentredObjectIsInLaneAndShoulderIsNot) {
    EgoLane lane;
    EXPECT_TRUE(lane.contains({600, 500, 680, 600}, W, H, 0.45f));
    EXPECT_FALSE(lane.contains({20, 500, 120, 600}, W, H, 0.45f));
    EXPECT_FALSE(lane.contains({600, 100, 680, 200}, W, H, 0.45f));  // above horizon
}

TEST(Distance, WidthAndGroundCuesAgreeOnSyntheticCar) {
    CameraModel cam;
    cam.focalLengthPx = 1000;
    const auto det = carAt(25.0, cam.focalLengthPx, cam);
    EXPECT_NEAR(estimateDistanceM(det, W, H, cam), 25.0, 0.1);
}

TEST(LeadTracker, EstimatesTtcForClosingLeadVehicle) {
    // Ego at 25 m/s, lead at 15 m/s: closing at 10 m/s from 40 m -> TTC(t) = (40 - 10t)/10.
    CameraModel cam;
    cam.focalLengthPx = 1000;
    LeadTracker tracker;
    LeadVehicle lead;
    double t = 0;
    for (int i = 0; i <= 10; ++i, t += 0.1) {
        std::vector<Detection> dets{carAt(40.0 - 10.0 * t, cam.focalLengthPx, cam)};
        lead = tracker.update(dets, 1000.0 + t, W, H, cam, 25.0);
        EXPECT_EQ(dets[0].trackId, 1) << "same car must keep its track id";
    }
    // At the last frame t = 1.0 s: distance 30 m, TTC 3 s, headway 30/25 s.
    ASSERT_TRUE(lead.present);
    EXPECT_NEAR(lead.distanceM, 30.0, 0.5);
    EXPECT_NEAR(lead.ttcS, 3.0, 0.05);
    EXPECT_NEAR(lead.closingSpeedMps, 10.0, 0.3);
    EXPECT_NEAR(lead.headwayS, 1.2, 0.05);
}

TEST(LeadTracker, NoTtcWhenGapIsSteady) {
    CameraModel cam;
    cam.focalLengthPx = 1000;
    LeadTracker tracker;
    LeadVehicle lead;
    for (int i = 0; i < 10; ++i) {
        std::vector<Detection> dets{carAt(30.0, cam.focalLengthPx, cam)};
        lead = tracker.update(dets, i * 0.1, W, H, cam, 25.0);
    }
    ASSERT_TRUE(lead.present);
    EXPECT_EQ(lead.ttcS, 0.0);
}

TEST(LeadTracker, TimeGapResetsTracks) {
    CameraModel cam;
    LeadTracker tracker;
    std::vector<Detection> a{carAt(30, 800, cam)};
    tracker.update(a, 0.0, W, H, cam, 20);
    std::vector<Detection> b{carAt(30, 800, cam)};
    tracker.update(b, 10.0, W, H, cam, 20);
    EXPECT_NE(a[0].trackId, b[0].trackId);
}

TEST(TrackerRegistry, SeparatesVehiclesAndEvictsIdle) {
    TrackerRegistry reg({}, 10.0);
    auto a = reg.acquire("truck-1", 0);
    auto b = reg.acquire("truck-2", 0);
    EXPECT_NE(a.get(), b.get());
    EXPECT_EQ(reg.acquire("truck-1", 1).get(), a.get());
    reg.acquire("truck-3", 20);  // sweep: truck-1/2 idle > 10 s
    EXPECT_EQ(reg.size(), 1u);
}
