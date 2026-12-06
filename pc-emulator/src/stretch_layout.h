#pragma once
// Stretch / aspect layout for the Real GTA 6 picture. Platform-free so it can be unit tested.
//
// Two stages use these values:
//   bake  -> applied when the recording texture is built (PSComposite), so MP4s match the screen
//   blit  -> applied when the texture is drawn into the window (PSBlit)
// With "apply to recording" ON, the bake happens once and the blit undoes nothing extra; with it
// OFF, only the blit applies the stretch.
//
// Fill mode (mode 0): the picture ALWAYS covers the whole viewport edge to edge.
//   sx/sy > 1 crop the sides/top/bottom (true stretch look); values < 1 would leave black bars,
//   so they are clamped to 1. Resizing the window therefore never shrinks or insets the picture.
// Fit mode (mode 1): the picture keeps its aspect (target = source aspect * sx / sy) and is
//   centred with bars, so the full PS5 HUD is never cropped.

#include <algorithm>

namespace vicebox {

struct StretchLayout {
    float bakeX = 1.0f, bakeY = 1.0f;   // uv scale used when building the recording texture
    float blitX = 1.0f, blitY = 1.0f;   // uv scale used when drawing into the window
    float rectX = 0.0f, rectY = 0.0f;   // picture rectangle inside the viewport, pixels
    float rectW = 0.0f, rectH = 0.0f;
};

inline StretchLayout ComputeStretchLayout(int srcW, int srcH, int vpW, int vpH,
                                          int mode, float sx, float sy, bool applyToRecording) {
    StretchLayout L;
    sx = std::clamp(sx, 0.40f, 2.00f);
    sy = std::clamp(sy, 0.40f, 2.00f);
    const float srcAspect = static_cast<float>(std::max(1, srcW)) / static_cast<float>(std::max(1, srcH));
    const float vw = static_cast<float>(std::max(1, vpW));
    const float vh = static_cast<float>(std::max(1, vpH));

    if (mode == 0) {
        const float fx = std::max(sx, 1.0f);
        const float fy = std::max(sy, 1.0f);
        if (applyToRecording) { L.bakeX = fx; L.bakeY = fy; }
        else                  { L.blitX = fx; L.blitY = fy; }
        L.rectX = 0.0f; L.rectY = 0.0f; L.rectW = vw; L.rectH = vh;
        return L;
    }

    // Fit mode
    const float target = std::clamp(srcAspect * (sx / sy), 0.35f, 4.0f);
    float drawW = vw, drawH = vh;
    if (vw / vh > target) drawW = vh * target;
    else                  drawH = vw / target;
    L.rectW = drawW;
    L.rectH = drawH;
    L.rectX = (vw - drawW) * 0.5f;
    L.rectY = (vh - drawH) * 0.5f;
    if (applyToRecording) {
        // Recording letterbox: the picture occupies the central comp fraction of the texture.
        const float compX = std::min(1.0f, target / srcAspect);
        const float compY = std::min(1.0f, srcAspect / target);
        L.bakeX = compX;
        L.bakeY = compY;
        L.blitX = 1.0f / std::max(0.1f, compX);
        L.blitY = 1.0f / std::max(0.1f, compY);
    }
    return L;
}

} // namespace vicebox
