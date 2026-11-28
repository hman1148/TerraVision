// Portable backend: OpenCV DNN loading the ONNX export of the YOLO model.
// Used for development, CI and CPU-only nodes. If OpenCV was built with CUDA DNN support
// it runs on the GPU; otherwise CPU. Production GPU nodes should use the TensorRT backend.

#include <stdexcept>

#include <opencv2/core/cuda.hpp>
#include <opencv2/dnn.hpp>

#include "tv/vision/inference_engine.hpp"

namespace tv::vision {
namespace {

class OpenCvDnnEngine final : public IInferenceEngine {
public:
    explicit OpenCvDnnEngine(const EngineConfig& cfg) : cfg_(cfg) {
        net_ = cv::dnn::readNetFromONNX(cfg.modelPath);
        if (net_.empty()) throw std::runtime_error("failed to load ONNX model: " + cfg.modelPath);

        if (cv::cuda::getCudaEnabledDeviceCount() > 0) {
            net_.setPreferableBackend(cv::dnn::DNN_BACKEND_CUDA);
            net_.setPreferableTarget(cv::dnn::DNN_TARGET_CUDA);
            device_ = "cuda:" + std::to_string(cfg.deviceId);
            backend_ = "opencv-dnn-cuda";
        } else {
            net_.setPreferableBackend(cv::dnn::DNN_BACKEND_OPENCV);
            net_.setPreferableTarget(cv::dnn::DNN_TARGET_CPU);
            device_ = "cpu";
            backend_ = "opencv-dnn-cpu";
        }
        blob_.resize(static_cast<size_t>(3) * cfg.inputW * cfg.inputH);
    }

    EngineOutput infer(const cv::Mat& bgr) override {
        if (bgr.type() != CV_8UC3) throw std::invalid_argument("expected 8-bit BGR image");

        EngineOutput out;
        out.letterbox = Letterbox::compute(bgr.cols, bgr.rows, cfg_.inputW, cfg_.inputH);
        letterboxToChwCpu(bgr.ptr<uint8_t>(), static_cast<int>(bgr.step), out.letterbox,
                          blob_.data());

        const int shape[] = {1, 3, cfg_.inputH, cfg_.inputW};
        cv::Mat input(4, shape, CV_32F, blob_.data());
        net_.setInput(input);
        cv::Mat result = net_.forward();

        if (result.dims != 3 || result.size[0] != 1)
            throw std::runtime_error("unexpected YOLO output rank");
        out.dim1 = result.size[1];
        out.dim2 = result.size[2];
        const float* p = result.ptr<float>();
        out.data.assign(p, p + static_cast<size_t>(out.dim1) * out.dim2);
        return out;
    }

    std::string backendName() const override { return backend_; }
    std::string device() const override { return device_; }

private:
    EngineConfig cfg_;
    cv::dnn::Net net_;
    std::vector<float> blob_;
    std::string backend_;
    std::string device_;
};

}  // namespace

std::unique_ptr<IInferenceEngine> createOpenCvDnnEngine(const EngineConfig& cfg) {
    return std::make_unique<OpenCvDnnEngine>(cfg);
}

}  // namespace tv::vision
