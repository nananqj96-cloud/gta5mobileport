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
#include <deque>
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
     * Renders the completely remade In-Window GTA VI / RAGE 9 Dev Log Console & Engine
     * Telemetry HUD strictly INSIDE ViceBox X's viewport rect (NEVER fullscreen outside!).
     * Never exposes "Fake FPS" / "Limiter" / "Remote Play" strings — looks 100% authentic.
     */
    void RenderInWindowDevOverlay(const RealGta6OverlayConfig& cfg,
                                  const CompositorTelemetry& comp,
                                  const VirtualPadState& pad,
                                  const RecorderStatus& rec,
                                  const OverlayTelemetryInput& hw,
                                  float vpX, float vpY, float vpW, float vpH,
                                  ImFont* boldFont, ImFont* monoFont) {
        (void)pad;
        (void)rec;
        if (!cfg.inWindowDevOverlay || vpW < 240.0f || vpH < 180.0f) return;

        ImDrawList* dl = ImGui::GetForegroundDrawList();
        const ImVec2 clipMin(vpX, vpY);
        const ImVec2 clipMax(vpX + vpW, vpY + vpH);
        dl->PushClipRect(clipMin, clipMax, true);

        const float op = std::clamp(cfg.devOverlayOpacity, 0.35f, 1.0f);
        auto col = [&](float r, float g, float b, float a) {
            return ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, a * op));
        };

        // Authentic reported FPS & frame time (seamlessly matches real output OR active framerate target
        // with natural micro-jitter — NEVER displays "Fake FPS", "Cap", or "Limiter"!)
        double rawFps = comp.outputFps > 1.0 ? comp.outputFps : 60.0;
        double jitter = std::sin(hw.timeSec * 3.7) * 0.28 + std::cos(hw.timeSec * 9.1) * 0.14;
        double shownFps = rawFps;
        if (cfg.fakeFpsEnabled) {
            double base = std::min(rawFps, static_cast<double>(cfg.fakeFpsTarget));
            shownFps = std::max(1.0, base + jitter * (cfg.fakeFpsTarget <= 20 ? 0.55 : 0.90));
        } else {
            shownFps = std::max(1.0, rawFps + jitter * 0.35);
        }
        double shownMs = 1000.0 / shownFps;

        // Advance rapid-fire authentic RAGE 9 / GTA VI engine dev console log stream
        double dtSec = (lastOverlayTimeSec_ > 0.0f && hw.timeSec > lastOverlayTimeSec_)
            ? std::clamp(static_cast<double>(hw.timeSec - lastOverlayTimeSec_), 0.001, 0.10)
            : 0.0166;
        lastOverlayTimeSec_ = hw.timeSec;
        AdvanceDevConsole(dtSec, cfg.devConsoleSpeed, shownFps, shownMs, hw);

        // Authentic jet-black developer terminal color palette
        const ImU32 cTermBg   = col(0.012f, 0.015f, 0.020f, 0.90f);
        const ImU32 cTermBgDk = col(0.004f, 0.006f, 0.009f, 0.94f);
        const ImU32 cBorder   = col(0.24f,  0.30f,  0.36f,  0.72f);
        const ImU32 cGreen    = col(0.26f,  0.94f,  0.54f,  1.00f);
        const ImU32 cCyan     = col(0.28f,  0.86f,  0.96f,  1.00f);
        const ImU32 cAmber    = col(0.98f,  0.78f,  0.24f,  1.00f);
        const ImU32 cRed      = col(0.98f,  0.32f,  0.32f,  1.00f);
        const ImU32 cPurple   = col(0.72f,  0.66f,  0.98f,  1.00f);
        const ImU32 cWhite    = col(0.92f,  0.94f,  0.96f,  0.98f);
        const ImU32 cDim      = col(0.56f,  0.62f,  0.70f,  0.92f);

        auto levelColor = [&](int lvl) -> ImU32 {
            switch (lvl) {
                case 1: return cCyan;   // RAGE::STREAM / MEM
                case 2: return cGreen;  // RAGE::RENDER / DX12
                case 3: return cPurple; // AI / PHYS::EUPHORIA
                case 4: return cAmber;  // [WARN]
                default: return cWhite; // WORLD / SCRIPT / AUDIO
            }
        };

        auto fpsColor = [&](double f) -> ImU32 {
            if (f >= 48.0) return cGreen;
            if (f >= 26.0) return cAmber;
            return cRed;
        };

        const float padX = vpX + 12.0f;
        const float padY = vpY + 10.0f;

        // =====================================================================
        // STYLE 1: FULL-WINDOW TRANSLUCENT BLACK DEV CONSOLE BACKDROP
        // Spams rapid-fire RAGE 9 / GTA VI engine logs across a dark terminal bg!
        // =====================================================================
        if (cfg.devOverlayStyle == 1) {
            if (cfg.devConsoleBg) {
                dl->AddRectFilled(ImVec2(vpX, vpY), ImVec2(vpX + vpW, vpY + vpH),
                                  col(0.005f, 0.007f, 0.010f, 0.68f));
            }
            // Top single-line engine bar
            dl->AddRectFilled(ImVec2(vpX, vpY), ImVec2(vpX + vpW, vpY + 26.0f), cTermBgDk);
            dl->AddLine(ImVec2(vpX, vpY + 26.0f), ImVec2(vpX + vpW, vpY + 26.0f), cBorder, 1.0f);
            char hdr[256]{};
            std::snprintf(hdr, sizeof(hdr),
                          "GTA6_WIN64_DX12_DEV  //  RAGE 9.2.4810 (CL#29481042)  |  %.1f FPS (%.2f ms)  |  GPU %.0f%% %.0fMB  |  CPU %.1f%%  |  RAM %.1f/%.1fGB  |  Frame #%llu",
                          shownFps, shownMs, hw.gpuPct, hw.vramUsedMb, hw.cpuPct, hw.ramUsedGb, hw.ramTotalGb,
                          static_cast<unsigned long long>(rageFrameNum_));
            dl->AddText(monoFont, 12.0f, ImVec2(vpX + 10.0f, vpY + 6.0f), fpsColor(shownFps), hdr);

            // Fill full console height with fast scrolling engine logs
            const float lineH = 15.0f;
            const float startY = vpY + 32.0f;
            const int maxLines = std::max(4, static_cast<int>((vpH - 42.0f) / lineH));
            const int total = static_cast<int>(consoleLines_.size());
            const int first = std::max(0, total - maxLines);
            float cy = startY;
            for (int i = first; i < total; ++i) {
                dl->AddText(monoFont, 11.5f, ImVec2(vpX + 10.0f, cy), levelColor(consoleLines_[i].level),
                            consoleLines_[i].text.c_str());
                cy += lineH;
            }
            dl->PopClipRect();
            return;
        }

        // =====================================================================
        // STYLE 2: COMPACT ENGINE TELEMETRY BAR + MINI SCROLLING BLACK CONSOLE
        // =====================================================================
        if (cfg.devOverlayStyle == 2) {
            const float boxW = std::min(640.0f, vpW - 24.0f);
            const float hdrH = 26.0f;
            const int   showN = 8;
            const float lineH = 14.5f;
            const float boxH = hdrH + showN * lineH + 10.0f;

            if (cfg.devConsoleBg) {
                dl->AddRectFilled(ImVec2(padX, padY), ImVec2(padX + boxW, padY + boxH), cTermBg, 4.0f);
                dl->AddRect(ImVec2(padX, padY), ImVec2(padX + boxW, padY + boxH), cBorder, 4.0f, 0, 1.0f);
            }
            dl->AddRectFilled(ImVec2(padX, padY), ImVec2(padX + boxW, padY + hdrH), cTermBgDk, 4.0f, ImDrawFlags_RoundCornersTop);
            char topL[220]{};
            std::snprintf(topL, sizeof(topL),
                          "RAGE9_DEV  |  %.1f FPS (%.1f ms)  |  GPU %.0f%% %.0fMB  |  CPU %.0f%%  |  %s",
                          shownFps, shownMs, hw.gpuPct, hw.vramUsedMb, hw.cpuPct,
                          hw.resLabel.empty() ? "1920x1080" : hw.resLabel.c_str());
            dl->AddText(monoFont, 12.0f, ImVec2(padX + 8.0f, padY + 6.0f), fpsColor(shownFps), topL);

            const int total = static_cast<int>(consoleLines_.size());
            const int first = std::max(0, total - showN);
            float cy = padY + hdrH + 5.0f;
            for (int i = first; i < total; ++i) {
                dl->AddText(monoFont, 11.0f, ImVec2(padX + 8.0f, cy), levelColor(consoleLines_[i].level),
                            consoleLines_[i].text.c_str());
                cy += lineH;
            }
            dl->PopClipRect();
            return;
        }

        // =====================================================================
        // STYLE 0 (DEFAULT): FULL AUTHENTIC GTA VI / RAGE 9 BLACK DEV CONSOLE
        //   - Top-Left: Crisp black DX12 Engine Profiler + Frametime Oscilloscope
        //   - Bottom / Background: Wide jet-black real-time spamming RAGE 9 Console
        // =====================================================================
        const float topW = std::min(470.0f, vpW - 24.0f);
        const float topH = 128.0f;
        dl->AddRectFilled(ImVec2(padX, padY), ImVec2(padX + topW, padY + topH), cTermBg, 4.0f);
        dl->AddRect(ImVec2(padX, padY), ImVec2(padX + topW, padY + topH), cBorder, 4.0f, 0, 1.0f);
        dl->AddRectFilled(ImVec2(padX + 1.0f, padY + 1.0f), ImVec2(padX + topW - 1.0f, padY + 22.0f),
                          cTermBgDk, 3.0f, ImDrawFlags_RoundCornersTop);

        dl->AddText(boldFont, 11.5f, ImVec2(padX + 8.0f, padY + 4.0f), cGreen,
                    "GTA6_WIN64_DX12_DEV  //  RAGE 9.2.4810 (CL#29481042)");

        // Authentic FPS + ms + DX12 pipeline info (ZERO fake/limiter/stream text!)
        char fpsTxt[64]{};
        std::snprintf(fpsTxt, sizeof(fpsTxt), "%.1f FPS", shownFps);
        dl->AddText(boldFont, 21.0f, ImVec2(padX + 10.0f, padY + 26.0f), fpsColor(shownFps), fpsTxt);

        char statsLine1[160]{};
        std::snprintf(statsLine1, sizeof(statsLine1),
                      "%.2f ms  |  %s DX12  |  DrawCalls: %d  |  Frame #%llu",
                      shownMs,
                      hw.resLabel.empty() ? "1920x1080" : hw.resLabel.c_str(),
                      4850 + static_cast<int>((rageFrameNum_ * 17ULL) % 640ULL),
                      static_cast<unsigned long long>(rageFrameNum_));
        dl->AddText(monoFont, 11.0f, ImVec2(padX + 112.0f, padY + 28.0f), cWhite, statsLine1);

        char statsLine2[160]{};
        std::string gpuShort = hw.gpuName.empty() ? "NVIDIA GeForce GTX 1050" : hw.gpuName;
        if (gpuShort.size() > 20) gpuShort = gpuShort.substr(0, 18) + "..";
        std::snprintf(statsLine2, sizeof(statsLine2),
                      "GPU: %s %.0f%% (%.0fMB)  |  CPU: %.1f%%  |  RAM: %.1f/%.1fGB",
                      gpuShort.c_str(), hw.gpuPct, hw.vramUsedMb, hw.cpuPct, hw.ramUsedGb, hw.ramTotalGb);
        dl->AddText(monoFont, 10.5f, ImVec2(padX + 112.0f, padY + 44.0f), cDim, statsLine2);

        // Live Frametime Oscilloscope (uses authentic paced frame time when limiter is active!)
        const float gx0 = padX + 10.0f;
        const float gy0 = padY + 64.0f;
        const float gw  = topW - 20.0f;
        const float gh  = 38.0f;
        dl->AddRectFilled(ImVec2(gx0, gy0), ImVec2(gx0 + gw, gy0 + gh), col(0.0f, 0.0f, 0.0f, 0.92f), 2.0f);
        dl->AddRect(ImVec2(gx0, gy0), ImVec2(gx0 + gw, gy0 + gh), col(0.20f, 0.26f, 0.30f, 0.55f), 2.0f);
        const float maxMsScale = (shownMs > 42.0) ? 90.0f : 55.0f;
        float y60 = gy0 + gh - (16.67f / maxMsScale) * gh;
        float y30 = gy0 + gh - (33.33f / maxMsScale) * gh;
        dl->AddLine(ImVec2(gx0, y60), ImVec2(gx0 + gw, y60), col(0.26f, 0.94f, 0.54f, 0.25f), 1.0f);
        dl->AddLine(ImVec2(gx0, y30), ImVec2(gx0 + gw, y30), col(0.98f, 0.78f, 0.24f, 0.25f), 1.0f);

        for (int i = 1; i < kFtSamples; ++i) {
            int i0 = (ftHead_ + i - 1) % kFtSamples;
            int i1 = (ftHead_ + i) % kFtSamples;
            float x0 = gx0 + (static_cast<float>(i - 1) / static_cast<float>(kFtSamples - 1)) * gw;
            float x1 = gx0 + (static_cast<float>(i)     / static_cast<float>(kFtSamples - 1)) * gw;
            float v0 = std::clamp(ftHistory_[i0], 3.0f, maxMsScale);
            float v1 = std::clamp(ftHistory_[i1], 3.0f, maxMsScale);
            float py0 = gy0 + gh - (v0 / maxMsScale) * gh;
            float py1 = gy0 + gh - (v1 / maxMsScale) * gh;
            dl->AddLine(ImVec2(x0, py0), ImVec2(x1, py1), fpsColor(shownFps), 1.4f);
        }

        // Bottom engine subsystem summary row inside top card
        char poolRow[180]{};
        std::snprintf(poolRow, sizeof(poolRow),
                      "TexPool: 3294/4096MB  |  Peds: %d  |  Veh: %d  |  Sector: %s  |  RTGI: ON",
                      118 + static_cast<int>((rageFrameNum_ / 41ULL) % 24ULL),
                      76 + static_cast<int>((rageFrameNum_ / 29ULL) % 19ULL),
                      GetCurrentSectorName());
        dl->AddText(monoFont, 10.5f, ImVec2(padX + 10.0f, padY + 108.0f), cCyan, poolRow);

        // =====================================================================
        // JET-BLACK RAPID-FIRE GTA VI / RAGE 9 ENGINE DEV CONSOLE (BOTTOM/BG)
        // Positioned neatly so it avoids covering the bottom-left minimap when wide,
        // or spans cleanly across the lower-right / lower terminal band!
        // =====================================================================
        if (vpH >= 320.0f) {
            const float consH = std::clamp(vpH * 0.34f, 150.0f, 270.0f);
            // Leave room for GTA's bottom-left minimap (~245px) on wide screens so gameplay stays playable!
            const float leftClear = (vpW >= 960.0f) ? 256.0f : 12.0f;
            const float cx0 = vpX + leftClear;
            const float cy0 = vpY + vpH - consH - 10.0f;
            const float cw  = vpW - leftClear - 12.0f;

            if (cfg.devConsoleBg) {
                dl->AddRectFilled(ImVec2(cx0, cy0), ImVec2(cx0 + cw, cy0 + consH), cTermBg, 4.0f);
                dl->AddRect(ImVec2(cx0, cy0), ImVec2(cx0 + cw, cy0 + consH), cBorder, 4.0f, 0, 1.0f);
            }
            dl->AddRectFilled(ImVec2(cx0 + 1.0f, cy0 + 1.0f), ImVec2(cx0 + cw - 1.0f, cy0 + 21.0f),
                              cTermBgDk, 3.0f, ImDrawFlags_RoundCornersTop);
            dl->AddLine(ImVec2(cx0, cy0 + 21.0f), ImVec2(cx0 + cw, cy0 + 21.0f), cBorder, 1.0f);

            char conHdr[192]{};
            std::snprintf(conHdr, sizeof(conHdr),
                          "RAGE9::CONSOLE [americas_win64_dx12_dev.exe]  --  LIVE ENGINE TRACE  (%llu lines)  [F10 Hide]",
                          static_cast<unsigned long long>(totalConsoleLines_));
            dl->AddText(monoFont, 11.0f, ImVec2(cx0 + 8.0f, cy0 + 4.0f), cGreen, conHdr);

            // Clip strictly inside the black console box so long log lines never spill out!
            dl->PushClipRect(ImVec2(cx0 + 4.0f, cy0 + 23.0f), ImVec2(cx0 + cw - 4.0f, cy0 + consH - 4.0f), true);
            const float lineH = 14.5f;
            const int maxLines = std::max(3, static_cast<int>((consH - 28.0f) / lineH));
            const int total = static_cast<int>(consoleLines_.size());
            const int first = std::max(0, total - maxLines);
            float ly = cy0 + 24.0f;
            for (int i = first; i < total; ++i) {
                dl->AddText(monoFont, 11.0f, ImVec2(cx0 + 8.0f, ly), levelColor(consoleLines_[i].level),
                            consoleLines_[i].text.c_str());
                ly += lineH;
            }
            dl->PopClipRect();
        }

        dl->PopClipRect();
    }

    /**
     * Subtle in-viewport status pills (REC badge & compact [U] Menu hint)
     * strictly clipped inside ViceBox X's viewport with proper monoFont measurement.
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
            std::snprintf(recTxt, sizeof(recTxt), "REC %02d:%02d | %.0f FPS | %.1f MB%s",
                          secs / 60, secs % 60,
                          rec.encodedFps > 1.0 ? rec.encodedFps : static_cast<double>(cfg.recFps),
                          rec.fileSizeMb,
                          rec.dualSenseMicUsed ? " | DualSense Mic" : (cfg.recMicAudio ? " | Mic" : ""));
            ImVec2 sz = monoFont ? monoFont->CalcTextSizeA(12.0f, 9999.0f, 0.0f, recTxt) : ImGui::CalcTextSize(recTxt);
            float pw = sz.x + 34.0f;
            float px = vpX + vpW - pw - 12.0f;
            float py = vpY + 10.0f;
            dl->AddRectFilled(ImVec2(px, py), ImVec2(px + pw, py + 26.0f),
                              ImGui::ColorConvertFloat4ToU32(ImVec4(0.45f, 0.04f, 0.09f, 0.90f)), 13.0f);
            dl->AddRect(ImVec2(px, py), ImVec2(px + pw, py + 26.0f),
                        ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 0.25f, 0.32f, 0.95f)), 13.0f, 0, 1.2f);
            float pulse = 0.45f + 0.55f * std::sin(timeSec * 5.0f);
            dl->AddCircleFilled(ImVec2(px + 13.0f, py + 13.0f), 4.5f,
                                ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 0.16f, 0.24f, pulse)));
            dl->AddText(monoFont, 12.0f, ImVec2(px + 24.0f, py + 6.0f),
                        ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 0.95f, 0.96f, 1.0f)), recTxt);
        }

        // Bottom-right compact cosmic shortcut pill (hidden when U menu OR Dev Log Console is open!)
        if (!open_ && !cfg.inWindowDevOverlay) {
            char sensBuf[24]{};
            std::snprintf(sensBuf, sizeof(sensBuf), "%.0f%%", cfg.mouseMasterSens * 100.0f);
            std::string hint;
            if (pad.mouseLocked) {
                hint = std::string("MOUSE LOCKED (Sens ") + sensBuf + ")  |  [Esc] Unlock  |  [/] Sens  |  [U] Menu  |  [F10] Dev Log";
            } else if (cfg.kbmEnabled && !pad.vigemInstalled) {
                hint = "Click Game to Look  |  [U] Install 360 Analog Mouse (4s) & Sens  |  [F10] Dev Log";
            } else if (cfg.kbmEnabled) {
                hint = std::string("Click Game to Look (Sens ") + sensBuf + ")  |  [/] Sens  |  [U] Menu  |  [F10] Dev Log";
            } else {
                hint = "[U] Controls & FX  |  [F9] Rec  |  [F10] Dev Log  |  [F11] Fullscreen";
            }
            ImVec2 sz = monoFont ? monoFont->CalcTextSizeA(11.5f, 9999.0f, 0.0f, hint.c_str()) : ImGui::CalcTextSize(hint.c_str());
            float pw = std::min(vpW - 24.0f, sz.x + 22.0f);
            float px = vpX + vpW - pw - 12.0f;
            float py = vpY + vpH - 32.0f;
            dl->AddRectFilled(ImVec2(px, py), ImVec2(px + pw, py + 23.0f),
                              ImGui::ColorConvertFloat4ToU32(ImVec4(0.025f, 0.028f, 0.075f, 0.80f)), 11.0f);
            dl->AddRect(ImVec2(px, py), ImVec2(px + pw, py + 23.0f),
                        ImGui::ColorConvertFloat4ToU32(ImVec4(0.56f, 0.38f, 1.0f, 0.48f)), 11.0f);
            dl->AddText(monoFont, 11.5f, ImVec2(px + 11.0f, py + 5.0f),
                        ImGui::ColorConvertFloat4ToU32(ImVec4(0.90f, 0.94f, 1.0f, 0.94f)), hint.c_str());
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

        // Cosmic void backdrop veil strictly inside the ViceBox X viewport
        ImDrawList* bgDl = ImGui::GetForegroundDrawList();
        bgDl->AddRectFilled(ImVec2(vpX, vpY), ImVec2(vpX + vpW, vpY + vpH),
                            ImGui::ColorConvertFloat4ToU32(ImVec4(0.012f, 0.014f, 0.042f, 0.50f)));

        const float modalW = std::clamp(vpW - 44.0f, 700.0f, 1000.0f);
        const float modalH = std::clamp(vpH - 38.0f, 460.0f, 660.0f);
        const float mx = vpX + (vpW - modalW) * 0.5f;
        const float my = vpY + (vpH - modalH) * 0.5f;

        ImGui::SetNextWindowPos(ImVec2(mx, my), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(modalW, modalH), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.028f, 0.032f, 0.078f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.56f, 0.38f, 1.0f, 0.72f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 16.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.6f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 14.0f));

        ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
        if (ImGui::Begin("##ViceBoxUKeyOverlay", nullptr, flags)) {
            // Cosmic starlight top header ribbon inside the modal
            ImDrawList* mdl = ImGui::GetWindowDrawList();
            mdl->AddRectFilledMultiColor(
                ImVec2(mx + 14.0f, my + 1.0f), ImVec2(mx + modalW - 14.0f, my + 3.5f),
                ImGui::ColorConvertFloat4ToU32(ImVec4(0.56f, 0.36f, 1.0f, 0.95f)),
                ImGui::ColorConvertFloat4ToU32(ImVec4(0.22f, 0.84f, 1.0f, 0.95f)),
                ImGui::ColorConvertFloat4ToU32(ImVec4(0.94f, 0.32f, 0.72f, 0.95f)),
                ImGui::ColorConvertFloat4ToU32(ImVec4(0.56f, 0.36f, 1.0f, 0.95f)));
            for (int si = 0; si < 16; ++si) {
                float sx = mx + 24.0f + std::fmod(si * 71.3f, modalW - 48.0f);
                float sy = my + 10.0f + std::fmod(si * 17.7f, 28.0f);
                mdl->AddCircleFilled(ImVec2(sx, sy), (si % 3 == 0) ? 1.4f : 0.9f,
                                     ImGui::ColorConvertFloat4ToU32(ImVec4(0.84f, 0.90f, 1.0f, 0.35f)), 6);
            }

            // Header row
            ImGui::PushFont(boldFont);
            ImGui::TextColored(ImVec4(0.76f, 0.86f, 1.0f, 1.0f),
                               cfg.pcPortShowcaseMode
                                   ? "GTA VI PC PORT  //  COSMIC CONTROL CENTER  [U]"
                                   : "VICEBOX X COSMIC  //  REAL GTA 6 CONTROL CENTER  [U]");
            ImGui::PopFont();
            ImGui::SameLine(modalW - 148.0f);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.56f, 0.16f, 0.34f, 0.95f));
            if (ImGui::Button("Close [U]", ImVec2(116.0f, 26.0f))) {
                SetOpen(false);
            }
            ImGui::PopStyleColor();

            // Quick Master Toggles Strip right at the top (everything is a 1-click toggle!)
            ImGui::Separator();
            ImGui::Spacing();
            {
                auto quickToggle = [&](const char* id, const char* label, bool& val, ImVec4 onCol) {
                    ImGui::PushStyleColor(ImGuiCol_Button, val ? onCol : ImVec4(0.08f, 0.09f, 0.19f, 0.95f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, val ? ImVec4(std::min(1.0f, onCol.x * 1.18f), std::min(1.0f, onCol.y * 1.18f), std::min(1.0f, onCol.z * 1.18f), 1.0f)
                                                                      : ImVec4(0.14f, 0.16f, 0.30f, 1.0f));
                    std::string full = std::string(label) + (val ? ": ON" : ": OFF") + "##qt_" + id;
                    if (ImGui::Button(full.c_str(), ImVec2(0.0f, 28.0f))) {
                        val = !val;
                        changed = true;
                    }
                    ImGui::PopStyleColor(2);
                };

                quickToggle("kbm", "Minecraft Mouse/KBM", cfg.kbmEnabled, ImVec4(0.36f, 0.24f, 0.88f, 1.0f));
                ImGui::SameLine();
                quickToggle("fg", "30->60 FrameGen", cfg.frameGenEnabled, ImVec4(0.10f, 0.56f, 0.44f, 1.0f));
                ImGui::SameLine();
                quickToggle("rs", "ReShade FX", cfg.reshadeEnabled, ImVec4(0.72f, 0.20f, 0.58f, 1.0f));
                ImGui::SameLine();
                quickToggle("dev", "Dev Log Console", cfg.inWindowDevOverlay, ImVec4(0.18f, 0.46f, 0.78f, 1.0f));
                ImGui::SameLine();
                quickToggle("fps", "FPS Cap", cfg.fakeFpsEnabled, ImVec4(0.46f, 0.24f, 0.74f, 1.0f));
                ImGui::SameLine();
                bool isRec = recorder.IsRecording();
                ImGui::PushStyleColor(ImGuiCol_Button, isRec ? ImVec4(0.84f, 0.12f, 0.24f, 1.0f) : ImVec4(0.16f, 0.12f, 0.26f, 0.95f));
                if (ImGui::Button(isRec ? "STOP REC [F9]" : "REC [F9]", ImVec2(0.0f, 28.0f))) {
                    if (onToggleRecord) onToggleRecord();
                }
                ImGui::PopStyleColor();
            }

            ImGui::Spacing();

            // 5 Clean Sub-Tabs
            if (ImGui::BeginTabBar("##UOverlayTabs")) {
                if (ImGui::BeginTabItem("  Minecraft Mouse & KBM  ")) {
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
                if (ImGui::BeginTabItem("  Dev Log & PC Port  ")) {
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

        // Top enable + Mouse Lock + Minecraft 360 Analog Status Banner
        if (ImGui::Checkbox("Enable Minecraft-Smooth Mouse & Keyboard", &cfg.kbmEnabled)) changed = true;
        ImGui::SameLine(370.0f);
        if (ImGui::Checkbox("Click Game to Lock & Hide Cursor ([Esc] unlocks)", &cfg.kbmAutoCaptureMouse)) changed = true;

        // Prominent 1-Click ViGEmBus Callout when not yet installed (explains WHY this makes turning 100% Minecraft-smooth!)
        if (!pad.vigemInstalled) {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.14f, 0.07f, 0.26f, 0.92f));
            ImGui::BeginChild("##vigem_cta", ImVec2(0.0f, 64.0f), true);
            ImGui::PushFont(boldFont);
            ImGui::TextColored(ImVec4(0.76f, 0.88f, 1.0f, 1.0f),
                               "WANT 100%% MINECRAFT-SMOOTH 360-DEGREE ANALOG MOUSE TURNING?");
            ImGui::PopFont();
            ImGui::TextColored(ImVec4(0.78f, 0.82f, 0.96f, 0.92f),
                               "Install signed ViGEmBus v1.22.0 in 1 click (~4 sec) so Windows gives Real GTA 6 a true analog right-stick!");
            ImGui::SameLine();
            ImGui::BeginDisabled(kbm.IsInstallingViGEm());
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.42f, 0.24f, 0.92f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.54f, 0.34f, 1.00f, 1.0f));
            if (ImGui::Button(kbm.IsInstallingViGEm() ? "Installing (~4s)..." : "1-CLICK INSTALL ViGEmBus (TRUE ANALOG)")) {
                kbm.StartInstallViGEmBus();
            }
            ImGui::PopStyleColor(2);
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Refresh")) kbm.RefreshViGEmStatus();
            ImGui::EndChild();
            ImGui::PopStyleColor();
        } else {
            ImGui::PushFont(monoFont);
            ImGui::TextColored(ImVec4(0.24f, 0.95f, 0.66f, 1.0f),
                               "ACTIVE: %s   [500Hz Sliding-Window Translator LIVE]", pad.backendStatus.c_str());
            ImGui::PopFont();
        }

        // Backend selector + install feedback
        ImGui::SetNextItemWidth(290.0f);
        const char* backends[3] = {
            "Auto (ViGEmBus 360 Analog if installed)",
            "Built-In Zero-Driver Modulated Bridge",
            "ViGEmBus Virtual DualShock 4 (360 Analog)"
        };
        if (ImGui::Combo("Input Backend", &cfg.kbmBackend, backends, 3)) changed = true;
        ImGui::SameLine();
        ImGui::TextDisabled("Live Sens Hotkeys:  [  (-10%)  /  ]  (+10%)   |   Pause: [P]   |   Unlock Mouse: [Esc]");
        std::string instMsg = kbm.GetInstallStatus();
        if (!instMsg.empty()) {
            ImGui::TextColored(ImVec4(0.32f, 0.90f, 1.0f, 1.0f), "%s", instMsg.c_str());
        }

        ImGui::Separator();

        // TWO COLUMNS: Left = Sick Interactive Visual DualSense Controller Diagram + Mouse Tuning
        //              Right = Complete Custom Button-Mapping List (Click any row to bind!)
        const float availW = ImGui::GetContentRegionAvail().x;
        const float leftW = std::min(430.0f, availW * 0.48f);

        ImGui::BeginChild("##ds_visual_col", ImVec2(leftW, 0.0f), true);
        {
            // Put Minecraft-Smooth Mouse Sensitivity RIGHT AT THE TOP so it's instant zero-scroll!
            ImGui::PushFont(boldFont);
            ImGui::TextColored(ImVec4(0.54f, 0.88f, 1.0f, 1.0f), "MINECRAFT-SMOOTH MOUSE SENSITIVITY");
            ImGui::PopFont();

            float sensPct = cfg.mouseMasterSens * 100.0f;
            if (ImGui::SliderFloat("Master Sensitivity", &sensPct, 10.0f, 800.0f, "%.0f%%")) {
                cfg.mouseMasterSens = std::clamp(sensPct / 100.0f, 0.10f, 8.00f);
                changed = true;
            }
            if (ImGui::SmallButton("Slow 100%"))      { cfg.mouseMasterSens = 1.00f; changed = true; }
            ImGui::SameLine();
            if (ImGui::SmallButton("Minecraft 180%")) { cfg.mouseMasterSens = 1.80f; changed = true; }
            ImGui::SameLine();
            if (ImGui::SmallButton("Fast 280%"))      { cfg.mouseMasterSens = 2.80f; changed = true; }
            ImGui::SameLine();
            if (ImGui::SmallButton("Hyper 420%"))     { cfg.mouseMasterSens = 4.20f; changed = true; }

            if (ImGui::SliderFloat("Horizontal Ratio (X)", &cfg.mouseSensX, 0.25f, 3.00f, "%.2fx")) changed = true;
            if (ImGui::SliderFloat("Vertical Ratio (Y)", &cfg.mouseSensY, 0.25f, 3.00f, "%.2fx")) changed = true;
            if (ImGui::SliderFloat("ADS Aim Slowdown", &cfg.mouseAdsMult, 0.20f, 1.20f, "%.2fx")) changed = true;
            if (ImGui::SliderFloat("Response Curve", &cfg.mouseCurve, 0.35f, 1.25f, "%.2f (0.70=Linear)")) changed = true;
            if (ImGui::SliderFloat("Anti-Deadzone", &cfg.mouseDeadzone, 0.00f, 0.38f, "%.2f")) changed = true;
            if (ImGui::SliderFloat("Smoothing", &cfg.mouseSmoothing, 0.00f, 0.65f, "%.2f")) changed = true;
            if (ImGui::Checkbox("Invert Y-Axis", &cfg.mouseInvertY)) changed = true;

            ImGui::Separator();
            ImGui::Spacing();
            ImGui::PushFont(boldFont);
            ImGui::TextColored(ImVec4(0.68f, 0.56f, 1.0f, 1.0f), "INTERACTIVE DUALSENSE VISUAL MAPPER");
            ImGui::PopFont();
            ImGui::TextDisabled("Click ANY button on the DualSense below to map a key or mouse button!");

            // Custom Vector DualSense Controller Canvas
            const ImVec2 canvasPos = ImGui::GetCursorScreenPos();
            const float cw = leftW - 24.0f;
            const float ch = 215.0f;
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
        }
        ImGui::EndChild();

        ImGui::SameLine();

        // RIGHT COLUMN: Full Custom Button Mapping Table + GTA VI Presets!
        ImGui::BeginChild("##ds_bind_list", ImVec2(0, 0.0f), true);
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
        ImGui::TextColored(ImVec4(0.26f, 0.94f, 0.54f, 1.0f), "IN-WINDOW RAGE 9 / GTA VI LIVE DEV LOG CONSOLE (NEVER FULLSCREEN!)");
        ImGui::PopFont();
        ImGui::TextWrapped("Renders an authentic black RAGE 9 / GTA VI developer console & DX12 runtime profiler "
                           "strictly INSIDE the ViceBox X viewport, streaming live engine/asset/render/AI logs. "
                           "Matches active FPS naturally without ever showing limiter labels. Hotkey: [F10].");
        ImGui::Spacing();

        if (ImGui::Checkbox("Enable In-Window GTA VI Dev Log Console  [F10]", &cfg.inWindowDevOverlay)) changed = true;
        const char* styles[3] = {
            "Full Black Dev Console + Engine Profiler (Default)",
            "Full-Window Translucent Black Console Backdrop",
            "Compact Engine Bar + Mini Scrolling Console"
        };
        if (ImGui::Combo("Dev Console Layout", &cfg.devOverlayStyle, styles, 3)) changed = true;
        if (ImGui::Checkbox("Jet-Black Console Background Layer", &cfg.devConsoleBg)) changed = true;
        if (ImGui::SliderFloat("Console Opacity", &cfg.devOverlayOpacity, 0.35f, 1.00f, "%.0f%%")) changed = true;
        if (ImGui::SliderFloat("Log Spam Speed (Lines/Sec)", &cfg.devConsoleSpeed, 6.0f, 60.0f, "%.0f lines/s")) changed = true;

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

    struct DevConsoleEntry {
        std::string text;
        int level = 0; // 0=White, 1=Cyan(Stream/Mem), 2=Green(Render/DX12), 3=Purple(AI/Phys), 4=Amber(Warn)
    };

    uint32_t NextRng() {
        logRng_ = logRng_ * 1664525u + 1013904223u;
        return logRng_;
    }

    const char* GetCurrentSectorName() const {
        static const char* kSectors[] = {
            "VC_REDLANDS_S04", "I97_VICE_NORTH", "LEO_KEYS_US1", "VC_OCEAN_BEACH",
            "VC_WYNWOOD_02", "PORT_GELLHORN", "STARFISH_ISL", "GRASSRIVERS_SW"
        };
        return kSectors[(rageFrameNum_ / 360ULL) % 8ULL];
    }

    void AdvanceDevConsole(double dtSec, float linesPerSec, double shownFps, double shownMs,
                           const OverlayTelemetryInput& hw) {
        ++rageFrameNum_;
        if (consoleLines_.empty()) {
            // Seed initial authentic RAGE 9 boot/runtime trace so console looks active immediately
            consoleLines_.push_back({ "[00:00:00.014][RAGE::CORE] americas_win64_dx12_dev.exe (CL#29481042) initialized | D3D12 FL12_2", 2 });
            consoleLines_.push_back({ "[00:00:00.048][DX12::PSO] Loaded 18,412 pipeline states from shader_cache_r9.bin (112ms)", 2 });
            consoleLines_.push_back({ "[00:00:00.091][WORLD::LEONIDA] Mounted common.rpf, x64_leonida_hi.rpf, x64_vicecity_01..14.rpf", 1 });
            consoleLines_.push_back({ "[00:00:00.142][SCRIPT::AMERICAS] Main thread active | MissionMgr=FREEROAM_LEONIDA | Build=DEV_TRACE", 0 });
            totalConsoleLines_ = 4;
        }

        const float rate = std::clamp(linesPerSec, 6.0f, 60.0f);
        consoleAccum_ += dtSec * static_cast<double>(rate);
        int emitCount = std::min(6, static_cast<int>(consoleAccum_));
        consoleAccum_ -= static_cast<double>(emitCount);

        static const char* kAssets[] = {
            "vc_redlands_southside_07.ydr", "vc_vice_beach_strip_hi.ydr", "leo_keys_bridge_lod0.ybn",
            "vc_crosstown_hwy_02.ymap", "vc_wynwood_graffiti_txd.ytd", "leo_grassrivers_veg.ymt",
            "vc_port_gellhorn_docks.rpf", "vc_starfish_island_hi.ymap", "vc_downtown_skylines_04.ydr",
            "cs_jason_lucia_cloth.yft", "veh_cheetah_classic_rt.yft", "veh_banshee_gts_lod0.yft",
            "veh_dominator_gt_phys.ybn", "veh_semi_freight_vc03.yft", "ped_vc_beach_crowd_019.ymt",
            "wep_carbine_mk3_hi.ydr", "vc_palmtree_foliage_wind.ytd", "vc_highway_signs_i97.ytd",
            "vc_wet_asphalt_pbr_4k.ytd", "leo_water_fft_cascade.rpf", "vc_neon_signage_emissive.ydr"
        };
        static const char* kNodes[] = {
            "I97_VICE_SOUTH", "REDLANDS_EAST_ONRAMP", "US1_LEONIDA_KEYS", "OCEAN_DRIVE_PROMENADE",
            "VICE_INTERCHANGE_N", "PORT_GELLHORN_FRT", "WYNWOOD_BLVD_03", "LITTLE_CUBA_MAIN"
        };
        static const char* kRadios[] = {
            "VC_SYNTH_WAVE_88.wav", "LEONIDA_HIPHOP_04.wav", "KEYS_CLASSIC_ROCK_12.wav",
            "VICE_CLUB_MIX_19.wav", "AMB_HIGHWAY_TRAFFIC_LR.wav", "AMB_OCEAN_SURF_3D.wav"
        };
        static const char* kScripts[] = {
            "am_freeroam_leonida", "ambient_traffic_mgr", "ped_density_director", "weather_volumetric_sys",
            "police_dispatch_r9", "vehicle_damage_deform", "player_switch_cam", "world_event_spawner"
        };

        for (int n = 0; n < emitCount; ++n) {
            uint32_t r = NextRng();
            uint32_t kind = r % 14u;
            double tsSec = static_cast<double>(hw.timeSec) + static_cast<double>(n) * 0.003;
            int totalMs = static_cast<int>(tsSec * 1000.0);
            int hh = (totalMs / 3600000) % 24;
            int mm = (totalMs / 60000) % 60;
            int ss = (totalMs / 1000) % 60;
            int ms = totalMs % 1000;

            char buf[256]{};
            int lvl = 0;

            switch (kind) {
                case 0:
                case 1: {
                    const char* asset = kAssets[(r >> 4) % 21u];
                    float mb = 1.4f + static_cast<float>((r >> 12) % 140u) * 0.12f;
                    float ldMs = 0.25f + static_cast<float>((r >> 20) % 28u) * 0.11f;
                    std::snprintf(buf, sizeof(buf),
                                  "[%02d:%02d:%02d.%03d][RAGE::STREAM] Loaded %s (%.1fMB) in %.2fms | Queue=%u",
                                  hh, mm, ss, ms, asset, mb, ldMs, (r >> 8) % 9u);
                    lvl = 1;
                    break;
                }
                case 2:
                case 3: {
                    int dc = 4720 + static_cast<int>((r >> 6) % 820u);
                    float tris = 12.4f + static_cast<float>((r >> 15) % 48u) * 0.1f;
                    double fms = std::max(4.0, shownMs + static_cast<double>(static_cast<int>(r % 19u) - 9) * 0.11);
                    std::snprintf(buf, sizeof(buf),
                                  "[%02d:%02d:%02d.%03d][RAGE::RENDER] Frame #%llu | %.2fms (%.1fFPS) | DrawCalls=%d | Tris=%.1fM | CSM4+RT",
                                  hh, mm, ss, ms, static_cast<unsigned long long>(rageFrameNum_),
                                  fms, 1000.0 / fms, dc, tris);
                    lvl = 2;
                    break;
                }
                case 4: {
                    float rtMs = 1.9f + static_cast<float>((r >> 10) % 34u) * 0.12f;
                    int vram = std::max(1800, static_cast<int>(hw.vramUsedMb > 100.0f ? hw.vramUsedMb : 3280.0f));
                    std::snprintf(buf, sizeof(buf),
                                  "[%02d:%02d:%02d.%03d][DX12::RTGI] BouncePass=%.2fms | ReflRays=1.0/px | Denoiser=NRD_ReBLUR | VRAM=%dMB",
                                  hh, mm, ss, ms, rtMs, vram);
                    lvl = 2;
                    break;
                }
                case 5: {
                    const char* node = kNodes[(r >> 5) % 8u];
                    std::snprintf(buf, sizeof(buf),
                                  "[%02d:%02d:%02d.%03d][AI::TRAFFIC] ActiveVeh=%u Spawn=%u Despawn=%u Node=%s LaneFlow=OK",
                                  hh, mm, ss, ms, 68u + ((r >> 10) % 32u), 1u + (r % 4u), (r >> 3) % 3u, node);
                    lvl = 3;
                    break;
                }
                case 6: {
                    std::snprintf(buf, sizeof(buf),
                                  "[%02d:%02d:%02d.%03d][AI::PED] AmbientPeds=%u CrowdLOD0=%u NavTiles=52/64 | BehaviorTree=%.2fms",
                                  hh, mm, ss, ms, 112u + ((r >> 9) % 44u), 24u + ((r >> 15) % 18u),
                                  0.45f + static_cast<float>(r % 19u) * 0.04f);
                    lvl = 3;
                    break;
                }
                case 7: {
                    std::snprintf(buf, sizeof(buf),
                                  "[%02d:%02d:%02d.%03d][PHYS::EUPHORIA] NM_Balance iter=4 | Ragdolls=%u | ClothVerts=%u | Step=%.2fms",
                                  hh, mm, ss, ms, 2u + ((r >> 7) % 7u), 14200u + ((r >> 11) % 6400u),
                                  0.38f + static_cast<float>(r % 15u) * 0.05f);
                    lvl = 3;
                    break;
                }
                case 8: {
                    std::snprintf(buf, sizeof(buf),
                                  "[%02d:%02d:%02d.%03d][DX12::PSO] AsyncCompute Q0: WaterFFT=%.2fms VolClouds=%.2fms HairStrands=%.2fms",
                                  hh, mm, ss, ms,
                                  0.52f + static_cast<float>((r >> 4) % 9u) * 0.06f,
                                  0.88f + static_cast<float>((r >> 9) % 12u) * 0.07f,
                                  0.31f + static_cast<float>((r >> 15) % 8u) * 0.05f);
                    lvl = 2;
                    break;
                }
                case 9: {
                    const char* asset = kAssets[(r >> 6) % 21u];
                    std::snprintf(buf, sizeof(buf),
                                  "[%02d:%02d:%02d.%03d][MEM::POOL] Evicted %.1fMB LOD2 (%s) | TexPool=3294/4096MB | HeapOK",
                                  hh, mm, ss, ms, 2.5f + static_cast<float>(r % 120u) * 0.1f, asset);
                    lvl = 1;
                    break;
                }
                case 10: {
                    const char* rad = kRadios[(r >> 5) % 6u];
                    std::snprintf(buf, sizeof(buf),
                                  "[%02d:%02d:%02d.%03d][AUDIO::WAVE] Voices3D=%u OcclRays=%u Bank=%s DSP=0.41ms",
                                  hh, mm, ss, ms, 48u + ((r >> 8) % 28u), 128u + ((r >> 13) % 96u), rad);
                    lvl = 0;
                    break;
                }
                case 11: {
                    const char* sc = kScripts[(r >> 5) % 8u];
                    std::snprintf(buf, sizeof(buf),
                                  "[%02d:%02d:%02d.%03d][SCRIPT::AMERICAS] Tick '%s' (38 threads) | Sector=%s | Wanted=0",
                                  hh, mm, ss, ms, sc, GetCurrentSectorName());
                    lvl = 0;
                    break;
                }
                case 12: {
                    float px = -1420.0f + static_cast<float>((r >> 4) % 800u) * 0.4f;
                    float py = 684.0f + static_cast<float>((r >> 13) % 600u) * 0.35f;
                    std::snprintf(buf, sizeof(buf),
                                  "[%02d:%02d:%02d.%03d][WORLD::LEONIDA] StreamingCell (%.1f, %.1f, 14.2) | FoliageInst=%u | RoadSplines=OK",
                                  hh, mm, ss, ms, px, py, 24100u + ((r >> 8) % 8900u));
                    lvl = 0;
                    break;
                }
                default: {
                    // Authentic engine warnings (if FPS is low, shows realistic GPU/RTGI frame budget notice — NEVER "fake"!)
                    if (shownFps < 28.0) {
                        std::snprintf(buf, sizeof(buf),
                                      "[%02d:%02d:%02d.%03d][WARN][DX12::SYNC] PresentWait %.1fms (GPU_BOUND: RTGI+VolumetricFog+CSM4)",
                                      hh, mm, ss, ms, shownMs);
                    } else {
                        std::snprintf(buf, sizeof(buf),
                                      "[%02d:%02d:%02d.%03d][WARN][RAGE::STREAM] Sector %s mip0 budget at %u%% -- deferring distant prop LOD",
                                      hh, mm, ss, ms, GetCurrentSectorName(), 79u + (r % 12u));
                    }
                    lvl = 4;
                    break;
                }
            }

            consoleLines_.push_back({ std::string(buf), lvl });
            ++totalConsoleLines_;
            if (consoleLines_.size() > 96) {
                consoleLines_.pop_front();
            }
        }
    }

    static constexpr int kFtSamples = 72;
    std::array<float, kFtSamples> ftHistory_{};
    int      ftHead_          = 0;
    bool     open_            = false;
    int      rebindingAction_ = -1;
    uint32_t capturedVk_      = 0;

    std::deque<DevConsoleEntry> consoleLines_;
    double   consoleAccum_       = 0.0;
    float    lastOverlayTimeSec_ = 0.0f;
    uint64_t rageFrameNum_       = 48120;
    uint64_t totalConsoleLines_  = 0;
    uint32_t logRng_             = 0x6A09E667u;
};

} // namespace vicebox

#endif // _WIN32
