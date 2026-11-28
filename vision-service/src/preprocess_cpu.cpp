#include "tv/vision/preprocess.hpp"

#include <algorithm>
#include <cmath>

namespace tv::vision {

Letterbox Letterbox::compute(int srcW, int srcH, int dstW, int dstH) {
    Letterbox lb;
    lb.srcW = srcW;
    lb.srcH = srcH;
    lb.dstW = dstW;
    lb.dstH = dstH;
    lb.scale = std::min(static_cast<float>(dstW) / srcW, static_cast<float>(dstH) / srcH);
    lb.newW = static_cast<int>(std::lround(srcW * lb.scale));
    lb.newH = static_cast<int>(std::lround(srcH * lb.scale));
    lb.padX = (dstW - lb.newW) / 2;
    lb.padY = (dstH - lb.newH) / 2;
    return lb;
}

namespace {
inline float sampleBilinear(const uint8_t* bgr, int stride, int w, int h, float sx, float sy,
                            int channel) {
    sx = std::clamp(sx, 0.f, static_cast<float>(w - 1));
    sy = std::clamp(sy, 0.f, static_cast<float>(h - 1));
    const int x0 = static_cast<int>(sx);
    const int y0 = static_cast<int>(sy);
    const int x1 = std::min(x0 + 1, w - 1);
    const int y1 = std::min(y0 + 1, h - 1);
    const float fx = sx - x0;
    const float fy = sy - y0;
    const uint8_t* r0 = bgr + y0 * stride;
    const uint8_t* r1 = bgr + y1 * stride;
    const float p00 = r0[x0 * 3 + channel];
    const float p01 = r0[x1 * 3 + channel];
    const float p10 = r1[x0 * 3 + channel];
    const float p11 = r1[x1 * 3 + channel];
    const float top = p00 + (p01 - p00) * fx;
    const float bot = p10 + (p11 - p10) * fx;
    return top + (bot - top) * fy;
}
}  // namespace

void letterboxToChwCpu(const uint8_t* bgr, int srcStride, const Letterbox& lb, float* dst) {
    const int plane = lb.dstW * lb.dstH;
    const float inv = 1.f / lb.scale;
    for (int y = 0; y < lb.dstH; ++y) {
        for (int x = 0; x < lb.dstW; ++x) {
            const int idx = y * lb.dstW + x;
            const int cx = x - lb.padX;
            const int cy = y - lb.padY;
            if (cx < 0 || cy < 0 || cx >= lb.newW || cy >= lb.newH) {
                dst[idx] = dst[plane + idx] = dst[2 * plane + idx] = kLetterboxPad;
                continue;
            }
            const float sx = (cx + 0.5f) * inv - 0.5f;
            const float sy = (cy + 0.5f) * inv - 0.5f;
            // Output is RGB planar; source is BGR interleaved.
            dst[idx] = sampleBilinear(bgr, srcStride, lb.srcW, lb.srcH, sx, sy, 2) / 255.f;
            dst[plane + idx] = sampleBilinear(bgr, srcStride, lb.srcW, lb.srcH, sx, sy, 1) / 255.f;
            dst[2 * plane + idx] =
                sampleBilinear(bgr, srcStride, lb.srcW, lb.srcH, sx, sy, 0) / 255.f;
        }
    }
}

}  // namespace tv::vision
