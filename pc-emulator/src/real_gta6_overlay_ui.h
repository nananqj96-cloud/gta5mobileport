#pragma once

#ifdef _WIN32

#include "imgui.h"
#include "saas_theme.h"
#include "real_gta6_config.h"
#include "gpu_stream_compositor.h"
#include "kbm_controller.h"
#include "fg_model_store.h"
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

    void ClearConsole() {
        consoleLines_.clear();
        totalConsoleLines_ = 0;
    }

    void InjectCustomConsoleLine(const std::string& msg, int level = 4) {
        consoleLines_.push_back({ msg, level });
        ++totalConsoleLines_;
        if (consoleLines_.size() > 160) {
            consoleLines_.pop_front();
        }
    }

    /**
     * Renders the Customizable Rockstar GTA 6 / RAGE 9 Developer Overlay Studio HUD
     * strictly INSIDE Aetherix's viewport rect (NEVER fullscreen outside!).
     * Preserves the authentic jet-black RAGE 9 live console log ENABLED BY DEFAULT
     * unless explicitly toggled off in customization!
     */
    void RenderInWindowDevOverlay(const RealGta6OverlayConfig& cfg,
                                  const CompositorTelemetry& comp,
                                  const VirtualPadState& pad,
                                  const RecorderStatus& rec,
                                  const OverlayTelemetryInput& hw,
                                  float vpX, float vpY, float vpW, float vpH,
                                  ImFont* boldFont, ImFont* monoFont) {
        (void)rec;
        if (!cfg.inWindowDevOverlay || vpW < 240.0f || vpH < 180.0f) return;

        ImDrawList* dl = ImGui::GetForegroundDrawList();
        const ImVec2 clipMin(vpX, vpY);
        const ImVec2 clipMax(vpX + vpW, vpY + vpH);
        dl->PushClipRect(clipMin, clipMax, true);

        const float op = std::clamp(cfg.devOverlayOpacity, 0.35f, 1.0f);
        const float sc = std::clamp(cfg.devHudScale, 0.80f, 1.35f);
        auto col = [&](float r, float g, float b, float a) {
            return ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, std::clamp(a * op, 0.0f, 1.0f)));
        };
        auto colV = [&](ImVec4 v, float a) {
            return ImGui::ColorConvertFloat4ToU32(ImVec4(v.x, v.y, v.z, std::clamp(a * op, 0.0f, 1.0f)));
        };

        // Pick user-selected accent palette for Rockstar HUD chrome
        ImVec4 accentVec(0.24f, 0.86f, 0.98f, 1.0f); // 0: Rockstar Cyan
        if (cfg.devAccentPalette == 1)      accentVec = ImVec4(0.24f, 0.94f, 0.54f, 1.0f); // 1: RAGE Matrix Green
        else if (cfg.devAccentPalette == 2) accentVec = ImVec4(0.98f, 0.74f, 0.22f, 1.0f); // 2: BankRelease Amber
        else if (cfg.devAccentPalette == 3) accentVec = ImVec4(0.96f, 0.34f, 0.72f, 1.0f); // 3: Leonida Vice Pink
        else if (cfg.devAccentPalette == 4) accentVec = GetActiveTheme().accentPrimary;    // 4: Match SaaS Theme

        // Authentic reported FPS & frame time (matches active cadence naturally)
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
        if (!cfg.devConsolePaused) {
            AdvanceDevConsole(dtSec, cfg.devConsoleSpeed, shownFps, shownMs, hw);
        } else {
            ++rageFrameNum_;
        }

        // Authentic jet-black Rockstar terminal palette
        const ImU32 cTermBg   = col(0.010f, 0.012f, 0.017f, 0.92f);
        const ImU32 cTermBgDk = col(0.003f, 0.004f, 0.007f, 0.96f);
        const ImU32 cBorder   = colV(accentVec, 0.44f);
        const ImU32 cBorderDm = col(0.24f,  0.30f,  0.38f,  0.65f);
        const ImU32 cAccent   = colV(accentVec, 1.00f);
        const ImU32 cGreen    = col(0.24f,  0.94f,  0.54f,  1.00f);
        const ImU32 cCyan     = col(0.28f,  0.86f,  0.98f,  1.00f);
        const ImU32 cAmber    = col(0.98f,  0.76f,  0.22f,  1.00f);
        const ImU32 cRed      = col(0.98f,  0.32f,  0.34f,  1.00f);
        const ImU32 cPurple   = col(0.74f,  0.64f,  0.98f,  1.00f);
        const ImU32 cWhite    = col(0.93f,  0.95f,  0.98f,  0.98f);
        const ImU32 cDim      = col(0.56f,  0.63f,  0.72f,  0.92f);

        auto levelColor = [&](int lvl) -> ImU32 {
            switch (lvl) {
                case 1: return cCyan;   // RAGE::STREAM / RPF9 / MEM
                case 2: return cGreen;  // RAGE::RENDER / DX12 / PSO
                case 3: return cPurple; // AI DEBUG / BTREE / EUPHORIA
                case 4: return cAmber;  // [WARN] / [ASSERT]
                default: return cWhite; // WORLD / SCRIPT / RAG / AUDIO
            }
        };

        auto fpsColor = [&](double f) -> ImU32 {
            if (f >= 48.0) return cGreen;
            if (f >= 26.0) return cAmber;
            return cRed;
        };

        static const char* kBuildFlavors[4] = {
            "game_win64_bankrelease.exe",
            "game_win64_debug.exe",
            "game_win64_beta.exe",
            "GTA6_Win64_DX12.exe"
        };
        const char* buildExe = kBuildFlavors[std::clamp(cfg.devBuildFlavor, 0, 3)];

        const float edgePad = 10.0f;
        float leftY  = vpY + edgePad;
        float rightY = vpY + edgePad;

        // =====================================================================
        // MODULE 1: ROCKSTAR BUILD WATERMARK & CAPTURE STAMP (Americas_1)
        // =====================================================================
        if (cfg.devShowBuildStamp) {
            const float barH = 24.0f * sc;
            ImVec2 b0(vpX + edgePad, vpY + edgePad);
            ImVec2 b1(vpX + vpW - edgePad, vpY + edgePad + barH);
            dl->AddRectFilled(b0, b1, cTermBgDk, 4.0f);
            dl->AddRect(b0, b1, cBorder, 4.0f, 0, 1.0f);

            dl->AddCircleFilled(ImVec2(b0.x + 10.0f, b0.y + barH * 0.5f), 3.4f * sc, cAccent, 10);

            char stampL[220]{};
            std::snprintf(stampL, sizeof(stampL),
                          "%s  |  CL# 48291044  |  Americas_1  |  RAGE 9.4.12 (DX12 SM6.6)  |  %s",
                          buildExe, GetCurrentDistrictLabel());
            dl->AddText(monoFont, 11.0f * sc, ImVec2(b0.x + 20.0f, b0.y + (barH - 12.0f * sc) * 0.5f), cWhite, stampL);

            int blockedPopups = 3 + static_cast<int>((rageFrameNum_ / 240ULL) % 14ULL);
            char stampR[160]{};
            std::snprintf(stampR, sizeof(stampR),
                          "Blocked Popups (%d)  |  //gta6/dev_ng_live  |  [F10] Toggle  [U] Studio",
                          blockedPopups);
            ImVec2 rs = monoFont ? monoFont->CalcTextSizeA(10.5f * sc, 9999.0f, 0.0f, stampR) : ImGui::CalcTextSize(stampR);
            if (b1.x - rs.x - 10.0f > b0.x + 360.0f * sc) {
                dl->AddText(monoFont, 10.5f * sc, ImVec2(b1.x - rs.x - 10.0f, b0.y + (barH - 11.5f * sc) * 0.5f), cAmber, stampR);
            }

            leftY  += barH + 8.0f;
            rightY += barH + 8.0f;
        }

        // =====================================================================
        // MODULE 2: LIVE FPS, FRAMETIME OSCILLOSCOPE & HARDWARE TELEMETRY STRIP
        // =====================================================================
        const float leftColW = std::min(430.0f * sc, vpW * 0.44f);
        if (cfg.devShowPerfStrip) {
            const float boxH = 122.0f * sc;
            ImVec2 p0(vpX + edgePad, leftY);
            ImVec2 p1(p0.x + leftColW, p0.y + boxH);
            dl->AddRectFilled(p0, p1, cTermBg, 4.0f);
            dl->AddRect(p0, p1, cBorder, 4.0f, 0, 1.0f);
            dl->AddRectFilled(ImVec2(p0.x + 1.0f, p0.y + 1.0f), ImVec2(p1.x - 1.0f, p0.y + 20.0f * sc),
                              cTermBgDk, 3.0f, ImDrawFlags_RoundCornersTop);

            char pHdr[160]{};
            std::snprintf(pHdr, sizeof(pHdr), "RAGE9::PROFILER  //  FRAME #%llu  %s%s",
                          static_cast<unsigned long long>(rageFrameNum_),
                          cfg.frameGenEnabled ? "[FG 30->60] " : "",
                          cfg.reshadeEnabled ? "[RESHADE]" : "");
            dl->AddText(boldFont, 10.8f * sc, ImVec2(p0.x + 8.0f, p0.y + 3.5f * sc), cAccent, pHdr);

            char fpsTxt[48]{};
            std::snprintf(fpsTxt, sizeof(fpsTxt), "%.1f FPS", shownFps);
            dl->AddText(boldFont, 20.0f * sc, ImVec2(p0.x + 10.0f, p0.y + 23.0f * sc), fpsColor(shownFps), fpsTxt);

            char statsL1[160]{};
            std::snprintf(statsL1, sizeof(statsL1), "%.2f ms  |  %s DX12  |  DC: %d  |  %.1fM tris",
                          shownMs,
                          hw.resLabel.empty() ? "1920x1080" : hw.resLabel.c_str(),
                          4850 + static_cast<int>((rageFrameNum_ * 17ULL) % 640ULL),
                          12.8f + static_cast<float>((rageFrameNum_ % 29ULL)) * 0.1f);
            dl->AddText(monoFont, 10.5f * sc, ImVec2(p0.x + 108.0f * sc, p0.y + 25.0f * sc), cWhite, statsL1);

            std::string gpuShort = hw.gpuName.empty() ? "Direct3D 11 GPU" : hw.gpuName;
            if (gpuShort.size() > 19) gpuShort = gpuShort.substr(0, 17) + "..";
            char statsL2[160]{};
            std::snprintf(statsL2, sizeof(statsL2), "GPU %s %.0f%% (%.0fMB) | CPU %.0f%% | RAM %.1f/%.0fG",
                          gpuShort.c_str(), hw.gpuPct, hw.vramUsedMb, hw.cpuPct, hw.ramUsedGb, hw.ramTotalGb);
            dl->AddText(monoFont, 10.0f * sc, ImVec2(p0.x + 108.0f * sc, p0.y + 40.0f * sc), cDim, statsL2);

            const float gx0 = p0.x + 10.0f;
            const float gy0 = p0.y + 58.0f * sc;
            const float gw  = leftColW - 20.0f;
            const float gh  = 38.0f * sc;
            dl->AddRectFilled(ImVec2(gx0, gy0), ImVec2(gx0 + gw, gy0 + gh), col(0.0f, 0.0f, 0.0f, 0.94f), 2.0f);
            dl->AddRect(ImVec2(gx0, gy0), ImVec2(gx0 + gw, gy0 + gh), cBorderDm, 2.0f);
            const float maxMsScale = (shownMs > 42.0) ? 90.0f : 55.0f;
            float y60 = gy0 + gh - (16.67f / maxMsScale) * gh;
            float y30 = gy0 + gh - (33.33f / maxMsScale) * gh;
            dl->AddLine(ImVec2(gx0, y60), ImVec2(gx0 + gw, y60), col(0.24f, 0.94f, 0.54f, 0.26f), 1.0f);
            dl->AddLine(ImVec2(gx0, y30), ImVec2(gx0 + gw, y30), col(0.98f, 0.76f, 0.22f, 0.26f), 1.0f);

            for (int i = 1; i < kFtSamples; ++i) {
                int i0 = (ftHead_ + i - 1) % kFtSamples;
                int i1 = (ftHead_ + i) % kFtSamples;
                float x0 = gx0 + (static_cast<float>(i - 1) / static_cast<float>(kFtSamples - 1)) * gw;
                float x1 = gx0 + (static_cast<float>(i)     / static_cast<float>(kFtSamples - 1)) * gw;
                float v0 = std::clamp(ftHistory_[i0], 3.0f, maxMsScale);
                float v1 = std::clamp(ftHistory_[i1], 3.0f, maxMsScale);
                dl->AddLine(ImVec2(x0, gy0 + gh - (v0 / maxMsScale) * gh),
                            ImVec2(x1, gy0 + gh - (v1 / maxMsScale) * gh),
                            fpsColor(shownFps), 1.4f);
            }

            char pipeLine[160]{};
            std::snprintf(pipeLine, sizeof(pipeLine),
                          "RTGI: ON (NRD_ReBLUR)  |  GPU Pipe: %.2fms  |  %s  |  Sector: %s",
                          comp.gpuPipelineMs > 0.01 ? comp.gpuPipelineMs : 0.84,
                          comp.showingGenFrame ? "FRAME: INTERP-GEN" : "FRAME: NATIVE",
                          GetCurrentSectorName());
            dl->AddText(monoFont, 10.0f * sc, ImVec2(p0.x + 10.0f, p0.y + 101.0f * sc), cCyan, pipeLine);

            leftY += boxH + 7.0f;
        }

        // =====================================================================
        // MODULE 3: LEONIDA COORDINATES & LAW ENFORCEMENT / WANTED DEBUG
        // =====================================================================
        if (cfg.devShowCoordsWanted && leftY + 82.0f * sc < vpY + vpH - 40.0f) {
            const float boxH = 78.0f * sc;
            ImVec2 c0(vpX + edgePad, leftY);
            ImVec2 c1(c0.x + leftColW, c0.y + boxH);
            dl->AddRectFilled(c0, c1, cTermBg, 4.0f);
            dl->AddRect(c0, c1, cBorderDm, 4.0f, 0, 1.0f);
            dl->AddRectFilled(ImVec2(c0.x + 1.0f, c0.y + 1.0f), ImVec2(c1.x - 1.0f, c0.y + 18.0f * sc),
                              cTermBgDk, 3.0f, ImDrawFlags_RoundCornersTop);

            dl->AddText(boldFont, 10.2f * sc, ImVec2(c0.x + 8.0f, c0.y + 3.0f * sc), cAccent,
                        "WORLD::COORDS & WANTED RECOGNITION DEBUG");

            float px = 1842.6f + std::sin(hw.timeSec * 0.22f) * 34.5f;
            float py = -2194.2f + std::cos(hw.timeSec * 0.17f) * 28.0f;
            float pz = 14.8f + std::sin(hw.timeSec * 0.11f) * 0.4f;
            float hdg = std::fmod(247.4f + hw.timeSec * 4.5f, 360.0f);
            if (hdg < 0.0f) hdg += 360.0f;

            char l1[160]{};
            std::snprintf(l1, sizeof(l1), "POS: X %+.2f  Y %+.2f  Z %+.2f  |  HDG %05.1f deg  |  FOV 54.0",
                          px, py, pz, hdg);
            dl->AddText(monoFont, 10.4f * sc, ImVec2(c0.x + 8.0f, c0.y + 23.0f * sc), cWhite, l1);

            char l2[160]{};
            std::snprintf(l2, sizeof(l2), "ZONE: %s  |  Weather: CLEAR_HUMID (Acc: 0.14)",
                          GetCurrentDistrictLabel());
            dl->AddText(monoFont, 10.2f * sc, ImVec2(c0.x + 8.0f, c0.y + 40.0f * sc), cCyan, l2);

            const bool wantedPulse = ((rageFrameNum_ / 600ULL) % 5ULL) == 4ULL;
            char l3[160]{};
            std::snprintf(l3, sizeof(l3), "WANTED: %s | ClothingID: 0x4A1F (%s) | FaceRec: %d%% | Plate: %s",
                          wantedPulse ? "1* SEARCH" : "0* CLEAR",
                          wantedPulse ? "FLAGGED" : "UNKNOWN",
                          wantedPulse ? 42 : 0,
                          wantedPulse ? "BOLO" : "CLEAN");
            dl->AddText(monoFont, 10.2f * sc, ImVec2(c0.x + 8.0f, c0.y + 57.0f * sc),
                        wantedPulse ? cAmber : cGreen, l3);

            leftY += boxH + 7.0f;
        }

        // =====================================================================
        // MODULE 4: RAGE 9 ENGINE POOLS & RPF9 STREAMING PROFILER
        // =====================================================================
        if (cfg.devShowRagePools && leftY + 98.0f * sc < vpY + vpH - 40.0f) {
            const float boxH = 104.0f * sc;
            ImVec2 r0(vpX + edgePad, leftY);
            ImVec2 r1(r0.x + leftColW, r0.y + boxH);
            dl->AddRectFilled(r0, r1, cTermBg, 4.0f);
            dl->AddRect(r0, r1, cBorderDm, 4.0f, 0, 1.0f);
            dl->AddRectFilled(ImVec2(r0.x + 1.0f, r0.y + 1.0f), ImVec2(r1.x - 1.0f, r0.y + 18.0f * sc),
                              cTermBgDk, 3.0f, ImDrawFlags_RoundCornersTop);
            dl->AddText(boldFont, 10.2f * sc, ImVec2(r0.x + 8.0f, r0.y + 3.0f * sc), cPurple,
                        "RAGE9::POOLS  //  RPF9 & scrThread HEAP MONITOR");

            struct PoolMetric { const char* name; int used; int maxVal; ImU32 barCol; };
            const int pedU = 114 + static_cast<int>((rageFrameNum_ / 31ULL) % 34ULL);
            const int vehU = 74  + static_cast<int>((rageFrameNum_ / 23ULL) % 26ULL);
            const int scrU = 42  + static_cast<int>((rageFrameNum_ / 71ULL) % 11ULL);
            const int texU = std::clamp(static_cast<int>(hw.vramUsedMb > 200.0f ? hw.vramUsedMb : 3180.0f), 800, 3980);
            PoolMetric pools[4] = {
                { "CPed / CVehicle", pedU + vehU, 512,  cGreen  },
                { "RPF9 StreamHeap", 2840 + static_cast<int>((rageFrameNum_ / 19ULL) % 320ULL), 4096, cCyan   },
                { "TTPF TexturePool",texU,        4096, cAmber  },
                { "scrThread Fibers",scrU,        128,  cPurple }
            };
            float py = r0.y + 23.0f * sc;
            for (const auto& pm : pools) {
                float frac = std::clamp(static_cast<float>(pm.used) / static_cast<float>(pm.maxVal), 0.0f, 1.0f);
                char pTxt[64]{};
                std::snprintf(pTxt, sizeof(pTxt), "%-16s %4d/%4d", pm.name, pm.used, pm.maxVal);
                dl->AddText(monoFont, 10.0f * sc, ImVec2(r0.x + 8.0f, py), cWhite, pTxt);
                float bx0 = r0.x + 196.0f * sc;
                float bx1 = r1.x - 10.0f;
                if (bx1 > bx0 + 30.0f) {
                    dl->AddRectFilled(ImVec2(bx0, py + 2.0f), ImVec2(bx1, py + 11.0f * sc), col(0.06f, 0.08f, 0.12f, 0.90f), 2.0f);
                    dl->AddRectFilled(ImVec2(bx0, py + 2.0f), ImVec2(bx0 + (bx1 - bx0) * frac, py + 11.0f * sc), pm.barCol, 2.0f);
                }
                py += 19.0f * sc;
            }
            leftY += boxH + 7.0f;
        }

        // =====================================================================
        // RIGHT COLUMN: AUTHENTIC ROCKSTAR GTA 6 "AI DEBUG" + WORLD EVENTS + RAG
        // =====================================================================
        const float rightColW = std::min(338.0f * sc, vpW * 0.36f);
        const float rightX    = vpX + vpW - rightColW - edgePad;

        // MODULE 5: AUTHENTIC ROCKSTAR GTA 6 "AI DEBUG" SUBSYSTEM INSPECTOR
        if (cfg.devShowAiDebug && vpW >= 680.0f) {
            static const char* kAiModules[] = {
                "AIBehaviour",
                "AIMemory / Blackboard",
                "BTree (AiMultithreading)",
                "Combat Director",
                "CoverBlackboard",
                "AwarenessComponent",
                "EOIPerception / FOV",
                "EmotionalLocoRequests",
                "DynamicMapScenes",
                "EventScriptQueue",
                "PrioritizedClipSetStreaming",
                "WeaponControlGraph_Upperbody",
                "WeatherAccumulationInfo"
            };
            const int showRows = 9;
            const float rowH = 14.5f * sc;
            const float boxH = 24.0f * sc + showRows * rowH + 22.0f * sc;
            ImVec2 a0(rightX, rightY);
            ImVec2 a1(rightX + rightColW, rightY + boxH);
            dl->AddRectFilled(a0, a1, cTermBg, 4.0f);
            dl->AddRect(a0, a1, cBorder, 4.0f, 0, 1.0f);
            dl->AddRectFilled(ImVec2(a0.x + 1.0f, a0.y + 1.0f), ImVec2(a1.x - 1.0f, a0.y + 20.0f * sc),
                              cTermBgDk, 3.0f, ImDrawFlags_RoundCornersTop);
            dl->AddText(boldFont, 10.6f * sc, ImVec2(a0.x + 8.0f, a0.y + 3.5f * sc), cAccent,
                        "ROCKSTAR::AI DEBUG  [LIVE SUBSYSTEMS]");

            const int startIdx = static_cast<int>((rageFrameNum_ / 180ULL) % 5ULL);
            float ay = a0.y + 24.0f * sc;
            for (int i = 0; i < showRows; ++i) {
                int idx = (startIdx + i) % 13;
                float msTick = 0.08f + static_cast<float>((idx * 7 + (rageFrameNum_ / 13ULL)) % 24ULL) * 0.025f;
                bool busy = (msTick > 0.52f);
                dl->AddCircleFilled(ImVec2(a0.x + 12.0f, ay + 5.5f * sc), 2.8f * sc, busy ? cAmber : cGreen, 8);
                dl->AddText(monoFont, 10.2f * sc, ImVec2(a0.x + 21.0f, ay), cWhite, kAiModules[idx]);
                char msBuf[24]{};
                std::snprintf(msBuf, sizeof(msBuf), "%.2fms", msTick);
                ImVec2 msSz = monoFont ? monoFont->CalcTextSizeA(10.0f * sc, 999.0f, 0.0f, msBuf) : ImGui::CalcTextSize(msBuf);
                dl->AddText(monoFont, 10.0f * sc, ImVec2(a1.x - msSz.x - 8.0f, ay), busy ? cAmber : cDim, msBuf);
                ay += rowH;
            }
            dl->AddLine(ImVec2(a0.x + 6.0f, a1.y - 19.0f * sc), ImVec2(a1.x - 6.0f, a1.y - 19.0f * sc), cBorderDm, 1.0f);
            char aiFoot[96]{};
            std::snprintf(aiFoot, sizeof(aiFoot), "ActivePeds: %d | CombatSlots: 4/12 | NavMesh: OK",
                          118 + static_cast<int>((rageFrameNum_ / 41ULL) % 24ULL));
            dl->AddText(monoFont, 9.8f * sc, ImVec2(a0.x + 8.0f, a1.y - 15.0f * sc), cPurple, aiFoot);

            rightY += boxH + 7.0f;
        }

        // MODULE 6: AUTHENTIC ROCKSTAR GTA 6 WORLD EVENT RULE EVALUATOR (Passing / NotPassing)
        if (cfg.devShowWorldEvents && vpW >= 680.0f && rightY + 115.0f * sc < vpY + vpH - 40.0f) {
            struct EventRule { const char* name; bool passing; };
            const bool isLucia = ((rageFrameNum_ / 480ULL) % 2ULL) == 0ULL;
            const bool inVeh   = ((rageFrameNum_ / 310ULL) % 3ULL) == 1ULL;
            const bool wanted  = ((rageFrameNum_ / 600ULL) % 5ULL) == 4ULL;
            EventRule rules[6] = {
                { isLucia ? "isPlayableCharacter (PlayerLucia)" : "isPlayableCharacter (PlayerJason)", true },
                { "isWantedRule (HeatLevel == 0)",          !wanted },
                { "isInDistrict (Leonida_ActiveCell)",       true   },
                { "canTriggerDynamicMapScene",               true   },
                { "isClipSetStreamed (Prioritized)",         true   },
                { "isPlayerInVehicle (TransportAnim)",       inVeh  }
            };
            const float rowH = 14.5f * sc;
            const float boxH = 24.0f * sc + 6 * rowH + 6.0f * sc;
            ImVec2 w0(rightX, rightY);
            ImVec2 w1(rightX + rightColW, rightY + boxH);
            dl->AddRectFilled(w0, w1, cTermBg, 4.0f);
            dl->AddRect(w0, w1, cBorderDm, 4.0f, 0, 1.0f);
            dl->AddRectFilled(ImVec2(w0.x + 1.0f, w0.y + 1.0f), ImVec2(w1.x - 1.0f, w0.y + 20.0f * sc),
                              cTermBgDk, 3.0f, ImDrawFlags_RoundCornersTop);
            dl->AddText(boldFont, 10.4f * sc, ImVec2(w0.x + 8.0f, w0.y + 3.5f * sc), cAmber,
                        "WORLD EVENT RULE EVALUATOR");

            float wy = w0.y + 24.0f * sc;
            for (const auto& rl : rules) {
                dl->AddText(monoFont, 10.0f * sc, ImVec2(w0.x + 8.0f, wy), cWhite, rl.name);
                const char* stLbl = rl.passing ? "Passing" : "NotPassing";
                ImVec2 stSz = monoFont ? monoFont->CalcTextSizeA(10.0f * sc, 999.0f, 0.0f, stLbl) : ImGui::CalcTextSize(stLbl);
                dl->AddText(monoFont, 10.0f * sc, ImVec2(w1.x - stSz.x - 8.0f, wy), rl.passing ? cGreen : cRed, stLbl);
                wy += rowH;
            }
            rightY += boxH + 7.0f;
        }

        // MODULE 7: ROCKSTAR RAG BANK (-rag) & LIVE DUALSENSE INPUT TELEMETRY
        if (cfg.devShowRagInput && vpW >= 680.0f && rightY + 78.0f * sc < vpY + vpH - 40.0f) {
            const float boxH = 74.0f * sc;
            ImVec2 g0(rightX, rightY);
            ImVec2 g1(rightX + rightColW, rightY + boxH);
            dl->AddRectFilled(g0, g1, cTermBg, 4.0f);
            dl->AddRect(g0, g1, cBorderDm, 4.0f, 0, 1.0f);
            dl->AddRectFilled(ImVec2(g0.x + 1.0f, g0.y + 1.0f), ImVec2(g1.x - 1.0f, g0.y + 18.0f * sc),
                              cTermBgDk, 3.0f, ImDrawFlags_RoundCornersTop);
            dl->AddText(boldFont, 10.2f * sc, ImVec2(g0.x + 8.0f, g0.y + 3.0f * sc), cCyan,
                        "RAG BANK (-rag)  //  LIVE INPUT VECTOR");

            char r1[128]{};
            std::snprintf(r1, sizeof(r1), "L-Stick (%+5.2f,%+5.2f) | R-Stick (%+5.2f,%+5.2f)",
                          pad.lx, pad.ly, pad.rx, pad.ry);
            dl->AddText(monoFont, 10.0f * sc, ImVec2(g0.x + 8.0f, g0.y + 23.0f * sc), cWhite, r1);

            char r2[128]{};
            std::snprintf(r2, sizeof(r2), "L2: %3.0f%%  R2: %3.0f%%  |  MouseLock: %s  |  ViGEm: %s",
                          pad.l2 * 100.0f, pad.r2 * 100.0f,
                          pad.mouseLocked ? "ON" : "OFF",
                          pad.vigemInstalled ? "DS4" : "BRIDGE");
            dl->AddText(monoFont, 10.0f * sc, ImVec2(g0.x + 8.0f, g0.y + 40.0f * sc), cGreen, r2);

            dl->AddText(monoFont, 9.8f * sc, ImVec2(g0.x + 8.0f, g0.y + 56.0f * sc), cDim,
                        "RAG: TimeScale 1.00 | GodMode OFF | FreeCam OFF");
            rightY += boxH + 7.0f;
        }

        // =====================================================================
        // MODULE 8 (DEFAULT ON!): PRESERVED JET-BLACK RAGE 9 LIVE CONSOLE LOG
        // Stays active by default unless explicitly closed in Dev Overlay customization!
        // =====================================================================
        if (cfg.devShowConsoleLog && vpH >= 220.0f) {
            const int   visLines = std::clamp(cfg.devConsoleLines, 4, 24);
            const float lineH    = 14.0f * sc;
            const float hdrH     = 21.0f * sc;
            const float maxConsH = std::max(96.0f, vpH * 0.48f);
            const float consH    = std::min(maxConsH, hdrH + visLines * lineH + 10.0f);

            float cx0 = vpX + edgePad;
            float cy0 = vpY + vpH - consH - edgePad;
            float cw  = std::min(760.0f * sc, vpW - edgePad * 2.0f);

            switch (std::clamp(cfg.devConsoleDock, 0, 4)) {
                case 0: // Bottom-Left (avoids overlapping right AI panels)
                    cx0 = vpX + edgePad;
                    cw  = (vpW >= 1040.0f) ? std::min(vpW - rightColW - edgePad * 3.0f, 760.0f * sc) : (vpW - edgePad * 2.0f);
                    cy0 = vpY + vpH - consH - edgePad;
                    break;
                case 1: // Top-Left (below Perf/Coords stack)
                    cx0 = vpX + edgePad;
                    cw  = std::min(680.0f * sc, vpW - edgePad * 2.0f);
                    cy0 = std::min(leftY, vpY + vpH - consH - edgePad);
                    break;
                case 2: // Bottom-Right
                    cw  = std::min(680.0f * sc, vpW - edgePad * 2.0f);
                    cx0 = vpX + vpW - cw - edgePad;
                    cy0 = vpY + vpH - consH - edgePad;
                    break;
                case 3: // Top-Right (below AI/Events stack)
                    cw  = std::min(620.0f * sc, vpW - edgePad * 2.0f);
                    cx0 = vpX + vpW - cw - edgePad;
                    cy0 = std::min(rightY, vpY + vpH - consH - edgePad);
                    break;
                case 4: // Bottom-Full-Width Terminal
                default:
                    cx0 = vpX + edgePad;
                    cw  = vpW - edgePad * 2.0f;
                    cy0 = vpY + vpH - consH - edgePad;
                    break;
            }

            if (cfg.devConsoleBg) {
                dl->AddRectFilled(ImVec2(cx0, cy0), ImVec2(cx0 + cw, cy0 + consH),
                                  col(0.004f, 0.005f, 0.008f, 0.94f), 4.0f);
                dl->AddRect(ImVec2(cx0, cy0), ImVec2(cx0 + cw, cy0 + consH), cBorder, 4.0f, 0, 1.0f);
            }
            dl->AddRectFilled(ImVec2(cx0 + 1.0f, cy0 + 1.0f), ImVec2(cx0 + cw - 1.0f, cy0 + hdrH),
                              cTermBgDk, 3.0f, ImDrawFlags_RoundCornersTop);
            dl->AddLine(ImVec2(cx0, cy0 + hdrH), ImVec2(cx0 + cw, cy0 + hdrH), cBorderDm, 1.0f);

            static const char* kFilterNames[5] = { "ALL", "RAGE/DX12", "AI/BTREE", "STREAM/WORLD", "WARN/ASSERT" };
            char conHdr[220]{};
            std::snprintf(conHdr, sizeof(conHdr),
                          "RAGE9::CONSOLE [%s]  //  %s%s  (%llu lines)  [F10 Hide | U Customize]",
                          buildExe,
                          kFilterNames[std::clamp(cfg.devConsoleFilter, 0, 4)],
                          cfg.devConsolePaused ? " · PAUSED" : "",
                          static_cast<unsigned long long>(totalConsoleLines_));
            dl->AddText(monoFont, 10.6f * sc, ImVec2(cx0 + 8.0f, cy0 + 4.0f * sc), cGreen, conHdr);

            std::vector<int> filteredIdx;
            filteredIdx.reserve(consoleLines_.size());
            const int flt = std::clamp(cfg.devConsoleFilter, 0, 4);
            for (int i = 0; i < static_cast<int>(consoleLines_.size()); ++i) {
                int lvl = consoleLines_[i].level;
                bool keep = (flt == 0) ||
                            (flt == 1 && (lvl == 2 || lvl == 0)) ||
                            (flt == 2 && lvl == 3) ||
                            (flt == 3 && (lvl == 1 || lvl == 0)) ||
                            (flt == 4 && lvl == 4);
                if (keep) filteredIdx.push_back(i);
            }

            dl->PushClipRect(ImVec2(cx0 + 4.0f, cy0 + hdrH + 2.0f), ImVec2(cx0 + cw - 4.0f, cy0 + consH - 4.0f), true);
            const int maxLines = std::max(3, std::min(visLines, static_cast<int>((consH - hdrH - 6.0f) / lineH)));
            const int total = static_cast<int>(filteredIdx.size());
            const int first = std::max(0, total - maxLines);
            float ly = cy0 + hdrH + 4.0f;
            for (int i = first; i < total; ++i) {
                const auto& entry = consoleLines_[filteredIdx[i]];
                dl->AddText(monoFont, 10.8f * sc, ImVec2(cx0 + 8.0f, ly), levelColor(entry.level),
                            entry.text.c_str());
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
            const SaasTheme& thPill = GetActiveTheme();
            ImVec2 sz = monoFont ? monoFont->CalcTextSizeA(11.5f, 9999.0f, 0.0f, hint.c_str()) : ImGui::CalcTextSize(hint.c_str());
            float pw = std::min(vpW - 24.0f, sz.x + 22.0f);
            float px = vpX + vpW - pw - 12.0f;
            float py = vpY + vpH - 32.0f;
            dl->AddRectFilled(ImVec2(px, py), ImVec2(px + pw, py + 23.0f),
                              ImGui::ColorConvertFloat4ToU32(ImVec4(thPill.bgVoidTop.x, thPill.bgVoidTop.y, thPill.bgVoidTop.z, 0.86f)), 11.0f);
            dl->AddRect(ImVec2(px, py), ImVec2(px + pw, py + 23.0f),
                        ImGui::ColorConvertFloat4ToU32(ImVec4(thPill.accentPrimary.x, thPill.accentPrimary.y, thPill.accentPrimary.z, 0.52f)), 11.0f);
            dl->AddText(monoFont, 11.5f, ImVec2(px + 11.0f, py + 5.0f),
                        ImGui::ColorConvertFloat4ToU32(thPill.textPrimary), hint.c_str());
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

        // Theme-aware backdrop veil strictly inside the ViceBox X viewport
        const SaasTheme& th = GetActiveTheme();
        // Must be the BACKGROUND draw list: the foreground list renders above every window and was greying out the menu itself.
        ImDrawList* bgDl = ImGui::GetBackgroundDrawList();
        bgDl->AddRectFilled(ImVec2(vpX, vpY), ImVec2(vpX + vpW, vpY + vpH),
                            ImGui::ColorConvertFloat4ToU32(ImVec4(th.bgVoidTop.x, th.bgVoidTop.y, th.bgVoidTop.z, 0.56f)));

        const float modalW = std::clamp(vpW - 44.0f, 700.0f, 1000.0f);
        const float modalH = std::clamp(vpH - 38.0f, 460.0f, 660.0f);
        const float mx = vpX + (vpW - modalW) * 0.5f;
        const float my = vpY + (vpH - modalH) * 0.5f;

        ImGui::SetNextWindowPos(ImVec2(mx, my), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(modalW, modalH), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(th.surfaceBase.x, th.surfaceBase.y, th.surfaceBase.z, 0.97f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(th.accentPrimary.x, th.accentPrimary.y, th.accentPrimary.z, 0.72f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.4f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 14.0f));

        ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse;
        if (ImGui::Begin("##ViceBoxUKeyOverlay", nullptr, flags)) {
            // Sleek SaaS top gradient accent bar
            ImDrawList* mdl = ImGui::GetWindowDrawList();
            mdl->AddRectFilledMultiColor(
                ImVec2(mx + 14.0f, my + 1.0f), ImVec2(mx + modalW - 14.0f, my + 3.0f),
                ImGui::ColorConvertFloat4ToU32(th.accentPrimary),
                ImGui::ColorConvertFloat4ToU32(th.accentSecondary),
                ImGui::ColorConvertFloat4ToU32(th.accentTertiary),
                ImGui::ColorConvertFloat4ToU32(th.accentPrimary));

            // Header row
            ImGui::PushFont(boldFont);
            ImGui::TextColored(th.textPrimary,
                               cfg.pcPortShowcaseMode
                                   ? "GTA VI PC PORT  /  CONTROL CENTER  [U]"
                                   : "AETHERIX  /  REAL GTA 6 CONTROL CENTER  [U]");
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
                quickToggle("fg", "Frame Gen", cfg.frameGenEnabled, ImVec4(0.10f, 0.56f, 0.44f, 1.0f));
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
            // Immediate access to the actual compositor fill mode, without hunting through tabs.
            const bool fillWindow = cfg.aspectStretchMode == 0;
            ImGui::PushStyleColor(ImGuiCol_Button, fillWindow ? ImVec4(0.12f, 0.56f, 0.72f, 1.0f) : ImVec4(0.10f, 0.11f, 0.22f, 0.96f));
            if (ImGui::Button(fillWindow ? "STRETCH TO FILL: ON" : "STRETCH TO FILL: OFF", ImVec2(220.0f, 30.0f))) {
                cfg.ApplyAspectPreset(fillWindow ? 0 : 1);
                changed = true;
            }
            ImGui::PopStyleColor();
            ImGui::SameLine();
            ImGui::TextDisabled("Fills viewport; may distort image. More controls in Stretch tab.");
            if (!comp.capturing) ImGui::TextColored(ImVec4(1.0f, 0.68f, 0.36f, 1.0f),
                "Stretch requires compositor capture; unavailable in direct-window fallback.");

            ImGui::Spacing();

            // 6 Clean Sub-Tabs
            if (ImGui::BeginTabBar("##UOverlayTabs")) {
                if (ImGui::BeginTabItem("  Minecraft Mouse & KBM  ")) {
                    changed |= RenderKbmTab(cfg, kbm, boldFont, monoFont);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("  Frame Gen  ")) {
                    changed |= RenderFrameGenTab(cfg, comp, boldFont, monoFont);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("  ReShade FX  ")) {
                    changed |= RenderReshadeTab(cfg, boldFont, monoFont);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("  Aspect Ratio & Stretch  ")) {
                    changed |= RenderAspectRatioTab(cfg, comp, boldFont, monoFont);
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("  Dev Overlay Studio  ")) {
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
        if (ImGui::Checkbox("Enable Smooth Mouse & Keyboard Look (v2)", &cfg.kbmEnabled)) changed = true;
        ImGui::SameLine(370.0f);
        if (ImGui::Checkbox("Click Game to Lock & Hide Cursor ([Esc] unlocks)", &cfg.kbmAutoCaptureMouse)) changed = true;

        ImGui::TextWrapped("%s Esc releases the mouse; F8 toggles capture. Alt-Tab remains available.",
                           cfg.kbmAutoCaptureMouse ? "Click the game to capture the mouse." : "Click-to-capture is off; press F8 to capture.");
        ImGui::Text("Mouse capture: %s | Raw mouse packets while captured: %llu", pad.mouseLocked ? "ON" : "OFF", kbm.RawMousePackets());
        if (kbm.MouseCaptureError()) ImGui::TextWrapped("Mouse capture failed (Windows error %lu).", static_cast<unsigned long>(kbm.MouseCaptureError()));
        if (!kbm.IsRawInputReady()) {
            ImGui::TextWrapped("Raw mouse input registration failed (Windows error %lu); mouse look cannot work.",
                               static_cast<unsigned long>(kbm.RawInputError()));
        }

        // Prominent 1-Click ViGEmBus Callout when not yet installed (explains WHY this makes turning 100% analog smooth!)
        if (!pad.vigemInstalled) {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.14f, 0.07f, 0.26f, 0.92f));
            ImGui::BeginChild("##vigem_cta", ImVec2(0.0f, 64.0f), true);
            ImGui::PushFont(boldFont);
            ImGui::TextColored(ImVec4(0.76f, 0.88f, 1.0f, 1.0f),
                               "RECOMMENDED FOR SILKY 360-DEGREE ANALOG MOUSE LOOK (ZERO SNAPPING):");
            ImGui::PopFont();
            ImGui::TextColored(ImVec4(0.78f, 0.82f, 0.96f, 0.92f),
                               "Install signed ViGEmBus v1.22.0 in 1 click (~4 sec) so Real GTA 6 gets a true analog right-stick!");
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
                               "ACTIVE: %s", pad.backendStatus.c_str());
            ImGui::PopFont();
        }

        // Backend selector + install feedback
        ImGui::SetNextItemWidth(290.0f);
        const char* backends[3] = {
            "Auto (ViGEmBus 360 Analog if installed)",
            "Built-In 60Hz Sigma-Delta Fallback",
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
            // Smooth Two-Stage Mouse Sensitivity & Feel Presets RIGHT AT THE TOP
            ImGui::PushFont(boldFont);
            ImGui::TextColored(ImVec4(0.54f, 0.88f, 1.0f, 1.0f), "SMOOTH ANALOG MOUSE LOOK (v2 ENGINE)");
            ImGui::PopFont();

            float sensPct = cfg.mouseMasterSens * 100.0f;
            if (ImGui::SliderFloat("Master Sensitivity", &sensPct, 10.0f, 600.0f, "%.0f%%")) {
                cfg.mouseMasterSens = std::clamp(sensPct / 100.0f, 0.10f, 6.00f);
                changed = true;
            }
            if (ImGui::SmallButton("Silky Natural")) {
                cfg.mouseMasterSens = 1.00f; cfg.mouseSensX = 1.00f; cfg.mouseSensY = 0.85f;
                cfg.mouseCurve = 1.12f; cfg.mouseDeadzone = 0.14f; cfg.mouseSmoothing = 0.30f;
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Precision Aim")) {
                cfg.mouseMasterSens = 0.75f; cfg.mouseSensX = 1.00f; cfg.mouseSensY = 0.80f;
                cfg.mouseCurve = 1.30f; cfg.mouseDeadzone = 0.10f; cfg.mouseSmoothing = 0.40f;
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Balanced Fast")) {
                cfg.mouseMasterSens = 1.45f; cfg.mouseSensX = 1.00f; cfg.mouseSensY = 0.90f;
                cfg.mouseCurve = 1.05f; cfg.mouseDeadzone = 0.14f; cfg.mouseSmoothing = 0.22f;
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("High DPI")) {
                cfg.mouseMasterSens = 0.55f; cfg.mouseSensX = 1.00f; cfg.mouseSensY = 0.85f;
                cfg.mouseCurve = 1.20f; cfg.mouseDeadzone = 0.10f; cfg.mouseSmoothing = 0.32f;
                changed = true;
            }

            if (ImGui::SliderFloat("Horizontal Ratio (X)", &cfg.mouseSensX, 0.25f, 3.00f, "%.2fx")) changed = true;
            if (ImGui::SliderFloat("Vertical Ratio (Y)", &cfg.mouseSensY, 0.25f, 3.00f, "%.2fx")) changed = true;
            if (ImGui::SliderFloat("ADS Aim Slowdown", &cfg.mouseAdsMult, 0.20f, 1.20f, "%.2fx")) changed = true;
            if (ImGui::SliderFloat("Response Curve", &cfg.mouseCurve, 0.50f, 2.00f, "%.2f (1.15=Smooth)")) changed = true;
            if (ImGui::SliderFloat("Soft Anti-Deadzone", &cfg.mouseDeadzone, 0.00f, 0.35f, "%.2f")) changed = true;
            if (ImGui::SliderFloat("Smoothing", &cfg.mouseSmoothing, 0.00f, 1.00f, "%.2f")) changed = true;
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
    static int CurrentMonitorRefreshHz() {
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1) {
            return static_cast<int>(dm.dmDisplayFrequency);
        }
        return 60;
    }

    bool RenderFrameGenTab(RealGta6OverlayConfig& cfg, const CompositorTelemetry& comp,
                           ImFont* boldFont, ImFont* monoFont) {
        bool changed = false;
        ImGui::BeginChild("##fg_scroll", ImVec2(0, 0), false);

        ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(0.18f, 0.96f, 0.56f, 1.0f),
                           "FRAME GENERATION  -  TARGET 60 TO 320 FPS (GTX 1050 OPTIMIZED)");
        ImGui::PopFont();
        ImGui::TextWrapped("Generates smooth intermediate motion-compensated frames directly on your GPU using lightweight "
                           "block-matching SAD optical flow + static HUD protection (~0.5 - 1.2ms on a GTX 1050).");
        ImGui::Spacing();

        if (ImGui::Checkbox("Enable Frame Generation", &cfg.frameGenEnabled)) changed = true;
        ImGui::SameLine(340.0f);
        ImGui::PushFont(monoFont);
        ImGui::TextColored(ImVec4(0.18f, 0.92f, 1.0f, 1.0f),
                           "SRC: %.1f FPS  ->  OUT: %.1f FPS  |  GPU: %.2f ms  |  Gen Frames: %llu",
                           comp.sourceFps, comp.outputFps, comp.gpuPipelineMs,
                           static_cast<unsigned long long>(comp.generatedFrames));
        ImGui::PopFont();

        ImGui::Spacing();
        ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(0.18f, 0.92f, 1.0f, 1.0f), "OUTPUT TARGET");
        ImGui::PopFont();
        {
            // Typed value (any integer 60..320). 120 is the recommended max; above it we warn.
            int target = cfg.frameGenTargetFps;
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::InputInt("Target FPS##fgtarget", &target, 1, 10)) {
                cfg.frameGenTargetFps = ClampFrameGenTarget(target);
                changed = true;
            }
            ImGui::SameLine();
            ImGui::TextDisabled("(60 - 320)   Recommended max: %d", kFrameGenRecommendedMax);
            const int presets[5] = { 60, 90, 120, 144, 240 };
            for (int i = 0; i < 5; ++i) {
                if (i > 0) ImGui::SameLine();
                char lbl[16];
                std::snprintf(lbl, sizeof(lbl), "%d##fgp%d", presets[i], presets[i]);
                if (ImGui::Button(lbl, ImVec2(64.0f, 26.0f))) {
                    cfg.frameGenTargetFps = presets[i];
                    changed = true;
                }
            }
            if (FrameGenAboveRecommended(cfg.frameGenTargetFps)) {
                ImGui::TextColored(ImVec4(1.0f, 0.68f, 0.36f, 1.0f),
                    "WARNING: %d FPS is above the recommended %d. On a GTX 1050 the game might lag; "
                    "a steady 60-120 FPS often looks better than 320.",
                    cfg.frameGenTargetFps, kFrameGenRecommendedMax);
            }
            const int hz = CurrentMonitorRefreshHz();
            if (cfg.frameGenTargetFps > hz) {
                ImGui::TextColored(ImVec4(1.0f, 0.68f, 0.36f, 1.0f),
                    "Your monitor refreshes at %d Hz, so frames above that are not all visible.", hz);
            } else {
                ImGui::TextDisabled("Monitor refresh: %d Hz", hz);
            }
        }

        ImGui::Spacing();
        ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(0.18f, 0.92f, 1.0f, 1.0f), "FRAME GEN MODEL");
        ImGui::PopFont();
        {
            // Selector items: Default + every catalog model, separated by NUL for ImGui::Combo.
            std::string items = "Default (built-in GTX 1050 optical flow)";
            items.push_back('\0');
            for (int i = 0; i < kFgModelCount; ++i) {
                items += kFgModels[i].name;
                items.push_back('\0');
            }
            items.push_back('\0');
            int sel = std::clamp(cfg.frameGenModel, 0, kFgModelCount);
            ImGui::SetNextItemWidth(420.0f);
            if (ImGui::Combo("Model##fgmodel", &sel, items.c_str())) {
                cfg.frameGenModel = sel;
                changed = true;
            }
            FgModelDownloader& dl = FgModelDownloader::Get();
            if (sel > 0) {
                const FgModelInfo& m = kFgModels[sel - 1];
                ImGui::TextWrapped("%s", m.detail);
                if (dl.IsBusy()) {
                    ImGui::ProgressBar(static_cast<float>(dl.Progress()), ImVec2(320.0f, 0.0f));
                } else if (FgModelDownloader::IsReady(m) && FgModelDownloader::RuntimeReady()) {
                    ImGui::TextColored(ImVec4(0.18f, 0.96f, 0.56f, 1.0f), "Model and ONNX Runtime ready on this PC.");
                } else if (ImGui::Button("Download model from the cloud", ImVec2(260.0f, 28.0f))) {
                    dl.StartDownload(m);
                }
                if (!dl.Status().empty()) ImGui::TextDisabled("%s", dl.Status().c_str());
                const std::string engine = FgNeuralStatusGet();
                const bool engineOk = engine.find("running") != std::string::npos;
                ImGui::TextColored(engineOk ? ImVec4(0.18f, 0.96f, 0.56f, 1.0f) : ImVec4(1.0f, 0.68f, 0.36f, 1.0f),
                    "%s", engine.c_str());
                if (!engineOk) {
                    ImGui::TextDisabled("Until the neural engine runs, generated frames use the Default optical flow.");
                }
            }
        }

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
                           "AETHERIX RESHADE FX  //  REAL-TIME HLSL POST-PROCESSING (~0.25 ms ON GTX 1050)");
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
    // TAB 4: CUSTOMIZABLE ROCKSTAR GTA 6 / RAGE 9 DEV OVERLAY STUDIO + PORT
    // =========================================================================
    bool RenderDevAndPortTab(RealGta6OverlayConfig& cfg, ImFont* boldFont, ImFont* monoFont) {
        bool changed = false;
        ImGui::BeginChild("##dev_scroll", ImVec2(0, 0), false);

        ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(0.24f, 0.94f, 0.56f, 1.0f),
                           "ROCKSTAR GTA 6 / RAGE 9 DEVELOPER OVERLAY STUDIO  [F10]");
        ImGui::PopFont();
        ImGui::TextWrapped("Modeled on authentic Rockstar Americas_1 / BankRelease / RAG developer builds. "
                           "Toggle any individual widget below — the jet-black RAGE 9 live console stays ON "
                           "by default unless you close it here.");
        ImGui::Spacing();

        // Master Controls Row
        if (ImGui::Checkbox("Enable In-Window Dev Overlay  [F10]", &cfg.inWindowDevOverlay)) changed = true;
        ImGui::SameLine(330.0f);
        if (ImGui::Checkbox("Live Preview on Dashboard (Test Without PS5)", &cfg.devPreviewOnDashboard)) {
            if (cfg.devPreviewOnDashboard && !cfg.inWindowDevOverlay) cfg.inWindowDevOverlay = true;
            changed = true;
        }
        ImGui::Spacing();

        // 1-Click Authentic Rockstar Presets
        ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(0.32f, 0.86f, 1.0f, 1.0f), "1. AUTHENTIC ROCKSTAR PRESETS");
        ImGui::PopFont();
        static const char* kPresets[5] = {
            "Full DevKit (Default)",
            "Americas_1 Build",
            "Jet-Black Console",
            "RAG Engine Profiler",
            "Minimal FPS (No Console)"
        };
        for (int i = 0; i < 5; ++i) {
            if (i > 0) ImGui::SameLine();
            bool sel = (cfg.devPreset == i);
            ImGui::PushStyleColor(ImGuiCol_Button, sel ? ImVec4(0.18f, 0.48f, 0.84f, 1.0f) : ImVec4(0.10f, 0.12f, 0.22f, 0.95f));
            char pid[64];
            std::snprintf(pid, sizeof(pid), "%s##devp_%d", kPresets[i], i);
            if (ImGui::Button(pid, ImVec2(0.0f, 28.0f))) {
                cfg.ApplyDevOverlayPreset(i);
                cfg.inWindowDevOverlay = true;
                changed = true;
            }
            ImGui::PopStyleColor();
        }
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // 8 Individual Modular Rockstar Widgets (2-Column Grid)
        ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(0.98f, 0.78f, 0.24f, 1.0f), "2. MODULAR DEV HUD WIDGETS (MIX & MATCH)");
        ImGui::PopFont();

        auto modCheck = [&](const char* lbl, bool& flag) {
            if (ImGui::Checkbox(lbl, &flag)) {
                cfg.devPreset = 5; // Custom
                changed = true;
            }
        };

        ImGui::Columns(2, "##dev_mod_cols", false);
        modCheck("Jet-Black RAGE 9 Live Console Log  [DEFAULT ON]", cfg.devShowConsoleLog);
        modCheck("Rockstar Build Watermark & Blocked Popups (N)",   cfg.devShowBuildStamp);
        modCheck("Live FPS, Frametime Graph & GPU/FrameGen Strip",  cfg.devShowPerfStrip);
        modCheck("Leonida XYZ Coords & Wanted Recognition Debug",   cfg.devShowCoordsWanted);
        ImGui::NextColumn();
        modCheck("Rockstar AI DEBUG Subsystem Inspector",           cfg.devShowAiDebug);
        modCheck("World Event Rule Evaluator (Passing/NotPassing)", cfg.devShowWorldEvents);
        modCheck("RAGE 9 Memory Pools (CPed / RPF9 / TTPF / scr)",  cfg.devShowRagePools);
        modCheck("RAG Bank Flags (-rag) & Live DualSense Input",    cfg.devShowRagInput);
        ImGui::Columns(1);

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // Jet-Black Console Customizer
        ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(0.24f, 0.94f, 0.56f, 1.0f), "3. JET-BLACK RAGE 9 CONSOLE CUSTOMIZATION");
        ImGui::PopFont();
        ImGui::BeginDisabled(!cfg.devShowConsoleLog);
        static const char* kDocks[5] = {
            "Bottom-Left (Classic)", "Top-Left", "Bottom-Right", "Top-Right", "Bottom Full-Width Terminal"
        };
        if (ImGui::Combo("Console Dock Position", &cfg.devConsoleDock, kDocks, 5)) changed = true;
        static const char* kFilters[5] = {
            "All Subsystems", "RAGE / DX12 / PSO", "AI DEBUG / BTree / Euphoria", "World / RPF9 Streaming", "Warnings & Asserts Only"
        };
        if (ImGui::Combo("Console Log Channel Filter", &cfg.devConsoleFilter, kFilters, 5)) changed = true;
        if (ImGui::SliderInt("Visible Console Lines", &cfg.devConsoleLines, 4, 24, "%d lines")) changed = true;
        if (ImGui::SliderFloat("Console Stream Speed", &cfg.devConsoleSpeed, 4.0f, 60.0f, "%.0f lines/s")) changed = true;
        if (ImGui::Checkbox("Pure Jet-Black Console Backdrop", &cfg.devConsoleBg)) changed = true;
        ImGui::SameLine(280.0f);
        if (ImGui::Checkbox("Pause Console Scroll", &cfg.devConsolePaused)) changed = true;
        ImGui::SameLine(460.0f);
        if (ImGui::Button("Clear Console", ImVec2(115.0f, 24.0f))) {
            ClearConsole();
        }
        ImGui::SameLine();
        if (ImGui::Button("Inject Assert", ImVec2(115.0f, 24.0f))) {
            InjectCustomConsoleLine("[ASSERT][RAG::BANK] Blocked Popup #14: CWorldEventRule('isWantedRule') verified OK", 4);
        }
        ImGui::EndDisabled();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // Visual Styling & Build Flavor
        ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(0.74f, 0.64f, 1.0f, 1.0f), "4. HUD THEME, SCALE & BUILD FLAVOR");
        ImGui::PopFont();
        static const char* kAccents[5] = {
            "Rockstar Cyan (Default)", "RAGE Matrix Green", "BankRelease Amber", "Leonida Vice Pink", "Match Active Aetherix Theme"
        };
        if (ImGui::Combo("Overlay Accent Theme", &cfg.devAccentPalette, kAccents, 5)) changed = true;
        static const char* kFlavors[4] = {
            "game_win64_bankrelease.exe  (Authentic Rockstar Dev)",
            "game_win64_debug.exe  (Full Symbol Debug)",
            "game_win64_beta.exe  (QA Beta Build)",
            "GTA6_Win64_DX12.exe  (Retail PC Tag)"
        };
        if (ImGui::Combo("Build Watermark Flavor", &cfg.devBuildFlavor, kFlavors, 4)) changed = true;
        if (ImGui::SliderFloat("HUD Text & Panel Scale", &cfg.devHudScale, 0.80f, 1.35f, "%.0f%%")) changed = true;
        if (ImGui::SliderFloat("Overlay Opacity", &cfg.devOverlayOpacity, 0.35f, 1.00f, "%.0f%%")) changed = true;

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // Real GTA 6 Window Containment Selector (Always strictly INSIDE Aetherix!)
        ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(0.28f, 0.86f, 0.98f, 1.0f), "5. REAL GTA 6 IN-WINDOW CONTAINMENT ENGINE");
        ImGui::PopFont();
        static const char* kEmbedModes[2] = {
            "WGC GPU Compositor Inside Aetherix (Default — Zero-Copy + FrameGen, ReShade, Dev HUD & Recorder)",
            "Direct Borderless Lock Inside Aetherix (Deadlock-Free Native Viewport — Zero Capture Overhead)"
        };
        if (ImGui::Combo("Containment Mode", &cfg.realGta6EmbedMode, kEmbedModes, 2)) changed = true;
        ImGui::TextDisabled("Applies cleanly on next connect. Both modes keep Real GTA 6 strictly inside Aetherix with zero freeze.");

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(1.0f, 0.30f, 0.68f, 1.0f), "6. PC PORT SHOWCASE MODE (HIDE PS5 / REMOTE PLAY LABELS)");
        ImGui::PopFont();
        ImGui::TextWrapped("Disabled by default. When enabled, hides PS5 / Remote Play / Chiaki labels across the "
                           "in-window HUD, header bar, and Real GTA 6 dashboard so your showcase & recordings present "
                           "a clean native Grand Theft Auto VI PC Port (RAGE 9 DX12) experience.");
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
        ImGui::TextWrapped("Records directly from Aetherix's GPU compositor (including 60 FPS Frame Gen + ReShade FX) "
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
            ViceBoxMediaRecorder::OpenRecordingsFolder(cfg);
        }
        ImGui::SameLine();
        if (ImGui::Button("Refresh Microphones", ImVec2(160.0f, 36.0f))) {
            recorder.RefreshMicrophones();
        }

        ImGui::Spacing();
        ImGui::BeginDisabled(st.recording);
        if (ImGui::Button("Choose recordings folder...")) {
            if (ViceBoxMediaRecorder::ChooseRecordingsFolder(cfg)) changed = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Use default folder")) { cfg.recOutputFolder.clear(); changed = true; }
        ImGui::EndDisabled();
        ImGui::TextWrapped("Save location: %s", ViceBoxMediaRecorder::GetRecordingsDirDisplay(cfg).c_str());
        if (st.recording) ImGui::TextDisabled("Stop recording before changing the folder.");

        // Live status bar
        ImGui::Spacing();
        ImGui::PushFont(monoFont);
        if (st.recording) {
            int s = static_cast<int>(st.durationSec);
            ImGui::TextColored(ImVec4(1.0f, 0.32f, 0.38f, 1.0f),
                               "RECORDING LIVE: %02d:%02d  |  %.1f FPS (%llu frames, %llu dropped)  |  %.1f MB  |  %s  |  Mic: %s",
                               s / 60, s % 60, st.encodedFps,
                               static_cast<unsigned long long>(st.framesEncoded),
                               static_cast<unsigned long long>(st.framesDropped),
                               st.fileSizeMb,
                               st.encoderLabel.empty() ? "H.264" : st.encoderLabel.c_str(),
                               st.activeMicName.c_str());
        } else if (!st.lastSavedPath.empty()) {
            ImGui::TextColored(ImVec4(0.18f, 0.96f, 0.56f, 1.0f),
                               "Last Saved (%.1f MB): %s", st.fileSizeMb, st.lastSavedPath.c_str());
        } else {
            ImGui::TextDisabled("Recordings are saved as MP4 in the selected folder.");
        }
        if (!st.lastError.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.45f, 1.0f));
            ImGui::TextWrapped("Error: %s", st.lastError.c_str());
            ImGui::PopStyleColor();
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

    const char* GetCurrentDistrictLabel() const {
        static const char* kDistricts[] = {
            "Vice Beach · Ocean Drive",
            "Port Gellhorn · Freight Docks",
            "Leonida Keys · Dalton Island",
            "Grassrivers · Wetlands",
            "Redlands · Crosstown I-97",
            "Tequesta Retreat · Gloriana Key",
            "Starfish Island · Vice Bay",
            "Wynwood Arts · North Strip"
        };
        return kDistricts[(rageFrameNum_ / 360ULL) % 8ULL];
    }

    void AdvanceDevConsole(double dtSec, float linesPerSec, double shownFps, double shownMs,
                           const OverlayTelemetryInput& hw) {
        ++rageFrameNum_;
        if (consoleLines_.empty()) {
            // Seed initial authentic Rockstar Americas_1 / RAGE 9 BankRelease trace
            consoleLines_.push_back({ "[00:00:00.014][RAGE::CORE] game_win64_bankrelease.exe (CL#48291044 · Americas_1) | D3D12 SM6.6", 2 });
            consoleLines_.push_back({ "[00:00:00.048][DX12::PSO] Loaded 24,812 pipeline states from shader_cache_r9.bin (98ms)", 2 });
            consoleLines_.push_back({ "[00:00:00.091][RPF9::LEONIDA] Mounted common.rpf9, x64_leonida_hi.rpf9, vice_beach_01..14.rpf9", 1 });
            consoleLines_.push_back({ "[00:00:00.128][AI::DEBUG] Registered BTree, Combat Director, CoverBlackboard, EOIPerception, DynamicMapScenes", 3 });
            consoleLines_.push_back({ "[00:00:00.155][RAG::BANK] -rag connected | WorldEventEvaluator=ACTIVE | Blocked Popups (3)", 0 });
            totalConsoleLines_ = 5;
        }

        const float rate = std::clamp(linesPerSec, 4.0f, 60.0f);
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
                    static const char* kAiSubs[] = {
                        "Combat Director", "CoverBlackboard", "EOIPerception",
                        "EmotionalLocoRequests", "DynamicMapScenes", "WeaponControlGraph_Upperbody"
                    };
                    std::snprintf(buf, sizeof(buf),
                                  "[%02d:%02d:%02d.%03d][AI::DEBUG] %s | Peds=%u CrowdLOD0=%u BTree=%.2fms | SharedAwareness=OK",
                                  hh, mm, ss, ms, kAiSubs[(r >> 4) % 6u],
                                  112u + ((r >> 9) % 44u), 24u + ((r >> 15) % 18u),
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
                                  "[%02d:%02d:%02d.%03d][WORLD::EVENT] Rule '%s' -> Passing | Player=%s | District=%s | scrThreads=44",
                                  hh, mm, ss, ms, sc, ((r >> 3) & 1u) ? "PlayerLucia" : "PlayerJason", GetCurrentSectorName());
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

    bool RenderAspectRatioTab(RealGta6OverlayConfig& cfg,
                              const CompositorTelemetry& comp,
                              ImFont* boldFont, ImFont* monoFont) {
        bool changed = false;
        ImGui::BeginChild("##AspectRatioChild", ImVec2(0, 0), false);
        ImGui::Spacing();

        if (boldFont) ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(0.18f, 0.90f, 1.00f, 1.0f),
                           "ASPECT RATIO & SCREEN STRETCH  (HORIZONTAL OR VERTICAL — YOUR CHOICE)");
        if (boldFont) ImGui::PopFont();
        ImGui::TextColored(ImVec4(0.76f, 0.80f, 0.92f, 1.0f),
                           "Stretch the PS5 screen horizontally (wide 4:3 / 5:4 / 16:10), vertically (tall / 9:16), or dial in custom H & V stretch in real time.");

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // 1-Click Presets
        if (boldFont) ImGui::PushFont(boldFont);
        ImGui::TextColored(ImVec4(0.86f, 0.72f, 1.0f, 1.0f), "QUICK ASPECT & STRETCH PRESETS:");
        if (boldFont) ImGui::PopFont();
        ImGui::Spacing();

        auto presetBtn = [&](const char* label, int presetId, ImVec4 activeCol) {
            bool active = (cfg.aspectPreset == presetId);
            ImGui::PushStyleColor(ImGuiCol_Button, active ? activeCol : ImVec4(0.10f, 0.11f, 0.22f, 0.96f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active
                ? ImVec4(std::min(1.0f, activeCol.x * 1.16f), std::min(1.0f, activeCol.y * 1.16f), std::min(1.0f, activeCol.z * 1.16f), 1.0f)
                : ImVec4(0.16f, 0.18f, 0.34f, 1.0f));
            if (ImGui::Button(label, ImVec2(0.0f, 30.0f))) {
                cfg.ApplyAspectPreset(presetId);
                changed = true;
            }
            ImGui::PopStyleColor(2);
        };

        const ImVec4 cCyan   (0.12f, 0.56f, 0.72f, 1.0f);
        const ImVec4 cViolet (0.44f, 0.24f, 0.86f, 1.0f);
        const ImVec4 cPink   (0.72f, 0.20f, 0.54f, 1.0f);
        const ImVec4 cGreen  (0.12f, 0.56f, 0.38f, 1.0f);

        // Row 1: Native, Fill, & Horizontal Stretches
        presetBtn("Native 16:9", 0, cGreen);
        ImGui::SameLine();
        presetBtn("Fill Window (No Bars)", 1, cCyan);
        ImGui::SameLine();
        presetBtn("4:3 Horizontal Stretch", 2, cViolet);
        ImGui::SameLine();
        presetBtn("5:4 Extra-Wide H", 3, cViolet);
        ImGui::SameLine();
        presetBtn("16:10 Subtle H", 4, cViolet);

        // Row 2: Vertical Stretches & Cinema/Portrait
        presetBtn("Vertical Stretch (Tall)", 5, cPink);
        ImGui::SameLine();
        presetBtn("21:9 Cinema Ultra", 6, cCyan);
        ImGui::SameLine();
        presetBtn("9:16 Portrait Vertical", 7, cPink);
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.32f, 0.14f, 0.22f, 0.95f));
        if (ImGui::Button("Reset Default (16:9)", ImVec2(0.0f, 30.0f))) {
            cfg.ApplyAspectPreset(0);
            changed = true;
        }
        ImGui::PopStyleColor();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // Two-column layout: Left = Mode + Independent H/V Stretch Sliders, Right = Live Preview Diagram
        if (ImGui::BeginTable("##AspectStudioTbl", 2, ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Controls", ImGuiTableColumnFlags_WidthStretch, 1.38f);
            ImGui::TableSetupColumn("Preview",  ImGuiTableColumnFlags_WidthStretch, 1.00f);
            ImGui::TableNextRow();

            ImGui::TableSetColumnIndex(0);
            {
                if (boldFont) ImGui::PushFont(boldFont);
                ImGui::TextColored(ImVec4(0.92f, 0.94f, 1.0f, 1.0f), "STRETCH STYLE (CHOOSE HOW SCREEN SCALES):");
                if (boldFont) ImGui::PopFont();
                ImGui::Spacing();

                if (ImGui::RadioButton("Full Screen Stretch  (Zero Black Bars — classic stretched res)", cfg.aspectStretchMode == 0)) {
                    cfg.aspectStretchMode = 0;
                    cfg.aspectPreset = 8;
                    changed = true;
                }
                if (ImGui::RadioButton("Fit Aspect Frame  (Keep 100% Full PS5 HUD — never crops minimap)", cfg.aspectStretchMode == 1)) {
                    cfg.aspectStretchMode = 1;
                    cfg.aspectPreset = 8;
                    changed = true;
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                if (cfg.aspectStretchMode == 0) {
                    ImGui::TextDisabled("Stretch to Fill: the picture always covers the whole window. Above 1.00x crops the edges; below 1.00x is ignored (no black bars).");
                }
                // Horizontal Stretch Slider + quick nudges
                if (boldFont) ImGui::PushFont(boldFont);
                ImGui::TextColored(ImVec4(0.30f, 0.88f, 1.0f, 1.0f), "HORIZONTAL STRETCH  (Left <-> Right):");
                if (boldFont) ImGui::PopFont();
                ImGui::SetNextItemWidth(-145.0f);
                if (ImGui::SliderFloat("##AspectStretchX", &cfg.aspectStretchX, 0.40f, 2.00f, "%.2fx  (Horizontal)")) {
                    cfg.aspectPreset = 8;
                    changed = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("-##hx", ImVec2(32.0f, 0))) {
                    cfg.aspectStretchX = std::clamp(cfg.aspectStretchX - 0.05f, 0.40f, 2.00f);
                    cfg.aspectPreset = 8;
                    changed = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("1.0x##hx1", ImVec2(48.0f, 0))) {
                    cfg.aspectStretchX = 1.00f;
                    cfg.aspectPreset = 8;
                    changed = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("+##hxp", ImVec2(32.0f, 0))) {
                    cfg.aspectStretchX = std::clamp(cfg.aspectStretchX + 0.05f, 0.40f, 2.00f);
                    cfg.aspectPreset = 8;
                    changed = true;
                }
                ImGui::TextDisabled("  > 1.00x stretches wider horizontally (4:3 = 1.33x)  |  < 1.00x narrows screen");

                ImGui::Spacing();

                // Vertical Stretch Slider + quick nudges
                if (boldFont) ImGui::PushFont(boldFont);
                ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.78f, 1.0f), "VERTICAL STRETCH  (Top <-> Bottom):");
                if (boldFont) ImGui::PopFont();
                ImGui::SetNextItemWidth(-145.0f);
                if (ImGui::SliderFloat("##AspectStretchY", &cfg.aspectStretchY, 0.40f, 2.00f, "%.2fx  (Vertical)")) {
                    cfg.aspectPreset = 8;
                    changed = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("-##vy", ImVec2(32.0f, 0))) {
                    cfg.aspectStretchY = std::clamp(cfg.aspectStretchY - 0.05f, 0.40f, 2.00f);
                    cfg.aspectPreset = 8;
                    changed = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("1.0x##vy1", ImVec2(48.0f, 0))) {
                    cfg.aspectStretchY = 1.00f;
                    cfg.aspectPreset = 8;
                    changed = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("+##vyp", ImVec2(32.0f, 0))) {
                    cfg.aspectStretchY = std::clamp(cfg.aspectStretchY + 0.05f, 0.40f, 2.00f);
                    cfg.aspectPreset = 8;
                    changed = true;
                }
                ImGui::TextDisabled("  > 1.00x stretches taller vertically  |  < 1.00x compresses height (21:9 cinema)");

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                if (ImGui::Checkbox("Apply Stretch to [F9] MP4 Recordings Too", &cfg.aspectApplyToRecording)) {
                    changed = true;
                }
                ImGui::TextDisabled("  ON: Saved videos look identical to your stretched screen. OFF: Videos record clean 16:9.");
            }

            ImGui::TableSetColumnIndex(1);
            {
                if (boldFont) ImGui::PushFont(boldFont);
                ImGui::TextColored(ImVec4(0.86f, 0.90f, 1.0f, 1.0f), "LIVE STRETCH PREVIEW:");
                if (boldFont) ImGui::PopFont();
                ImGui::Spacing();

                const float availW = std::max(180.0f, ImGui::GetContentRegionAvail().x - 8.0f);
                const float boxW = availW;
                const float boxH = std::min(210.0f, boxW * (9.0f / 16.0f));
                ImVec2 p0 = ImGui::GetCursorScreenPos();
                ImVec2 p1(p0.x + boxW, p0.y + boxH);
                ImDrawList* dl = ImGui::GetWindowDrawList();

                // Monitor outer bezel (16:9 screen area)
                dl->AddRectFilled(p0, p1, IM_COL32(8, 10, 20, 255), 8.0f);
                dl->AddRect(p0, p1, IM_COL32(95, 110, 160, 200), 8.0f, 0, 1.5f);

                const float sx = std::clamp(cfg.aspectStretchX, 0.40f, 2.00f);
                const float sy = std::clamp(cfg.aspectStretchY, 0.40f, 2.00f);
                const float srcAspect = (comp.sourceWidth > 0 && comp.sourceHeight > 0)
                    ? (static_cast<float>(comp.sourceWidth) / static_cast<float>(comp.sourceHeight))
                    : (16.0f / 9.0f);

                float rw = boxW - 12.0f;
                float rh = boxH - 12.0f;
                if (cfg.aspectStretchMode == 0) {
                    // Full screen mode: shrink box only if user squeezed <1.0, otherwise fill edge-to-edge!
                    rw *= std::min(1.0f, sx);
                    rh *= std::min(1.0f, sy);
                } else {
                    const float targetAspect = std::clamp(srcAspect * (sx / sy), 0.35f, 4.0f);
                    const float boxAspect = rw / std::max(1.0f, rh);
                    if (boxAspect > targetAspect) {
                        rw = rh * targetAspect;
                    } else {
                        rh = rw / targetAspect;
                    }
                }
                const float cx = (p0.x + p1.x) * 0.5f;
                const float cy = (p0.y + p1.y) * 0.5f;
                ImVec2 r0(cx - rw * 0.5f, cy - rh * 0.5f);
                ImVec2 r1(cx + rw * 0.5f, cy + rh * 0.5f);

                // Drawn game frame inside monitor
                dl->AddRectFilled(r0, r1, IM_COL32(28, 72, 118, 220), 4.0f);
                dl->AddRect(r0, r1, IM_COL32(46, 230, 255, 255), 4.0f, 0, 2.0f);

                // Visualize character/aspect ellipse stretched proportionally by H vs V!
                const float ellRx = std::clamp(22.0f * (sx / std::max(0.4f, sy)), 8.0f, rw * 0.38f);
                const float ellRy = std::clamp(22.0f * (sy / std::max(0.4f, sx)), 8.0f, rh * 0.38f);
                dl->AddLine(ImVec2(r0.x + 8.0f, cy), ImVec2(r1.x - 8.0f, cy), IM_COL32(120, 230, 255, 80), 1.0f);
                dl->AddLine(ImVec2(cx, r0.y + 8.0f), ImVec2(cx, r1.y - 8.0f), IM_COL32(255, 110, 200, 80), 1.0f);
                dl->AddRect(ImVec2(cx - ellRx, cy - ellRy), ImVec2(cx + ellRx, cy + ellRy),
                            IM_COL32(255, 230, 110, 230), 6.0f, 0, 2.0f);

                ImGui::Dummy(ImVec2(boxW, boxH + 6.0f));

                // Numeric telemetry badge below preview
                const float effRatio = srcAspect * (sx / sy);
                if (monoFont) ImGui::PushFont(monoFont);
                ImGui::TextColored(ImVec4(0.28f, 0.96f, 0.72f, 1.0f),
                                   "Scale:  H %.2fx  x  V %.2fx", sx, sy);
                ImGui::TextColored(ImVec4(0.80f, 0.86f, 0.98f, 1.0f),
                                   "Effective Aspect:  %.2f : 1", effRatio);
                ImGui::TextColored(ImVec4(0.72f, 0.76f, 0.90f, 1.0f),
                                   "Mode: %s",
                                   cfg.aspectStretchMode == 0 ? "Full Screen (No Bars)" : "Fit Frame (Full HUD)");
                ImGui::TextColored(ImVec4(0.68f, 0.72f, 0.86f, 1.0f),
                                   "Source: %dx%d  |  Rec: %s",
                                   comp.sourceWidth > 0 ? comp.sourceWidth : 1920,
                                   comp.sourceHeight > 0 ? comp.sourceHeight : 1080,
                                   cfg.aspectApplyToRecording ? "Stretched" : "Native 16:9");
                if (monoFont) ImGui::PopFont();
            }

            ImGui::EndTable();
        }

        ImGui::EndChild();
        return changed;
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
