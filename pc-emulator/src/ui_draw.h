#pragma once

#include "imgui.h"
#include "saas_theme.h"
#include "sound_engine.h"
#include <algorithm>
#include <cmath>
#include <string>

namespace vicebox {

// ==================== SMOOTH FRAME-RATE-INDEPENDENT EASING ====================
inline float ExpLerp(float current, float target, float speed, float dt) {
    float f = 1.0f - std::exp(-speed * std::clamp(dt, 0.0005f, 0.05f));
    return current + (target - current) * f;
}

inline float EaseOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    float u = 1.0f - t;
    return 1.0f - u * u * u;
}

inline ImU32 ColAlpha(ImVec4 c, float alphaMult) {
    c.w = std::clamp(c.w * alphaMult, 0.0f, 1.0f);
    return ImGui::ColorConvertFloat4ToU32(c);
}

inline ImVec4 LerpColor(ImVec4 a, ImVec4 b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return ImVec4(
        a.x + (b.x - a.x) * t,
        a.y + (b.y - a.y) * t,
        a.z + (b.z - a.z) * t,
        a.w + (b.w - a.w) * t);
}

// ==================== COSMIC DARK SPACE BRAND PALETTE (v4.0) ====================
namespace Palette {
    inline constexpr ImVec4 NebulaViolet = ImVec4(0.56f, 0.36f, 1.00f, 1.0f); // Andromeda Violet
    inline constexpr ImVec4 StarIndigo   = ImVec4(0.32f, 0.24f, 0.88f, 1.0f); // Deep Interstellar Indigo
    inline constexpr ImVec4 CosmicBlue   = ImVec4(0.24f, 0.62f, 1.00f, 1.0f); // Sirius Blue
    inline constexpr ImVec4 SolarGold    = ImVec4(1.00f, 0.78f, 0.32f, 1.0f); // Supergiant Gold
    inline constexpr ImVec4 Starlight    = ImVec4(0.94f, 0.96f, 1.00f, 1.0f); // Pure Starlight White

    // Harmonized core accents (Aurora Emerald, Pulsar Cyan, Supernova Pink, Nebula Glass)
    inline constexpr ImVec4 Emerald      = ImVec4(0.20f, 0.88f, 0.62f, 1.0f); // Aurora Mint Emerald
    inline constexpr ImVec4 EmeraldDeep  = ImVec4(0.08f, 0.50f, 0.38f, 1.0f);
    inline constexpr ImVec4 Cyan         = ImVec4(0.22f, 0.84f, 1.00f, 1.0f); // Pulsar Ice Cyan
    inline constexpr ImVec4 VicePink     = ImVec4(0.94f, 0.32f, 0.72f, 1.0f); // Supernova Rose Magenta
    inline constexpr ImVec4 ViceOrange   = ImVec4(1.00f, 0.58f, 0.30f, 1.0f); // Solar Corona Amber
    inline constexpr ImVec4 GlassBg      = ImVec4(0.032f, 0.038f, 0.086f, 0.84f); // Translucent Cosmic Obsidian
    inline constexpr ImVec4 GlassDeep    = ImVec4(0.020f, 0.024f, 0.060f, 0.92f); // Deep Space Void Glass
    inline constexpr ImVec4 TextHi       = ImVec4(0.95f, 0.97f, 1.00f, 1.0f);
    inline constexpr ImVec4 TextMid      = ImVec4(0.68f, 0.73f, 0.88f, 1.0f);
    inline constexpr ImVec4 TextDim      = ImVec4(0.45f, 0.50f, 0.66f, 1.0f);
    inline constexpr ImVec4 BorderSub    = ImVec4(0.68f, 0.78f, 1.00f, 0.14f);
}

// Helper: draw a crisp 4-point celestial star glint
inline void DrawStarSparkle(ImDrawList* dl, ImVec2 c, float size, ImVec4 col, float alpha = 1.0f) {
    ImU32 u = ColAlpha(col, alpha);
    dl->AddLine(ImVec2(c.x - size, c.y), ImVec2(c.x + size, c.y), u, 1.1f);
    dl->AddLine(ImVec2(c.x, c.y - size), ImVec2(c.x, c.y + size), u, 1.1f);
    dl->AddCircleFilled(c, std::max(1.0f, size * 0.28f), ColAlpha(Palette::Starlight, alpha), 8);
}

