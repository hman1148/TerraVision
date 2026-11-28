#include <stdexcept>

#include "tv/vision/inference_engine.hpp"

namespace tv::vision {

namespace {
bool endsWith(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}
}  // namespace

std::unique_ptr<IInferenceEngine> createEngine(const EngineConfig& cfg) {
    std::string backend = cfg.backend;
    if (backend == "auto") {
        const bool serializedTrt = endsWith(cfg.modelPath, ".engine") || endsWith(cfg.modelPath, ".plan");
#ifdef TV_WITH_TENSORRT
        backend = serializedTrt ? "tensorrt" : "opencv";
#else
        if (serializedTrt) {
            throw std::runtime_error(
                "model is a TensorRT engine but this build has no TensorRT support "
                "(rebuild with -DTV_WITH_TENSORRT=ON or pass an .onnx model)");
        }
        backend = "opencv";
#endif
    }

    if (backend == "tensorrt") {
#ifdef TV_WITH_TENSORRT
        return createTensorRtEngine(cfg);
#else
        throw std::runtime_error("backend 'tensorrt' requested but not compiled in");
#endif
    }
    if (backend == "opencv") return createOpenCvDnnEngine(cfg);
    throw std::runtime_error("unknown backend: " + backend);
}

}  // namespace tv::vision
