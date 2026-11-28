#include <gtest/gtest.h>

#include <cmath>
#include <random>
#include <vector>

#include "tv/vision/preprocess.hpp"

#ifdef TV_WITH_CUDA
#include <cuda_runtime.h>
#endif

using namespace tv::vision;

TEST(Letterbox, WideImageIsPaddedVertically) {
    const auto lb = Letterbox::compute(1920, 1080, 640, 640);
    EXPECT_FLOAT_EQ(lb.scale, 640.f / 1920.f);
    EXPECT_EQ(lb.newW, 640);
    EXPECT_EQ(lb.newH, 360);
    EXPECT_EQ(lb.padX, 0);
    EXPECT_EQ(lb.padY, 140);
    EXPECT_NEAR(lb.unmapX(320), 960, 1e-3);
    EXPECT_NEAR(lb.unmapY(140 + 180), 540, 1e-3);
}

TEST(Letterbox, CpuProducesRgbPlanarWithGreyPadding) {
    // 4x2 solid BGR image (B=10, G=20, R=30) -> 8x8 canvas.
    const int w = 4, h = 2;
    std::vector<uint8_t> img(w * h * 3);
    for (int i = 0; i < w * h; ++i) {
        img[i * 3 + 0] = 10;
        img[i * 3 + 1] = 20;
        img[i * 3 + 2] = 30;
    }
    const auto lb = Letterbox::compute(w, h, 8, 8);
    std::vector<float> out(3 * 64);
    letterboxToChwCpu(img.data(), w * 3, lb, out.data());

    ASSERT_EQ(lb.padY, 2);
    EXPECT_FLOAT_EQ(out[0], kLetterboxPad);                 // top padding row
    const int inside = 3 * 8 + 3;                           // row 3, col 3
    EXPECT_NEAR(out[inside], 30 / 255.f, 1e-6);             // R plane
    EXPECT_NEAR(out[64 + inside], 20 / 255.f, 1e-6);        // G plane
    EXPECT_NEAR(out[128 + inside], 10 / 255.f, 1e-6);       // B plane
}

#ifdef TV_WITH_CUDA
TEST(Letterbox, CudaKernelMatchesCpuReference) {
    int devices = 0;
    if (cudaGetDeviceCount(&devices) != cudaSuccess || devices == 0)
        GTEST_SKIP() << "no CUDA device";

    const int w = 1280, h = 720;
    std::vector<uint8_t> img(w * h * 3);
    std::mt19937 rng(42);
    for (auto& p : img) p = static_cast<uint8_t>(rng() & 0xFF);
    const auto lb = Letterbox::compute(w, h, 640, 640);

    std::vector<float> cpu(3 * 640 * 640), gpu(cpu.size());
    letterboxToChwCpu(img.data(), w * 3, lb, cpu.data());

    uint8_t* dImg = nullptr;
    float* dOut = nullptr;
    ASSERT_EQ(cudaMalloc(&dImg, img.size()), cudaSuccess);
    ASSERT_EQ(cudaMalloc(&dOut, gpu.size() * sizeof(float)), cudaSuccess);
    cudaMemcpy(dImg, img.data(), img.size(), cudaMemcpyHostToDevice);
    letterboxToChwCuda(dImg, w * 3, lb, dOut, nullptr);
    cudaMemcpy(gpu.data(), dOut, gpu.size() * sizeof(float), cudaMemcpyDeviceToHost);
    cudaFree(dImg);
    cudaFree(dOut);

    float maxDiff = 0;
    for (size_t i = 0; i < cpu.size(); ++i) maxDiff = std::max(maxDiff, std::fabs(cpu[i] - gpu[i]));
    EXPECT_LT(maxDiff, 1e-4f);
}
#endif