// ==================== VECTOR LOGO: AETHERIX PRISM-ORBIT "A" (THEME-AWARE) ====================
inline void DrawViceBoxLogo(ImDrawList* dl, ImVec2 center, float radius, float time, float alpha = 1.0f) {
    const SaasTheme& th = GetActiveTheme();
    dl->AddCircleFilled(center, radius * 1.75f, ColAlpha(ImVec4(th.accentPrimary.x, th.accentPrimary.y, th.accentPrimary.z, 0.14f), alpha), 32);
    dl->AddCircleFilled(center, radius * 1.25f, ColAlpha(ImVec4(th.accentSecondary.x, th.accentSecondary.y, th.accentSecondary.z, 0.15f), alpha), 28);

    // Tilted celestial orbital halo
    constexpr int kOrbSegs = 28;
    ImVec2 prevPt{};
    const float tilt = -0.34f;
    const float ct = std::cos(tilt), st = std::sin(tilt);
    const float rx = radius * 1.48f;
    const float ry = radius * 0.38f;
    for (int i = 0; i <= kOrbSegs; ++i) {
        float a = (static_cast<float>(i) / static_cast<float>(kOrbSegs)) * 6.2831853f;
        float lx = std::cos(a) * rx;
        float ly = std::sin(a) * ry;
        ImVec2 pt(center.x + lx * ct - ly * st, center.y + lx * st + ly * ct);
        if (i > 0) {
            float front = (std::sin(a) > 0.0f) ? 0.52f : 0.16f;
            dl->AddLine(prevPt, pt, ColAlpha(th.accentSecondary, front * alpha), 1.25f);
        }
        prevPt = pt;
    }

    dl->AddCircleFilled(center, radius, ColAlpha(ImVec4(th.bgVoidTop.x, th.bgVoidTop.y, th.bgVoidTop.z, 0.98f), alpha), 32);

    float a0 = time * 0.80f;
    dl->PathArcTo(center, radius * 0.92f, a0, a0 + 2.35f, 24);
    dl->PathStroke(ColAlpha(th.accentPrimary, 0.95f * alpha), 0, std::max(1.5f, radius * 0.12f));
    dl->PathArcTo(center, radius * 0.92f, a0 + 3.14159f, a0 + 3.14159f + 2.25f, 24);
    dl->PathStroke(ColAlpha(th.accentSecondary, 0.95f * alpha), 0, std::max(1.5f, radius * 0.12f));

    dl->AddCircle(center, radius, ColAlpha(th.borderStrong, alpha), 28, 1.0f);

    // Sleek geometric Aetherix prism "A" monogram
    const float thick = std::max(1.8f, radius * 0.19f);
    ImVec2 apex(center.x, center.y - radius * 0.50f);
    ImVec2 botL(center.x - radius * 0.44f, center.y + radius * 0.42f);
    ImVec2 botR(center.x + radius * 0.44f, center.y + radius * 0.42f);
    ImVec2 barL(center.x - radius * 0.24f, center.y + radius * 0.10f);
    ImVec2 barR(center.x + radius * 0.24f, center.y + radius * 0.10f);
    dl->AddLine(botL, apex, ColAlpha(th.accentPrimary, alpha), thick);
    dl->AddLine(apex, botR, ColAlpha(th.accentSecondary, alpha), thick);
    dl->AddLine(barL, barR, ColAlpha(Palette::Starlight, 0.94f * alpha), std::max(1.4f, thick * 0.72f));
    DrawStarSparkle(dl, apex, radius * 0.24f, Palette::Starlight, 0.95f * alpha);

    float moonA = time * 1.40f;
    float mx = std::cos(moonA) * rx;
    float my = std::sin(moonA) * ry;
    ImVec2 moonPos(center.x + mx * ct - my * st, center.y + mx * st + my * ct);
    dl->AddCircleFilled(moonPos, std::max(1.6f, radius * 0.13f), ColAlpha(Palette::Starlight, 0.92f * alpha), 10);
}

