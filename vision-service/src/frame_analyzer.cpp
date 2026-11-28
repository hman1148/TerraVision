#include "tv/vision/frame_analyzer.hpp"

#include <chrono>
#include <stdexcept>

namespace tv::vision {

EnginePool::EnginePool(size_t size,
                       const std::function<std::unique_ptr<IInferenceEngine>()>& factory) {
    if (size == 0) throw std::invalid_argument("engine pool size must be > 0");
    for (size_t i = 0; i < size; ++i) {
        owned_.push_back(factory());
        free_.push_back(owned_.back().get());
    }
}

EnginePool::Lease EnginePool::acquire() {
    std::unique_lock<std::mutex> lk(mu_);
    cv_.wait(lk, [&] { return !free_.empty(); });
    IInferenceEngine* e = free_.back();
    free_.pop_back();
    return Lease(*this, e);
}

void EnginePool::release(IInferenceEngine* e) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        free_.push_back(e);
    }
    cv_.notify_one();
}

FrameAnalyzer::FrameAnalyzer(std::unique_ptr<EnginePool> engines, YoloDecoder decoder,
                             EgoLane lane, TrackerConfig trackerCfg)
    : engines_(std::move(engines)), decoder_(std::move(decoder)), lane_(lane),
      trackers_(trackerCfg) {}

FrameResult FrameAnalyzer::analyze(const cv::Mat& bgr, const FrameInput& input) {
    const auto start = std::chrono::steady_clock::now();
    std::vector<Detection> dets;
    {
        auto engine = engines_->acquire();
        const EngineOutput raw = engine->infer(bgr);
        dets = decoder_.decode(raw.data.data(), raw.dim1, raw.dim2, raw.letterbox);
    }
    FrameResult r = postprocess(std::move(dets), bgr.cols, bgr.rows, input);
    r.inferenceMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
    return r;
}

FrameResult FrameAnalyzer::postprocess(std::vector<Detection> dets, int imgW, int imgH,
                                       const FrameInput& input) {
    FrameResult r;
    for (auto& d : dets) {
        d.inEgoLane = lane_.contains(d.box, imgW, imgH, static_cast<float>(input.camera.horizonYFrac));
        if (d.inEgoLane && isVulnerableRoadUser(d.cls)) r.vruInPath = true;
    }

    const double wall = std::chrono::duration<double>(
                            std::chrono::steady_clock::now().time_since_epoch()).count();
    auto entry = trackers_.acquire(input.vehicleId, wall);
    {
        std::lock_guard<std::mutex> lk(entry->mu);  // frames for one vehicle are applied in order
        r.lead = entry->tracker.update(dets, input.capturedAtUnixMs / 1000.0, imgW, imgH,
                                       input.camera, input.vehicleSpeedMps);
    }
    r.detections = std::move(dets);
    return r;
}

}  // namespace tv::vision
