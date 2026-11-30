#pragma once

#ifdef _WIN32

#include "imgui.h"
#include "real_gta6_config.h"
#include "gpu_stream_compositor.h"
#include "kbm_controller.h"
#include "media_recorder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace vicebox {

struct OverlayTelemetryInput {
    float  gpuPct        = 0.0f;
    float  vramUsedMb    = 0.0f;
    float  cpuPct        = 0.0f;
    float  ramUsedGb     = 0.0f;
    float  ramTotalGb    = 16.0f;
    double pingMs        = 0.0;
    double streamMbps    = 0.0;
    std::string gpuName;
    std::string resLabel;
    std::string codecLabel;
    bool   sessionLive   = false;
    bool   isDevAccount  = false;
    float  timeSec       = 0.0f;
};

class RealGta6OverlayUi {
public:
    bool IsOpen() const { return open_; }

    void SetOpen(bool open) {
        if (open_ == open) return;
        open_ = open;
        if (!open_) {
            rebindingAction_ = -1;
        }
    }

    void ToggleOpen() { SetOpen(!open_); }

    bool IsRebinding() const { return rebindingAction_ >= 0; }

    void PushFrametimeSample(float ms) {
        ftHistory_[ftHead_] = std::clamp(ms, 2.0f, 120.0f);
        ftHead_ = (ftHead_ + 1) % kFtSamples;
    }