inline void DrawAetherixLogo(ImDrawList* dl, ImVec2 center, float radius, float time, float alpha = 1.0f) {
    DrawViceBoxLogo(dl, center, radius, time, alpha);
}

// ==================== SPINNING DUAL-ORBIT COSMIC LOADER ====================
inline void DrawSpinnerRing(ImDrawList* dl, ImVec2 center, float radius, float thickness,
                            float time, ImVec4 colA, ImVec4 colB, float alpha = 1.0f) {
    dl->AddCircle(center, radius, ColAlpha(ImVec4(0.72f, 0.82f, 1.0f, 0.11f), alpha), 44, thickness);

    float rot1 = time * 3.1f;
    dl->PathArcTo(center, radius, rot1, rot1 + 2.20f, 32);
    dl->PathStroke(ColAlpha(colA, alpha), 0, thickness);

    float rot2 = -time * 2.2f + 1.2f;
    dl->PathArcTo(center, radius * 0.72f, rot2, rot2 + 1.90f, 26);
    dl->PathStroke(ColAlpha(colB, 0.88f * alpha), 0, thickness * 0.78f);

    // Orbiting starlight beacon on outer ring
    ImVec2 starDot(center.x + std::cos(rot1 + 2.20f) * radius, center.y + std::sin(rot1 + 2.20f) * radius);
    dl->AddCircleFilled(starDot, thickness * 1.1f, ColAlpha(Palette::Starlight, alpha), 10);

    // Pulsing star core
    float pulse = 0.55f + 0.45f * std::sin(time * 4.2f);
    dl->AddCircleFilled(center, radius * 0.25f, ColAlpha(colA, 0.24f * pulse * alpha), 18);
    DrawStarSparkle(dl, center, radius * 0.19f * (0.8f + 0.25f * pulse), Palette::Starlight, 0.82f * alpha);
}

// ==================== SAAS ELEVATED OBSIDIAN GLASS CARD (THEME-AWARE) ====================
inline void DrawGlassCard(ImDrawList* dl, ImVec2 pMin, ImVec2 pMax, float rounding,
                          ImVec4 accentCol, float hoverT, float alpha = 1.0f, bool disabled = false) {
    const SaasTheme& th = GetActiveTheme();
    // Subtle SaaS ambient drop shadow
    dl->AddRectFilled(
        ImVec2(pMin.x - 2.0f, pMin.y + 4.0f),
        ImVec2(pMax.x + 2.0f, pMax.y + 8.0f),
        ColAlpha(ImVec4(0.0f, 0.0f, 0.01f, 0.42f + 0.14f * hoverT), alpha),
        rounding + 3.0f);

    if (hoverT > 0.01f) {
        dl->AddRect(
            ImVec2(pMin.x - 1.5f, pMin.y - 1.5f),
            ImVec2(pMax.x + 1.5f, pMax.y + 1.5f),
            ColAlpha(accentCol, (disabled ? 0.12f : 0.24f) * hoverT * alpha),
            rounding + 1.5f, 0, 2.2f);
    }

    ImVec4 bgFill = disabled ? th.surfaceSubtle : th.surfaceBase;
    dl->AddRectFilled(pMin, pMax, ColAlpha(bgFill, alpha), rounding);

    // Subtle SaaS top-edge accent wash (tasteful Linear/Vercel polish)
    dl->AddRectFilledMultiColor(
        ImVec2(pMin.x + 1.0f, pMin.y + 1.0f),
        ImVec2(pMax.x - 1.0f, std::min(pMax.y - 1.0f, pMin.y + 62.0f)),
        ColAlpha(accentCol, (0.045f + 0.065f * hoverT) * alpha),
        ColAlpha(th.accentPrimary, (0.025f + 0.045f * hoverT) * alpha),
        ColAlpha(accentCol, 0.0f),
        ColAlpha(accentCol, 0.0f));

    // Crisp 1px SaaS hairline border with smooth hover accent highlight
    ImVec4 borderCol = LerpColor(th.borderHairline, accentCol, 0.12f + 0.56f * hoverT);
    dl->AddRect(pMin, pMax, ColAlpha(borderCol, alpha), rounding, 0, 1.0f + 0.35f * hoverT);

    // Top specular glass highlight
    dl->AddLine(
        ImVec2(pMin.x + rounding, pMin.y + 1.0f),
        ImVec2(pMax.x - rounding, pMin.y + 1.0f),
        ColAlpha(ImVec4(1.0f, 1.0f, 1.0f, 0.12f + 0.12f * hoverT), alpha),
        1.0f);
}

