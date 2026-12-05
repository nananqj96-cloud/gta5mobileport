#pragma once
// Pure timing helpers for the Frame Gen target FPS (60 .. 320).
// Kept free of Win32/D3D so they can be unit-tested on any platform.

#include <algorithm>

namespace vicebox {

constexpr int kFrameGenTargetMin = 60;
constexpr int kFrameGenTargetMax = 320;
constexpr int kFrameGenRecommendedMax = 120; // Above this a GTX 1050 class GPU may lag

inline int ClampFrameGenTarget(int fps) {
    return std::clamp(fps, kFrameGenTargetMin, kFrameGenTargetMax);
}

// True when the next generated/presented frame is due for a target of `targetFps`.
// `slackMs` absorbs timer jitter so a 60 FPS target does not skip every other tick.
inline bool FrameGenPresentDue(double nowMs, double lastPresentMs, int targetFps,
                               double slackMs = 1.5) {
    const double intervalMs = 1000.0 / static_cast<double>(ClampFrameGenTarget(targetFps));
    return (nowMs - lastPresentMs) >= (intervalMs - slackMs);
}

// Interpolation phase in [0, 1] between the previous and newest real game frame.
// `periodMs` is the measured real-frame period (e.g. ~33.3 ms for a 30 FPS game).
inline float FrameGenPhase(double nowMs, double lastRealMs, double periodMs) {
    const double period = std::max(8.0, periodMs);
    const double p = (nowMs - lastRealMs) / period;
    return static_cast<float>(std::clamp(p, 0.0, 1.0));
}

// True when the user typed a target above the recommended ceiling (shows a lag warning).
inline bool FrameGenAboveRecommended(int targetFps) {
    return ClampFrameGenTarget(targetFps) > kFrameGenRecommendedMax;
}

// Uncapped (tearing) presentation is only needed when the target exceeds the
// usual 60 Hz vsync cadence; otherwise keep the normal vsynced present.
inline bool FrameGenNeedsUncappedPresent(bool frameGenEnabled, int targetFps) {
    return frameGenEnabled && ClampFrameGenTarget(targetFps) > 60;
}

} // namespace vicebox