    /**
     * Renders the In-Window RAGE 9 / GTA VI Dev Telemetry HUD strictly INSIDE
     * ViceBox X's viewport rect (NEVER fullscreen outside ViceBox X!).
     */
    void RenderInWindowDevOverlay(const RealGta6OverlayConfig& cfg,
                                  const CompositorTelemetry& comp,
                                  const VirtualPadState& pad,
                                  const RecorderStatus& rec,
                                  const OverlayTelemetryInput& hw,
                                  float vpX, float vpY, float vpW, float vpH,
                                  ImFont* boldFont, ImFont* monoFont) {
        if (!cfg.inWindowDevOverlay || vpW < 240.0f || vpH < 180.0f) return;

        ImDrawList* dl = ImGui::GetForegroundDrawList();
        const ImVec2 clipMin(vpX, vpY);
        const ImVec2 clipMax(vpX + vpW, vpY + vpH);
        dl->PushClipRect(clipMin, clipMax, true);

        const float op = std::clamp(cfg.devOverlayOpacity, 0.35f, 1.0f);
        auto col = [&](float r, float g, float b, float a) {
            return ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, a * op));
        };

        // Effective displayed FPS (respects Fake FPS Limiter & 30->60 Frame Gen cleanly!)
        double shownFps = comp.outputFps > 1.0 ? comp.outputFps : (cfg.fakeFpsEnabled ? cfg.fakeFpsTarget : 60.0);
        if (cfg.fakeFpsEnabled) {
            shownFps = std::min(shownFps, static_cast<double>(cfg.fakeFpsTarget));
        }
        double shownMs = (shownFps > 0.5) ? (1000.0 / shownFps) : 16.67;

        const ImU32 cBg      = col(0.035f, 0.045f, 0.082f, 0.90f);
        const ImU32 cBorder  = cfg.pcPortShowcaseMode
            ? col(1.00f, 0.24f, 0.62f, 0.72f)  // Vice Neon Pink for PC Port Showcase
            : col(0.00f, 0.85f, 1.00f, 0.72f); // Cyber Cyan
        const ImU32 cCyan    = col(0.18f, 0.92f, 1.00f, 1.00f);
        const ImU32 cPink    = col(1.00f, 0.26f, 0.68f, 1.00f);
        const ImU32 cGreen   = col(0.18f, 0.95f, 0.56f, 1.00f);
        const ImU32 cGold    = col(1.00f, 0.80f, 0.22f, 1.00f);
        const ImU32 cTextHi  = col(0.96f, 0.98f, 1.00f, 1.00f);
        const ImU32 cTextMid = col(0.72f, 0.80f, 0.92f, 0.95f);

        const float padX = vpX + 14.0f;
        const float padY = vpY + 12.0f;

        if (cfg.devOverlayStyle == 2) {
            // STYLE 2: Corner Minimal Telemetry Pill
            const float boxW = 310.0f;
            const float boxH = 56.0f;
            dl->AddRectFilled(ImVec2(padX, padY), ImVec2(padX + boxW, padY + boxH), cBg, 8.0f);
            dl->AddRect(ImVec2(padX, padY), ImVec2(padX + boxW, padY + boxH), cBorder, 8.0f, 0, 1.2f);
            char line1[128]{};
            std::snprintf(line1, sizeof(line1), "%.1f FPS (%.1f ms)  |  GPU %.0f%%  CPU %.0f%%",
                          shownFps, shownMs, hw.gpuPct, hw.cpuPct);
            dl->AddText(monoFont, 13.5f, ImVec2(padX + 10.0f, padY + 8.0f), cGreen, line1);

            char line2[128]{};
            std::snprintf(line2, sizeof(line2), "%s%s%s%s",
                          cfg.pcPortShowcaseMode ? "GTA VI PC PORT (RAGE 9)" : "REAL GTA 6",
                          cfg.frameGenEnabled ? "  |  FG 30->60" : "",
                          cfg.reshadeEnabled  ? "  |  RESHADE" : "",
                          cfg.fakeFpsEnabled  ? "  |  FPS CAP" : "");
            dl->AddText(monoFont, 11.5f, ImVec2(padX + 10.0f, padY + 30.0f), cCyan, line2);
            dl->PopClipRect();
            return;
        }

        if (cfg.devOverlayStyle == 1) {
            // STYLE 1: Compact Single-Line Top Telemetry Ribbon
            const float ribW = std::min(vpW - 28.0f, 920.0f);
            const float ribH = 32.0f;
            dl->AddRectFilled(ImVec2(padX, padY), ImVec2(padX + ribW, padY + ribH), cBg, 7.0f);
            dl->AddRect(ImVec2(padX, padY), ImVec2(padX + ribW, padY + ribH), cBorder, 7.0f, 0, 1.1f);
            char rib[256]{};
            if (cfg.pcPortShowcaseMode) {
                std::snprintf(rib, sizeof(rib),
                              "RAGE 9.2 DX12 PC PORT  |  %.1f FPS (%.1fms)  |  GPU %.0f%% %.0fMB  |  CPU %.0f%%  |  %s%s%s",
                              shownFps, shownMs, hw.gpuPct, hw.vramUsedMb, hw.cpuPct,
                              cfg.frameGenEnabled ? "FG:ON " : "FG:OFF ",
                              cfg.reshadeEnabled  ? "FX:ON " : "FX:OFF ",
                              cfg.kbmEnabled      ? "KBM:ON" : "PAD");
            } else {
                std::snprintf(rib, sizeof(rib),
                              "VICEBOX DEV HUD  |  %.1f FPS (SRC %.0f)  |  %.1fms  |  GPU %.0f%%  CPU %.0f%%  |  %.0fms %.1fMbps  |  %s%s",
                              shownFps, comp.sourceFps, shownMs, hw.gpuPct, hw.cpuPct, hw.pingMs, hw.streamMbps,
                              cfg.frameGenEnabled ? "FG:60 " : "",
                              cfg.reshadeEnabled  ? "RESHADE" : "");
            }
            dl->AddText(monoFont, 12.5f, ImVec2(padX + 10.0f, padY + 8.0f), cTextHi, rib);
            dl->PopClipRect();
            return;
        }

        // STYLE 0: Full In-Window RAGE 9 / GTA VI DevKit Telemetry HUD (strictly inside viewport!)
        const float topCardW = std::min(430.0f, vpW - 28.0f);
        const float topCardH = 148.0f;
        dl->AddRectFilled(ImVec2(padX, padY), ImVec2(padX + topCardW, padY + topCardH), cBg, 10.0f);
        dl->AddRect(ImVec2(padX, padY), ImVec2(padX + topCardW, padY + topCardH), cBorder, 10.0f, 0, 1.4f);

        // Top accent bar
        dl->AddRectFilled(ImVec2(padX + 1.0f, padY + 1.0f), ImVec2(padX + topCardW - 1.0f, padY + 24.0f),
                          col(0.10f, 0.14f, 0.28f, 0.95f), 9.0f, ImDrawFlags_RoundCornersTop);
        const char* hdrTxt = cfg.pcPortShowcaseMode
            ? "RAGE 9.2 PC-PORT  //  GRAND THEFT AUTO VI  //  DX12 NATIVE"
            : "VICEBOX X DEVKIT  //  RAGE 9 TELEMETRY  //  IN-WINDOW HUD";
        dl->AddText(boldFont, 12.0f, ImVec2(padX + 10.0f, padY + 5.0f), cfg.pcPortShowcaseMode ? cPink : cCyan, hdrTxt);

        // Big FPS + Frametime readout
        char fpsBuf[96]{};
        std::snprintf(fpsBuf, sizeof(fpsBuf), "%.1f FPS", shownFps);
        dl->AddText(boldFont, 22.0f, ImVec2(padX + 12.0f, padY + 30.0f),
                    shownFps >= 50.0 ? cGreen : (shownFps >= 28.0 ? cGold : cPink), fpsBuf);

        char ftBuf[128]{};
        if (cfg.frameGenEnabled && !cfg.fakeFpsEnabled) {
            std::snprintf(ftBuf, sizeof(ftBuf), "%.2f ms  |  SRC %.0f -> OUT %.0f FPS (FG %.2fms)",
                          shownMs, comp.sourceFps > 1.0 ? comp.sourceFps : 30.0, shownFps, comp.gpuPipelineMs);
        } else if (cfg.fakeFpsEnabled) {
            std::snprintf(ftBuf, sizeof(ftBuf), "%.2f ms  |  FAKE FPS LIMITER (%d FPS CAP)", shownMs, cfg.fakeFpsTarget);
        } else {
            std::snprintf(ftBuf, sizeof(ftBuf), "%.2f ms  |  %dx%d  |  GPU PIPE %.2fms",
                          shownMs, comp.sourceWidth, comp.sourceHeight, comp.gpuPipelineMs);
        }
        dl->AddText(monoFont, 11.5f, ImVec2(padX + 116.0f, padY + 36.0f), cTextMid, ftBuf);

        // Live 60Hz Frametime Oscilloscope Graph inside top card
        const float gx0 = padX + 12.0f;
        const float gy0 = padY + 60.0f;
        const float gw  = topCardW - 24.0f;
        const float gh  = 42.0f;
        dl->AddRectFilled(ImVec2(gx0, gy0), ImVec2(gx0 + gw, gy0 + gh), col(0.02f, 0.03f, 0.06f, 0.85f), 4.0f);
        // 16.6ms (60 FPS) & 33.3ms (30 FPS) reference lines
        float y60 = gy0 + gh - (16.67f / 50.0f) * gh;
        float y30 = gy0 + gh - (33.33f / 50.0f) * gh;
        dl->AddLine(ImVec2(gx0, y60), ImVec2(gx0 + gw, y60), col(0.18f, 0.95f, 0.56f, 0.28f), 1.0f);
        dl->AddLine(ImVec2(gx0, y30), ImVec2(gx0 + gw, y30), col(1.00f, 0.80f, 0.22f, 0.25f), 1.0f);

        for (int i = 1; i < kFtSamples; ++i) {
            int i0 = (ftHead_ + i - 1) % kFtSamples;
            int i1 = (ftHead_ + i) % kFtSamples;
            float x0 = gx0 + (static_cast<float>(i - 1) / static_cast<float>(kFtSamples - 1)) * gw;
            float x1 = gx0 + (static_cast<float>(i)     / static_cast<float>(kFtSamples - 1)) * gw;
            float v0 = std::clamp(ftHistory_[i0], 4.0f, 50.0f);
            float v1 = std::clamp(ftHistory_[i1], 4.0f, 50.0f);
            float py0 = gy0 + gh - (v0 / 50.0f) * gh;
            float py1 = gy0 + gh - (v1 / 50.0f) * gh;
            dl->AddLine(ImVec2(x0, py0), ImVec2(x1, py1), cCyan, 1.5f);
        }

        // Active Feature Badges row
        float bx = padX + 12.0f;
        const float by = padY + 112.0f;
        auto drawMiniBadge = [&](const char* lbl, ImU32 bgCol, ImU32 txtCol) {
            ImVec2 sz = ImGui::CalcTextSize(lbl);
            float bw = sz.x + 12.0f;
            if (bx + bw > padX + topCardW - 8.0f) return;
            dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + 22.0f), bgCol, 5.0f);
            dl->AddText(monoFont, 11.0f, ImVec2(bx + 6.0f, by + 4.0f), txtCol, lbl);
            bx += bw + 6.0f;
        };
        if (cfg.frameGenEnabled) drawMiniBadge("FG 30->60", col(0.06f, 0.45f, 0.28f, 0.92f), cGreen);
        if (cfg.reshadeEnabled)  drawMiniBadge("RESHADE FX", col(0.45f, 0.12f, 0.35f, 0.92f), cPink);
        if (cfg.kbmEnabled)      drawMiniBadge(pad.usingViGEm ? "KBM ANALOG" : "KBM->PAD", col(0.08f, 0.28f, 0.56f, 0.92f), cCyan);
        if (cfg.fakeFpsEnabled)  drawMiniBadge("FAKE FPS", col(0.48f, 0.34f, 0.05f, 0.92f), cGold);
        if (rec.recording)       drawMiniBadge("REC ON", col(0.68f, 0.08f, 0.14f, 0.95f), cTextHi);
        if (bx == padX + 12.0f)  drawMiniBadge("STOCK PIPELINE", col(0.14f, 0.18f, 0.28f, 0.90f), cTextMid);

        // Bottom-Left Hardware & RAGE 9 Memory Pools Card (only when viewport tall enough)
        if (vpH >= 360.0f) {
            const float memW = std::min(315.0f, vpW - 28.0f);
            const float memH = cfg.pcPortShowcaseMode ? 128.0f : 144.0f;
            const float mx = padX;
            const float my = vpY + vpH - memH - 14.0f;
            dl->AddRectFilled(ImVec2(mx, my), ImVec2(mx + memW, my + memH), cBg, 10.0f);
            dl->AddRect(ImVec2(mx, my), ImVec2(mx + memW, my + memH), cBorder, 10.0f, 0, 1.1f);

            float ly = my + 8.0f;
            char hw1[128]{};
            std::string gpuShort = hw.gpuName.empty() ? "NVIDIA GTX 1050" : hw.gpuName;
            if (gpuShort.size() > 22) gpuShort = gpuShort.substr(0, 20) + "..";
            std::snprintf(hw1, sizeof(hw1), "GPU: %s (%.0f%%) | %.0f MB", gpuShort.c_str(), hw.gpuPct, hw.vramUsedMb);
            dl->AddText(monoFont, 11.5f, ImVec2(mx + 10.0f, ly), cTextHi, hw1);
            ly += 17.0f;

            char hw2[128]{};
            std::snprintf(hw2, sizeof(hw2), "CPU: %.1f%%  |  RAM: %.1f / %.1f GB", hw.cpuPct, hw.ramUsedGb, hw.ramTotalGb);
            dl->AddText(monoFont, 11.5f, ImVec2(mx + 10.0f, ly), cTextMid, hw2);
            ly += 18.0f;

            // RAGE 9 DevKit Pool Bars (matching ViceBox X classic dev telemetry aesthetic!)
            struct Pool { const char* name; float pct; const char* val; };
            const Pool pools[4] = {
                { "TexturePool",  0.81f, "3,240 / 4,000 MB" },
                { "StreamingMem", 0.64f, "1,920 / 3,000 MB" },
                { "ShaderCache",  0.48f, "  482 / 1,000 MB" },
                { "GeoPipeline",  0.57f, "  855 / 1,500 MB" }
            };
            for (const auto& p : pools) {
                dl->AddText(monoFont, 10.5f, ImVec2(mx + 10.0f, ly), cTextMid, p.name);
                float barX = mx + 98.0f;
                float barW = 92.0f;
                dl->AddRectFilled(ImVec2(barX, ly + 3.0f), ImVec2(barX + barW, ly + 11.0f), col(0.12f, 0.16f, 0.26f, 0.9f), 3.0f);
                dl->AddRectFilled(ImVec2(barX, ly + 3.0f), ImVec2(barX + barW * p.pct, ly + 11.0f),
                                  p.pct > 0.75f ? cPink : cCyan, 3.0f);
                dl->AddText(monoFont, 10.0f, ImVec2(barX + barW + 6.0f, ly + 1.0f), cTextMid, p.val);
                ly += 17.0f;
            }

            if (!cfg.pcPortShowcaseMode) {
                char netLine[128]{};
                std::snprintf(netLine, sizeof(netLine), "PS5 LINK: %.1f ms  |  %.1f Mbps  |  %s",
                              hw.pingMs, hw.streamMbps, comp.usingWgc ? "WGC GPU" : "DWM");
                dl->AddText(monoFont, 10.5f, ImVec2(mx + 10.0f, ly + 3.0f), cCyan, netLine);
            }
        }

        dl->PopClipRect();
    }

    /**
     * Subtle in-viewport status pills (REC badge, Mouse Lock badge, & [U] Menu hint)
     * strictly clipped inside ViceBox X's viewport.
     */
    void RenderViewportQuickHints(const RealGta6OverlayConfig& cfg,
                                  const VirtualPadState& pad,
                                  const RecorderStatus& rec,
                                  float vpX, float vpY, float vpW, float vpH,
                                  float timeSec, ImFont* monoFont) {
        if (vpW < 240.0f || vpH < 160.0f) return;
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        dl->PushClipRect(ImVec2(vpX, vpY), ImVec2(vpX + vpW, vpY + vpH), true);

        // Top-right Live Recording Pill
        if (rec.recording) {
            int secs = static_cast<int>(rec.durationSec);
            char recTxt[160]{};
            std::snprintf(recTxt, sizeof(recTxt), "REC  %02d:%02d  |  %.0f FPS  |  %.1f MB%s",
                          secs / 60, secs % 60,
                          rec.encodedFps > 1.0 ? rec.encodedFps : static_cast<double>(cfg.recFps),
                          rec.fileSizeMb,
                          rec.dualSenseMicUsed ? "  |  DualSense Mic" : (cfg.recMicAudio ? "  |  Mic ON" : ""));
            ImVec2 sz = ImGui::CalcTextSize(recTxt);
            float pw = sz.x + 34.0f;
            float px = vpX + vpW - pw - 14.0f;
            float py = vpY + 12.0f;
            dl->AddRectFilled(ImVec2(px, py), ImVec2(px + pw, py + 28.0f),
                              ImGui::ColorConvertFloat4ToU32(ImVec4(0.45f, 0.04f, 0.09f, 0.90f)), 14.0f);
            dl->AddRect(ImVec2(px, py), ImVec2(px + pw, py + 28.0f),
                        ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 0.25f, 0.32f, 0.95f)), 14.0f, 0, 1.3f);
            float pulse = 0.45f + 0.55f * std::sin(timeSec * 5.0f);
            dl->AddCircleFilled(ImVec2(px + 14.0f, py + 14.0f), 5.0f,
                                ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 0.16f, 0.24f, pulse)));
            dl->AddText(monoFont, 12.0f, ImVec2(px + 25.0f, py + 7.0f),
                        ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 0.95f, 0.96f, 1.0f)), recTxt);
        }

        // Bottom-right non-intrusive shortcut pill (hidden when U menu is open)
        if (!open_) {
            std::string hint;
            if (pad.mouseLocked) {
                hint = "MOUSE LOCKED (KBM->PAD)  |  [U] Menu & Unlock  |  [Alt] Release Cursor  |  [F9] Rec";
            } else if (cfg.kbmEnabled) {
                hint = "Click Viewport to Lock Mouse  |  [U] GTA 6 Controls, FrameGen & ReShade  |  [F9] Rec  |  [F10] Dev HUD";
            } else {
                hint = "[U] Open GTA 6 Overlay (KBM, 60 FPS FrameGen, ReShade, DualSense Rec)  |  [F10] Dev HUD";
            }
            ImVec2 sz = ImGui::CalcTextSize(hint.c_str());
            float pw = sz.x + 22.0f;
            float px = vpX + vpW - pw - 14.0f;
            float py = vpY + vpH - 34.0f;
            dl->AddRectFilled(ImVec2(px, py), ImVec2(px + pw, py + 24.0f),
                              ImGui::ColorConvertFloat4ToU32(ImVec4(0.03f, 0.045f, 0.085f, 0.72f)), 12.0f);
            dl->AddRect(ImVec2(px, py), ImVec2(px + pw, py + 24.0f),
                        ImGui::ColorConvertFloat4ToU32(ImVec4(0.20f, 0.85f, 1.0f, 0.35f)), 12.0f);
            dl->AddText(monoFont, 11.5f, ImVec2(px + 11.0f, py + 5.0f),
                        ImGui::ColorConvertFloat4ToU32(ImVec4(0.84f, 0.92f, 1.0f, 0.92f)), hint.c_str());
        }

        dl->PopClipRect();
    }

    /**
     * Renders the interactive `U` Key Control Center INSIDE ViceBox X right over the live stream!
     * Returns true if any config setting was changed (caller auto-saves to real_gta6_overlay.ini).
     */
    bool RenderUKeyOverlayGui(RealGta6OverlayConfig& cfg,
                              const CompositorTelemetry& comp,
                              KbmControllerEngine& kbm,
                              ViceBoxMediaRecorder& recorder,
                              const std::function<void()>& onToggleRecord,
                              const std::function<void(const std::string&)>& onToast,
                              float vpX, float vpY, float vpW, float vpH,
                              ImFont* boldFont, ImFont* monoFont) {
        if (!open_) return false;
        bool changed = false;

        // Handle live "Press any Key or Mouse Button" rebinding capture!
        if (rebindingAction_ >= 0 && rebindingAction_ < kPadActionCount) {
            if (PollAnyPressedKeyOrMouse(capturedVk_)) {
                if (capturedVk_ == VK_ESCAPE) {
                    rebindingAction_ = -1; // Cancel rebinding cleanly on Esc
                } else {
                    cfg.bindings[rebindingAction_] = capturedVk_;
                    changed = true;
                    if (onToast) {
                        const auto& meta = GetPadActionMeta(static_cast<PadAction>(rebindingAction_));
                        onToast(std::string("Mapped ") + meta.psLabel + " -> " + VkToDisplayName(capturedVk_));
                    }
                    rebindingAction_ = -1;
                }
            }
        }

        // Subtle backdrop dim strictly inside the ViceBox X viewport so live ReShade/FG preview stays visible!
        ImDrawList* bgDl = ImGui::GetForegroundDrawList();
        bgDl->AddRectFilled(ImVec2(vpX, vpY), ImVec2(vpX + vpW, vpY + vpH),
                            ImGui::ColorConvertFloat4ToU32(ImVec4(0.015f, 0.02f, 0.045f, 0.42f)));

        const float modalW = std::clamp(vpW - 48.0f, 680.0f, 980.0f);
        const float modalH = std::clamp(vpH - 42.0f, 440.0f, 640.0f);
        const float mx = vpX + (vpW - modalW) * 0.5f;
        const float my = vpY + (vpH - modalH) * 0.5f;

        ImGui::SetNextWindowPos(ImVec2(mx, my), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(modalW, modalH), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.042f, 0.055f, 0.105f, 0.94f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.0f, 0.85f, 1.0f, 0.65f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.6f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 14.0f));

        ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
        if (ImGui::Begin("##ViceBoxUKeyOverlay", nullptr, flags)) {
            // Header row
            ImGui::PushFont(boldFont);
            ImGui::TextColored(ImVec4(0.18f, 0.92f, 1.0f, 1.0f),
                               cfg.pcPortShowcaseMode
                                   ? "GTA VI PC PORT  //  CONTROLS, 60 FPS FRAME GEN, RESHADE & RECORDER  [U]"
                                   : "VICEBOX X  //  REAL GTA 6 IN-WINDOW CONTROL CENTER  [U]");
            ImGui::PopFont();
            ImGui::SameLine(modalW - 148.0f);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.14f, 0.24f, 0.95f));
            if (ImGui::Button("Close [U]", ImVec2(116.0f, 26.0f))) {
                SetOpen(false);
            }
            ImGui::PopStyleColor();

            // Quick Master Toggles Strip right at the top (everything is a 1-click toggle!)
            ImGui::Separator();
            ImGui::Spacing();
            {
                auto quickToggle = [&](const char* id, const char* label, bool& val, ImVec4 onCol) {
                    ImGui::PushStyleColor(ImGuiCol_Button, val ? onCol : ImVec4(0.12f, 0.15f, 0.24f, 0.95f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, val ? ImVec4(onCol.x * 1.15f, onCol.y * 1.15f, onCol.z * 1.15f, 1.0f)
                                                                      : ImVec4(0.18f, 0.22f, 0.34f, 1.0f));
                    std::string full = std::string(label) + (val ? ": ON" : ": OFF") + "##qt_" + id;
                    if (ImGui::Button(full.c_str(), ImVec2(0.0f, 28.0f))) {
                        val = !val;
                        changed = true;
                    }
                    ImGui::PopStyleColor(2);
                };

                quickToggle("kbm", "KBM -> Pad", cfg.kbmEnabled, ImVec4(0.08f, 0.44f, 0.85f, 1.0f));
                ImGui::SameLine();
                quickToggle("fg", "30->60 FrameGen", cfg.frameGenEnabled, ImVec4(0.06f, 0.56f, 0.34f, 1.0f));
                ImGui::SameLine();
                quickToggle("rs", "ReShade FX", cfg.reshadeEnabled, ImVec4(0.76f, 0.16f, 0.52f, 1.0f));
                ImGui::SameLine();
                quickToggle("dev", "In-Window Dev HUD", cfg.inWindowDevOverlay, ImVec4(0.55f, 0.38f, 0.06f, 1.0f));
                ImGui::SameLine();
                quickToggle("fps", "Fake FPS", cfg.fakeFpsEnabled, ImVec4(0.45f, 0.24f, 0.72f, 1.0f));
                ImGui::SameLine();
                bool isRec = recorder.IsRecording();
                ImGui::PushStyleColor(ImGuiCol_Button, isRec ? ImVec4(0.84f, 0.10f, 0.18f, 1.0f) : ImVec4(0.20f, 0.14f, 0.22f, 0.95f));
                if (ImGui::Button(isRec ? "STOP REC [F9]" : "REC [F9]", ImVec2(0.0f, 28.0f))) {
                    if (onToggleRecord) onToggleRecord();
                }
                ImGui::PopStyleColor();
            }

            ImGui::Spacing();

            // 5 Clean Sub-Tabs
            if (ImGui::BeginTabBar("##UOverlayTabs")) {
                if (ImGui::BeginTabItem("  KBM + Mouse -> Controller  ")) {
                    changed |= RenderKbmTab(cfg, kbm, boldFont, monoFont);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("  30->60 Frame Gen & Fake FPS  ")) {
                    changed |= RenderFrameGenTab(cfg, comp, boldFont, monoFont);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("  ReShade FX  ")) {
                    changed |= RenderReshadeTab(cfg, boldFont, monoFont);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("  Dev HUD & PC Port  ")) {
                    changed |= RenderDevAndPortTab(cfg, boldFont, monoFont);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("  Recorder & DualSense Mic  ")) {
                    changed |= RenderRecorderTab(cfg, recorder, onToggleRecord, boldFont, monoFont);
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
        }
        ImGui::End();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);

        return changed;
    }