// ==================== SAAS METRIC KPI CARD ====================
inline void DrawSaasKpiCard(ImDrawList* dl, ImVec2 p0, ImVec2 p1,
                            const char* label, const char* value, const char* sub,
                            ImVec4 accent, float progress01, float alpha,
                            ImFont* boldFont, ImFont* monoFont) {
    const SaasTheme& th = GetActiveTheme();
    DrawGlassCard(dl, p0, p1, 12.0f, accent, 0.0f, alpha, false);
    const float x = p0.x + 16.0f;
    const float w = (p1.x - p0.x) - 32.0f;

    // Label + status dot
    dl->AddCircleFilled(ImVec2(x + 4.0f, p0.y + 20.0f), 3.2f, ColAlpha(accent, alpha), 10);
    if (monoFont) {
        dl->AddText(monoFont, 11.5f, ImVec2(x + 14.0f, p0.y + 13.0f), ColAlpha(th.textMuted, alpha), label);
    } else {
        dl->AddText(ImVec2(x + 14.0f, p0.y + 13.0f), ColAlpha(th.textMuted, alpha), label);
    }

    // Main value
    if (boldFont) {
        dl->AddText(boldFont, 22.0f, ImVec2(x, p0.y + 34.0f), ColAlpha(th.textPrimary, alpha), value);
    } else {
        dl->AddText(ImVec2(x, p0.y + 34.0f), ColAlpha(th.textPrimary, alpha), value);
    }

    // Sub caption
    dl->AddText(nullptr, 12.5f, ImVec2(x, p0.y + 62.0f), ColAlpha(th.textSecondary, 0.92f * alpha), sub);

    // Sleek bottom micro sparkbar
    if (progress01 >= 0.0f) {
        float by = p1.y - 13.0f;
        dl->AddRectFilled(ImVec2(x, by), ImVec2(x + w, by + 4.0f),
                          ColAlpha(ImVec4(1.0f, 1.0f, 1.0f, 0.08f), alpha), 2.0f);
        float fillW = w * std::clamp(progress01, 0.02f, 1.0f);
        dl->AddRectFilled(ImVec2(x, by), ImVec2(x + fillW, by + 4.0f),
                          ColAlpha(accent, 0.92f * alpha), 2.0f);
    }
}

// ==================== SAAS INLINE CATEGORY TAG ====================
inline float DrawSaasTag(ImDrawList* dl, ImVec2 pos, const char* text, ImVec4 col, float alpha, ImFont* monoFont) {
    ImVec2 ts = monoFont ? monoFont->CalcTextSizeA(11.0f, 999.0f, 0.0f, text) : ImGui::CalcTextSize(text);
    float w = ts.x + 14.0f;
    float h = 20.0f;
    dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h),
                      ColAlpha(ImVec4(col.x, col.y, col.z, 0.16f), alpha), 5.0f);
    dl->AddRect(pos, ImVec2(pos.x + w, pos.y + h),
                ColAlpha(col, 0.48f * alpha), 5.0f, 0, 1.0f);
    if (monoFont) {
        dl->AddText(monoFont, 11.0f, ImVec2(pos.x + 7.0f, pos.y + 4.0f), ColAlpha(col, 0.98f * alpha), text);
    } else {
        dl->AddText(ImVec2(pos.x + 7.0f, pos.y + 3.0f), ColAlpha(col, 0.98f * alpha), text);
    }
    return w;
}

