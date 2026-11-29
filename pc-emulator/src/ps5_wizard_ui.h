#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "imgui.h"
#include "ps5_vault.h"
#include "ps5_protocol.h"
#include "ps5_chiaki.h"

namespace vicebox {

class Ps5WizardUi {
public:
    Ps5WizardUi() = default;
    ~Ps5WizardUi() { JoinBackgroundTask(); }

    void OpenWizard(const RealGta6Settings& currentSettings, const Ps5Credentials& existingCreds) {
        wizardOpen_ = true;
        step_ = 1;
        settings_ = currentSettings;
        if (existingCreds.IsComplete()) {
            std::snprintf(ipBuf_, sizeof(ipBuf_), "%s", existingCreds.ps5Ip.c_str());
            std::snprintf(accountIdBuf_, sizeof(accountIdBuf_), "%s", existingCreds.psnAccountIdB64.c_str());
            selectedNickname_ = existingCreds.serverNickname;
            pairedSuccess_ = true;
            pairStatusMsg_ = "Currently paired with " + existingCreds.serverNickname + " (" + existingCreds.ps5Ip + "). You can re-pair anytime.";
        } else {
            pairedSuccess_ = false;
            pairStatusMsg_.clear();
        }
        pinBuf_[0] = '\0';
        scanError_.clear();
        testSummary_.clear();
        testPassed_ = false;
        downloadMsg_.clear();
        downloadErr_.clear();
    }

    void OpenScriptEditor(const RealGta6Settings& currentSettings) {
        scriptEditorOpen_ = true;
        std::string s = currentSettings.launchScript.empty()
            ? DefaultRealGta6LaunchScript()
            : currentSettings.launchScript;
        std::snprintf(scriptBuf_, sizeof(scriptBuf_), "%s", s.c_str());
        verifyMaxTries_ = std::clamp(currentSettings.verifyMaxTries, 1, 15);
        tileCaptureMsg_.clear();
    }

    bool IsAnyModalOpen() const {
        return wizardOpen_ || scriptEditorOpen_;
    }

    void JoinBackgroundTask() {
        cancelTask_.store(true);
        if (bgThread_.joinable()) bgThread_.join();
        busy_.store(false);
        cancelTask_.store(false);
    }

    /**
     * Renders the 7-Step Beginner Setup Wizard modal.
     * Calls onWizardFinished(settings, enableRealGta6Now) when Step 7 completes.
     */
    void RenderWizardModal(
        RealGta6Controller& ctrl,
        const std::function<void(const RealGta6Settings&, bool)>& onSettingsUpdated,
        const std::function<void(const std::string&)>& onLog) {
        if (!wizardOpen_) return;

        ImGui::SetNextWindowSize(ImVec2(760, 565), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.08f, 0.13f, 0.98f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.22f, 0.56f, 0.96f, 0.72f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22, 18));

        bool keepOpen = wizardOpen_;
        if (ImGui::Begin("PS5 Remote Play Setup Wizard — real gta 6 (chiaki-ng)##ps5wiz",
                         &keepOpen, ImGuiWindowFlags_NoCollapse)) {

            // Step header bar (1..7)
            static const char* kStepTitles[7] = {
                "1. Prepare PS5",
                "2. Find PS5",
                "3. PSN Account ID",
                "4. Pair (PIN)",
                "5. Stream Quality",
                "6. Test Link",
                "7. Finish"
            };
            ImGui::TextColored(ImVec4(0.42f, 0.80f, 1.0f, 1.0f),
                               "STEP %d OF 7  —  %s", step_, kStepTitles[step_ - 1]);
            ImGui::SameLine(ImGui::GetWindowWidth() - 230.0f);
            ImGui::TextColored(ImVec4(0.56f, 0.95f, 0.72f, 1.0f), "Local LAN Only | DPAPI Encrypted");

            // Progress bar
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.18f, 0.62f, 0.98f, 1.0f));
            ImGui::ProgressBar(static_cast<float>(step_) / 7.0f, ImVec2(-1, 7), "");
            ImGui::PopStyleColor();
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            // Main scrollable step body
            ImGui::BeginChild("wiz_body", ImVec2(0, -54), false);

            switch (step_) {
                case 1: RenderStep1Prepare(ctrl, onLog); break;
                case 2: RenderStep2FindPs5(onLog); break;
                case 3: RenderStep3AccountId(); break;
                case 4: RenderStep4PairPin(ctrl, onLog); break;
                case 5: RenderStep5Quality(onSettingsUpdated); break;
                case 6: RenderStep6Test(ctrl, onLog); break;
                case 7: RenderStep7Finish(ctrl, onSettingsUpdated); break;
                default: step_ = 1; break;
            }

            ImGui::EndChild();
            ImGui::Separator();
            ImGui::Spacing();

