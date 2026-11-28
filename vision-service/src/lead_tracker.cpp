#include "tv/vision/lead_tracker.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace tv::vision {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kDefaultHfovDeg = 100.0;  // typical wide road-facing fleet dashcam

double realWidthM(ObjectClass c) {
    switch (c) {
        case ObjectClass::Car: return 1.8;
        case ObjectClass::Truck: return 2.5;   // FMCSA max trailer width is 102 in (2.59 m)
        case ObjectClass::Bus: return 2.55;
        case ObjectClass::Motorcycle: return 0.8;
        default: return 0.0;
    }
}
}  // namespace

bool EgoLane::contains(const Box& box, int imgW, int imgH, float horizonYFrac) const {
    const float yb = box.y2 / imgH;           // object contact point with the road
    const float hy = horizonYFrac;
    if (yb <= hy) return false;               // above the horizon cannot be on our road
    const float t = (yb - hy) / (1.f - hy);   // 0 at horizon, 1 at bottom row
    const float left = topLeft + (bottomLeft - topLeft) * t;
    const float right = topRight + (bottomRight - topRight) * t;

    // In-lane if the bottom edge overlaps the lane span by at least 30% of the lane width
    // (or of the object width, for narrow objects such as pedestrians).
    const float bl = box.x1 / imgW, br = box.x2 / imgW;
    const float overlap = std::min(br, right) - std::max(bl, left);
    const float ref = std::min(right - left, br - bl);
    return ref > 0 && overlap >= 0.3f * ref;
}

double focalLengthPx(const CameraModel& cam, int imgW) {
    if (cam.focalLengthPx > 0) return cam.focalLengthPx;
    return (imgW / 2.0) / std::tan(kDefaultHfovDeg * kPi / 360.0);
}

double estimateDistanceM(const Detection& det, int imgW, int imgH, const CameraModel& cam) {
    const double f = focalLengthPx(cam, imgW);
    double sum = 0;
    int n = 0;

    const double w = realWidthM(det.cls);
    if (w > 0 && det.box.width() > 2.f) {
        sum += f * w / det.box.width();
        ++n;
    }
    const double dy = det.box.y2 - cam.horizonYFrac * imgH;
    if (cam.mountHeightM > 0 && dy > 2.0) {
        sum += f * cam.mountHeightM / dy;
        ++n;
    }
    return n ? sum / n : 0.0;
}

double LeadTracker::scaleRate(const Track& tr) const {
    const auto& h = tr.history;
    if (static_cast<int>(h.size()) < cfg_.minSamplesForTtc) return 0.0;
    // Apparent width w = f*W/d grows hyperbolically as the gap closes, so a straight-line fit on
    // w lags. Its inverse u = 1/w = d/(f*W) is exactly linear in time at constant closing speed,
    // so fit u(t) by least squares and use  TTC = u / (-du/dt)  =>  rate = -slope / u_now.
    double mt = 0, mu = 0;
    for (const auto& s : h) {
        if (s.width <= 0) return 0.0;
        mt += s.t;
        mu += 1.0 / s.width;
    }
    mt /= h.size();
    mu /= h.size();
    double num = 0, den = 0;
    for (const auto& s : h) {
        num += (s.t - mt) * (1.0 / s.width - mu);
        den += (s.t - mt) * (s.t - mt);
    }
    if (den <= 1e-9) return 0.0;
    const double slope = num / den;
    const double uNow = mu + slope * (h.back().t - mt);  // fitted value at the latest sample
    return uNow > 0 ? -slope / uNow : 0.0;
}

LeadVehicle LeadTracker::update(std::vector<Detection>& dets, double t, int imgW, int imgH,
                                const CameraModel& cam, double egoSpeedMps) {
    if (lastT_ >= 0 && (t < lastT_ || t - lastT_ > cfg_.resetGapS)) tracks_.clear();
    lastT_ = t;

    // Greedy IoU association, best pairs first, same class only.
    struct Pair {
        float iou;
        size_t det, track;
    };
    std::vector<Pair> pairs;
    for (size_t d = 0; d < dets.size(); ++d)
        for (size_t k = 0; k < tracks_.size(); ++k)
            if (tracks_[k].cls == dets[d].cls) {
                const float v = iou(dets[d].box, tracks_[k].box);
                if (v >= cfg_.iouMatch) pairs.push_back({v, d, k});
            }
    std::sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) { return a.iou > b.iou; });

    std::vector<bool> detUsed(dets.size(), false), trackUsed(tracks_.size(), false);
    for (const auto& p : pairs) {
        if (detUsed[p.det] || trackUsed[p.track]) continue;
        detUsed[p.det] = trackUsed[p.track] = true;
        Track& tr = tracks_[p.track];
        tr.box = dets[p.det].box;
        tr.lastSeen = t;
        tr.history.push_back({t, dets[p.det].box.width()});
        while (!tr.history.empty() && t - tr.history.front().t > cfg_.ttcWindowS)
            tr.history.pop_front();
        dets[p.det].trackId = tr.id;
    }
    for (size_t d = 0; d < dets.size(); ++d) {
        if (detUsed[d]) continue;
        Track tr{nextId_++, dets[d].cls, dets[d].box, t, {}};
        tr.history.push_back({t, dets[d].box.width()});
        dets[d].trackId = tr.id;
        tracks_.push_back(std::move(tr));
    }
    tracks_.erase(std::remove_if(tracks_.begin(), tracks_.end(),
                                 [&](const Track& tr) { return t - tr.lastSeen > cfg_.maxTrackAgeS; }),
                  tracks_.end());

    // Lead = the closest in-lane vehicle seen in this frame (largest bottom y).
    const Detection* lead = nullptr;
    for (const auto& d : dets)
        if (d.inEgoLane && isVehicle(d.cls) && (!lead || d.box.y2 > lead->box.y2)) lead = &d;

    LeadVehicle out;
    if (!lead) return out;
    out.present = true;
    out.trackId = lead->trackId;
    out.confidence = lead->confidence;
    out.distanceM = estimateDistanceM(*lead, imgW, imgH, cam);
    if (egoSpeedMps > 1.0 && out.distanceM > 0) out.headwayS = out.distanceM / egoSpeedMps;

    const auto it = std::find_if(tracks_.begin(), tracks_.end(),
                                 [&](const Track& tr) { return tr.id == lead->trackId; });
    if (it != tracks_.end()) {
        const double rate = scaleRate(*it);
        if (rate > cfg_.minScaleRate) {
            const double ttc = 1.0 / rate;
            if (ttc <= cfg_.maxReportedTtcS) {
                out.ttcS = ttc;
                out.closingSpeedMps = out.distanceM > 0 ? out.distanceM / ttc : 0.0;
            }
        }
    }
    return out;
}

std::shared_ptr<TrackerRegistry::Entry> TrackerRegistry::acquire(const std::string& vehicleId,
                                                                 double now) {
    std::lock_guard<std::mutex> lk(mu_);
    if (now - lastSweep_ > idleEvictS_ / 4) {
        for (auto it = entries_.begin(); it != entries_.end();)
            it = (now - it->second->lastUsedWall > idleEvictS_) ? entries_.erase(it) : std::next(it);
        lastSweep_ = now;
    }
    auto& e = entries_[vehicleId];
    if (!e) e = std::make_shared<Entry>(cfg_);
    e->lastUsedWall = now;
    return e;
}

size_t TrackerRegistry::size() const {
    std::lock_guard<std::mutex> lk(mu_);
    return entries_.size();
}

}  // namespace tv::vision