// ==================== VECTOR SCENE ART: GTA V (COSMIC STARLIT LOS SANTOS) ====================
inline void DrawGta5BannerArt(ImDrawList* dl, ImVec2 pMin, ImVec2 pMax, float time, float hoverT, float alpha) {
    dl->PushClipRect(pMin, pMax, true);
    float w = pMax.x - pMin.x;
    float h = pMax.y - pMin.y;

    // Deep Cosmic Indigo -> Aurora Emerald night sky gradient
    dl->AddRectFilledMultiColor(
        pMin, pMax,
        ColAlpha(ImVec4(0.03f, 0.04f, 0.13f, 1.0f), alpha),
        ColAlpha(ImVec4(0.06f, 0.05f, 0.18f, 1.0f), alpha),
        ColAlpha(ImVec4(0.03f, 0.12f, 0.16f, 1.0f), alpha),
        ColAlpha(ImVec4(0.05f, 0.16f, 0.18f, 1.0f), alpha));

    // Twinkling stars above Los Santos skyline
    for (int i = 0; i < 18; ++i) {
        float sx = pMin.x + w * std::fmod(0.07f + i * 0.173f, 0.94f);
        float sy = pMin.y + h * (0.10f + std::fmod(i * 0.237f, 0.46f));
        float tw = 0.45f + 0.55f * std::sin(time * (1.8f + (i % 3)) + i * 1.7f);
        dl->AddCircleFilled(ImVec2(sx, sy), (i % 4 == 0) ? 1.6f : 1.0f,
                            ColAlpha(Palette::Starlight, tw * 0.85f * alpha), 6);
    }

    // Glowing Aurora Moon / Planet rising behind skyline
    ImVec2 sunPos(pMin.x + w * 0.72f, pMin.y + h * (0.48f - 0.03f * hoverT));
    for (int i = 5; i >= 1; --i) {
        float r = h * (0.15f * i);
        dl->AddCircleFilled(sunPos, r,
                            ColAlpha(ImVec4(0.18f, 0.86f, 0.70f, 0.055f + 0.025f * hoverT), alpha), 32);
    }
    dl->AddCircleFilled(sunPos, h * 0.20f, ColAlpha(ImVec4(0.44f, 0.95f, 0.86f, 0.34f), alpha), 32);

    // Los Santos Downtown skyline silhouettes (Maze Bank tower + skyscrapers)
    const float baseY = pMax.y;
    const float bldgs[][3] = {
        {0.05f, 0.07f, 0.34f}, {0.13f, 0.06f, 0.48f}, {0.20f, 0.08f, 0.28f},
        {0.31f, 0.07f, 0.54f}, {0.39f, 0.09f, 0.72f},
        {0.49f, 0.07f, 0.46f}, {0.57f, 0.08f, 0.36f}, {0.78f, 0.07f, 0.42f}, {0.86f, 0.08f, 0.30f}
    };
    for (const auto& b : bldgs) {
        float bx0 = pMin.x + w * b[0];
        float bx1 = bx0 + w * b[1];
        float by0 = baseY - h * b[2];
        dl->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx1, baseY),
                          ColAlpha(ImVec4(0.02f, 0.025f, 0.06f, 0.94f), alpha), 2.0f);
        dl->AddLine(ImVec2(bx0 + 2.0f, by0 + 2.0f), ImVec2(bx1 - 2.0f, by0 + 2.0f),
                    ColAlpha(Palette::Cyan, (0.34f + 0.25f * hoverT) * alpha), 1.5f);
    }

    // Animated starlight shimmer sweep
    float sweepX = pMin.x + std::fmod(time * 88.0f, w + 180.0f) - 90.0f;
    dl->AddQuadFilled(
        ImVec2(sweepX, pMin.y), ImVec2(sweepX + 46.0f, pMin.y),
        ImVec2(sweepX - 24.0f, pMax.y), ImVec2(sweepX - 70.0f, pMax.y),
        ColAlpha(ImVec4(0.55f, 0.92f, 1.0f, (0.04f + 0.05f * hoverT) * alpha), 1.0f));

    // Bottom fade into cosmic glass card
    dl->AddRectFilledMultiColor(
        ImVec2(pMin.x, pMin.y + h * 0.58f), pMax,
        ColAlpha(ImVec4(0.03f, 0.035f, 0.08f, 0.0f), alpha),
        ColAlpha(ImVec4(0.03f, 0.035f, 0.08f, 0.0f), alpha),
        ColAlpha(ImVec4(0.03f, 0.035f, 0.08f, 0.96f), alpha),
        ColAlpha(ImVec4(0.03f, 0.035f, 0.08f, 0.96f), alpha));

    dl->PopClipRect();
}