            // Footer navigation buttons
            bool isBusy = busy_.load();
            if (step_ > 1) {
                ImGui::BeginDisabled(isBusy);
                if (ImGui::Button("< Back", ImVec2(110, 32))) {
                    --step_;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
            }

            if (ImGui::Button("Close", ImVec2(90, 32))) {
                keepOpen = false;
            }

            ImGui::SameLine(ImGui::GetWindowWidth() - 240.0f);
            if (step_ < 7) {
                bool canNext = !isBusy;
                if (step_ == 2 && std::strlen(ipBuf_) < 7) canNext = false;
                if (step_ == 3) {
                    std::array<uint8_t, 8> acctBytes{};
                    std::string normB64, err;
                    if (!ps5_codec::ValidatePsnAccountId(accountIdBuf_, acctBytes, normB64, err)) canNext = false;
                }
                if (step_ == 4 && !pairedSuccess_ && !ctrl.HasRegisteredPs5()) canNext = false;

                ImGui::BeginDisabled(!canNext);
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.10f, 0.48f, 0.88f, 1.0f));
                if (ImGui::Button("Next Step >", ImVec2(210, 32))) {
                    ++step_;
                }
                ImGui::PopStyleColor();
                ImGui::EndDisabled();
            } else {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.10f, 0.66f, 0.36f, 1.0f));
                if (ImGui::Button("Enable 'real gta 6' & Finish", ImVec2(215, 32))) {
                    if (onSettingsUpdated) onSettingsUpdated(settings_, true);
                    keepOpen = false;
                }
                ImGui::PopStyleColor();
            }
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);

        if (!keepOpen) {
            wizardOpen_ = false;
        }
    }

    /**
     * Renders the Editable GTA 6 Auto-Launch Script modal.
     */
    void RenderScriptEditorModal(
        RealGta6Controller& ctrl,
        RealGta6Settings& liveSettings,
        const std::function<void(const RealGta6Settings&)>& onSave) {
        if (!scriptEditorOpen_) return;

        ImGui::SetNextWindowSize(ImVec2(660, 480), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.08f, 0.13f, 0.98f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.75f, 0.35f, 0.95f, 0.72f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20, 16));

        bool keepOpen = scriptEditorOpen_;
        if (ImGui::Begin("Editable PS5 GTA 6 Launch Script & Tile Verifier##gta6script",
                         &keepOpen, ImGuiWindowFlags_NoCollapse)) {
            ImGui::TextColored(ImVec4(0.86f, 0.58f, 1.0f, 1.0f),
                               "AUTOMATIC GTA 6 LAUNCH SEQUENCE (RUNS HIDDEN BEHIND INTRO)");
            ImGui::TextWrapped(
                "Customize the controller steps and delays ViceBox X executes after connecting to your PS5. "
                "Supported commands: WAIT <ms>, KEY <PS|CROSS|CIRCLE|SQUARE|TRIANGLE|LEFT|RIGHT|UP|DOWN|OPTIONS>, "
                "VERIFY_GTA6_TILE <max_tries>, WAIT_SPLASH <timeout_ms>, REVEAL.");
            ImGui::Spacing();

            ImGui::InputTextMultiline("##gta6_script_box", scriptBuf_, sizeof(scriptBuf_),
                                      ImVec2(-1, 210), ImGuiInputTextFlags_AllowTabInput);

            ImGui::Spacing();
            ImGui::SetNextItemWidth(220);
            ImGui::SliderInt("Default Tile Verification Retries", &verifyMaxTries_, 1, 12, "%d tries");

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            // Optional exact reference tile capture for ultra-accurate template matching
            bool hasTpl = RealGta6Controller::HasTileTemplate();
            ImGui::TextColored(hasTpl ? ImVec4(0.40f, 0.95f, 0.65f, 1.0f) : ImVec4(0.75f, 0.80f, 0.90f, 1.0f),
                               "GTA 6 Tile Reference Template: %s",
                               hasTpl ? "SAVED (Exact Template Matching Active)"
                                      : "Not Captured (Using Built-in GTA VI Visual Signature)");

            if (ImGui::Button("Capture GTA 6 Reference Tile (While Streaming)", ImVec2(320, 28))) {
                ctrl.CaptureGta6TileTemplate(tileCaptureMsg_);
            }
            if (hasTpl) {
                ImGui::SameLine();
                if (ImGui::Button("Clear Reference", ImVec2(130, 28))) {
                    DeleteFileW(RealGta6Controller::GetTileTemplatePathW().c_str());
                    tileCaptureMsg_ = "Cleared saved tile template; reverted to built-in GTA VI signature.";
                }
            }
            if (!tileCaptureMsg_.empty()) {
                ImGui::TextWrapped("%s", tileCaptureMsg_.c_str());
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            if (ImGui::Button("Reset Default Script", ImVec2(160, 30))) {
                std::string d = DefaultRealGta6LaunchScript();
                std::snprintf(scriptBuf_, sizeof(scriptBuf_), "%s", d.c_str());
                verifyMaxTries_ = 5;
            }
            ImGui::SameLine(ImGui::GetWindowWidth() - 220.0f);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.64f, 0.36f, 1.0f));
            if (ImGui::Button("Save Launch Script", ImVec2(195, 30))) {
                liveSettings.launchScript = scriptBuf_;
                liveSettings.verifyMaxTries = verifyMaxTries_;
                if (onSave) onSave(liveSettings);
                keepOpen = false;
            }
            ImGui::PopStyleColor();
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);

        if (!keepOpen) scriptEditorOpen_ = false;
    }

    /**
     * Renders the compact live PS5 stream telemetry overlay HUD (latency, bitrate, FPS, packet loss)
     * in the top-right corner when streaming real gta 6 and showStreamStats is enabled.
     */
    static void RenderStreamStatsHud(const Ps5StreamStats& st, float topOffsetPx,
                                     const std::function<void()>& onCaptureTile,
                                     const std::function<void()>& onDisconnect) {
        ImGuiIO& io = ImGui::GetIO();
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 14.0f, topOffsetPx + 10.0f),
                                ImGuiCond_Always, ImVec2(1.0f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.05f, 0.07f, 0.12f, 0.84f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.22f, 0.68f, 1.0f, 0.62f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 8));

        ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                 ImGuiWindowFlags_NoNav;
        if (ImGui::Begin("##ps5_stream_stats_hud", nullptr, flags)) {
            ImVec4 latCol = (st.latencyMs <= 12.0) ? ImVec4(0.35f, 0.96f, 0.62f, 1.0f)
                          : (st.latencyMs <= 28.0) ? ImVec4(1.0f, 0.82f, 0.30f, 1.0f)
                                                   : ImVec4(1.0f, 0.42f, 0.42f, 1.0f);

            ImGui::TextColored(ImVec4(0.45f, 0.82f, 1.0f, 1.0f), "PS5 LIVE STREAM");
            ImGui::SameLine();
            ImGui::TextDisabled("| %s | %s", st.resLabel.c_str(), st.codecLabel.c_str());

            ImGui::TextColored(latCol, "Latency: %.1f ms", st.latencyMs);
            ImGui::SameLine();
            ImGui::Text(" | %.1f Mbps | %.0f FPS | Loss: %.1f%%",
                        st.bitrateMbps, st.fps, st.packetLossPct);

            if (!st.runningApp.empty()) {
                ImGui::TextColored(ImVec4(0.75f, 0.88f, 1.0f, 0.90f), "Running: %s", st.runningApp.c_str());
            }

            if (ImGui::SmallButton("Capture GTA 6 Tile")) {
                if (onCaptureTile) onCaptureTile();
            }
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.16f, 0.22f, 0.90f));
            if (ImGui::SmallButton("Disconnect PS5")) {
                if (onDisconnect) onDisconnect();
            }
            ImGui::PopStyleColor();
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
    }

