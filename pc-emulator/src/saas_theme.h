#pragma once

#include "imgui.h"
#include "sound_engine.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace vicebox {

// ============================================================================
// ViceBox X v5.0 — Unified SaaS Design System & Multi-Theme Engine
// 5 curated modern dark SaaS themes — instant 1-click live switching!
// ============================================================================
static constexpr int kSaasThemeCount = 5;

struct SaasTheme {
    int         id = 0;
    const char* name = "Nebula Obsidian";
    const char* badge = "DEFAULT";
    const char* tagline = "Linear-grade obsidian surfaces with deep-space indigo starlight";

    // Canvas & elevated surfaces
    ImVec4 bgVoidTop;
    ImVec4 bgVoidBot;
    ImVec4 sidebarBg;
    ImVec4 headerBg;
    ImVec4 surfaceBase;
    ImVec4 surfaceRaised;
    ImVec4 surfaceSubtle;
    ImVec4 inputBg;
    ImVec4 inputHover;

    // Borders
    ImVec4 borderHairline;
    ImVec4 borderStrong;

    // Brand & semantic accents
    ImVec4 accentPrimary;
    ImVec4 accentSecondary;
    ImVec4 accentTertiary;
    ImVec4 success;
    ImVec4 warning;
    ImVec4 danger;

    // Typography
    ImVec4 textPrimary;
    ImVec4 textSecondary;
    ImVec4 textMuted;

    // Ambient space backdrop tint
    ImVec4 nebulaA;
    ImVec4 nebulaB;
    ImVec4 nebulaC;
    float  starIntensity = 0.85f;
    bool   shootingStars = true;

    ImVec4 SidebarActiveBg() const {
        return ImVec4(accentPrimary.x, accentPrimary.y, accentPrimary.z, 0.18f);
    }
};