// ==================== VECTOR SCENE ART: GTA VI (COSMIC NEBULA VICE CITY) ====================
inline void DrawGta6BannerArt(ImDrawList* dl, ImVec2 pMin, ImVec2 pMax, float time, float hoverT, float alpha) {
    dl->PushClipRect(pMin, pMax, true);
    float w = pMax.x - pMin.x;
    float h = pMax.y - pMin.y;

    // Deep Space Andromeda Violet -> Supernova Magenta -> Pulsar Cyan sky
    dl->AddRectFilledMultiColor(
        pMin, pMax,
        ColAlpha(ImVec4(0.05f, 0.03f, 0.14f, 1.0f), alpha),
        ColAlpha(ImVec4(0.16f, 0.05f, 0.22f, 1.0f), alpha),
        ColAlpha(ImVec4(0.04f, 0.10f, 0.22f, 1.0f), alpha),
        ColAlpha(ImVec4(0.14f, 0.05f, 0.19f, 1.0f), alpha));

    // Cosmic starfield across Vice City night sky
    for (int i = 0; i < 22; ++i) {
        float sx = pMin.x + w * std::fmod(0.04f + i * 0.157f, 0.95f);
        float sy = pMin.y + h * (0.08f + std::fmod(i * 0.271f, 0.50f));
        float tw = 0.45f + 0.55f * std::sin(time * (1.5f + (i % 4) * 0.6f) + i * 2.1f);
        ImVec4 sc = (i % 3 == 0) ? Palette::Cyan : ((i % 3 == 1) ? Palette::Starlight : Palette::VicePink);
        dl->AddCircleFilled(ImVec2(sx, sy), (i % 5 == 0) ? 1.7f : 1.0f, ColAlpha(sc, tw * 0.90f * alpha), 6);
    }

    // Cosmic Vice Ringed Supernova Sun
    ImVec2 sunPos(pMin.x + w * 0.68f, pMin.y + h * (0.50f - 0.02f * hoverT));
    float sunR = h * 0.28f;
    for (int i = 4; i >= 1; --i) {
        dl->AddCircleFilled(sunPos, sunR * (0.85f + 0.44f * i),
                            ColAlpha(ImVec4(0.86f, 0.26f, 0.72f, 0.065f), alpha), 36);
    }
    dl->AddCircleFilled(sunPos, sunR, ColAlpha(ImVec4(0.92f, 0.34f, 0.72f, 0.74f), alpha), 36);
    dl->AddCircleFilled(ImVec2(sunPos.x, sunPos.y - sunR * 0.16f), sunR * 0.74f,
                        ColAlpha(ImVec4(0.56f, 0.36f, 1.00f, 0.52f), alpha), 32);

    // Synthwave cosmic slices
    for (int s = 0; s < 4; ++s) {
        float sy = sunPos.y + sunR * (0.14f + 0.22f * s);
        float sh = 2.0f + s * 1.1f;
        dl->AddRectFilled(ImVec2(sunPos.x - sunR - 4.0f, sy),
                          ImVec2(sunPos.x + sunR + 4.0f, sy + sh),
                          ColAlpha(ImVec4(0.06f, 0.04f, 0.14f, 0.85f), alpha));
    }

    // Vice Beach Palm Silhouette
    ImVec2 trunkBase(pMin.x + w * 0.86f, pMax.y);
    ImVec2 trunkMid(pMin.x + w * 0.83f, pMin.y + h * 0.56f);
    ImVec2 trunkTop(pMin.x + w * 0.79f, pMin.y + h * 0.24f);
    ImU32 silCol = ColAlpha(ImVec4(0.02f, 0.02f, 0.06f, 0.94f), alpha);
    dl->AddLine(trunkBase, trunkMid, silCol, 6.0f);
    dl->AddLine(trunkMid, trunkTop, silCol, 4.2f);
    const float frondAngs[] = {-2.7f, -2.1f, -1.4f, -0.55f, 0.15f, 0.75f};
    for (float fa : frondAngs) {
        float sway = 0.04f * std::sin(time * 1.6f + fa);
        float len = h * 0.28f;
        ImVec2 tip(trunkTop.x + std::cos(fa + sway) * len, trunkTop.y + std::sin(fa + sway) * len + 6.0f);
        ImVec2 ctrl(trunkTop.x + std::cos(fa + sway) * len * 0.55f, trunkTop.y + std::sin(fa + sway) * len * 0.35f - 4.0f);
        dl->AddBezierQuadratic(trunkTop, ctrl, tip, silCol, 3.4f, 10);
    }

    // Leonida Ocean Beach skyline bars
    const float vb[][3] = {{0.06f, 0.06f, 0.38f}, {0.13f, 0.08f, 0.52f}, {0.22f, 0.06f, 0.42f}, {0.29f, 0.07f, 0.30f}};
    for (const auto& b : vb) {
        float x0 = pMin.x + w * b[0], x1 = x0 + w * b[1], y0 = pMax.y - h * b[2];
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, pMax.y), silCol, 2.0f);
        dl->AddLine(ImVec2(x0 + 2.0f, y0 + 2.0f), ImVec2(x1 - 2.0f, y0 + 2.0f),
                    ColAlpha(Palette::Cyan, 0.45f * alpha), 1.5f);
    }

    dl->AddRectFilled(pMin, pMax, ColAlpha(ImVec4(0.03f, 0.03f, 0.08f, 0.22f), alpha));

    // Bottom fade into cosmic card body
    dl->AddRectFilledMultiColor(
        ImVec2(pMin.x, pMin.y + h * 0.58f), pMax,
        ColAlpha(ImVec4(0.03f, 0.035f, 0.08f, 0.0f), alpha),
        ColAlpha(ImVec4(0.03f, 0.035f, 0.08f, 0.0f), alpha),
        ColAlpha(ImVec4(0.03f, 0.035f, 0.08f, 0.96f), alpha),
        ColAlpha(ImVec4(0.03f, 0.035f, 0.08f, 0.96f), alpha));

    dl->PopClipRect();
}