private:
    void LaunchBgTask(std::function<void()> fn) {
        JoinBackgroundTask();
        busy_.store(true);
        cancelTask_.store(false);
        bgThread_ = std::thread([this, f = std::move(fn)]() {
            f();
            busy_.store(false);
        });
    }

    void RenderStep1Prepare(RealGta6Controller&, const std::function<void(const std::string&)>& onLog) {
        ImGui::TextWrapped(
            "Welcome! This wizard connects ViceBox X to YOUR own PlayStation 5 on your home network using "
            "official unmodified chiaki-ng v1.10.1 (downloaded directly from GitHub Releases with SHA-256 verification). "
            "No PSN password is ever entered or stored.");
        ImGui::Spacing();

        ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.32f, 1.0f), "Quick PS5 Checklist (check off as you verify on your TV):");
        ImGui::Checkbox("1. My PS5 and this PC are connected to the same home router (Ethernet recommended)", &chkSameLan_);
        ImGui::Checkbox("2. On PS5: Settings > System > Remote Play > Enable Remote Play = ON", &chkEnableRp_);
        ImGui::Checkbox("3. On PS5: Power Saving > Rest Mode > Stay Connected + Turn On PS5 from Network = ON", &chkRestMode_);
        ImGui::Checkbox("4. Tip: Grand Theft Auto VI is placed at the start of my PS5 Home row (played recently)", &chkGtaFirst_);

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        bool chiakiReady = !RealGta6Controller::FindChiakiExePathW().empty();
        ImGui::TextColored(chiakiReady ? ImVec4(0.36f, 0.96f, 0.62f, 1.0f) : ImVec4(1.0f, 0.80f, 0.35f, 1.0f),
                           "Official chiaki-ng v1.10.1 Status: %s",
                           chiakiReady ? "INSTALLED & READY" : "NOT DOWNLOADED YET (Auto-installs in 1 click)");
        ImGui::TextDisabled("Pinned Official SHA-256: %s...", std::string(kChiakiReleaseSha256).substr(0, 28).c_str());

        if (!chiakiReady) {
            ImGui::BeginDisabled(busy_.load());
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.52f, 0.92f, 1.0f));
            if (ImGui::Button("Download & Verify Official chiaki-ng v1.10.1 (~113 MB)", ImVec2(410, 32))) {
                LaunchBgTask([this, onLog]() {
                    std::wstring exeOut;
                    std::string errOut;
                    bool ok = RealGta6Controller::EnsureChiakiInstalled(
                        [this](float p, const std::string& m) {
                            std::lock_guard<std::mutex> lk(mu_);
                            downloadProg_ = p;
                            downloadMsg_ = m;
                            downloadErr_.clear();
                        },
                        exeOut, errOut, &cancelTask_);
                    std::lock_guard<std::mutex> lk(mu_);
                    if (ok) {
                        downloadProg_ = 1.0f;
                        downloadMsg_ = "Verified SHA-256 & installed official chiaki-ng v1.10.1!";
                        downloadErr_.clear();
                        if (onLog) onLog("[REALGTA6] Installed & SHA-256 verified official chiaki-ng v1.10.1.");
                    } else {
                        downloadErr_ = errOut;
                    }
                });
            }
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
        }

        std::string dm, de;
        float dp = 0.0f;
        {
            std::lock_guard<std::mutex> lk(mu_);
            dm = downloadMsg_;
            de = downloadErr_;
            dp = downloadProg_;
        }
        if (busy_.load() && dp > 0.0f) {
            ImGui::ProgressBar(dp, ImVec2(-1, 16));
        }
        if (!dm.empty()) ImGui::TextColored(ImVec4(0.55f, 0.90f, 1.0f, 1.0f), "%s", dm.c_str());
        if (!de.empty()) ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.42f, 1.0f), "%s", de.c_str());
    }

    void RenderStep2FindPs5(const std::function<void(const std::string&)>& onLog) {
        ImGui::TextWrapped(
            "Click 'Scan Home Network' to find your PS5 automatically over UDP 9302, or type your PS5's IP address "
            "(found on PS5 under Settings > Network > Connection Status > View Connection Status > IPv4 Address).");
        ImGui::Spacing();

        ImGui::BeginDisabled(busy_.load());
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.56f, 0.92f, 1.0f));
        if (ImGui::Button(busy_.load() ? "Scanning Home Network..." : "Scan Home Network for PS5", ImVec2(250, 32))) {
            LaunchBgTask([this, onLog]() {
                auto found = ps5_proto::DiscoverPs5OnLan(2200);
                std::lock_guard<std::mutex> lk(mu_);
                discoveredHosts_ = found;
                if (found.empty()) {
                    scanError_ = "No PS5 answered LAN broadcast on UDP 9302. Make sure your PS5 is on the same Wi-Fi/Ethernet network (and Remote Play is ON), or enter your PS5 IP manually below.";
                } else {
                    scanError_.clear();
                    if (ipBuf_[0] == '\0') {
                        std::snprintf(ipBuf_, sizeof(ipBuf_), "%s", found[0].ip.c_str());
                        selectedNickname_ = found[0].hostName;
                    }
                }
                if (onLog) onLog("[REALGTA6] LAN scan found " + std::to_string(found.size()) + " PS5 console(s).");
            });
        }
        ImGui::PopStyleColor();
        ImGui::EndDisabled();

        std::vector<Ps5DiscoveredHost> hostsCopy;
        std::string errCopy;
        {
            std::lock_guard<std::mutex> lk(mu_);
            hostsCopy = discoveredHosts_;
            errCopy = scanError_;
        }

        if (!hostsCopy.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.40f, 0.96f, 0.65f, 1.0f), "Discovered PS5 Consoles (click to select):");
            for (size_t i = 0; i < hostsCopy.size(); ++i) {
                const auto& h = hostsCopy[i];
                const char* stStr = (h.state == Ps5PowerState::Ready) ? "Awake"
                                  : (h.state == Ps5PowerState::Standby) ? "Rest Mode" : "Unknown";
                char label[256];
                std::snprintf(label, sizeof(label), "%s  (%s)  —  %s  |  %.1f ms##ps5h%zu",
                              h.hostName.c_str(), h.ip.c_str(), stStr, h.rttMs, i);
                bool sel = (std::string(ipBuf_) == h.ip);
                if (ImGui::Selectable(label, sel, 0, ImVec2(0, 26))) {
                    std::snprintf(ipBuf_, sizeof(ipBuf_), "%s", h.ip.c_str());
                    selectedNickname_ = h.hostName;
                    std::lock_guard<std::mutex> lk(mu_);
                    scanError_.clear();
                }
            }
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::Text("PS5 Local IP Address (Auto-filled or Manual):");
        ImGui::SetNextItemWidth(260);
        ImGui::InputText("##ps5_manual_ip", ipBuf_, sizeof(ipBuf_));
        ImGui::SameLine();
        ImGui::BeginDisabled(busy_.load() || std::strlen(ipBuf_) < 7);
        if (ImGui::Button("Verify IP", ImVec2(120, 26))) {
            std::string ipCopy(ipBuf_);
            LaunchBgTask([this, ipCopy]() {
                Ps5DiscoveredHost h{};
                std::string err;
                bool ok = ps5_proto::ProbePs5Host(ipCopy, h, err, 2000);
                std::lock_guard<std::mutex> lk(mu_);
                if (ok) {
                    selectedNickname_ = h.hostName;
                    scanError_.clear();
                    discoveredHosts_.clear();
                    discoveredHosts_.push_back(h);
                } else {
                    scanError_ = err;
                }
            });
        }
        ImGui::EndDisabled();

        if (!errCopy.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.56f, 0.36f, 1.0f), "%s", errCopy.c_str());
        }
    }

    void RenderStep3AccountId() {
        ImGui::TextWrapped(
            "Sony Remote Play pairing requires your 8-byte base64 PSN Account ID (looks like 'AbCdEfGhIjK='). "
            "This is NOT your PSN password — ViceBox X never asks for or stores your PlayStation password.");
        ImGui::Spacing();

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.44f, 0.84f, 1.0f));
        if (ImGui::Button("Open Official chiaki-ng Account ID Guide in Browser", ImVec2(390, 30))) {
            ShellExecuteA(nullptr, "open", kChiakiWikiAccountUrl, nullptr, nullptr, SW_SHOWNORMAL);
        }
        ImGui::PopStyleColor();
        ImGui::Spacing();

        ImGui::BulletText("Fastest option: Open the guide above to look up your PSN username's Base64 Account ID.");
        ImGui::BulletText("Copy the exact 12-character base64 string (ending with '=') and paste it below.");
        ImGui::Spacing();

        ImGui::Text("Your Base64 PSN Account ID:");
        ImGui::SetNextItemWidth(340);
        ImGui::InputText("##psn_account_id", accountIdBuf_, sizeof(accountIdBuf_));

        std::array<uint8_t, 8> acctBytes{};
        std::string normB64, valErr;
        if (std::strlen(accountIdBuf_) > 0) {
            if (ps5_codec::ValidatePsnAccountId(accountIdBuf_, acctBytes, normB64, valErr)) {
                ImGui::TextColored(ImVec4(0.35f, 0.96f, 0.62f, 1.0f),
                                   "Valid 8-byte Base64 PSN Account ID! Ready for Step 4.");
            } else {
                ImGui::TextColored(ImVec4(1.0f, 0.48f, 0.42f, 1.0f), "%s", valErr.c_str());
            }
        }
    }

    void RenderStep4PairPin(RealGta6Controller& ctrl, const std::function<void(const std::string&)>& onLog) {
        ImGui::TextWrapped(
            "Now link your PC directly to your PS5 over your local network:\n"
            "  1. Make sure your PS5 is turned ON and logged into your profile.\n"
            "  2. On your PS5, open Settings > System > Remote Play > Link Device.\n"
            "  3. Type the 8-digit code shown on your TV below and click 'Link PS5 Now'.");
        ImGui::Spacing();

        ImGui::TextColored(ImVec4(0.68f, 0.84f, 1.0f, 1.0f), "Target PS5 IP: %s", ipBuf_);
        ImGui::Spacing();

        ImGui::Text("8-Digit PS5 Pairing PIN:");
        ImGui::SetNextItemWidth(210);
        ImGui::InputText("##ps5_pin", pinBuf_, sizeof(pinBuf_), ImGuiInputTextFlags_CharsDecimal);

        uint32_t parsedPin = 0;
        std::string pinErr;
        bool pinValid = ps5_codec::ValidatePin8(pinBuf_, parsedPin, pinErr);
        ImGui::SameLine();

        ImGui::BeginDisabled(busy_.load() || !pinValid);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.64f, 0.36f, 1.0f));
        if (ImGui::Button(busy_.load() ? "Pairing with PS5..." : "Link PS5 Now", ImVec2(190, 28))) {
            std::string ipStr(ipBuf_);
            std::string acctStr(accountIdBuf_);
            uint32_t pinNumCopy = parsedPin;
            // Immediately clear PIN from UI input buffer!
            SecureZeroMemory(pinBuf_, sizeof(pinBuf_));

            LaunchBgTask([this, &ctrl, ipStr, acctStr, pinNumCopy, onLog]() mutable {
                std::array<uint8_t, 8> acctBytes{};
                std::string normB64, acctErr;
                if (!ps5_codec::ValidatePsnAccountId(acctStr, acctBytes, normB64, acctErr)) {
                    std::lock_guard<std::mutex> lk(mu_);
                    pairErrMsg_ = acctErr;
                    return;
                }

                Ps5Credentials newCreds{};
                std::string regErr;
                bool ok = ps5_proto::RegisterPs5Host(ipStr, acctBytes, pinNumCopy, newCreds, regErr);
                pinNumCopy = 0;
                SecureZeroMemory(acctBytes.data(), acctBytes.size());

                if (ok) {
                    newCreds.psnAccountIdB64 = normB64;
                    std::string saveErr;
                    if (Ps5CredentialVault::Save(newCreds, saveErr)) {
                        ctrl.SetCredsInMemory(newCreds);
                        std::lock_guard<std::mutex> lk(mu_);
                        pairedSuccess_ = true;
                        selectedNickname_ = newCreds.serverNickname;
                        pairStatusMsg_ = "SUCCESS! Paired with " + newCreds.serverNickname +
                                         " (" + newCreds.ps5Ip + ") and encrypted credentials with Windows DPAPI!";
                        pairErrMsg_.clear();
                        if (onLog) onLog("[REALGTA6] Paired PS5 (" + newCreds.serverNickname + ") and saved DPAPI encrypted vault.");
                    } else {
                        std::lock_guard<std::mutex> lk(mu_);
                        pairErrMsg_ = "Paired with PS5, but failed encrypting vault: " + saveErr;
                    }
                } else {
                    std::lock_guard<std::mutex> lk(mu_);
                    pairErrMsg_ = regErr;
                }
                newCreds.SecureWipe();
            });
        }
        ImGui::PopStyleColor();
        ImGui::EndDisabled();

        if (std::strlen(pinBuf_) > 0 && !pinValid) {
            ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.36f, 1.0f), "%s", pinErr.c_str());
        }

        std::string sm, em;
        {
            std::lock_guard<std::mutex> lk(mu_);
            sm = pairStatusMsg_;
            em = pairErrMsg_;
        }
        if (!sm.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.36f, 0.96f, 0.62f, 1.0f), "%s", sm.c_str());
        }
        if (!em.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.42f, 1.0f), "%s", em.c_str());
        }
    }

    void RenderStep5Quality(const std::function<void(const RealGta6Settings&, bool)>& onSettingsUpdated) {
        ImGui::TextWrapped(
            "Pre-tuned for NVIDIA GTX 1050 2GB (automatic NVDEC hardware decoding) at 1080p60 @ 20 Mbps H.264. "
            "Adjust any option below to match your screen and home Wi-Fi/Ethernet speed:");
        ImGui::Spacing();

        bool changed = false;

        ImGui::Text("Stream Resolution:");
        ImGui::SameLine(200);
        if (ImGui::RadioButton("1080p (Recommended)", settings_.res1080p)) { settings_.res1080p = true; changed = true; }
        ImGui::SameLine();
        if (ImGui::RadioButton("720p (Ultra-Low Latency)", !settings_.res1080p)) { settings_.res1080p = false; changed = true; }

        ImGui::Text("Frame Rate:");
        ImGui::SameLine(200);
        if (ImGui::RadioButton("60 FPS (Smooth)", settings_.fps == 60)) { settings_.fps = 60; changed = true; }
        ImGui::SameLine();
        if (ImGui::RadioButton("30 FPS (Low Bandwidth)", settings_.fps == 30)) { settings_.fps = 30; changed = true; }

        ImGui::Text("Video Bitrate:");
        ImGui::SameLine(200);
        ImGui::SetNextItemWidth(260);
        if (ImGui::SliderInt("##wiz_br", &settings_.bitrateMbps, 5, 50, "%d Mbps")) changed = true;
        ImGui::SameLine();
        ImGui::TextDisabled("(default 20 Mbps)");

        ImGui::Text("Video Codec:");
        ImGui::SameLine(200);
        if (ImGui::RadioButton("H.264 (Default / Lowest Latency)", !settings_.useHevc)) { settings_.useHevc = false; changed = true; }
        ImGui::SameLine();
        if (ImGui::RadioButton("HEVC / H.265 (Sharper)", settings_.useHevc)) { settings_.useHevc = true; changed = true; }

        ImGui::Spacing();
        if (ImGui::Checkbox("Supersampled 1080p -> 720p Mode (Streams 1080p + Lanczos downscales to 720p)", &settings_.supersample720p)) {
            changed = true;
        }
        if (ImGui::Checkbox("Show Live Stream Stats Overlay (Latency, Bitrate, FPS, Packet Loss)", &settings_.showStreamStats)) {
            changed = true;
        }
        if (ImGui::Checkbox("Turn Remote Play Off / Put PS5 to Rest Mode on Disconnect", &settings_.sleepOnDisconnect)) {
            changed = true;
        }

        ImGui::Spacing();
        ImGui::TextColored(ImVec4(0.55f, 0.88f, 1.0f, 1.0f),
                           "GPU Decoding: Hardware acceleration (hw_decoder = auto / NVDEC / D3D11VA) is enabled automatically.");

        if (changed && onSettingsUpdated) {
            onSettingsUpdated(settings_, false);
        }
    }

    void RenderStep6Test(RealGta6Controller& ctrl, const std::function<void(const std::string&)>& onLog) {
        ImGui::TextWrapped(
            "Verify everything before launching! This checks your official chiaki-ng v1.10.1 installation, "
            "encrypted DPAPI credentials, and live LAN response + ping latency from your PS5.");
        ImGui::Spacing();

        ImGui::BeginDisabled(busy_.load());
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.56f, 0.92f, 1.0f));
        if (ImGui::Button(busy_.load() ? "Testing PS5 Connection..." : "Run Connection Test", ImVec2(230, 34))) {
            Ps5Credentials c = ctrl.GetCredsCopy();
            LaunchBgTask([this, c, onLog]() mutable {
                std::string report;
                bool allOk = true;

                // 1. chiaki-ng binary
                bool hasChiaki = !RealGta6Controller::FindChiakiExePathW().empty();
                report += hasChiaki
                    ? "[PASS] Official chiaki-ng v1.10.1 binary installed & SHA-256 verified.\n"
                    : "[WARN] chiaki-ng v1.10.1 not downloaded yet (will auto-download & verify on first launch).\n";

                // 2. DPAPI vault
                if (c.IsComplete()) {
                    report += "[PASS] Encrypted DPAPI PS5 vault loaded for '" + c.serverNickname + "' (" + c.ps5Ip + ").\n";
                } else {
                    report += "[FAIL] PS5 credentials missing — complete Step 4 first.\n";
                    allOk = false;
                }

                // 3. Live UDP 9302 probe
                if (c.IsComplete()) {
                    Ps5DiscoveredHost h{};
                    std::string pe;
                    if (ps5_proto::ProbePs5Host(c.ps5Ip, h, pe, 2200)) {
                        const char* st = (h.state == Ps5PowerState::Ready) ? "Awake & Ready"
                                       : (h.state == Ps5PowerState::Standby) ? "Rest Mode (Auto-Wake Supported)"
                                       : "Online";
                        char buf[256];
                        std::snprintf(buf, sizeof(buf),
                                      "[PASS] PS5 responded on LAN: %s | State: %s | Latency: %.1f ms\n",
                                      h.hostName.c_str(), st, h.rttMs);
                        report += buf;
                        if (!h.runningAppName.empty()) {
                            report += "       Currently running on PS5: " + h.runningAppName + "\n";
                        }
                    } else {
                        report += "[FAIL] " + pe + "\n";
                        allOk = false;
                    }
                }
                c.SecureWipe();

                std::lock_guard<std::mutex> lk(mu_);
                testSummary_ = report;
                testPassed_ = allOk;
                if (onLog) onLog(std::string("[REALGTA6] Connection test ") + (allOk ? "PASSED." : "FAILED."));
            });
        }
        ImGui::PopStyleColor();
        ImGui::EndDisabled();

        std::string sum;
        bool pass = false;
        {
            std::lock_guard<std::mutex> lk(mu_);
            sum = testSummary_;
            pass = testPassed_;
        }
        if (!sum.empty()) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.03f, 0.05f, 0.09f, 0.92f));
            ImGui::BeginChild("test_report_box", ImVec2(-1, 180), true);
            ImGui::TextColored(pass ? ImVec4(0.42f, 0.96f, 0.64f, 1.0f) : ImVec4(1.0f, 0.72f, 0.36f, 1.0f),
                               "%s", sum.c_str());
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }
    }

    void RenderStep7Finish(RealGta6Controller& ctrl, const std::function<void(const RealGta6Settings&, bool)>&) {
        Ps5Credentials c = ctrl.GetCredsCopy();
        ImGui::TextColored(ImVec4(0.40f, 0.96f, 0.65f, 1.0f), "YOU ARE ALL SET FOR 'real gta 6'!");
        ImGui::Spacing();
        ImGui::TextWrapped(
            "Click 'Enable real gta 6 & Finish' below. From now on, whenever you press Play on Grand Theft Auto VI "
            "inside PS5, Xbox, or ViceOS:");
        ImGui::Spacing();
        ImGui::BulletText("ViceBox X plays the Rockstar GTA VI startup intro immediately.");
        ImGui::BulletText("Behind the intro, ViceBox X wakes your PS5, connects official chiaki-ng v1.10.1 silently, "
                          "verifies the GTA 6 tile, presses Cross, and waits for the game splash screen.");
        ImGui::BulletText("Once GTA 6 is loading, the intro fades out smoothly into your live fullscreen PS5 stream!");
        ImGui::BulletText("Keyboard & controller input pass straight through; F11 toggles borderless fullscreen.");

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::Text("Linked PS5:      %s (%s)",
                    c.serverNickname.empty() ? "Not Paired" : c.serverNickname.c_str(),
                    c.ps5Ip.empty() ? "-" : c.ps5Ip.c_str());
        ImGui::Text("Quality Profile: %s %d FPS @ %d Mbps (%s)%s",
                    (settings_.res1080p || settings_.supersample720p) ? "1080p" : "720p",
                    settings_.fps, settings_.bitrateMbps,
                    settings_.useHevc ? "HEVC" : "H.264",
                    settings_.supersample720p ? " + Supersampled 720p Lanczos" : "");
        ImGui::Text("Security:        Credentials encrypted with Windows DPAPI (no PSN password stored)");
        c.SecureWipe();
    }

    bool wizardOpen_ = false;
    bool scriptEditorOpen_ = false;
    int  step_ = 1;

    bool chkSameLan_  = true;
    bool chkEnableRp_ = true;
    bool chkRestMode_ = false;
    bool chkGtaFirst_ = false;

    RealGta6Settings settings_;
    char ipBuf_[64] = "";
    char accountIdBuf_[64] = "";
    char pinBuf_[16] = "";
    char scriptBuf_[4096] = "";
    int  verifyMaxTries_ = 5;

    std::string selectedNickname_;
    bool pairedSuccess_ = false;

    mutable std::mutex mu_;
    std::vector<Ps5DiscoveredHost> discoveredHosts_;
    std::string scanError_;
    std::string pairStatusMsg_;
    std::string pairErrMsg_;
    std::string testSummary_;
    bool testPassed_ = false;
    float downloadProg_ = 0.0f;
    std::string downloadMsg_;
    std::string downloadErr_;
    std::string tileCaptureMsg_;

    std::atomic<bool> busy_{false};
    std::atomic<bool> cancelTask_{false};
    std::thread bgThread_;
};

