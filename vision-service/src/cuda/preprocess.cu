// Fused YOLO preprocessing on the GPU.
//
// One thread per output pixel writes all three channels: bilinear resize with the same
// half-pixel convention as the CPU reference, grey letterbox padding, BGR->RGB swap,
// /255 normalisation and HWC->CHW transpose. Writing straight into the inference engine's
// input binding avoids any intermediate cv::Mat or extra device copy.

#include <cuda_runtime.h>

#include <cstdint>
#include <stdexcept>
#include <string>

#include "tv/vision/preprocess.hpp"

namespace tv::vision {
namespace {

__device__ __forceinline__ float clampf(float v, float lo, float hi) {
    return fminf(fmaxf(v, lo), hi);
}

__global__ void letterboxKernel(const uint8_t* __restrict__ src, int srcStride, int srcW,
                                int srcH, float* __restrict__ dst, int dstW, int dstH, int padX,
                                int padY, int newW, int newH, float invScale, float padValue) {
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= dstW || y >= dstH) return;

    const int plane = dstW * dstH;
    const int idx = y * dstW + x;
    const int cx = x - padX;
    const int cy = y - padY;

    if (cx < 0 || cy < 0 || cx >= newW || cy >= newH) {
        dst[idx] = padValue;
        dst[plane + idx] = padValue;
        dst[2 * plane + idx] = padValue;
        return;
    }

    const float sx = clampf((cx + 0.5f) * invScale - 0.5f, 0.f, static_cast<float>(srcW - 1));
    const float sy = clampf((cy + 0.5f) * invScale - 0.5f, 0.f, static_cast<float>(srcH - 1));
    const int x0 = static_cast<int>(sx);
    const int y0 = static_cast<int>(sy);
    const int x1 = min(x0 + 1, srcW - 1);
    const int y1 = min(y0 + 1, srcH - 1);
    const float fx = sx - x0;
    const float fy = sy - y0;

    const uint8_t* r0 = src + y0 * srcStride;
    const uint8_t* r1 = src + y1 * srcStride;

#pragma unroll
    for (int c = 0; c < 3; ++c) {
        const float p00 = r0[x0 * 3 + c];
        const float p01 = r0[x1 * 3 + c];
        const float p10 = r1[x0 * 3 + c];
        const float p11 = r1[x1 * 3 + c];
        const float top = p00 + (p01 - p00) * fx;
        const float bot = p10 + (p11 - p10) * fx;
        // c is the BGR source channel; RGB planar output puts B (c=0) in plane 2.
        dst[(2 - c) * plane + idx] = (top + (bot - top) * fy) * (1.f / 255.f);
    }
}

}  // namespace

void letterboxToChwCuda(const uint8_t* d_bgr, int srcStride, const Letterbox& lb, float* d_dst,
                        void* stream) {
    const dim3 block(32, 8);
    const dim3 grid((lb.dstW + block.x - 1) / block.x, (lb.dstH + block.y - 1) / block.y);
    letterboxKernel<<<grid, block, 0, static_cast<cudaStream_t>(stream)>>>(
        d_bgr, srcStride, lb.srcW, lb.srcH, d_dst, lb.dstW, lb.dstH, lb.padX, lb.padY, lb.newW,
        lb.newH, 1.f / lb.scale, kLetterboxPad);
    const cudaError_t err = cudaGetLastError();
    if (err != cudaSuccess) {
        throw std::runtime_error(std::string("letterbox kernel launch failed: ") +
                                 cudaGetErrorString(err));
    }
}

}  // namespace tv::vision