private:
    static bool PollAnyPressedKeyOrMouse(uint32_t& outVk) {
        // Ignore 'U' right on the opening frame if still held
        static const uint32_t kMouseVks[5] = { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2 };
        for (uint32_t mvk : kMouseVks) {
            if (GetAsyncKeyState(static_cast<int>(mvk)) & 0x0001) {
                outVk = mvk;
                return true;
            }
        }
        for (uint32_t vk = 8; vk <= 254; ++vk) {
            if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU) continue; // prefer specific L/R keys
            if (GetAsyncKeyState(static_cast<int>(vk)) & 0x0001) {
                outVk = vk;
                return true;
            }
        }
        return false;
    }

    // =========================================================================
    // TAB 1: SICK INTERACTIVE DUALSENSE <-> KEYBOARD/MOUSE MAPPING EDITOR!
    // =========================================================================
    bool RenderKbmTab(RealGta6OverlayConfig& cfg, KbmControllerEngine& kbm, ImFont* boldFont, ImFont* monoFont) {
        bool changed = false;
        const VirtualPadState pad = kbm.GetLiveState();

        ImGui::BeginChild("##kbm_scroll", ImVec2(0, 0), false);

        // Top enable + Mouse Lock + Backend status row
        if (ImGui::Checkbox("Enable Keyboard + Mouse -> DualSense Controller", &cfg.kbmEnabled)) changed = true;
        ImGui::SameLine(390.0f);
        if (ImGui::Checkbox("Auto-Lock & Hide Mouse When Clicking Game", &cfg.kbmAutoCaptureMouse)) changed = true;

        ImGui::PushFont(monoFont);
        ImGui::TextColored(pad.usingViGEm ? ImVec4(0.20f, 0.96f, 0.56f, 1.0f) : ImVec4(1.0f, 0.80f, 0.25f, 1.0f),
                           "Active Driver: %s", pad.backendStatus.c_str());
        ImGui::PopFont();

        // ViGEmBus 1-click installer / backend selector
        ImGui::SetNextItemWidth(260.0f);
        const char* backends[3] = {
            "Auto (ViGEmBus Analog if installed)",
            "Built-In Zero-Driver Bridge (Instant)",
            "ViGEmBus Virtual DualShock 4 (360° Analog)"
        };
        if (ImGui::Combo("Input Backend", &cfg.kbmBackend, backends, 3)) changed = true;
        ImGui::SameLine();
        if (!pad.vigemInstalled) {
            ImGui::BeginDisabled(kbm.IsInstallingViGEm());
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.08f, 0.52f, 0.34f, 1.0f));
            if (ImGui::Button(kbm.IsInstallingViGEm() ? "Installing ViGEmBus..." : "1-Click Install ViGEmBus (True Analog Mouse)")) {
                kbm.StartInstallViGEmBus();
            }
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Refresh")) kbm.RefreshViGEmStatus();
        } else {
            ImGui::TextColored(ImVec4(0.20f, 0.96f, 0.56f, 1.0f), "[ViGEmBus Ready]");
        }
        std::string instMsg = kbm.GetInstallStatus();
        if (!instMsg.empty()) {
            ImGui::TextColored(ImVec4(0.22f, 0.92f, 1.0f, 1.0f), "%s", instMsg.c_str());
        }

        ImGui::Separator();

        // TWO COLUMNS: Left = Sick Interactive Visual DualSense Controller Diagram + Mouse Tuning
        //              Right = Complete Custom Button-Mapping List (Click any row to bind!)
        const float availW = ImGui::GetContentRegionAvail().x;
        const float leftW = std::min(430.0f, availW * 0.48f);

        ImGui::BeginChild("##ds_visual_col", ImVec2(leftW, 385.0f), true);
        {
            ImGui::PushFont(boldFont);
            ImGui::TextColored(ImVec4(0.20f, 0.92f, 1.0f, 1.0f), "INTERACTIVE DUALSENSE VISUAL MAPPER");
            ImGui::PopFont();
            ImGui::TextDisabled("Click ANY button on the DualSense below to map a key or mouse button!");

            // Custom Vector DualSense Controller Canvas
            const ImVec2 canvasPos = ImGui::GetCursorScreenPos();
            const float cw = leftW - 20.0f;
            const float ch = 225.0f;
            ImGui::InvisibleButton("##ds_canvas_bg", ImVec2(cw, ch));
            ImDrawList* dl = ImGui::GetWindowDrawList();

            const float cx = canvasPos.x + cw * 0.5f;
            const float cy = canvasPos.y + ch * 0.50f;
            const float s  = std::min(cw / 390.0f, ch / 220.0f);

            // Outer glowing DualSense body silhouette
            dl->AddRectFilled(ImVec2(cx - 145 * s, cy - 58 * s), ImVec2(cx + 145 * s, cy + 44 * s),
                              ImGui::ColorConvertFloat4ToU32(ImVec4(0.11f, 0.14f, 0.22f, 0.96f)), 32.0f * s);
            // Left & Right ergonomic grips
            dl->AddCircleFilled(ImVec2(cx - 122 * s, cy + 56 * s), 34.0f * s,
                                ImGui::ColorConvertFloat4ToU32(ImVec4(0.09f, 0.12f, 0.20f, 0.96f)), 24);
            dl->AddCircleFilled(ImVec2(cx + 122 * s, cy + 56 * s), 34.0f * s,
                                ImGui::ColorConvertFloat4ToU32(ImVec4(0.09f, 0.12f, 0.20f, 0.96f)), 24);
            // DualSense body border glow
            dl->AddRect(ImVec2(cx - 145 * s, cy - 58 * s), ImVec2(cx + 145 * s, cy + 44 * s),
                        ImGui::ColorConvertFloat4ToU32(ImVec4(0.08f, 0.78f, 1.0f, 0.60f)), 32.0f * s, 0, 1.8f);

            // Helper to draw clickable interactive button hotspots on the DualSense!
            auto drawPadHotspot = [&](PadAction act, float ox, float oy, float bw, float bh,
                                      const char* shortTxt, ImVec4 accent, bool circle = false) {
                int idx = static_cast<int>(act);
                bool isRebind = (rebindingAction_ == idx);
                bool isDown = pad.pressed[idx];
                ImVec2 p0(cx + ox * s - bw * 0.5f * s, cy + oy * s - bh * 0.5f * s);
                ImVec2 p1(cx + ox * s + bw * 0.5f * s, cy + oy * s + bh * 0.5f * s);
                ImVec2 mp = ImGui::GetMousePos();
                bool hovered = (mp.x >= p0.x && mp.x <= p1.x && mp.y >= p0.y && mp.y <= p1.y);

                ImVec4 fill = isRebind ? ImVec4(1.0f, 0.72f, 0.10f, 0.95f)
                            : (isDown  ? ImVec4(accent.x, accent.y, accent.z, 0.95f)
                            : (hovered ? ImVec4(accent.x * 0.55f, accent.y * 0.55f, accent.z * 0.55f, 0.92f)
                                       : ImVec4(0.14f, 0.18f, 0.28f, 0.95f)));
                ImVec4 bord = (isRebind || hovered || isDown) ? accent : ImVec4(accent.x, accent.y, accent.z, 0.45f);

                if (circle) {
                    float rad = bw * 0.5f * s;
                    ImVec2 center(cx + ox * s, cy + oy * s);
                    dl->AddCircleFilled(center, rad, ImGui::ColorConvertFloat4ToU32(fill), 20);
                    dl->AddCircle(center, rad, ImGui::ColorConvertFloat4ToU32(bord), 20, 1.6f);
                } else {
                    dl->AddRectFilled(p0, p1, ImGui::ColorConvertFloat4ToU32(fill), 6.0f * s);
                    dl->AddRect(p0, p1, ImGui::ColorConvertFloat4ToU32(bord), 6.0f * s, 0, 1.5f);
                }

                std::string keyLbl = isRebind ? "..." : VkToDisplayName(cfg.bindings[idx]);
                if (keyLbl.size() > 6 && circle) keyLbl = keyLbl.substr(0, 5);
                ImVec2 tsz = ImGui::CalcTextSize(shortTxt);
                dl->AddText(monoFont, 10.5f, ImVec2(cx + ox * s - tsz.x * 0.5f, cy + oy * s - 10.0f * s),
                            ImGui::ColorConvertFloat4ToU32(ImVec4(1, 1, 1, 0.96f)), shortTxt);
                ImVec2 ksz = ImGui::CalcTextSize(keyLbl.c_str());
                dl->AddText(monoFont, 9.5f, ImVec2(cx + ox * s - ksz.x * 0.5f, cy + oy * s + 1.0f * s),
                            ImGui::ColorConvertFloat4ToU32(ImVec4(0.30f, 0.95f, 1.0f, 1.0f)), keyLbl.c_str());

                if (hovered) {
                    const auto& meta = GetPadActionMeta(act);
                    ImGui::SetTooltip("%s (%s)\nBound to: %s\nClick to remap!",
                                      meta.psLabel, meta.gta6Role, VkToDisplayName(cfg.bindings[idx]).c_str());
                    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                        rebindingAction_ = idx;
                    }
                }
            };

            const ImVec4 cPsBlue(0.16f, 0.62f, 1.0f, 1.0f);
            const ImVec4 cNeonPink(1.0f, 0.24f, 0.64f, 1.0f);
            const ImVec4 cEmerald(0.18f, 0.95f, 0.56f, 1.0f);
            const ImVec4 cAmber(1.0f, 0.78f, 0.22f, 1.0f);
            const ImVec4 cCyan(0.18f, 0.92f, 1.0f, 1.0f);

            // Triggers & Bumpers (Top edge)
            drawPadHotspot(PadAction::L2, -104, -84, 58, 22, "L2", cNeonPink);
            drawPadHotspot(PadAction::L1, -104, -58, 58, 20, "L1", cCyan);
            drawPadHotspot(PadAction::R2,  104, -84, 58, 22, "R2", cNeonPink);
            drawPadHotspot(PadAction::R1,  104, -58, 58, 20, "R1", cCyan);

            // Center Touchpad, Share, Options, PS Button
            drawPadHotspot(PadAction::Touchpad,   0, -34, 88, 38, "TOUCH", cPsBlue);
            drawPadHotspot(PadAction::Share,    -58, -36, 22, 22, "SH",    cAmber);
            drawPadHotspot(PadAction::Options,   58, -36, 22, 22, "OP",    cAmber);
            drawPadHotspot(PadAction::PsButton,   0,  34, 30, 22, "PS",    cPsBlue);

            // D-Pad (Left side)
            drawPadHotspot(PadAction::DpadUp,    -102, -24, 26, 22, "UP", cCyan);
            drawPadHotspot(PadAction::DpadDown,  -102,  16, 26, 22, "DN", cCyan);
            drawPadHotspot(PadAction::DpadLeft,  -126,  -4, 24, 22, "LT", cCyan);
            drawPadHotspot(PadAction::DpadRight,  -78,  -4, 24, 22, "RT", cCyan);

            // Face Buttons (Right side — authentic PlayStation colors!)
            drawPadHotspot(PadAction::Triangle,  104, -24, 28, 28, "/\\", cEmerald,  true);
            drawPadHotspot(PadAction::Circle,    130,  -2, 28, 28, "O",   cNeonPink, true);
            drawPadHotspot(PadAction::Cross,     104,  20, 28, 28, "X",   cPsBlue,   true);
            drawPadHotspot(PadAction::Square,     78,  -2, 28, 28, "[]",  ImVec4(0.84f, 0.44f, 1.0f, 1.0f), true);

            // Animated Left & Right Analog Sticks (click center to rebind L3 / R3!)
            auto drawStick = [&](float ox, float oy, float vx, float vy, PadAction clickAct, const char* lbl) {
                ImVec2 sc(cx + ox * s, cy + oy * s);
                float rad = 24.0f * s;
                dl->AddCircleFilled(sc, rad, ImGui::ColorConvertFloat4ToU32(ImVec4(0.06f, 0.08f, 0.14f, 0.96f)), 24);
                dl->AddCircle(sc, rad, ImGui::ColorConvertFloat4ToU32(ImVec4(0.18f, 0.90f, 1.0f, 0.55f)), 24, 1.5f);
                ImVec2 knob(sc.x + vx * 12.0f * s, sc.y + vy * 12.0f * s);
                dl->AddCircleFilled(knob, 9.0f * s, ImGui::ColorConvertFloat4ToU32(ImVec4(0.18f, 0.92f, 1.0f, 0.85f)), 16);
                drawPadHotspot(clickAct, ox, oy + 32.0f, 44, 18, lbl, cAmber);
            };
            drawStick(-46, 30, pad.lx, pad.ly, PadAction::L3, "L3");
            drawStick( 46, 30, pad.rx, pad.ry, PadAction::R3, "R3");

            // Mouse Camera Look Tuning Sliders
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.18f, 0.92f, 1.0f, 1.0f), "Mouse -> Right Stick Camera Tuning");
            if (ImGui::SliderFloat("Mouse Sens X", &cfg.mouseSensX, 0.25f, 4.50f, "%.2f")) changed = true;
            if (ImGui::SliderFloat("Mouse Sens Y", &cfg.mouseSensY, 0.25f, 4.50f, "%.2f")) changed = true;
            if (ImGui::SliderFloat("ADS Aim Mult (L2)", &cfg.mouseAdsMult, 0.20f, 1.20f, "%.2fx")) changed = true;
            if (ImGui::SliderFloat("Stick Deadzone Boost", &cfg.mouseDeadzone, 0.00f, 0.32f, "%.2f")) changed = true;
            if (ImGui::SliderFloat("Mouse Smoothing", &cfg.mouseSmoothing, 0.00f, 0.70f, "%.2f")) changed = true;
            if (ImGui::Checkbox("Invert Y-Axis", &cfg.mouseInvertY)) changed = true;
        }
        ImGui::EndChild();

        ImGui::SameLine();

        // RIGHT COLUMN: Full Custom Button Mapping Table + GTA VI Presets!
        ImGui::BeginChild("##ds_bind_list", ImVec2(0, 385.0f), true);
        {
            ImGui::PushFont(boldFont);
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.22f, 1.0f), "GTA VI CUSTOM BUTTON MAPPER");
            ImGui::PopFont();

            if (ImGui::Button("GTA VI Default")) { cfg.ResetGta6Bindings(); changed = true; }
            ImGui::SameLine();
            if (ImGui::Button("FPS / Shooter")) { cfg.ResetShooterBindings(); changed = true; }
            ImGui::SameLine();
            if (rebindingAction_ >= 0) {
                ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.18f, 1.0f), "PRESS ANY KEY / MOUSE (Esc cancels)");
            }

            ImGui::Separator();
            if (ImGui::BeginTable("##bind_tbl", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH)) {
                ImGui::TableSetupColumn("DualSense", ImGuiTableColumnFlags_WidthFixed, 108.0f);
                ImGui::TableSetupColumn("GTA VI Action", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Key / Mouse", ImGuiTableColumnFlags_WidthFixed, 108.0f);
                ImGui::TableHeadersRow();

                for (int i = 0; i < kPadActionCount; ++i) {
                    const auto& meta = GetPadActionMeta(static_cast<PadAction>(i));
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    if (pad.pressed[i]) {
                        ImGui::TextColored(ImVec4(0.18f, 0.96f, 0.56f, 1.0f), "%s", meta.psLabel);
                    } else {
                        ImGui::TextUnformatted(meta.psLabel);
                    }

                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextDisabled("%s", meta.gta6Role);

                    ImGui::TableSetColumnIndex(2);
                    bool waiting = (rebindingAction_ == i);
                    ImGui::PushStyleColor(ImGuiCol_Button, waiting
                        ? ImVec4(0.86f, 0.56f, 0.06f, 1.0f)
                        : ImVec4(0.12f, 0.18f, 0.30f, 1.0f));
                    std::string btnLbl = (waiting ? "Press key..." : VkToDisplayName(cfg.bindings[i])) + "##bind_" + std::to_string(i);
                    if (ImGui::Button(btnLbl.c_str(), ImVec2(98.0f, 22.0f))) {
                        rebindingAction_ = waiting ? -1 : i;
                    }
                    ImGui::PopStyleColor();
                }
                ImGui::EndTable();
            }
        }
        ImGui::EndChild();

        ImGui::EndChild();
        return changed;
    }

    // =========================================================================
    // TAB 2: ULTRA-LIGHTWEIGHT GTX 1050 30->60 FPS FRAME GEN + FAKE FPS LIMITER
    // =========================================================================
    bool RenderFrameGenTab(RealGta6OverlayConfig& cfg, const CompositorTelemetry& comp,
                           ImFont* boldFont, ImFont* monoFont) {
        bool changed = false;
        ImGui::BeginChild("##fg_scroll", ImVec2(0, 0), false);

        ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(0.18f, 0.96f, 0.56f, 1.0f),
                           "OPEN-SOURCE GPU OPTICAL-FLOW 30 -> 60 FPS FRAME GENERATION (GTX 1050 OPTIMIZED)");
        ImGui::PopFont();
        ImGui::TextWrapped("Generates smooth intermediate motion-compensated frames directly on your GPU using lightweight "
                           "block-matching SAD optical flow + static HUD protection (~0.5 - 1.2ms on a GTX 1050).");
        ImGui::Spacing();

        if (ImGui::Checkbox("Enable 30 -> 60 FPS Frame Generation", &cfg.frameGenEnabled)) changed = true;
        ImGui::SameLine(340.0f);
        ImGui::PushFont(monoFont);
        ImGui::TextColored(ImVec4(0.18f, 0.92f, 1.0f, 1.0f),
                           "SRC: %.1f FPS  ->  OUT: %.1f FPS  |  GPU: %.2f ms  |  Gen Frames: %llu",
                           comp.sourceFps, comp.outputFps, comp.gpuPipelineMs,
                           static_cast<unsigned long long>(comp.generatedFrames));
        ImGui::PopFont();

        ImGui::Spacing();
        const char* fgQuals[3] = {
            "Ultra-Light (GTX 1050 Recommended · ~0.5 ms)",
            "Balanced (Higher Motion Radius · ~0.9 ms)",
            "High Precision (1px Sub-Block Search · ~1.4 ms)"
        };
        if (ImGui::Combo("Optical-Flow Quality", &cfg.frameGenQuality, fgQuals, 3)) changed = true;
        if (ImGui::SliderFloat("Motion Compensation Strength", &cfg.frameGenStrength, 0.0f, 1.0f, "%.2f")) changed = true;
        if (ImGui::Checkbox("Static HUD / Minimap Protection (Zero Ghosting on UI & Subtitles)", &cfg.frameGenHudProtect)) changed = true;
        if (ImGui::SliderFloat("Scene-Cut Detection Threshold", &cfg.frameGenSceneCut, 0.08f, 0.50f, "%.2f")) changed = true;

        ImGui::Spacing();
        if (ImGui::Checkbox("Split-Screen Compare (Left: Raw 30 FPS / Right: 60 FPS FrameGen + ReShade)", &cfg.frameGenSplitCompare)) changed = true;
        if (cfg.frameGenSplitCompare) {
            if (ImGui::SliderFloat("Split Divider Position", &cfg.frameGenSplitPos, 0.05f, 0.95f, "%.0f%%")) changed = true;
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // FAKE FPS LIMITER FOR REAL GTA 6!
        ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(0.76f, 0.44f, 1.0f, 1.0f),
                           "FAKE FPS LIMITER (REAL GTA 6 PRESENTATION PACER — ZERO STREAM DROPS!)");
        ImGui::PopFont();
        ImGui::TextWrapped("Caps the displayed Real GTA 6 frame rate cleanly at the compositor stage without suspending "
                           "the network stream (prevents disconnects & bitrate corruption while testing low-FPS scenarios!).");
        if (ImGui::Checkbox("Enable Fake FPS Limiter on Real GTA 6", &cfg.fakeFpsEnabled)) changed = true;
        if (ImGui::SliderInt("Target Fake FPS Cap", &cfg.fakeFpsTarget, 1, 60, "%d FPS")) changed = true;
        if (ImGui::Button("15 FPS")) { cfg.fakeFpsEnabled = true; cfg.fakeFpsTarget = 15; changed = true; }
        ImGui::SameLine();
        if (ImGui::Button("24 FPS (Cinematic)")) { cfg.fakeFpsEnabled = true; cfg.fakeFpsTarget = 24; changed = true; }
        ImGui::SameLine();
        if (ImGui::Button("30 FPS (Console Lock)")) { cfg.fakeFpsEnabled = true; cfg.fakeFpsTarget = 30; changed = true; }
        ImGui::SameLine();
        if (ImGui::Button("Disable Cap")) { cfg.fakeFpsEnabled = false; changed = true; }

        ImGui::EndChild();
        return changed;
    }

    // =========================================================================
    // TAB 3: RESHADE-STYLE REAL-TIME GPU HLSL POST-PROCESSING (ALL TOGGLES!)
    // =========================================================================
    bool RenderReshadeTab(RealGta6OverlayConfig& cfg, ImFont* boldFont, ImFont* monoFont) {
        bool changed = false;
        ImGui::BeginChild("##rs_scroll", ImVec2(0, 0), false);

        ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(1.0f, 0.30f, 0.68f, 1.0f),
                           "VICEBOX RESHADE FX  //  REAL-TIME HLSL POST-PROCESSING (~0.25 ms ON GTX 1050)");
        ImGui::PopFont();

        if (ImGui::Checkbox("Enable ReShade Post-Processing Master Toggle", &cfg.reshadeEnabled)) changed = true;

        ImGui::SameLine(390.0f);
        if (ImGui::Button("Stock (Off)")) { cfg.ApplyReshadePreset(0); changed = true; }
        ImGui::SameLine();
        if (ImGui::Button("Crisp 4K CAS")) { cfg.ApplyReshadePreset(1); changed = true; }
        ImGui::SameLine();
        if (ImGui::Button("Vice City Neon")) { cfg.ApplyReshadePreset(2); changed = true; }
        ImGui::SameLine();
        if (ImGui::Button("Cinematic HDR")) { cfg.ApplyReshadePreset(3); changed = true; }

        ImGui::Separator();
        ImGui::Spacing();

        ImGui::BeginDisabled(!cfg.reshadeEnabled);

        // 1. AMD FidelityFX CAS Sharpen
        if (ImGui::Checkbox("AMD FidelityFX CAS Sharpen", &cfg.fxCasEnabled)) changed = true;
        ImGui::BeginDisabled(!cfg.fxCasEnabled);
        if (ImGui::SliderFloat("Sharpen Strength (CAS)", &cfg.fxCasStrength, 0.0f, 1.50f, "%.2f")) changed = true;
        ImGui::EndDisabled();

        ImGui::Spacing();

        // 2. SweetFX / ReShade Digital Vibrance
        if (ImGui::Checkbox("Digital Vibrance (Smart Selective Color Boost)", &cfg.fxVibranceEnabled)) changed = true;
        ImGui::BeginDisabled(!cfg.fxVibranceEnabled);
        if (ImGui::SliderFloat("Vibrance Amount", &cfg.fxVibrance, -1.00f, 1.50f, "%+.2f")) changed = true;
        ImGui::EndDisabled();

        ImGui::Spacing();

        // 3. Rec.709 Saturation
        if (ImGui::Checkbox("Color Saturation", &cfg.fxSaturationEnabled)) changed = true;
        ImGui::BeginDisabled(!cfg.fxSaturationEnabled);
        if (ImGui::SliderFloat("Saturation Multiplier", &cfg.fxSaturation, 0.00f, 2.00f, "%.2fx")) changed = true;
        ImGui::EndDisabled();

        ImGui::Spacing();

        // 4. Contrast, Brightness, Gamma & Miami Temperature
        if (ImGui::Checkbox("Color Grading (Contrast / Brightness / Gamma / Temperature)", &cfg.fxColorToneEnabled)) changed = true;
        ImGui::BeginDisabled(!cfg.fxColorToneEnabled);
        if (ImGui::SliderFloat("Contrast", &cfg.fxContrast, 0.50f, 1.60f, "%.2f")) changed = true;
        if (ImGui::SliderFloat("Brightness", &cfg.fxBrightness, -0.35f, 0.35f, "%+.2f")) changed = true;
        if (ImGui::SliderFloat("Gamma", &cfg.fxGamma, 0.65f, 1.50f, "%.2f")) changed = true;
        if (ImGui::SliderFloat("Color Temperature (Cool Night <-> Warm Sunset)", &cfg.fxTemperature, -0.50f, 0.50f, "%+.2f")) changed = true;
        ImGui::EndDisabled();

        ImGui::Spacing();

        // 5. ACES Filmic Tonemap
        if (ImGui::Checkbox("ACES Filmic Tonemap & Highlight Pop", &cfg.fxAcesEnabled)) changed = true;
        ImGui::BeginDisabled(!cfg.fxAcesEnabled);
        if (ImGui::SliderFloat("ACES Filmic Blend", &cfg.fxAcesStrength, 0.0f, 1.0f, "%.2f")) changed = true;
        ImGui::EndDisabled();

        ImGui::Spacing();

        // 6. Cinematic Vignette
        if (ImGui::Checkbox("Cinematic Vignette", &cfg.fxVignetteEnabled)) changed = true;
        ImGui::BeginDisabled(!cfg.fxVignetteEnabled);
        if (ImGui::SliderFloat("Vignette Strength", &cfg.fxVignette, 0.0f, 1.0f, "%.2f")) changed = true;
        ImGui::EndDisabled();

        ImGui::EndDisabled();
        (void)monoFont;
        ImGui::EndChild();
        return changed;
    }

    // =========================================================================
    // TAB 4: IN-WINDOW DEV OVERLAY + PC PORT SHOWCASE MODE (DISABLED BY DEFAULT)
    // =========================================================================
    bool RenderDevAndPortTab(RealGta6OverlayConfig& cfg, ImFont* boldFont, ImFont* monoFont) {
        bool changed = false;
        ImGui::BeginChild("##dev_scroll", ImVec2(0, 0), false);

        ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(0.18f, 0.92f, 1.0f, 1.0f), "IN-WINDOW RAGE 9 DEV TELEMETRY OVERLAY (NEVER FULLSCREEN!)");
        ImGui::PopFont();
        ImGui::TextWrapped("Renders ViceBox X's RAGE 9 DevKit telemetry HUD strictly INSIDE the ViceBox X game viewport "
                           "with live FPS, frametime graph, GPU/VRAM/CPU/RAM, memory pools, and active FX badges. Hotkey: [F10].");
        ImGui::Spacing();

        if (ImGui::Checkbox("Enable In-Window Dev Telemetry Overlay  [F10]", &cfg.inWindowDevOverlay)) changed = true;
        const char* styles[3] = {
            "Full In-Window RAGE 9 DevKit HUD (Graph + Pools)",
            "Compact Top Telemetry Ribbon",
            "Minimal Corner FPS + Status Pill"
        };
        if (ImGui::Combo("Dev HUD Layout", &cfg.devOverlayStyle, styles, 3)) changed = true;
        if (ImGui::SliderFloat("Overlay Opacity", &cfg.devOverlayOpacity, 0.35f, 1.00f, "%.0f%%")) changed = true;

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(1.0f, 0.30f, 0.68f, 1.0f), "PC PORT SHOWCASE MODE (HIDE PS5 / REMOTE PLAY LABELS)");
        ImGui::PopFont();
        ImGui::TextWrapped("Disabled by default. When enabled, hides PS5 / Remote Play / Chiaki labels across the "
                           "in-window HUD, header bar, and Real GTA 6 dashboard so your showcase & recordings present "
                           "a clean native Grand Theft Auto VI PC Port (RAGE 9 DX12) experience.");
        ImGui::Spacing();
        if (ImGui::Checkbox("Enable PC Port Showcase Mode (Hide PS5 Branding)  [OFF by default]", &cfg.pcPortShowcaseMode)) {
            changed = true;
        }
        ImGui::PushFont(monoFont);
        ImGui::TextColored(cfg.pcPortShowcaseMode ? ImVec4(1.0f, 0.30f, 0.68f, 1.0f) : ImVec4(0.65f, 0.75f, 0.88f, 1.0f),
                           "Current Presentation: %s",
                           cfg.pcPortShowcaseMode
                               ? "GRAND THEFT AUTO VI - NATIVE PC PORT (RAGE 9 DX12)"
                               : "Standard Transparent PS5 Remote Play Mode");
        ImGui::PopFont();

        ImGui::EndChild();
        return changed;
    }

    // =========================================================================
    // TAB 5: BUILT-IN HIGH-FPS RECORDER + DUALSENSE MICROPHONE
    // =========================================================================
    bool RenderRecorderTab(RealGta6OverlayConfig& cfg, ViceBoxMediaRecorder& recorder,
                           const std::function<void()>& onToggleRecord,
                           ImFont* boldFont, ImFont* monoFont) {
        bool changed = false;
        const RecorderStatus st = recorder.GetStatus();
        const auto mics = recorder.GetMicrophones();

        ImGui::BeginChild("##rec_scroll", ImVec2(0, 0), false);

        ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(1.0f, 0.28f, 0.34f, 1.0f),
                           "BUILT-IN HARDWARE H.264 MP4 RECORDER  //  DUALSENSE MICROPHONE SUPPORT");
        ImGui::PopFont();
        ImGui::TextWrapped("Records directly from ViceBox X's GPU compositor (including 60 FPS Frame Gen + ReShade FX) "
                           "using Windows Media Foundation hardware H.264 encoding + WASAPI Game Audio + DualSense Mic.");
        ImGui::Spacing();

        // Big Start / Stop Record button + Open Folder
        ImGui::PushStyleColor(ImGuiCol_Button, st.recording
            ? ImVec4(0.84f, 0.10f, 0.18f, 1.0f)
            : ImVec4(0.08f, 0.56f, 0.34f, 1.0f));
        if (ImGui::Button(st.recording ? "  STOP RECORDING  [F9]  " : "  START RECORDING MP4  [F9]  ", ImVec2(260.0f, 36.0f))) {
            if (onToggleRecord) onToggleRecord();
        }
        ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::Button("Open Recordings Folder", ImVec2(190.0f, 36.0f))) {
            ViceBoxMediaRecorder::OpenRecordingsFolder();
        }
        ImGui::SameLine();
        if (ImGui::Button("Refresh Microphones", ImVec2(160.0f, 36.0f))) {
            recorder.RefreshMicrophones();
        }

        // Live status bar
        ImGui::Spacing();
        ImGui::PushFont(monoFont);
        if (st.recording) {
            int s = static_cast<int>(st.durationSec);
            ImGui::TextColored(ImVec4(1.0f, 0.32f, 0.38f, 1.0f),
                               "RECORDING LIVE: %02d:%02d  |  %.1f FPS (%llu frames, %llu dropped)  |  ~%.1f MB  |  Mic: %s",
                               s / 60, s % 60, st.encodedFps,
                               static_cast<unsigned long long>(st.framesEncoded),
                               static_cast<unsigned long long>(st.framesDropped),
                               st.fileSizeMb, st.activeMicName.c_str());
        } else if (!st.lastSavedPath.empty()) {
            ImGui::TextColored(ImVec4(0.18f, 0.96f, 0.56f, 1.0f),
                               "Last Saved (%.1f MB): %s", st.fileSizeMb, st.lastSavedPath.c_str());
        } else {
            ImGui::TextDisabled("Recordings are saved as H.264 + AAC MP4 in Documents\\ViceBox X Recordings\\");
        }
        if (!st.lastError.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "Error: %s", st.lastError.c_str());
        }
        ImGui::PopFont();

        ImGui::Separator();
        ImGui::Spacing();

        // DualSense Microphone Selector
        bool foundDualSense = false;
        std::string previewName = "Auto (Prioritize DualSense Wireless Controller Mic)";
        for (const auto& m : mics) {
            if (m.isDualSense) foundDualSense = true;
            if (!cfg.recMicDeviceId.empty() && m.id == cfg.recMicDeviceId) {
                previewName = (m.isDualSense ? "[DualSense] " : "") + m.friendlyName;
            }
        }
        if (foundDualSense) {
            ImGui::TextColored(ImVec4(0.18f, 0.96f, 0.56f, 1.0f),
                               "DualSense Controller Microphone DETECTED via USB/Windows Audio!");
        } else {
            ImGui::TextColored(ImVec4(1.0f, 0.80f, 0.28f, 1.0f),
                               "Tip: Connect DualSense via USB to use its built-in mic (or choose any PC microphone below).");
        }

        if (ImGui::BeginCombo("Microphone Source", previewName.c_str())) {
            bool isAuto = cfg.recMicDeviceId.empty();
            if (ImGui::Selectable("Auto (Prioritize DualSense Wireless Controller Mic)", isAuto)) {
                cfg.recMicDeviceId.clear();
                changed = true;
            }
            for (const auto& m : mics) {
                bool sel = (cfg.recMicDeviceId == m.id);
                std::string label = (m.isDualSense ? "[DualSense] " : "") + m.friendlyName;
                if (ImGui::Selectable(label.c_str(), sel)) {
                    cfg.recMicDeviceId = m.id;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }

        // Audio Toggles & Sliders + Live VU Meters
        if (ImGui::Checkbox("Record Game Audio (System Loopback)", &cfg.recGameAudio)) changed = true;
        ImGui::SameLine(340.0f);
        if (ImGui::Checkbox("Record DualSense / Selected Microphone", &cfg.recMicAudio)) changed = true;

        if (ImGui::SliderFloat("Game Audio Volume", &cfg.recGameVolume, 0.0f, 1.50f, "%.0f%%")) changed = true;
        if (ImGui::SliderFloat("DualSense Mic Gain", &cfg.recMicGain, 0.0f, 2.50f, "%.0f%%")) changed = true;
        if (ImGui::Checkbox("Microphone Noise Gate (Cuts Background Hum Between Speech)", &cfg.recMicNoiseGate)) changed = true;

        // Live Audio Peak Meters
        ImGui::Text("Game Audio Level:");
        ImGui::SameLine(160.0f);
        ImGui::ProgressBar(std::clamp(st.gameAudioPeak * 1.4f, 0.0f, 1.0f), ImVec2(240.0f, 14.0f), "");
        ImGui::Text("DualSense Mic VU:");
        ImGui::SameLine(160.0f);
        ImGui::ProgressBar(std::clamp(st.micAudioPeak * 1.6f, 0.0f, 1.0f), ImVec2(240.0f, 14.0f), "");

        ImGui::Separator();

        // Video Quality (Locked while actively recording)
        ImGui::BeginDisabled(st.recording);
        int fpsIdx = (cfg.recFps == 30) ? 0 : 1;
        const char* fpsOpts[2] = { "30 FPS (Lightest CPU/GPU)", "60 FPS (Smooth High-FPS / Matches Frame Gen)" };
        if (ImGui::Combo("Recording FPS", &fpsIdx, fpsOpts, 2)) {
            cfg.recFps = (fpsIdx == 0) ? 30 : 60;
            changed = true;
        }
        if (ImGui::SliderInt("Video Bitrate (H.264 Hardware)", &cfg.recBitrateMbps, 6, 40, "%d Mbps")) changed = true;
        ImGui::EndDisabled();

        ImGui::EndChild();
        return changed;
    }

    static constexpr int kFtSamples = 72;
    std::array<float, kFtSamples> ftHistory_{};
    int      ftHead_          = 0;
    bool     open_            = false;
    int      rebindingAction_ = -1;
    uint32_t capturedVk_      = 0;
};

} // namespace vicebox

#endif // _WIN32
