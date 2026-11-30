#pragma once

#include "imgui.h"
#include "saas_theme.h"
#include "ui_draw.h"
#include "sound_engine.h"
#include "real_gta6_config.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>

namespace vicebox {

// ============================================================================
// SAAS THEME STUDIO STRIP (5 LIVE-SWITCHABLE PRO THEMES — ZERO RESTART!)
// ============================================================================
inline void RenderThemeStudioStrip(ImDrawList* dl, ImVec2 origin, float width,
                                   RealGta6OverlayConfig& overlayCfg, SoundEngine& sfx,
                                   const std::function<void(const std::string&, ImVec4)>& onToast,
                                   ImFont* boldFont, ImFont* monoFont, float alpha) {
    const SaasTheme& curTh = GetActiveTheme();
    const int activeIdx = GetActiveSaasThemeIndex();
    const float gap = 10.0f;
    const float cardW = (width - gap * (kSaasThemeCount - 1)) / static_cast<float>(kSaasThemeCount);
    const float cardH = 112.0f;

    for (int i = 0; i < kSaasThemeCount; ++i) {
        const SaasTheme& t = GetSaasThemeByIndex(i);
        const bool selected = (i == activeIdx);
        ImVec2 c0(origin.x + i * (cardW + gap), origin.y);
        ImVec2 c1(c0.x + cardW, c0.y + cardH);

        ImGui::SetCursorScreenPos(c0);
        char tid[32];
        std::snprintf(tid, sizeof(tid), "##theme_card_%d", i);
        bool clicked = ImGui::InvisibleButton(tid, ImVec2(cardW, cardH));
        bool hov = ImGui::IsItemHovered();

        // Card container
        dl->AddRectFilled(c0, c1, ColAlpha(t.surfaceBase, alpha), 12.0f);
        if (selected) {
            dl->AddRect(ImVec2(c0.x - 1.0f, c0.y - 1.0f), ImVec2(c1.x + 1.0f, c1.y + 1.0f),
                        ColAlpha(t.accentPrimary, 0.95f * alpha), 12.5f, 0, 2.0f);
        } else {
            dl->AddRect(c0, c1, ColAlpha(hov ? t.accentPrimary : curTh.borderHairline, (hov ? 0.65f : 1.0f) * alpha),
                        12.0f, 0, 1.0f);
        }

        // Miniature SaaS UI preview inside card (sidebar + top bar + content card + gradient)
        ImVec2 pv0(c0.x + 9.0f, c0.y + 9.0f);
        ImVec2 pv1(c1.x - 9.0f, c0.y + 58.0f);
        dl->AddRectFilledMultiColor(pv0, pv1,
            ColAlpha(t.bgVoidTop, alpha), ColAlpha(t.bgVoidTop, alpha),
            ColAlpha(t.bgVoidBot, alpha), ColAlpha(t.bgVoidBot, alpha));
        dl->AddRect(pv0, pv1, ColAlpha(t.borderHairline, alpha), 7.0f);

        // Mini sidebar
        float miniSideW = std::max(18.0f, (pv1.x - pv0.x) * 0.24f);
        dl->AddRectFilled(ImVec2(pv0.x + 1.0f, pv0.y + 1.0f),
                          ImVec2(pv0.x + miniSideW, pv1.y - 1.0f),
                          ColAlpha(t.sidebarBg, alpha), 6.0f, ImDrawFlags_RoundCornersLeft);
        // Mini active nav pill in sidebar
        dl->AddRectFilled(ImVec2(pv0.x + 4.0f, pv0.y + 11.0f),
                          ImVec2(pv0.x + miniSideW - 4.0f, pv0.y + 16.0f),
                          ColAlpha(t.accentPrimary, 0.92f * alpha), 2.5f);
        dl->AddRectFilled(ImVec2(pv0.x + 4.0f, pv0.y + 20.0f),
                          ImVec2(pv0.x + miniSideW - 7.0f, pv0.y + 23.0f),
                          ColAlpha(t.textMuted, 0.55f * alpha), 1.5f);
        dl->AddRectFilled(ImVec2(pv0.x + 4.0f, pv0.y + 27.0f),
                          ImVec2(pv0.x + miniSideW - 6.0f, pv0.y + 30.0f),
                          ColAlpha(t.textMuted, 0.40f * alpha), 1.5f);

        // Mini content hero + KPI blocks
        float mcX = pv0.x + miniSideW + 5.0f;
        float mcW = pv1.x - mcX - 5.0f;
        dl->AddRectFilledMultiColor(
            ImVec2(mcX, pv0.y + 6.0f), ImVec2(mcX + mcW, pv0.y + 19.0f),
            ColAlpha(ImVec4(t.accentPrimary.x, t.accentPrimary.y, t.accentPrimary.z, 0.42f), alpha),
            ColAlpha(ImVec4(t.accentSecondary.x, t.accentSecondary.y, t.accentSecondary.z, 0.34f), alpha),
            ColAlpha(ImVec4(t.accentSecondary.x, t.accentSecondary.y, t.accentSecondary.z, 0.14f), alpha),
            ColAlpha(ImVec4(t.accentPrimary.x, t.accentPrimary.y, t.accentPrimary.z, 0.14f), alpha));
        float halfMc = (mcW - 4.0f) * 0.5f;
        dl->AddRectFilled(ImVec2(mcX, pv0.y + 24.0f), ImVec2(mcX + halfMc, pv1.y - 6.0f),
                          ColAlpha(t.surfaceRaised, alpha), 3.0f);
        dl->AddRectFilled(ImVec2(mcX + halfMc + 4.0f, pv0.y + 24.0f), ImVec2(mcX + mcW, pv1.y - 6.0f),
                          ColAlpha(t.surfaceRaised, alpha), 3.0f);
        // Tiny accent dot inside preview
        dl->AddCircleFilled(ImVec2(mcX + 5.0f, pv0.y + 29.0f), 2.0f, ColAlpha(t.accentSecondary, alpha), 8);
        dl->AddCircleFilled(ImVec2(mcX + halfMc + 9.0f, pv0.y + 29.0f), 2.0f, ColAlpha(t.accentTertiary, alpha), 8);

        // Theme title + active check dot
        if (boldFont) {
            dl->AddText(boldFont, 13.5f, ImVec2(c0.x + 11.0f, c0.y + 65.0f), ColAlpha(t.textPrimary, alpha), t.name);
        } else {
            dl->AddText(ImVec2(c0.x + 11.0f, c0.y + 65.0f), ColAlpha(t.textPrimary, alpha), t.name);
        }

        // Swatch dots + badge row
        float dotY = c0.y + 92.0f;
        dl->AddCircleFilled(ImVec2(c0.x + 16.0f, dotY), 4.5f, ColAlpha(t.accentPrimary, alpha), 12);
        dl->AddCircleFilled(ImVec2(c0.x + 28.0f, dotY), 4.5f, ColAlpha(t.accentSecondary, alpha), 12);
        dl->AddCircleFilled(ImVec2(c0.x + 40.0f, dotY), 4.5f, ColAlpha(t.accentTertiary, alpha), 12);

        const char* statusTag = selected ? "ACTIVE" : t.badge;
        ImVec4 tagCol = selected ? t.success : t.textMuted;
        ImVec2 stSz = monoFont ? monoFont->CalcTextSizeA(10.5f, 999.0f, 0.0f, statusTag) : ImGui::CalcTextSize(statusTag);
        if (monoFont) {
            dl->AddText(monoFont, 10.5f, ImVec2(c1.x - stSz.x - 10.0f, dotY - 5.5f), ColAlpha(tagCol, alpha), statusTag);
        } else {
            dl->AddText(ImVec2(c1.x - stSz.x - 10.0f, dotY - 6.0f), ColAlpha(tagCol, alpha), statusTag);
        }

        if (hov) {
            ImGui::SetTooltip("%s — %s", t.name, t.tagline);
        }
        if (clicked && !selected) {
            SetActiveSaasTheme(i);
            overlayCfg.uiTheme = i;
            overlayCfg.Save();
            sfx.Play(SfxId::TabSwitch, 0.78f);
            if (onToast) {
                onToast(std::string("Theme switched to ") + t.name + " (" + t.tagline + ")", t.accentPrimary);
            }
        }
    }
}

// ============================================================================
// BRAND-NEW SAAS UPDATES & CHANGELOG TAB (LINEAR / VERCEL STYLE TIMELINE)
// ============================================================================
struct UpdateItemEntry {
    const char* category;   // "UI & Themes", "Mouse & Input", "Engine & GPU", "Fixes"
    const char* tagText;    // "NEW", "IMPROVED", "ENGINE", "FIX"
    const char* title;
    const char* detail;
    int catId;              // 1=UI & Themes, 2=Mouse & Input, 3=Engine & GPU, 4=Fixes
};

struct ReleaseRecord {
    const char* version;
    const char* codename;
    const char* dateStr;
    const char* badge;      // "LATEST", "MAJOR", "FEATURE", "CORE"
    const char* summary;
    const UpdateItemEntry* items;
    int itemCount;
};

inline void RenderUpdatesTab(float areaX, float areaY, float areaW, float areaH,
                             int& filterIdx, SoundEngine& sfx,
                             const std::function<void(int)>& onNavigateTab,
                             ImFont* titleFont, ImFont* subtitleFont, ImFont* boldFont, ImFont* monoFont,
                             float alpha) {
    static const UpdateItemEntry kV60Items[] = {
        { "Fixes", "FIX", "Real GTA 6 Strictly Locked INSIDE Aetherix (Zero Separate Window)",
          "Added microsecond Win32 SetWinEventHook interception, Taskbar/Alt-Tab eviction (SW_HIDE -> WS_EX_TOOLWINDOW + SWP_FRAMECHANGED), click-through stealth WGC cloaking, AttachThreadInput focus lock, sibling suppression, and automatic Direct Win32 SetParent fallback.", 4 },
        { "UI & Themes", "NEW", "Full Rebrand to Aetherix v6.0",
          "Rebranded across the SaaS workspace, prism-orbital 'A' monogram, PE metadata, built-in web shells, and Documents\\Aetherix Recordings — while seamlessly auto-preserving existing DPAPI PS5 vaults & chiaki-ng installs.", 1 },
        { "Engine & GPU", "NEW", "Customizable Rockstar GTA 6 / RAGE 9 Developer Overlay Studio [F10 / U]",
          "Modeled on authentic Americas_1 / BankRelease / RAG developer builds: 8 modular widgets (Build Watermark + Blocked Popups, Frametime Graph, AI DEBUG Inspector, World Event Rule Evaluator, Leonida Coords & Wanted Debug, RAGE 9 Pools, RAG Bank Input, and preserved default-ON Jet-Black RAGE 9 Console), 5 presets, dock corners, channel filters, accent themes, scale, and live Dashboard Preview.", 3 }
    };

    static const UpdateItemEntry kV50Items[] = {
        { "UI & Themes", "NEW", "Full SaaS Workspace Architecture",
          "Rebuilt the entire interface with a persistent 236px SaaS navigation rail, breadcrumb utility header, split-screen login portal, and Overview command dashboard.", 1 },
        { "UI & Themes", "NEW", "Theme Studio — 5 Live-Switchable Pro SaaS Themes",
          "Switch instantly between Nebula Obsidian (signature default), Vercel Carbon, Vice Horizon, Emerald Matrix, and Solar Eclipse from Settings or the sidebar footer. Auto-persisted across launches.", 1 },
        { "UI & Themes", "NEW", "Dedicated Updates & Changelog Hub",
          "Track every Aetherix build, engine milestone, and release note inside this filterable product changelog timeline.", 1 },
        { "UI & Themes", "IMPROVED", "Upgraded System Logs with Search & Category Filters",
          "Filter hypervisor diagnostics by subsystem (AUTH, REALGTA6, KBM, HTTP, DEV) or live keyword search with 1-click Copy & Clear.", 1 },
        { "Engine & GPU", "ENGINE", "100% Backend Parity Guarantee",
          "Every proven engine system — 500 Hz mouse translator, ViGEmBus DS4, D3D11 WGC compositor, 30->60 Frame Gen, ReShade FX, MP4 recorder, and PS5 DPAPI vault — runs natively.", 3 }
    };

    static const UpdateItemEntry kV40Items[] = {
        { "Mouse & Input", "NEW", "500 Hz Sub-Millisecond Minecraft-Smooth Mouse Translator",
          "Replaced coarse polling with a QPC 500 Hz sliding-window raw mouse accumulator for effortless 360-degree camera turning with zero choppiness.", 2 },
        { "Mouse & Input", "NEW", "Live In-Game Sensitivity Hotkeys ([ / ]) & Instant [Esc] Unlock",
          "Tune mouse sensitivity +/-15% live during gameplay with [ and ] or fine-tune Master Sensitivity, Response Curve, and Deadzone in the [U] Control Center.", 2 },
        { "Mouse & Input", "IMPROVED", "1-Click Signed ViGEmBus v1.22.0 Installer",
          "Installs the official virtual DualShock 4 driver in ~4 seconds with zero reboot so chiaki-ng receives true 16-bit analog right-stick turning.", 2 },
        { "UI & Themes", "NEW", "Animated Deep-Space Starfield & Celestial Backdrop",
          "Multi-depth parallax starfield, drifting nebula clouds, cursor constellations, and subtle shooting stars that adapt live to your selected theme.", 1 }
    };

    static const UpdateItemEntry kV35Items[] = {
        { "Engine & GPU", "NEW", "In-Window Jet-Black RAGE 9 Dev Log Console [F10]",
          "Press F10 anytime to toggle the authentic jet-black RAGE 9 scrolling debug console with live GPU/CPU/VRAM/frametime telemetry strictly inside Aetherix.", 3 },
        { "Fixes", "FIX", "Zero-Flicker WGC Capture & Window Layering",
          "Pinned chiaki-ng cleanly in compositor capture mode with zero taskbar clutter and reliable automatic window re-binding.", 4 }
    };

    static const UpdateItemEntry kV34Items[] = {
        { "Engine & GPU", "NEW", "D3D11 HLSL Optical-Flow 30->60 FPS Frame Generation",
          "Custom SM5.0 HLSL motion-compensated frame synthesizer tuned for GTX 1050 and modern GPUs, doubling 30 FPS streams to fluid 60 FPS.", 3 },
        { "Engine & GPU", "NEW", "GPU ReShade FX Suite & 60 FPS H.264/AAC MP4 Recorder [F9]",
          "Real-time Vice Sunset, Neon Noir, Sharp HDR, and Crisp Clarity shaders plus hardware Media Foundation MP4 recording with DualSense mic mixing.", 3 },
        { "Mouse & Input", "NEW", "Interactive [U] Real GTA 6 Control Center & 22-Action Mapper",
          "Rebind any keyboard key or mouse button live to any DualSense button or trigger, with collision-free defaults (Pause/Options on P).", 2 }
    };

    static const UpdateItemEntry kV30Items[] = {
        { "Engine & GPU", "NEW", "Direct In-Window Real PS5 Remote Play + Windows DPAPI Vault",
          "SHA-256 verified official chiaki-ng v1.10.1 engine, 5-step LAN discovery & 8-digit PIN pairing wizard, and encrypted local credential vault.", 3 },
        { "Engine & GPU", "NEW", "PS5, Xbox DashX360 & ViceOS Neo Embedded Hypervisor + fitanyexe",
          "Static Edge WebView2 COOP/COEP viewport host plus fitanyexe native Windows .exe embedder inside a single standalone x64 executable.", 3 }
    };

    static const ReleaseRecord kReleases[] = {
        { "v6.0.0", "Aetherix Rebrand, In-Window Lock & Rockstar Dev Studio", "Nov 2026", "LATEST",
          "Full rebrand to Aetherix, bulletproof in-window Real GTA 6 containment (zero separate window ever!), and a fully customizable 8-module Rockstar GTA 6 / RAGE 9 Developer Overlay Studio preserving default-ON jet-black console logging.",
          kV60Items, 3 },
        { "v5.0.0", "SaaS Edition & Theme Studio", "Nov 2026", "MAJOR",
          "Complete SaaS-product UI overhaul with a persistent sidebar workspace, Overview dashboard, 5 live-switchable pro themes, and this dedicated Updates center.",
          kV50Items, 5 },
        { "v4.0.0", "Cosmic Edition & Minecraft Mouse", "Nov 2026", "MAJOR",
          "True 500 Hz Minecraft-smooth 360-degree analog mouse look, live sensitivity hotkeys, 1-click ViGEmBus driver setup, and animated cosmic starfield backdrop.",
          kV40Items, 4 },
        { "v3.5.0", "RAGE 9 Black Dev Console", "Nov 2026", "FEATURE",
          "Authentic jet-black RAGE 9 scrolling developer console with live hardware telemetry and zero-flicker WGC compositor capture.",
          kV35Items, 2 },
        { "v3.4.0", "D3D11 Frame Gen, ReShade & Recorder", "Nov 2026", "MAJOR",
          "Full GPU post-processing pipeline with HLSL 30->60 FPS Frame Generation, ReShade shaders, 60 FPS hardware MP4 recording, and [U] Control Center.",
          kV34Items, 3 },
        { "v3.0.0", "Real PS5 Remote Play & Unified Host", "Nov 2026", "CORE",
          "Direct in-window PS5 Remote Play powered by SHA-256 verified chiaki-ng, DPAPI encrypted vault, multi-console WebView2 host, and fitanyexe.",
          kV30Items, 2 }
    };

    const SaasTheme& th = GetActiveTheme();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float padX = 28.0f;
    const float x = areaX + padX;
    const float w = std::max(540.0f, areaW - padX * 2.0f);
    const float topY = areaY + 18.0f + (1.0f - alpha) * 10.0f;

    // Header row
    ImGui::PushFont(titleFont);
    dl->AddText(ImVec2(x, topY), ColAlpha(th.textPrimary, alpha), "Product Updates");
    ImGui::PopFont();
    dl->AddText(nullptr, 14.0f, ImVec2(x, topY + 33.0f), ColAlpha(th.textSecondary, alpha),
                "Verified release history, engine milestones, and UI enhancements for Aetherix.");

    // Top-right current build badge
    DrawStatusPill(dl, ImVec2(x + w - 216.0f, topY + 6.0f), "v6.0.0 AETHERIX · UP TO DATE", th.success, alpha, true);

    // Hero Build Status Card
    const float bannerY = topY + 62.0f;
    const float bannerH = 74.0f;
    ImVec2 b0(x, bannerY), b1(x + w, bannerY + bannerH);
    DrawGlassCard(dl, b0, b1, 12.0f, th.accentPrimary, 0.25f, alpha, false);

    ImGui::PushFont(boldFont);
    dl->AddText(ImVec2(b0.x + 18.0f, b0.y + 14.0f), ColAlpha(th.textPrimary, alpha),
                "Aetherix v6.0.0 — In-Window Lock & Rockstar Dev Overlay Studio");
    ImGui::PopFont();
    ImGui::PushFont(monoFont);
    char metaLine[192];
    std::snprintf(metaLine, sizeof(metaLine),
                  "BUILD: x64 Static /MT  |  D3D11 SM5.0  |  ACTIVE THEME: %s  |  CONTAINMENT: STEALTH WGC + CHILD",
                  th.name);
    dl->AddText(ImVec2(b0.x + 18.0f, b0.y + 41.0f), ColAlpha(th.accentSecondary, 0.94f * alpha), metaLine);
    ImGui::PopFont();

    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    // Quick action button on banner -> Open Theme Studio
    ImGui::SetCursorPos(ImVec2(b1.x - 166.0f, b0.y + 19.0f));
    if (ImGui::Button("Open Theme Studio", ImVec2(148.0f, 36.0f))) {
        sfx.Play(SfxId::TabSwitch, 0.78f);
        if (onNavigateTab) onNavigateTab(4);
    }

    // Category Filter Chips Row
    const float filterY = bannerY + bannerH + 14.0f;
    static const char* kFilters[5] = { "All Updates", "UI & Themes", "Mouse & Input", "Engine & GPU", "Fixes" };
    float fx = x;
    ImGui::PushFont(boldFont);
    for (int i = 0; i < 5; ++i) {
        ImVec2 ts = ImGui::CalcTextSize(kFilters[i]);
        float cw = ts.x + 24.0f;
        ImVec2 cp(fx, filterY);
        ImGui::SetCursorPos(cp);
        char fid[24];
        std::snprintf(fid, sizeof(fid), "##upd_flt_%d", i);
        if (ImGui::InvisibleButton(fid, ImVec2(cw, 30.0f))) {
            filterIdx = i;
            sfx.Play(SfxId::Click, 0.65f);
        }
        bool sel = (filterIdx == i);
        bool hov = ImGui::IsItemHovered();
        dl->AddRectFilled(cp, ImVec2(cp.x + cw, cp.y + 30.0f),
                          ColAlpha(sel ? ImVec4(th.accentPrimary.x, th.accentPrimary.y, th.accentPrimary.z, 0.24f)
                                       : (hov ? th.surfaceRaised : th.surfaceBase), alpha), 8.0f);
        dl->AddRect(cp, ImVec2(cp.x + cw, cp.y + 30.0f),
                    ColAlpha(sel ? th.accentPrimary : th.borderHairline, (sel ? 0.85f : 1.0f) * alpha), 8.0f);
        dl->AddText(ImVec2(cp.x + 12.0f, cp.y + (30.0f - ts.y) * 0.5f),
                    ColAlpha(sel ? th.textPrimary : th.textSecondary, alpha), kFilters[i]);
        fx += cw + 8.0f;
    }
    ImGui::PopFont();

    // Scrollable Timeline Feed
    const float feedY = filterY + 42.0f;
    const float feedH = std::max(260.0f, (areaY + areaH) - feedY - 14.0f);
    ImGui::SetCursorPos(ImVec2(x, feedY));
    ImGui::BeginChild("##updates_timeline", ImVec2(w, feedH), false);

    ImDrawList* cdl = ImGui::GetWindowDrawList();
    const float availW = std::max(480.0f, ImGui::GetContentRegionAvail().x - 10.0f);

    for (const auto& rel : kReleases) {
        // Count matching items for active filter
        int matchCount = 0;
        for (int i = 0; i < rel.itemCount; ++i) {
            if (filterIdx == 0 || rel.items[i].catId == filterIdx) ++matchCount;
        }
        if (matchCount == 0) continue;

        const bool isLatest = (std::strcmp(rel.badge, "LATEST") == 0);
        ImVec4 verCol = isLatest ? th.accentPrimary
                      : (std::strcmp(rel.badge, "MAJOR") == 0 ? th.accentSecondary : th.accentTertiary);

        // Compute deterministic card height so timeline spine and borders align pixel-perfectly
        const float itemH = 54.0f;
        const float headerH = 74.0f;
        const float cardH = headerH + matchCount * itemH + 16.0f;

        ImVec2 rowStart = ImGui::GetCursorScreenPos();
        const float spineX = rowStart.x + 12.0f;
        const float cardX  = rowStart.x + 34.0f;
        const float cardW  = availW - 36.0f;

        // Vertical timeline rail + glowing version node
        cdl->AddLine(ImVec2(spineX, rowStart.y + 20.0f), ImVec2(spineX, rowStart.y + cardH + 14.0f),
                     ColAlpha(th.borderStrong, 0.70f * alpha), 1.5f);
        cdl->AddCircleFilled(ImVec2(spineX, rowStart.y + 22.0f), 8.5f,
                             ColAlpha(ImVec4(verCol.x, verCol.y, verCol.z, 0.22f), alpha), 16);
        cdl->AddCircleFilled(ImVec2(spineX, rowStart.y + 22.0f), 4.2f, ColAlpha(verCol, alpha), 12);

        // Release Card
        ImVec2 c0(cardX, rowStart.y);
        ImVec2 c1(cardX + cardW, rowStart.y + cardH);
        DrawGlassCard(cdl, c0, c1, 12.0f, verCol, isLatest ? 0.30f : 0.08f, alpha, false);

        // Card header: version tag + codename + badge + date
        float tx = c0.x + 18.0f;
        float ty = c0.y + 14.0f;
        float vw = DrawSaasTag(cdl, ImVec2(tx, ty + 2.0f), rel.version, verCol, alpha, monoFont);
        float bw = DrawSaasTag(cdl, ImVec2(tx + vw + 8.0f, ty + 2.0f), rel.badge,
                               isLatest ? th.success : th.textMuted, alpha, monoFont);

        if (subtitleFont) {
            cdl->AddText(subtitleFont, 18.0f, ImVec2(tx + vw + bw + 18.0f, ty),
                         ColAlpha(th.textPrimary, alpha), rel.codename);
        } else {
            cdl->AddText(ImVec2(tx + vw + bw + 18.0f, ty + 2.0f), ColAlpha(th.textPrimary, alpha), rel.codename);
        }

        ImVec2 dtSz = monoFont ? monoFont->CalcTextSizeA(12.0f, 999.0f, 0.0f, rel.dateStr) : ImGui::CalcTextSize(rel.dateStr);
        if (monoFont) {
            cdl->AddText(monoFont, 12.0f, ImVec2(c1.x - dtSz.x - 18.0f, ty + 4.0f),
                         ColAlpha(th.textMuted, alpha), rel.dateStr);
        }

        cdl->AddText(nullptr, 13.0f, ImVec2(tx, ty + 30.0f), ColAlpha(th.textSecondary, 0.94f * alpha),
                     rel.summary, nullptr, cardW - 36.0f);

        cdl->AddLine(ImVec2(c0.x + 18.0f, c0.y + headerH - 4.0f),
                     ImVec2(c1.x - 18.0f, c0.y + headerH - 4.0f),
                     ColAlpha(th.borderHairline, alpha), 1.0f);

        // Structured items
        float iy = c0.y + headerH + 4.0f;
        for (int i = 0; i < rel.itemCount; ++i) {
            const auto& it = rel.items[i];
            if (filterIdx != 0 && it.catId != filterIdx) continue;

            ImVec4 tagCol = (it.catId == 1) ? th.accentPrimary
                          : (it.catId == 2) ? th.accentSecondary
                          : (it.catId == 3) ? th.success : th.warning;
            float tw = DrawSaasTag(cdl, ImVec2(tx, iy + 2.0f), it.tagText, tagCol, alpha, monoFont);
            if (boldFont) {
                cdl->AddText(boldFont, 14.5f, ImVec2(tx + tw + 10.0f, iy + 2.0f),
                             ColAlpha(th.textPrimary, alpha), it.title);
            } else {
                cdl->AddText(ImVec2(tx + tw + 10.0f, iy + 2.0f), ColAlpha(th.textPrimary, alpha), it.title);
            }
            cdl->AddText(nullptr, 12.8f, ImVec2(tx + tw + 10.0f, iy + 22.0f),
                         ColAlpha(th.textSecondary, 0.88f * alpha), it.detail, nullptr, cardW - tw - 48.0f);
            iy += itemH;
        }

        ImGui::Dummy(ImVec2(availW, cardH + 14.0f));
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
}

} // namespace vicebox