inline const std::array<SaasTheme, kSaasThemeCount>& GetSaasThemes() {
    static const std::array<SaasTheme, kSaasThemeCount> kThemes = {{
        // 0. NEBULA OBSIDIAN — Signature Default (Linear × Deep Space SaaS)
        {
            0, "Nebula Obsidian", "SIGNATURE", "Obsidian SaaS surfaces with electric indigo-violet & starlight cyan",
            ImVec4(0.024f, 0.027f, 0.055f, 1.0f), // bgVoidTop
            ImVec4(0.043f, 0.048f, 0.095f, 1.0f), // bgVoidBot
            ImVec4(0.036f, 0.040f, 0.078f, 0.94f),// sidebarBg
            ImVec4(0.032f, 0.036f, 0.072f, 0.92f),// headerBg
            ImVec4(0.048f, 0.054f, 0.104f, 0.88f),// surfaceBase
            ImVec4(0.068f, 0.076f, 0.142f, 0.94f),// surfaceRaised
            ImVec4(0.036f, 0.042f, 0.084f, 0.80f),// surfaceSubtle
            ImVec4(0.032f, 0.038f, 0.076f, 0.94f),// inputBg
            ImVec4(0.062f, 0.068f, 0.138f, 0.98f),// inputHover
            ImVec4(0.74f, 0.80f, 1.00f, 0.10f),   // borderHairline
            ImVec4(0.74f, 0.80f, 1.00f, 0.22f),   // borderStrong
            ImVec4(0.49f, 0.36f, 1.00f, 1.0f),    // accentPrimary  (#7D5CFF)
            ImVec4(0.22f, 0.78f, 0.98f, 1.0f),    // accentSecondary(#38C7FA)
            ImVec4(0.92f, 0.34f, 0.72f, 1.0f),    // accentTertiary (#EB57B8)
            ImVec4(0.16f, 0.86f, 0.56f, 1.0f),    // success
            ImVec4(0.98f, 0.76f, 0.24f, 1.0f),    // warning
            ImVec4(0.96f, 0.28f, 0.38f, 1.0f),    // danger
            ImVec4(0.96f, 0.97f, 1.00f, 1.0f),    // textPrimary
            ImVec4(0.67f, 0.72f, 0.85f, 1.0f),    // textSecondary
            ImVec4(0.44f, 0.49f, 0.63f, 1.0f),    // textMuted
            ImVec4(0.46f, 0.26f, 0.96f, 0.085f),  // nebulaA
            ImVec4(0.14f, 0.64f, 0.98f, 0.070f),  // nebulaB
            ImVec4(0.84f, 0.24f, 0.64f, 0.055f),  // nebulaC
            0.85f, true
        },
        // 1. VERCEL CARBON — Ultra-Clean High-Contrast Monochrome SaaS
        {
            1, "Vercel Carbon", "MINIMAL", "Jet-black carbon surfaces, razor crisp silver borders & emerald status",
            ImVec4(0.018f, 0.019f, 0.024f, 1.0f),
            ImVec4(0.032f, 0.034f, 0.042f, 1.0f),
            ImVec4(0.028f, 0.030f, 0.037f, 0.96f),
            ImVec4(0.025f, 0.027f, 0.034f, 0.95f),
            ImVec4(0.044f, 0.046f, 0.055f, 0.92f),
            ImVec4(0.068f, 0.071f, 0.084f, 0.96f),
            ImVec4(0.032f, 0.034f, 0.042f, 0.88f),
            ImVec4(0.028f, 0.030f, 0.038f, 0.96f),
            ImVec4(0.062f, 0.065f, 0.078f, 0.99f),
            ImVec4(1.00f, 1.00f, 1.00f, 0.09f),
            ImVec4(1.00f, 1.00f, 1.00f, 0.22f),
            ImVec4(0.95f, 0.96f, 0.99f, 1.0f),    // Crisp White Primary
            ImVec4(0.14f, 0.84f, 0.56f, 1.0f),    // Pro Emerald Secondary
            ImVec4(0.32f, 0.70f, 1.00f, 1.0f),    // Vercel Blue Tertiary
            ImVec4(0.14f, 0.84f, 0.56f, 1.0f),
            ImVec4(0.98f, 0.74f, 0.20f, 1.0f),
            ImVec4(0.95f, 0.28f, 0.36f, 1.0f),
            ImVec4(0.98f, 0.98f, 0.99f, 1.0f),
            ImVec4(0.68f, 0.70f, 0.75f, 1.0f),
            ImVec4(0.45f, 0.47f, 0.52f, 1.0f),
            ImVec4(0.50f, 0.55f, 0.70f, 0.045f),
            ImVec4(0.14f, 0.72f, 0.54f, 0.040f),
            ImVec4(0.30f, 0.58f, 0.95f, 0.035f),
            0.48f, false
        },
        // 2. VICE HORIZON — Miami Midnight Neon SaaS
        {
            2, "Vice Horizon", "LEONIDA", "Deep twilight plum glass with Vice City magenta & sunset amber accents",
            ImVec4(0.038f, 0.020f, 0.064f, 1.0f),
            ImVec4(0.065f, 0.028f, 0.105f, 1.0f),
            ImVec4(0.052f, 0.025f, 0.088f, 0.94f),
            ImVec4(0.046f, 0.022f, 0.078f, 0.92f),
            ImVec4(0.068f, 0.034f, 0.114f, 0.88f),
            ImVec4(0.095f, 0.048f, 0.155f, 0.94f),
            ImVec4(0.050f, 0.025f, 0.088f, 0.82f),
            ImVec4(0.044f, 0.022f, 0.078f, 0.94f),
            ImVec4(0.092f, 0.044f, 0.148f, 0.98f),
            ImVec4(1.00f, 0.62f, 0.86f, 0.12f),
            ImVec4(1.00f, 0.52f, 0.80f, 0.26f),
            ImVec4(0.98f, 0.24f, 0.58f, 1.0f),    // Vice Magenta
            ImVec4(1.00f, 0.58f, 0.24f, 1.0f),    // Leonida Sunset Amber
            ImVec4(0.16f, 0.88f, 0.98f, 1.0f),    // Ocean Cyan
            ImVec4(0.18f, 0.88f, 0.60f, 1.0f),
            ImVec4(1.00f, 0.72f, 0.26f, 1.0f),
            ImVec4(1.00f, 0.28f, 0.36f, 1.0f),
            ImVec4(0.99f, 0.96f, 0.99f, 1.0f),
            ImVec4(0.78f, 0.68f, 0.84f, 1.0f),
            ImVec4(0.55f, 0.45f, 0.62f, 1.0f),
            ImVec4(0.96f, 0.20f, 0.58f, 0.095f),
            ImVec4(0.98f, 0.52f, 0.20f, 0.070f),
            ImVec4(0.10f, 0.80f, 0.96f, 0.060f),
            0.82f, true
        },
        // 3. EMERALD MATRIX — Hypervisor Dark Telemetry SaaS
        {
            3, "Emerald Matrix", "ENGINE", "Deep dark forest-slate with precision aurora emerald & teal telemetry",
            ImVec4(0.018f, 0.036f, 0.034f, 1.0f),
            ImVec4(0.028f, 0.056f, 0.054f, 1.0f),
            ImVec4(0.024f, 0.048f, 0.046f, 0.95f),
            ImVec4(0.021f, 0.042f, 0.040f, 0.93f),
            ImVec4(0.034f, 0.066f, 0.062f, 0.89f),
            ImVec4(0.048f, 0.092f, 0.086f, 0.94f),
            ImVec4(0.024f, 0.050f, 0.048f, 0.82f),
            ImVec4(0.022f, 0.046f, 0.044f, 0.94f),
            ImVec4(0.042f, 0.086f, 0.080f, 0.98f),
            ImVec4(0.42f, 0.96f, 0.78f, 0.11f),
            ImVec4(0.32f, 0.95f, 0.74f, 0.24f),
            ImVec4(0.10f, 0.86f, 0.54f, 1.0f),    // Aurora Emerald
            ImVec4(0.16f, 0.86f, 0.82f, 1.0f),    // Hypervisor Teal
            ImVec4(0.36f, 0.74f, 1.00f, 1.0f),    // Sky Cyan
            ImVec4(0.16f, 0.90f, 0.56f, 1.0f),
            ImVec4(0.98f, 0.78f, 0.24f, 1.0f),
            ImVec4(0.96f, 0.30f, 0.38f, 1.0f),
            ImVec4(0.94f, 0.99f, 0.97f, 1.0f),
            ImVec4(0.64f, 0.79f, 0.74f, 1.0f),
            ImVec4(0.42f, 0.56f, 0.52f, 1.0f),
            ImVec4(0.08f, 0.82f, 0.50f, 0.085f),
            ImVec4(0.10f, 0.76f, 0.78f, 0.065f),
            ImVec4(0.16f, 0.56f, 0.92f, 0.050f),
            0.70f, true
        },
        // 4. SOLAR ECLIPSE — Luxury Obsidian & Champagne Gold SaaS
        {
            4, "Solar Eclipse", "LUXURY", "Velvet pitch obsidian with champagne solar gold & warm starlight",
            ImVec4(0.028f, 0.024f, 0.036f, 1.0f),
            ImVec4(0.048f, 0.040f, 0.058f, 1.0f),
            ImVec4(0.040f, 0.034f, 0.050f, 0.95f),
            ImVec4(0.036f, 0.030f, 0.045f, 0.93f),
            ImVec4(0.056f, 0.048f, 0.068f, 0.89f),
            ImVec4(0.082f, 0.070f, 0.096f, 0.95f),
            ImVec4(0.042f, 0.036f, 0.052f, 0.84f),
            ImVec4(0.038f, 0.032f, 0.048f, 0.95f),
            ImVec4(0.076f, 0.064f, 0.090f, 0.98f),
            ImVec4(1.00f, 0.86f, 0.56f, 0.11f),
            ImVec4(1.00f, 0.82f, 0.44f, 0.25f),
            ImVec4(0.98f, 0.72f, 0.22f, 1.0f),    // Solar Gold
            ImVec4(1.00f, 0.52f, 0.26f, 1.0f),    // Corona Copper
            ImVec4(0.76f, 0.56f, 1.00f, 1.0f),    // Royal Violet
            ImVec4(0.22f, 0.86f, 0.58f, 1.0f),
            ImVec4(1.00f, 0.78f, 0.26f, 1.0f),
            ImVec4(0.96f, 0.30f, 0.38f, 1.0f),
            ImVec4(0.99f, 0.97f, 0.93f, 1.0f),
            ImVec4(0.78f, 0.73f, 0.66f, 1.0f),
            ImVec4(0.54f, 0.49f, 0.44f, 1.0f),
            ImVec4(0.98f, 0.68f, 0.18f, 0.080f),
            ImVec4(0.88f, 0.38f, 0.18f, 0.060f),
            ImVec4(0.62f, 0.38f, 0.92f, 0.055f),
            0.78f, true
        }
    }};
    return kThemes;
}

