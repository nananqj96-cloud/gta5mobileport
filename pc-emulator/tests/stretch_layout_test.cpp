// Stretch / fill layout checks (pure math; the same values drive the D3D11 bake and blit).
#include "../src/stretch_layout.h"

#include <cmath>
#include <cstdio>

using namespace vicebox;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)
static bool Near(float a, float b) { return std::fabs(a - b) < 1e-3f; }

int main() {
    // Fill, default values: identity everywhere, picture = whole viewport
    {
        StretchLayout L = ComputeStretchLayout(1920, 1080, 1568, 600, 0, 1.0f, 1.0f, true);
        CHECK(Near(L.bakeX, 1) && Near(L.bakeY, 1) && Near(L.blitX, 1) && Near(L.blitY, 1));
        CHECK(Near(L.rectX, 0) && Near(L.rectY, 0) && Near(L.rectW, 1568) && Near(L.rectH, 600));
    }
    // Fill with sliders below 1 (the bug): must still fill, never shrink or inset
    for (int vw : { 800, 1568, 2560 }) {
        for (int vh : { 400, 600, 1440 }) {
            StretchLayout L = ComputeStretchLayout(1920, 1080, vw, vh, 0, 0.40f, 0.90f, true);
            CHECK(Near(L.rectX, 0) && Near(L.rectY, 0));
            CHECK(Near(L.rectW, (float)vw) && Near(L.rectH, (float)vh));
            CHECK(L.bakeX >= 1.0f && L.bakeY >= 1.0f);
            CHECK(L.blitX == 1.0f && L.blitY == 1.0f);
        }
    }
    // Fill, horizontal crop-stretch, recording OFF: only the blit stretches
    {
        StretchLayout L = ComputeStretchLayout(1920, 1080, 1568, 600, 0, 1.333f, 1.0f, false);
        CHECK(Near(L.bakeX, 1) && Near(L.blitX, 1.333f));
        CHECK(Near(L.rectW, 1568) && Near(L.rectH, 600));
    }
    // Fill, recording ON: the bake carries the stretch, the blit is identity
    {
        StretchLayout L = ComputeStretchLayout(1920, 1080, 1568, 600, 0, 1.333f, 1.0f, true);
        CHECK(Near(L.bakeX, 1.333f) && Near(L.blitX, 1));
    }
    // Fit, default: 16:9 picture centred in a wide window with side bars
    {
        StretchLayout L = ComputeStretchLayout(1920, 1080, 1568, 600, 1, 1.0f, 1.0f, true);
        CHECK(Near(L.rectH, 600));
        CHECK(Near(L.rectW, 600.0f * 16.0f / 9.0f));
        CHECK(Near(L.rectX, (1568 - L.rectW) * 0.5f));
        CHECK(Near(L.bakeX, 1) && Near(L.bakeY, 1));  // default 16:9 needs no recording letterbox
    }
    // Fit + recording letterbox: blit must exactly undo the bake
    {
        StretchLayout L = ComputeStretchLayout(1920, 1080, 1000, 1000, 1, 1.0f, 1.0f, true);
        CHECK(Near(L.bakeX * L.blitX, 1.0f) && Near(L.bakeY * L.blitY, 1.0f));
    }
    // Resizing never leaves the fill picture outside the window
    {
        for (int vw = 320; vw <= 3840; vw += 320) {
            StretchLayout L = ComputeStretchLayout(1920, 1080, vw, 1080, 0, 0.6f, 1.2f, false);
            CHECK(L.rectX >= 0 && L.rectY >= 0 && L.rectX + L.rectW <= vw + 0.5f);
        }
    }
    if (failures == 0) std::printf("stretch_layout_test: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
