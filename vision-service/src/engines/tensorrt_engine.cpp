// Production GPU backend: TensorRT 10 engine + fused CUDA preprocessing.
//
// Per frame: raw BGR bytes -> device (one H2D copy into a reusable staging buffer) ->
// letterbox kernel writes directly into the engine's input binding -> enqueueV3 ->
// D2H copy of the YOLO head into pinned host memory. Everything runs on one stream.
//
// Build the engine on the target GPU (engines are not portable across GPU architectures):
//   trtexec --onnx=yolo11s.onnx --saveEngine=yolo11s.engine --fp16

#include <NvInfer.h>
#include <cuda_runtime.h>

#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "tv/vision/inference_engine.hpp"

namespace tv::vision {
namespace {

#define TV_CUDA_CHECK(expr)                                                                   \
    do {                                                                                      \
        const cudaError_t _e = (expr);                                                        \
        if (_e != cudaSuccess)                                                                \
            throw std::runtime_error(std::string(#expr " failed: ") + cudaGetErrorString(_e)); \
    } while (0)

class TrtLogger final : public nvinfer1::ILogger {
public:
    void log(Severity severity, const char* msg) noexcept override {
        if (severity <= Severity::kWARNING) std::cerr << "[tensorrt] " << msg << '\n';
    }
};

TrtLogger& logger() {
    static TrtLogger l;
    return l;
}

size_t volume(const nvinfer1::Dims& d) {
    size_t v = 1;
    for (int i = 0; i < d.nbDims; ++i) v *= static_cast<size_t>(d.d[i]);
    return v;
}

class TensorRtEngine final : public IInferenceEngine {
public:
    explicit TensorRtEngine(const EngineConfig& cfg) : cfg_(cfg) {
        TV_CUDA_CHECK(cudaSetDevice(cfg.deviceId));

        std::ifstream f(cfg.modelPath, std::ios::binary | std::ios::ate);
        if (!f) throw std::runtime_error("cannot open TensorRT engine: " + cfg.modelPath);
        std::vector<char> blob(static_cast<size_t>(f.tellg()));
        f.seekg(0);
        f.read(blob.data(), static_cast<std::streamsize>(blob.size()));

        runtime_.reset(nvinfer1::createInferRuntime(logger()));
        engine_.reset(runtime_->deserializeCudaEngine(blob.data(), blob.size()));
        if (!engine_) throw std::runtime_error("failed to deserialize engine " + cfg.modelPath);
        context_.reset(engine_->createExecutionContext());

        for (int i = 0; i < engine_->getNbIOTensors(); ++i) {
            const char* name = engine_->getIOTensorName(i);
            if (engine_->getTensorDataType(name) != nvinfer1::DataType::kFLOAT)
                throw std::runtime_error(std::string("tensor '") + name +
                                         "' is not FP32; export with FP32 I/O (fp16 internals are fine)");
            if (engine_->getTensorIOMode(name) == nvinfer1::TensorIOMode::kINPUT)
                inputName_ = name;
            else
                outputName_ = name;
        }
        if (inputName_.empty() || outputName_.empty())
            throw std::runtime_error("engine must have exactly one input and one output");

        // Fix the input shape for dynamic-shape engines.
        nvinfer1::Dims in = engine_->getTensorShape(inputName_.c_str());
        if (in.d[0] == -1 || in.d[2] == -1 || in.d[3] == -1) {
            in = nvinfer1::Dims4{1, 3, cfg.inputH, cfg.inputW};
            context_->setInputShape(inputName_.c_str(), in);
        }
        inputH_ = static_cast<int>(in.d[2]);
        inputW_ = static_cast<int>(in.d[3]);

        const nvinfer1::Dims outDims = context_->getTensorShape(outputName_.c_str());
        if (outDims.nbDims != 3) throw std::runtime_error("expected rank-3 YOLO output");
        dim1_ = static_cast<int>(outDims.d[1]);
        dim2_ = static_cast<int>(outDims.d[2]);

        TV_CUDA_CHECK(cudaStreamCreateWithFlags(&stream_, cudaStreamNonBlocking));
        TV_CUDA_CHECK(cudaMalloc(&dInput_, volume(in) * sizeof(float)));
        outCount_ = volume(outDims);
        TV_CUDA_CHECK(cudaMalloc(&dOutput_, outCount_ * sizeof(float)));
        TV_CUDA_CHECK(cudaMallocHost(&hOutput_, outCount_ * sizeof(float)));
        context_->setTensorAddress(inputName_.c_str(), dInput_);
        context_->setTensorAddress(outputName_.c_str(), dOutput_);

        cudaDeviceProp prop{};
        TV_CUDA_CHECK(cudaGetDeviceProperties(&prop, cfg.deviceId));
        device_ = std::string("cuda:") + std::to_string(cfg.deviceId) + " " + prop.name;
    }

    ~TensorRtEngine() override {
        if (stream_) cudaStreamSynchronize(stream_);
        cudaFree(dStaging_);
        cudaFree(dInput_);
        cudaFree(dOutput_);
        cudaFreeHost(hOutput_);
        if (stream_) cudaStreamDestroy(stream_);
    }

    EngineOutput infer(const cv::Mat& bgr) override {
        if (bgr.type() != CV_8UC3) throw std::invalid_argument("expected 8-bit BGR image");
        const cv::Mat src = bgr.isContinuous() ? bgr : bgr.clone();
        const size_t bytes = src.total() * src.elemSize();
        if (bytes > stagingBytes_) {
            cudaFree(dStaging_);
            TV_CUDA_CHECK(cudaMalloc(&dStaging_, bytes));
            stagingBytes_ = bytes;
        }

        EngineOutput out;
        out.letterbox = Letterbox::compute(src.cols, src.rows, inputW_, inputH_);
        TV_CUDA_CHECK(cudaMemcpyAsync(dStaging_, src.data, bytes, cudaMemcpyHostToDevice, stream_));
        letterboxToChwCuda(static_cast<const uint8_t*>(dStaging_), static_cast<int>(src.step),
                           out.letterbox, static_cast<float*>(dInput_), stream_);
        if (!context_->enqueueV3(stream_)) throw std::runtime_error("TensorRT enqueueV3 failed");
        TV_CUDA_CHECK(cudaMemcpyAsync(hOutput_, dOutput_, outCount_ * sizeof(float),
                                      cudaMemcpyDeviceToHost, stream_));
        TV_CUDA_CHECK(cudaStreamSynchronize(stream_));

        out.dim1 = dim1_;
        out.dim2 = dim2_;
        out.data.assign(hOutput_, hOutput_ + outCount_);
        return out;
    }

    std::string backendName() const override { return "tensorrt"; }
    std::string device() const override { return device_; }

private:
    template <typename T>
    struct TrtDelete {
        void operator()(T* p) const { delete p; }  // TensorRT 10: objects are deleted directly
    };

    EngineConfig cfg_;
    std::unique_ptr<nvinfer1::IRuntime, TrtDelete<nvinfer1::IRuntime>> runtime_;
    std::unique_ptr<nvinfer1::ICudaEngine, TrtDelete<nvinfer1::ICudaEngine>> engine_;
    std::unique_ptr<nvinfer1::IExecutionContext, TrtDelete<nvinfer1::IExecutionContext>> context_;
    std::string inputName_, outputName_, device_;
    int inputW_ = 0, inputH_ = 0, dim1_ = 0, dim2_ = 0;
    cudaStream_t stream_ = nullptr;
    void* dStaging_ = nullptr;
    size_t stagingBytes_ = 0;
    void* dInput_ = nullptr;
    void* dOutput_ = nullptr;
    float* hOutput_ = nullptr;
    size_t outCount_ = 0;
};

}  // namespace

std::unique_ptr<IInferenceEngine> createTensorRtEngine(const EngineConfig& cfg) {
    return std::make_unique<TensorRtEngine>(cfg);
}

}  // namespace tv::vision