inline int& ActiveSaasThemeIndex() {
    static int idx = 0;
    return idx;
}

inline int GetActiveSaasThemeIndex() {
    return std::clamp(ActiveSaasThemeIndex(), 0, kSaasThemeCount - 1);
}

inline const SaasTheme& GetSaasThemeByIndex(int idx) {
    return GetSaasThemes()[std::clamp(idx, 0, kSaasThemeCount - 1)];
}

inline const SaasTheme& GetActiveTheme() {
    return GetSaasThemeByIndex(ActiveSaasThemeIndex());
}

inline void ApplyActiveSaasImGuiStyle() {
    const SaasTheme& t = GetActiveTheme();
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowPadding = ImVec2(0, 0);
    st.WindowRounding = 0.0f;
    st.WindowBorderSize = 0.0f;
    st.FrameRounding = 8.0f;
    st.FramePadding = ImVec2(12.0f, 9.0f);
    st.ItemSpacing = ImVec2(10.0f, 10.0f);
    st.PopupRounding = 10.0f;
    st.GrabRounding = 7.0f;
    st.TabRounding = 7.0f;
    st.ChildRounding = 10.0f;
    st.ScrollbarSize = 7.0f;
    st.ScrollbarRounding = 7.0f;

    ImVec4* c = st.Colors;
    c[ImGuiCol_WindowBg]             = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ChildBg]              = ImVec4(t.surfaceSubtle.x, t.surfaceSubtle.y, t.surfaceSubtle.z, 0.45f);
    c[ImGuiCol_Text]                 = t.textPrimary;
    c[ImGuiCol_TextDisabled]         = t.textMuted;
    c[ImGuiCol_FrameBg]              = t.inputBg;
    c[ImGuiCol_FrameBgHovered]       = t.inputHover;
    c[ImGuiCol_FrameBgActive]        = ImVec4(t.inputHover.x + 0.03f, t.inputHover.y + 0.03f, t.inputHover.z + 0.04f, 1.0f);
    c[ImGuiCol_Border]               = t.borderHairline;
    c[ImGuiCol_CheckMark]            = t.accentPrimary;
    c[ImGuiCol_SliderGrab]           = t.accentPrimary;
    c[ImGuiCol_SliderGrabActive]     = t.accentSecondary;
    c[ImGuiCol_Button]               = t.surfaceRaised;
    c[ImGuiCol_ButtonHovered]        = ImVec4(
        std::min(1.0f, t.surfaceRaised.x + t.accentPrimary.x * 0.16f),
        std::min(1.0f, t.surfaceRaised.y + t.accentPrimary.y * 0.16f),
        std::min(1.0f, t.surfaceRaised.z + t.accentPrimary.z * 0.16f), 0.98f);
    c[ImGuiCol_ButtonActive]         = ImVec4(t.accentPrimary.x * 0.72f, t.accentPrimary.y * 0.72f, t.accentPrimary.z * 0.72f, 0.98f);
    c[ImGuiCol_PopupBg]              = ImVec4(t.surfaceRaised.x, t.surfaceRaised.y, t.surfaceRaised.z, 0.98f);
    c[ImGuiCol_Header]               = ImVec4(t.accentPrimary.x, t.accentPrimary.y, t.accentPrimary.z, 0.28f);
    c[ImGuiCol_HeaderHovered]        = ImVec4(t.accentPrimary.x, t.accentPrimary.y, t.accentPrimary.z, 0.42f);
    c[ImGuiCol_HeaderActive]         = ImVec4(t.accentPrimary.x, t.accentPrimary.y, t.accentPrimary.z, 0.56f);
    c[ImGuiCol_Tab]                  = t.surfaceSubtle;
    c[ImGuiCol_TabHovered]           = ImVec4(t.accentPrimary.x, t.accentPrimary.y, t.accentPrimary.z, 0.48f);
    c[ImGuiCol_TabActive]            = ImVec4(t.accentPrimary.x, t.accentPrimary.y, t.accentPrimary.z, 0.72f);
    c[ImGuiCol_Separator]            = t.borderHairline;
    c[ImGuiCol_ScrollbarBg]          = ImVec4(t.bgVoidTop.x, t.bgVoidTop.y, t.bgVoidTop.z, 0.35f);
    c[ImGuiCol_ScrollbarGrab]        = ImVec4(t.borderStrong.x, t.borderStrong.y, t.borderStrong.z, 0.32f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(t.accentPrimary.x, t.accentPrimary.y, t.accentPrimary.z, 0.65f);
    c[ImGuiCol_NavHighlight]         = t.accentSecondary;
}

inline void SetActiveSaasTheme(int idx) {
    ActiveSaasThemeIndex() = std::clamp(idx, 0, kSaasThemeCount - 1);
    ApplyActiveSaasImGuiStyle();
}

} // namespace vicebox
