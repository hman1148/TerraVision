#pragma once

#include <memory>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

#include "tv/vision/preprocess.hpp"

namespace tv::vision {

struct EngineOutput {
    std::vector<float> data;  // raw YOLO head output
    int dim1 = 0;             // shape [1, dim1, dim2]
    int dim2 = 0;
    Letterbox letterbox;
};

// One engine instance is NOT thread-safe; the service keeps a pool (see EnginePool).
class IInferenceEngine {
public:
    virtual ~IInferenceEngine() = default;
    virtual EngineOutput infer(const cv::Mat& bgr) = 0;
    virtual std::string backendName() const = 0;
    virtual std::string device() const = 0;
};

struct EngineConfig {
    std::string backend = "auto";  // auto | tensorrt | opencv
    std::string modelPath;         // .engine/.plan for TensorRT, .onnx for OpenCV DNN
    int inputW = 640;
    int inputH = 640;
    int deviceId = 0;
};

std::unique_ptr<IInferenceEngine> createEngine(const EngineConfig& cfg);

// Implementations (defined in src/engines/*). TensorRT only exists when built with it.
std::unique_ptr<IInferenceEngine> createOpenCvDnnEngine(const EngineConfig& cfg);
#ifdef TV_WITH_TENSORRT
std::unique_ptr<IInferenceEngine> createTensorRtEngine(const EngineConfig& cfg);
#endif

}  // namespace tv::vision
