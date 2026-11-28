#pragma once

#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "tv/vision/types.hpp"

namespace tv::vision {

// Ego-lane region as a trapezoid in normalised image coordinates: wide at the bottom of the
// frame, narrowing to the horizon. A fixed region is a deliberate first step; a lane-
// segmentation head can replace it later without changing the tracker.
struct EgoLane {
    float bottomLeft = 0.30f, bottomRight = 0.70f;  // x fractions at the bottom row
    float topLeft = 0.46f, topRight = 0.54f;        // x fractions at the horizon row

    bool contains(const Box& box, int imgW, int imgH, float horizonYFrac) const;
};

// Monocular range estimate. Two independent cues are fused when both are usable:
//  - width prior:   d = f * W_real / w_px   (needs a class-specific real width)
//  - ground plane:  d = f * h_cam / (y_bottom - y_horizon)  (needs a flat road)
// Wide-angle dashcams distort both, so distance is approximate; TTC below does not depend on it.
double estimateDistanceM(const Detection& det, int imgW, int imgH, const CameraModel& cam);

double focalLengthPx(const CameraModel& cam, int imgW);

struct TrackerConfig {
    float iouMatch = 0.3f;
    double maxTrackAgeS = 1.0;      // drop tracks not seen for this long
    double ttcWindowS = 2.0;        // history window for the scale-rate fit
    int minSamplesForTtc = 3;
    double minScaleRate = 0.01;     // 1/s; below this the lead is not considered closing
    double maxReportedTtcS = 30.0;  // larger TTCs are reported as 0 (not a near-term risk)
    double resetGapS = 1.5;         // a gap this long (or time going backwards) resets state
};

// Tracks objects across consecutive frames from ONE camera and estimates the lead vehicle's
// time-to-collision from the rate of change of its apparent width:
//   TTC = w / (dw/dt)  (computed via a least-squares fit of 1/w, which is linear in time)
// which holds for constant closing speed and needs no knowledge of the object's real size.
class LeadTracker {
public:
    explicit LeadTracker(TrackerConfig cfg = {}) : cfg_(cfg) {}

    // Assigns trackId on each detection and returns the lead vehicle estimate.
    LeadVehicle update(std::vector<Detection>& dets, double tSeconds, int imgW, int imgH,
                       const CameraModel& cam, double egoSpeedMps);

    size_t activeTracks() const { return tracks_.size(); }

private:
    struct Sample {
        double t;
        float width;
    };
    struct Track {
        int id;
        ObjectClass cls;
        Box box;
        double lastSeen;
        std::deque<Sample> history;
    };

    double scaleRate(const Track& tr) const;  // (dw/dt) / w, 1/s

    TrackerConfig cfg_;
    std::vector<Track> tracks_;
    int nextId_ = 1;
    double lastT_ = -1;
};

// Holds one LeadTracker per vehicle. Thread-safe; evicts vehicles idle for `idleEvictS`.
class TrackerRegistry {
public:
    explicit TrackerRegistry(TrackerConfig cfg = {}, double idleEvictS = 60.0)
        : cfg_(cfg), idleEvictS_(idleEvictS) {}

    struct Entry {
        std::mutex mu;
        LeadTracker tracker;
        double lastUsedWall = 0;
        explicit Entry(TrackerConfig c) : tracker(c) {}
    };

    std::shared_ptr<Entry> acquire(const std::string& vehicleId, double nowWallS);
    size_t size() const;

private:
    TrackerConfig cfg_;
    double idleEvictS_;
    mutable std::mutex mu_;
    std::unordered_map<std::string, std::shared_ptr<Entry>> entries_;
    double lastSweep_ = 0;
};

}  // namespace tv::vision
