// Pixel-layout tests for the RIFE engine conversions (BGRA <-> planar RGB float).
#include "../src/rife_convert.h"

#include <cmath>
#include <cstdio>
#include <vector>

using namespace vicebox;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static bool Near(float a, float b, float eps) { return std::fabs(a - b) <= eps; }

int main() {
    // 1) Solid colour: B=10 G=20 R=200 -> CHW planes R,G,B
    {
        const int w = 4, h = 4;
        std::vector<uint8_t> bgra(w * h * 4);
        for (int i = 0; i < w * h; ++i) {
            bgra[i * 4 + 0] = 10;   // B
            bgra[i * 4 + 1] = 20;   // G
            bgra[i * 4 + 2] = 200;  // R
            bgra[i * 4 + 3] = 255;
        }
        std::vector<float> chw;
        BgraToRgbChw(bgra.data(), w, h, 8, 8, chw);
        CHECK(chw.size() == 3u * 8 * 8);
        const size_t plane = 8 * 8;
        CHECK(Near(chw[0], 200.0f / 255.0f, 1e-5f));          // R plane
        CHECK(Near(chw[plane], 20.0f / 255.0f, 1e-5f));       // G plane
        CHECK(Near(chw[2 * plane + 63], 10.0f / 255.0f, 1e-5f)); // B plane, last pixel
    }

    // 2) Round trip at equal size keeps values within 1 LSB
    {
        const int w = 64, h = 32;
        std::vector<uint8_t> src(w * h * 4), back(w * h * 4);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                uint8_t* p = &src[(y * w + x) * 4];
                p[0] = static_cast<uint8_t>(x * 4);
                p[1] = static_cast<uint8_t>(y * 8);
                p[2] = static_cast<uint8_t>((x + y) * 2);
                p[3] = 255;
            }
        std::vector<float> chw;
        BgraToRgbChw(src.data(), w, h, w, h, chw);
        RgbChwToBgra(chw.data(), w, h, w, h, back.data());
        int worst = 0;
        for (size_t i = 0; i < src.size(); ++i) {
            if (i % 4 == 3) continue;
            int d = std::abs(int(src[i]) - int(back[i]));
            if (d > worst) worst = d;
        }
        CHECK(worst <= 1);
        CHECK(back[3] == 255);
    }

    // 3) Downscale 2x2 -> 1x1 averages the four pixels
    {
        std::vector<uint8_t> bgra = { 0,0,0,255,  255,255,255,255,  0,0,0,255,  255,255,255,255 };
        std::vector<float> chw;
        BgraToRgbChw(bgra.data(), 2, 2, 1, 1, chw);
        CHECK(chw.size() == 3u);
        CHECK(Near(chw[0], 0.5f, 1e-3f));
    }

    // 4) Upscale keeps a uniform image uniform
    {
        std::vector<float> chw(3 * 2 * 2, 0.25f);
        std::vector<uint8_t> out(5 * 3 * 4);
        RgbChwToBgra(chw.data(), 2, 2, 5, 3, out.data());
        bool uniform = true;
        for (size_t i = 0; i < out.size(); i += 4) {
            uniform = uniform && out[i] == 64 && out[i + 1] == 64 && out[i + 2] == 64 && out[i + 3] == 255;
        }
        CHECK(uniform);
    }

    if (failures == 0) std::printf("rife_convert_test: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