// ==================== SMOOTH ANIMATED COSMIC STARLIGHT BUTTON ====================
inline bool DrawNeonButton(const char* id, const char* label, ImVec2 size,
                           ImVec4 colA, ImVec4 colB, float& hoverState, float dt,
                           SoundEngine& sfx, bool disabled = false, float alpha = 1.0f,
                           ImVec2* outCenter = nullptr) {
    ImVec2 pos = ImGui::GetCursorScreenPos();
    if (outCenter) *outCenter = ImVec2(pos.x + size.x * 0.5f, pos.y + size.y * 0.5f);

    bool clicked = ImGui::InvisibleButton(id, size);
    bool hovered = ImGui::IsItemHovered();
    bool focused = ImGui::IsItemFocused();
    bool active = ImGui::IsItemActive();

    if ((hovered || focused) && hoverState < 0.06f && !disabled) {
        sfx.Play(SfxId::Hover, 0.55f);
    }
    hoverState = ExpLerp(hoverState, (hovered || focused) ? 1.0f : 0.0f, 13.0f, dt);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    float pressInset = active ? 1.5f : 0.0f;
    ImVec2 p0(pos.x + pressInset, pos.y + pressInset);
    ImVec2 p1(pos.x + size.x - pressInset, pos.y + size.y - pressInset);
    float rounding = 11.0f;

    if (disabled) {
        dl->AddRectFilled(p0, p1, ColAlpha(ImVec4(0.07f, 0.08f, 0.16f, 0.78f), alpha), rounding);
        dl->AddRect(p0, p1, ColAlpha(ImVec4(0.66f, 0.52f, 1.0f, 0.25f + 0.22f * hoverState), alpha), rounding, 0, 1.0f);
    } else {
        // Luminous outer nebula aura bloom on hover/focus
        if (hoverState > 0.02f) {
            dl->AddRectFilled(
                ImVec2(p0.x - 5.0f, p0.y - 4.0f),
                ImVec2(p1.x + 5.0f, p1.y + 5.0f),
                ColAlpha(colA, 0.24f * hoverState * alpha),
                rounding + 5.0f);
        }

        // Cosmic horizontal gradient fill
        ImVec4 cLeft  = LerpColor(colA, ImVec4(std::min(1.0f, colA.x + 0.16f), std::min(1.0f, colA.y + 0.16f), std::min(1.0f, colA.z + 0.18f), 1.0f), hoverState);
        ImVec4 cRight = LerpColor(colB, ImVec4(std::min(1.0f, colB.x + 0.16f), std::min(1.0f, colB.y + 0.16f), std::min(1.0f, colB.z + 0.18f), 1.0f), hoverState);
        dl->PushClipRect(p0, p1, true);
        dl->AddRectFilledMultiColor(p0, p1,
                                    ColAlpha(cLeft, alpha), ColAlpha(cRight, alpha),
                                    ColAlpha(cRight, alpha), ColAlpha(cLeft, alpha));
        dl->PopClipRect();

        // Crisp starlight glass border + top shine
        dl->AddRect(p0, p1, ColAlpha(ImVec4(0.86f, 0.92f, 1.0f, 0.28f + 0.32f * hoverState), alpha), rounding, 0, 1.05f);
        dl->AddLine(ImVec2(p0.x + rounding, p0.y + 1.0f), ImVec2(p1.x - rounding, p0.y + 1.0f),
                    ColAlpha(ImVec4(1.0f, 1.0f, 1.0f, 0.42f), alpha), 1.0f);
    }

    if (focused) {
        dl->AddRect(ImVec2(p0.x - 2.5f, p0.y - 2.5f), ImVec2(p1.x + 2.5f, p1.y + 2.5f),
                    ColAlpha(Palette::Cyan, 0.95f * alpha), rounding + 2.0f, 0, 2.2f);
    }

    // Centered crisp starlight label
    ImVec2 textSize = ImGui::CalcTextSize(label);
    ImVec2 textPos(pos.x + (size.x - textSize.x) * 0.5f, pos.y + (size.y - textSize.y) * 0.5f);
    ImVec4 txtCol = disabled ? ImVec4(0.60f, 0.66f, 0.80f, 0.85f) : Palette::Starlight;
    dl->AddText(textPos, ColAlpha(txtCol, alpha), label);

    if (clicked) {
        if (disabled) sfx.Play(SfxId::Locked, 0.85f);
        else sfx.Play(SfxId::Click, 0.90f);
    }
    return clicked;
}

