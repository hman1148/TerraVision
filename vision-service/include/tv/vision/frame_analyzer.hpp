#pragma once

#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

#include <opencv2/core.hpp>

#include "tv/vision/inference_engine.hpp"
#include "tv/vision/lead_tracker.hpp"
#include "tv/vision/yolo_decoder.hpp"

namespace tv::vision {

// Fixed-size pool of engines. Each engine owns its CUDA stream and buffers, so N engines on
// one GPU give N frames in flight. gRPC worker threads block here when all are busy.
class EnginePool {
public:
    EnginePool(size_t size, const std::function<std::unique_ptr<IInferenceEngine>()>& factory);

    class Lease {
    public:
        Lease(EnginePool& pool, IInferenceEngine* e) : pool_(pool), engine_(e) {}
        ~Lease() { pool_.release(engine_); }
        Lease(const Lease&) = delete;
        Lease& operator=(const Lease&) = delete;
        IInferenceEngine* operator->() const { return engine_; }

    private:
        EnginePool& pool_;
        IInferenceEngine* engine_;
    };

    Lease acquire();
    const IInferenceEngine& any() const { return *owned_.front(); }

private:
    void release(IInferenceEngine* e);
    std::vector<std::unique_ptr<IInferenceEngine>> owned_;
    std::vector<IInferenceEngine*> free_;
    std::mutex mu_;
    std::condition_variable cv_;
};

class FrameAnalyzer {
public:
    FrameAnalyzer(std::unique_ptr<EnginePool> engines, YoloDecoder decoder, EgoLane lane = {},
                  TrackerConfig trackerCfg = {});

    FrameResult analyze(const cv::Mat& bgr, const FrameInput& input);

    // Pure post-processing step (no inference); exposed for tests.
    FrameResult postprocess(std::vector<Detection> dets, int imgW, int imgH,
                            const FrameInput& input);

    const EnginePool& engines() const { return *engines_; }

private:
    std::unique_ptr<EnginePool> engines_;
    YoloDecoder decoder_;
    EgoLane lane_;
    TrackerRegistry trackers_;
};

}  // namespace tv::vision
