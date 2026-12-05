#include "../src/frame_gen_pacing.h"
#include <cstdio>

using namespace vicebox;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL line %d: %s\n", __LINE__, #cond); ++failures; } } while (0)

int main() {
    // Clamp range 60..320
    CHECK(ClampFrameGenTarget(10) == 60);
    CHECK(ClampFrameGenTarget(60) == 60);
    CHECK(ClampFrameGenTarget(200) == 200);
    CHECK(ClampFrameGenTarget(320) == 320);
    CHECK(ClampFrameGenTarget(999) == 320);

    // Presentation cadence at 60 FPS: due after ~16.7ms, not before ~15.2ms.
    CHECK(!FrameGenPresentDue(10.0, 0.0, 60));
    CHECK(FrameGenPresentDue(16.7, 0.0, 60));
    // 320 FPS: due after ~3.1ms.
    CHECK(!FrameGenPresentDue(1.0, 0.0, 320));
    CHECK(FrameGenPresentDue(3.2, 0.0, 320));

    // Phase is clamped to [0,1] and linear inside the period.
    CHECK(FrameGenPhase(100.0, 100.0, 33.3) == 0.0f);
    CHECK(FrameGenPhase(116.65, 100.0, 33.3) > 0.49f && FrameGenPhase(116.65, 100.0, 33.3) < 0.51f);
    CHECK(FrameGenPhase(500.0, 100.0, 33.3) == 1.0f);
    // Degenerate period is floored, never divides by ~0.
    CHECK(FrameGenPhase(105.0, 100.0, 0.0) <= 1.0f);

    // Uncapped present only above 60 and only with frame gen on.
    CHECK(!FrameGenNeedsUncappedPresent(false, 240));
    CHECK(!FrameGenNeedsUncappedPresent(true, 60));
    CHECK(FrameGenNeedsUncappedPresent(true, 120));

    // Recommended ceiling is 120; typing above it warns, but the value is still accepted up to 320.
    CHECK(!FrameGenAboveRecommended(60));
    CHECK(!FrameGenAboveRecommended(120));
    CHECK(FrameGenAboveRecommended(121));
    CHECK(FrameGenAboveRecommended(320));

    if (failures == 0) std::printf("frame_gen_pacing_test: all checks passed\n");
    return failures == 0 ? 0 : 1;
}