// ==================== SMALL COSMIC STARLIGHT PILL BADGE ====================
inline void DrawStatusPill(ImDrawList* dl, ImVec2 pos, const char* text, ImVec4 accentCol, float alpha = 1.0f, bool dot = true) {
    ImVec2 ts = ImGui::CalcTextSize(text);
    float padX = 11.0f;
    float dotSpace = dot ? 14.0f : 0.0f;
    float w = ts.x + padX * 2.0f + dotSpace;
    float h = ts.y + 8.0f;
    ImVec2 p1(pos.x + w, pos.y + h);

    dl->AddRectFilled(pos, p1, ColAlpha(ImVec4(accentCol.x * 0.16f + 0.03f, accentCol.y * 0.16f + 0.03f, accentCol.z * 0.22f + 0.06f, 0.84f), alpha), h * 0.5f);
    dl->AddRect(pos, p1, ColAlpha(accentCol, 0.58f * alpha), h * 0.5f, 0, 1.05f);

    if (dot) {
        ImVec2 dc(pos.x + padX + 3.5f, pos.y + h * 0.5f);
        dl->AddCircleFilled(dc, 5.4f, ColAlpha(accentCol, 0.32f * alpha), 12);
        dl->AddCircleFilled(dc, 2.7f, ColAlpha(Palette::Starlight, alpha), 10);
    }
    dl->AddText(ImVec2(pos.x + padX + dotSpace, pos.y + 4.0f), ColAlpha(Palette::TextHi, alpha), text);
}

} // namespace vicebox
