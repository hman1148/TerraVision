#pragma once

#include <cstdint>

namespace tv::vision {

// Geometry of a YOLO letterbox: the source image is scaled by `scale` (aspect preserved)
// and centred in a dstW x dstH canvas padded with grey (114).
struct Letterbox {
    int srcW = 0, srcH = 0;
    int dstW = 640, dstH = 640;
    float scale = 1.f;
    int padX = 0, padY = 0;
    int newW = 0, newH = 0;

    static Letterbox compute(int srcW, int srcH, int dstW, int dstH);

    // Map a point from letterboxed model space back to source pixels.
    float unmapX(float x) const { return (x - padX) / scale; }
    float unmapY(float y) const { return (y - padY) / scale; }
};

constexpr float kLetterboxPad = 114.f / 255.f;

// CPU reference: interleaved BGR8 (row stride in bytes) -> planar RGB float32 CHW in [0,1].
// Bilinear sampling uses the same half-pixel convention as the CUDA kernel so the two paths
// produce identical tensors (within float rounding); tests depend on that.
void letterboxToChwCpu(const uint8_t* bgr, int srcStride, const Letterbox& lb, float* dstChw);

#ifdef TV_WITH_CUDA
// GPU path: fused resize + pad + BGR->RGB + normalise + HWC->CHW in one kernel.
// `d_bgr` and `d_dst` are device pointers. Asynchronous on `stream` (a cudaStream_t).
void letterboxToChwCuda(const uint8_t* d_bgr, int srcStride, const Letterbox& lb, float* d_dst,
                        void* stream);
#endif

}  // namespace tv::vision