/**
 * Lightweight native Win32 click-through layered HUD pill floating over the live
 * chiaki-ng PS5 stream in BOTH windowed and F11 fullscreen modes (never occluded
 * by child HWNDs and never steals keyboard/controller focus).
 */
class Ps5StreamStatsOverlay {
public:
    Ps5StreamStatsOverlay() = default;
    ~Ps5StreamStatsOverlay() { Destroy(); }

    void Init(HWND ownerHwnd) {
        ownerHwnd_ = ownerHwnd;
    }

    void Update(bool show, const Ps5StreamStats& st, int topOffsetPx) {
        if (!show || !ownerHwnd_ || !IsWindow(ownerHwnd_) || IsIconic(ownerHwnd_)) {
            Hide();
            return;
        }
        if (!hwnd_) {
            CreateOverlayWindow();
            if (!hwnd_) return;
        }

        RECT rc{};
        if (!GetClientRect(ownerHwnd_, &rc)) return;
        POINT pt{ rc.right - kPillW - 14, topOffsetPx + 10 };
        ClientToScreen(ownerHwnd_, &pt);

        const ULONGLONG now = GetTickCount64();
        bool moved = (pt.x != lastX_ || pt.y != lastY_);
        bool needRedraw = !visible_ || (now - lastDrawMs_ >= 450ULL);

        if (moved || !visible_) {
            SetWindowPos(hwnd_, HWND_TOPMOST, pt.x, pt.y, kPillW, kPillH,
                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
            lastX_ = pt.x;
            lastY_ = pt.y;
            visible_ = true;
        }

        if (needRedraw) {
            lastDrawMs_ = now;
            PaintPill(st);
        }
    }

    void Hide() {
        if (hwnd_ && visible_) {
            ShowWindow(hwnd_, SW_HIDE);
            visible_ = false;
        }
    }

    void Destroy() {
        if (hwnd_) {
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
        visible_ = false;
    }

private:
    static constexpr int kPillW = 330;
    static constexpr int kPillH = 54;

    static LRESULT CALLBACK OverlayWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_NCHITTEST) return HTTRANSPARENT;
        if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        return DefWindowProcW(h, m, w, l);
    }

