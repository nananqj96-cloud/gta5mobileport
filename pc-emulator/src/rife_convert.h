#pragma once
// Pixel layout conversions for the RIFE engine. Platform-free so they can be unit tested on any OS.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace vicebox {

// Full-size BGRA (w*h*4) -> planar RGB float CHW at (dw x dh), box-averaged, values 0..1.
inline void BgraToRgbChw(const uint8_t* bgra, int w, int h, int dw, int dh, std::vector<float>& out) {
    out.assign(static_cast<size_t>(3) * dw * dh, 0.0f);
    const float inv255 = 1.0f / 255.0f;
    for (int y = 0; y < dh; ++y) {
        const int y0 = y * h / dh;
        const int y1 = std::max(y0 + 1, (y + 1) * h / dh);
        for (int x = 0; x < dw; ++x) {
            const int x0 = x * w / dw;
            const int x1 = std::max(x0 + 1, (x + 1) * w / dw);
            float r = 0, g = 0, b = 0;
            int n = 0;
            for (int sy = y0; sy < y1 && sy < h; ++sy) {
                const uint8_t* row = bgra + (static_cast<size_t>(sy) * w) * 4;
                for (int sx = x0; sx < x1 && sx < w; ++sx) {
                    const uint8_t* p = row + sx * 4;
                    b += p[0];
                    g += p[1];
                    r += p[2];
                    ++n;
                }
            }
            const float k = n ? inv255 / static_cast<float>(n) : 0.0f;
            const size_t idx = static_cast<size_t>(y) * dw + x;
            out[idx] = r * k;
            out[idx + static_cast<size_t>(dw) * dh] = g * k;
            out[idx + 2 * static_cast<size_t>(dw) * dh] = b * k;
        }
    }
}

// Planar RGB float CHW (sw x sh) -> BGRA bytes (dw x dh), bilinear, opaque alpha.
inline void RgbChwToBgra(const float* chw, int sw, int sh, int dw, int dh, uint8_t* out) {
    const size_t plane = static_cast<size_t>(sw) * sh;
    for (int y = 0; y < dh; ++y) {
        float fy = (y + 0.5f) * sh / dh - 0.5f;
        fy = std::clamp(fy, 0.0f, static_cast<float>(sh - 1));
        const int iy0 = static_cast<int>(fy);
        const int iy1 = std::min(iy0 + 1, sh - 1);
        const float wy = fy - iy0;
        for (int x = 0; x < dw; ++x) {
            float fx = (x + 0.5f) * sw / dw - 0.5f;
            fx = std::clamp(fx, 0.0f, static_cast<float>(sw - 1));
            const int ix0 = static_cast<int>(fx);
            const int ix1 = std::min(ix0 + 1, sw - 1);
            const float wx = fx - ix0;
            uint8_t* p = out + (static_cast<size_t>(y) * dw + x) * 4;
            for (int c = 0; c < 3; ++c) {  // c: 0=R 1=G 2=B  -> BGRA order below
                const float* ch = chw + c * plane;
                const float top = ch[iy0 * sw + ix0] * (1 - wx) + ch[iy0 * sw + ix1] * wx;
                const float bot = ch[iy1 * sw + ix0] * (1 - wx) + ch[iy1 * sw + ix1] * wx;
                const float v = std::clamp(top * (1 - wy) + bot * wy, 0.0f, 1.0f);
                p[2 - c] = static_cast<uint8_t>(v * 255.0f + 0.5f);
            }
            p[3] = 255;
        }
    }
}

} // namespace vicebox