    void CreateOverlayWindow() {
        HINSTANCE hInst = GetModuleHandleW(nullptr);
        static bool registered = false;
        if (!registered) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = OverlayWndProc;
            wc.hInstance = hInst;
            wc.lpszClassName = L"ViceBoxPs5StatsHud";
            RegisterClassExW(&wc);
            registered = true;
        }
        hwnd_ = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
            L"ViceBoxPs5StatsHud", L"",
            WS_POPUP,
            0, 0, kPillW, kPillH,
            ownerHwnd_, nullptr, hInst, nullptr);
        if (hwnd_) {
            SetLayeredWindowAttributes(hwnd_, 0, 226, LWA_ALPHA);
        }
    }

    void PaintPill(const Ps5StreamStats& st) {
        if (!hwnd_) return;
        HDC dc = GetDC(hwnd_);
        if (!dc) return;

        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, kPillW, kPillH);
        HGDIOBJ oldBmp = SelectObject(mem, bmp);

        RECT full{ 0, 0, kPillW, kPillH };
        HBRUSH bgBr = CreateSolidBrush(RGB(11, 16, 28));
        FillRect(mem, &full, bgBr);
        DeleteObject(bgBr);

        HPEN brdPen = CreatePen(PS_SOLID, 1, RGB(52, 168, 255));
        HGDIOBJ oldPen = SelectObject(mem, brdPen);
        HGDIOBJ oldBr = SelectObject(mem, GetStockObject(HOLLOW_BRUSH));
        Rectangle(mem, 0, 0, kPillW, kPillH);
        SelectObject(mem, oldBr);
        SelectObject(mem, oldPen);
        DeleteObject(brdPen);

        SetBkMode(mem, TRANSPARENT);
        HFONT fBold = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        HFONT fMono = CreateFontW(-13, 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_MODERN, L"Consolas");

        // Line 1: PS5 LIVE | Res | Codec
        HGDIOBJ oldF = SelectObject(mem, fBold);
        SetTextColor(mem, RGB(105, 208, 255));
        char line1[128];
        std::snprintf(line1, sizeof(line1), "PS5 REMOTE PLAY  |  %s  |  %s",
                      st.resLabel.c_str(), st.codecLabel.c_str());
        RECT r1{ 11, 6, kPillW - 10, 25 };
        DrawTextA(mem, line1, -1, &r1, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

        // Line 2: Latency | Bitrate | FPS | Loss
        SelectObject(mem, fMono);
        COLORREF latCol = (st.latencyMs <= 12.0) ? RGB(92, 244, 158)
                        : (st.latencyMs <= 28.0) ? RGB(255, 210, 76)
                                                 : RGB(255, 110, 110);
        SetTextColor(mem, latCol);
        char line2[128];
        std::snprintf(line2, sizeof(line2), "%.1f ms  |  %.1f Mbps  |  %.0f FPS  |  Loss %.1f%%",
                      st.latencyMs, st.bitrateMbps, st.fps, st.packetLossPct);
        RECT r2{ 11, 26, kPillW - 10, 48 };
        DrawTextA(mem, line2, -1, &r2, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

        SelectObject(mem, oldF);
        DeleteObject(fBold);
        DeleteObject(fMono);

        BitBlt(dc, 0, 0, kPillW, kPillH, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldBmp);
        DeleteObject(bmp);
        DeleteDC(mem);
        ReleaseDC(hwnd_, dc);
    }

    HWND ownerHwnd_ = nullptr;
    HWND hwnd_ = nullptr;
    bool visible_ = false;
    int lastX_ = -9999;
    int lastY_ = -9999;
    ULONGLONG lastDrawMs_ = 0;
};

} // namespace vicebox

#endif // _WIN32
