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
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "imgui.h"
#include "saas_theme.h"
#include "ps5_vault.h"
#include "ps5_protocol.h"
#include "ps5_chiaki.h"

namespace vicebox {

/**
 * Interactive Guided PS5 Setup Wizard + Inline Async Helper for the dedicated "Real GTA 6" Tab.
 *
 *   Step 1: Download & SHA-256 Verify Official Unmodified chiaki-ng v1.10.1
 *   Step 2: Discover PS5 on Home Network (UDP 9302) or Enter Manual IP
 *   Step 3: Base64 PSN Account ID (never asks for PSN password)
 *   Step 4: Pair PS5 with 8-Digit Link Device PIN & Encrypt with Windows DPAPI
 *   Step 5: Stream Quality & Connection Test
 *
 * Also exposes shared thread-safe async operations (download, LAN scan, IP probe, pair, test)
 * so the dedicated Real GTA 6 tab can run everything inline without needing to open a popup.
 */
class Ps5WizardUi {
public:
    Ps5WizardUi() = default;
    ~Ps5WizardUi() { JoinBgTask(); }

    void SyncFromCreds(const Ps5Credentials& existingCreds) {
        if (!existingCreds.ps5Ip.empty() && ipBuf_[0] == '\0') {
            std::snprintf(ipBuf_, sizeof(ipBuf_), "%s", existingCreds.ps5Ip.c_str());
        }
        if (!existingCreds.psnAccountIdB64.empty() && accountIdBuf_[0] == '\0') {
            std::snprintf(accountIdBuf_, sizeof(accountIdBuf_), "%s", existingCreds.psnAccountIdB64.c_str());
        }
        if (!existingCreds.serverNickname.empty() && selectedNickname_.empty()) {
            selectedNickname_ = existingCreds.serverNickname;
        }
        pairedSuccess_ = existingCreds.IsComplete();
    }

    void OpenWizard(const RealGta6Settings& currentSettings, const Ps5Credentials& existingCreds) {
        wizardOpen_ = true;
        step_ = 1;
        settings_ = currentSettings;
        std::snprintf(ipBuf_, sizeof(ipBuf_), "%s", existingCreds.ps5Ip.c_str());
        std::snprintf(accountIdBuf_, sizeof(accountIdBuf_), "%s", existingCreds.psnAccountIdB64.c_str());
        SecureZeroMemory(pinBuf_, sizeof(pinBuf_));
        selectedNickname_ = existingCreds.serverNickname;
        pairedSuccess_ = existingCreds.IsComplete();
        {
            std::lock_guard<std::mutex> lk(mu_);
            scanError_.clear();
            pairStatusMsg_.clear();
            pairErrMsg_.clear();
            testSummary_.clear();
            downloadErr_.clear();
        }
    }

    bool IsAnyModalOpen() const {
        return wizardOpen_;
    }

    void JoinBackgroundTask() {
        JoinBgTask();
    }

    // ---- Shared Inline Async Helpers for the Dedicated "Real GTA 6" Tab ----
    bool IsBusy() const { return busy_.load(); }
    char* IpBuf() { return ipBuf_; }
    size_t IpBufSize() const { return sizeof(ipBuf_); }
    char* AccountIdBuf() { return accountIdBuf_; }
    size_t AccountIdBufSize() const { return sizeof(accountIdBuf_); }
    char* PinBuf() { return pinBuf_; }
    size_t PinBufSize() const { return sizeof(pinBuf_); }

    void StartDownloadChiaki(const std::function<void(const std::string&)>& onLog) {
        LaunchBgTask([this, onLog]() {
            std::wstring exeW;
            std::string err;
            bool ok = RealGta6Controller::EnsureChiakiInstalled(
                [this](float f, const std::string& msg) {
                    std::lock_guard<std::mutex> lk(mu_);
                    downloadProg_ = f;
                    downloadMsg_ = msg;
                },
                exeW, err, &cancelTask_);
            std::lock_guard<std::mutex> lk(mu_);
            if (ok) {
                downloadProg_ = 1.0f;
                downloadMsg_ = "Official chiaki-ng v1.10.1 verified (SHA-256 OK) and ready!";
                downloadErr_.clear();
                if (onLog) onLog("[REALGTA6] Downloaded and SHA-256 verified official chiaki-ng v1.10.1.");
            } else {
                downloadErr_ = err;
            }
        });
    }

    void StartLanScan(const std::function<void(const std::string&)>& onLog) {
        LaunchBgTask([this, onLog]() {
            auto found = ps5_proto::DiscoverPs5OnLan(2200);
            std::lock_guard<std::mutex> lk(mu_);
            discoveredHosts_ = found;
            if (found.empty()) {
                scanError_ = "No PS5 answered LAN broadcast (UDP 9302). Check both devices are on the same network with Remote Play ON, or type your PS5 IP manually.";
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

    void StartVerifyIp(const std::string& ipCopy) {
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

    void StartPairPs5(RealGta6Controller& ctrl, uint32_t parsedPin,
                      const std::function<void(const std::string&)>& onLog) {
        std::string ipStr(ipBuf_);
        std::string acctStr(accountIdBuf_);
        SecureZeroMemory(pinBuf_, sizeof(pinBuf_));

        LaunchBgTask([this, &ctrl, ipStr, acctStr, parsedPin, onLog]() mutable {
            std::array<uint8_t, 8> acctBytes{};
            std::string normB64, acctErr;
            if (!ps5_codec::ValidatePsnAccountId(acctStr, acctBytes, normB64, acctErr)) {
                std::lock_guard<std::mutex> lk(mu_);
                pairErrMsg_ = acctErr;
                return;
            }

            Ps5Credentials newCreds{};
            std::string regErr;
            bool ok = ps5_proto::RegisterPs5Host(ipStr, acctBytes, parsedPin, newCreds, regErr);
            parsedPin = 0;
            SecureZeroMemory(acctBytes.data(), acctBytes.size());

            if (ok) {
                newCreds.psnAccountIdB64 = normB64;
                std::string saveErr;
                if (Ps5CredentialVault::Save(newCreds, saveErr)) {
                    ctrl.SetCredsInMemory(newCreds);
                    std::lock_guard<std::mutex> lk(mu_);
                    pairedSuccess_ = true;
                    selectedNickname_ = newCreds.serverNickname;
                    pairStatusMsg_ = "LINKED! Paired with " + newCreds.serverNickname +
                                     " (" + newCreds.ps5Ip + ") and encrypted with Windows DPAPI.";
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

    void StartConnectionTest(RealGta6Controller& ctrl, const std::function<void(const std::string&)>& onLog) {
        LaunchBgTask([this, &ctrl, onLog]() {
            std::string report;
            bool allOk = true;

            if (!RealGta6Controller::FindChiakiExePathW().empty()) {
                report += "[PASS] Official chiaki-ng v1.10.1 installed & SHA-256 verified.\n";
            } else {
                report += "[INFO] chiaki-ng not downloaded yet (auto-downloads on first Connect).\n";
            }

            Ps5Credentials c = ctrl.GetCredsCopy();
            if (!c.IsComplete()) {
                report += "[FAIL] No paired PS5 in Windows DPAPI vault yet.\n";
                allOk = false;
            } else {
                report += "[PASS] Encrypted DPAPI vault loaded for " + c.serverNickname + " (" + c.ps5Ip + ").\n";
                Ps5DiscoveredHost h{};
                std::string pe;
                if (ps5_proto::ProbePs5Host(c.ps5Ip, h, pe, 2200)) {
                    const char* st = (h.state == Ps5PowerState::Ready) ? "Awake"
                                   : (h.state == Ps5PowerState::Standby) ? "Rest Mode" : "Unknown";
                    char buf[256];
                    std::snprintf(buf, sizeof(buf),
                                  "[PASS] PS5 answered LAN probe: %s | State: %s | Ping: %.1f ms\n",
                                  h.hostName.c_str(), st, h.rttMs);
                    report += buf;
                    if (!h.runningAppName.empty()) {
                        report += "[INFO] Active PS5 Title: " + h.runningAppName + "\n";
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

    struct InlineUiSnapshot {
        std::vector<Ps5DiscoveredHost> hosts;
        std::string scanError;
        std::string pairStatus;
        std::string pairErr;
        std::string testSummary;
        bool testPassed = false;
        float downloadProg = 0.0f;
        std::string downloadMsg;
        std::string downloadErr;
    };

    InlineUiSnapshot GetInlineSnapshot() const {
        std::lock_guard<std::mutex> lk(mu_);
        InlineUiSnapshot s;
        s.hosts = discoveredHosts_;
        s.scanError = scanError_;
        s.pairStatus = pairStatusMsg_;
        s.pairErr = pairErrMsg_;
        s.testSummary = testSummary_;
        s.testPassed = testPassed_;
        s.downloadProg = downloadProg_;
        s.downloadMsg = downloadMsg_;
        s.downloadErr = downloadErr_;
        return s;
    }

    void ClearMessagesAfterForget() {
        std::lock_guard<std::mutex> lk(mu_);
        pairedSuccess_ = false;
        selectedNickname_.clear();
        pairStatusMsg_.clear();
        pairErrMsg_.clear();
        testSummary_.clear();
        ipBuf_[0] = '\0';
        accountIdBuf_[0] = '\0';
        SecureZeroMemory(pinBuf_, sizeof(pinBuf_));
    }

    /**
     * Renders the optional 5-Step Guided PS5 Setup Wizard popup.
     */
    void Render(RealGta6Controller& ctrl,
                const std::function<void(const RealGta6Settings&)>& onApplySettings,
                const std::function<void(const std::string&)>& onLog) {
        if (wizardOpen_) {
            ImGui::OpenPopup("PS5 Remote Play Setup Wizard##ps5wiz");
        }
        RenderWizardModal(ctrl, onApplySettings, onLog);
    }

private:
    void JoinBgTask() {
        cancelTask_.store(true);
        if (bgThread_.joinable()) {
            bgThread_.join();
        }
        busy_.store(false);
        cancelTask_.store(false);
    }

    void LaunchBgTask(std::function<void()> fn) {
        if (busy_.load()) return;
        if (bgThread_.joinable()) bgThread_.join();
        cancelTask_.store(false);
        busy_.store(true);
        bgThread_ = std::thread([this, f = std::move(fn)]() {
            f();
            busy_.store(false);
        });
    }

    void RenderWizardModal(RealGta6Controller& ctrl,
                           const std::function<void(const RealGta6Settings&)>& onApplySettings,
                           const std::function<void(const std::string&)>& onLog) {
        ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f,
                                       vp->WorkPos.y + vp->WorkSize.y * 0.5f),
                                ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(std::min(760.0f, vp->WorkSize.x - 40.0f),
                                        std::min(560.0f, vp->WorkSize.y - 40.0f)),
                                 ImGuiCond_Always);

        const SaasTheme& th = GetActiveTheme();
        ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(th.surfaceBase.x, th.surfaceBase.y, th.surfaceBase.z, 0.98f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(th.accentPrimary.x, th.accentPrimary.y, th.accentPrimary.z, 0.72f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24, 20));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.0f);

        bool open = wizardOpen_;
        if (ImGui::BeginPopupModal("PS5 Remote Play Setup Wizard##ps5wiz", &open,
                                   ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse)) {
            static const char* kStepTitles[5] = {
                "Step 1 of 5 — Download Official chiaki-ng Engine",
                "Step 2 of 5 — Find Your PS5 on Home Network",
                "Step 3 of 5 — Enter Your PSN Account ID",
                "Step 4 of 5 — Pair Your PS5 with 8-Digit PIN",
                "Step 5 of 5 — Stream Quality & Connection Test"
            };

            ImGui::TextColored(th.accentSecondary, "%s", kStepTitles[std::clamp(step_ - 1, 0, 4)]);
            ImGui::ProgressBar(static_cast<float>(step_) / 5.0f, ImVec2(-1, 6), "");
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            ImGui::BeginChild("wiz_body", ImVec2(0, -56), false);
            switch (step_) {
                case 1: RenderStep1Chiaki(onLog); break;
                case 2: RenderStep2FindPs5(onLog); break;
                case 3: RenderStep3AccountId(); break;
                case 4: RenderStep4PairPin(ctrl, onLog); break;
                case 5: RenderStep5QualityAndTest(ctrl, onLog); break;
            }
            ImGui::EndChild();

            ImGui::Separator();
            ImGui::Spacing();

            ImGui::BeginDisabled(busy_.load());
            if (step_ > 1) {
                if (ImGui::Button("<< Back", ImVec2(110, 32))) {
                    --step_;
                }
                ImGui::SameLine();
            }
            if (ImGui::Button("Close", ImVec2(95, 32))) {
                wizardOpen_ = false;
                ImGui::CloseCurrentPopup();
            }

            float rightX = ImGui::GetWindowContentRegionMax().x;
            if (step_ < 5) {
                bool canNext = true;
                if (step_ == 2 && std::strlen(ipBuf_) < 7) canNext = false;
                if (step_ == 3) {
                    std::array<uint8_t, 8> acctBytes{};
                    std::string normB64, err;
                    if (!ps5_codec::ValidatePsnAccountId(accountIdBuf_, acctBytes, normB64, err)) canNext = false;
                }
                if (step_ == 4 && !pairedSuccess_ && !ctrl.HasRegisteredPs5()) canNext = false;

                ImGui::SameLine(rightX - 135.0f);
                ImGui::BeginDisabled(!canNext);
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.11f, 0.48f, 0.92f, 1.0f));
                if (ImGui::Button("Next >>", ImVec2(135, 32))) {
                    ++step_;
                }
                ImGui::PopStyleColor();
                ImGui::EndDisabled();
            } else {
                ImGui::SameLine(rightX - 180.0f);
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.10f, 0.64f, 0.36f, 1.0f));
                if (ImGui::Button("Save & Finish", ImVec2(180, 32))) {
                    if (onApplySettings) onApplySettings(settings_);
                    wizardOpen_ = false;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopStyleColor();
            }
            ImGui::EndDisabled();

            ImGui::EndPopup();
        }
        if (!open) wizardOpen_ = false;

        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
    }

    void RenderStep1Chiaki(const std::function<void(const std::string&)>& onLog) {
        ImGui::TextWrapped(
            "Real GTA 6 streams your actual PS5 screen directly inside the ViceBox X window using the "
            "official unmodified open-source chiaki-ng v1.10.1 engine (OpenGL in-window mode — zero fake intro, zero fake UI).");
        ImGui::Spacing();
        ImGui::BulletText("PS5 Checklist: Make sure Settings > System > Remote Play > Enable Remote Play is ON.");
        ImGui::BulletText("Rest Mode Wake: Settings > System > Power Saving > Features Available in Rest Mode > Enable Turning On PS5 from Network.");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        bool installed = !RealGta6Controller::FindChiakiExePathW().empty();
        if (installed) {
            ImGui::TextColored(ImVec4(0.32f, 0.96f, 0.62f, 1.0f),
                               "[READY] Official chiaki-ng v1.10.1 is installed and SHA-256 verified!");
        } else {
            ImGui::TextColored(ImVec4(1.0f, 0.80f, 0.36f, 1.0f),
                               "Official chiaki-ng v1.10.1 (~113 MB) is not downloaded yet.");
            ImGui::Spacing();
            ImGui::BeginDisabled(busy_.load());
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.50f, 0.94f, 1.0f));
            if (ImGui::Button(busy_.load() ? "Downloading & Verifying..." : "Download Official chiaki-ng v1.10.1 Now", ImVec2(340, 34))) {
                StartDownloadChiaki(onLog);
            }
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
        }

        auto snap = GetInlineSnapshot();
        if (busy_.load() || snap.downloadProg > 0.0f) {
            ImGui::Spacing();
            ImGui::ProgressBar(snap.downloadProg, ImVec2(-1, 18), snap.downloadMsg.c_str());
        }
        if (!snap.downloadErr.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.42f, 1.0f), "%s", snap.downloadErr.c_str());
        }
    }

    void RenderStep2FindPs5(const std::function<void(const std::string&)>& onLog) {
        ImGui::TextWrapped(
            "Make sure your PS5 is turned ON (or in Rest Mode) on the same Wi-Fi/Ethernet network as this PC.");
        ImGui::Spacing();

        ImGui::BeginDisabled(busy_.load());
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.50f, 0.94f, 1.0f));
        if (ImGui::Button(busy_.load() ? "Scanning Home Network..." : "Scan Home Network for PS5", ImVec2(250, 32))) {
            StartLanScan(onLog);
        }
        ImGui::PopStyleColor();
        ImGui::EndDisabled();

        auto snap = GetInlineSnapshot();
        if (!snap.hosts.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.40f, 0.96f, 0.65f, 1.0f), "Discovered PS5 Consoles (click to select):");
            for (size_t i = 0; i < snap.hosts.size(); ++i) {
                const auto& h = snap.hosts[i];
                const char* stStr = (h.state == Ps5PowerState::Ready) ? "Awake"
                                  : (h.state == Ps5PowerState::Standby) ? "Rest Mode" : "Unknown";
                char label[256];
                std::snprintf(label, sizeof(label), "%s  (%s)  -  %s  |  %.1f ms##wizh%zu",
                              h.hostName.c_str(), h.ip.c_str(), stStr, h.rttMs, i);
                bool sel = (std::string(ipBuf_) == h.ip);
                if (ImGui::Selectable(label, sel, 0, ImVec2(0, 26))) {
                    std::snprintf(ipBuf_, sizeof(ipBuf_), "%s", h.ip.c_str());
                    selectedNickname_ = h.hostName;
                }
            }
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::Text("PS5 Local IP Address:");
        ImGui::SetNextItemWidth(260);
        ImGui::InputText("##wiz_ip", ipBuf_, sizeof(ipBuf_));
        ImGui::SameLine();
        ImGui::BeginDisabled(busy_.load() || std::strlen(ipBuf_) < 7);
        if (ImGui::Button("Verify IP", ImVec2(120, 26))) {
            StartVerifyIp(ipBuf_);
        }
        ImGui::EndDisabled();

        if (!snap.scanError.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.56f, 0.36f, 1.0f), "%s", snap.scanError.c_str());
        }
    }

    void RenderStep3AccountId() {
        ImGui::TextWrapped(
            "Sony Remote Play pairing requires your 8-byte Base64 PSN Account ID (e.g. 'AbCdEfGhIjK='). "
            "This is NOT your PSN password — ViceBox X never asks for or stores your PlayStation password.");
        ImGui::Spacing();

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.44f, 0.84f, 1.0f));
        if (ImGui::Button("Open Official chiaki-ng Account ID Guide in Browser", ImVec2(390, 30))) {
            ShellExecuteA(nullptr, "open", kChiakiWikiAccountUrl, nullptr, nullptr, SW_SHOWNORMAL);
        }
        ImGui::PopStyleColor();
        ImGui::Spacing();

        ImGui::Text("Your Base64 PSN Account ID:");
        ImGui::SetNextItemWidth(340);
        ImGui::InputText("##wiz_acct", accountIdBuf_, sizeof(accountIdBuf_));

        std::array<uint8_t, 8> acctBytes{};
        std::string normB64, valErr;
        if (std::strlen(accountIdBuf_) > 0) {
            if (ps5_codec::ValidatePsnAccountId(accountIdBuf_, acctBytes, normB64, valErr)) {
                ImGui::TextColored(ImVec4(0.35f, 0.96f, 0.62f, 1.0f), "Valid 8-byte Base64 PSN Account ID!");
            } else {
                ImGui::TextColored(ImVec4(1.0f, 0.48f, 0.42f, 1.0f), "%s", valErr.c_str());
            }
        }
    }

    void RenderStep4PairPin(RealGta6Controller& ctrl, const std::function<void(const std::string&)>& onLog) {
        ImGui::TextWrapped(
            "On your PS5, open Settings > System > Remote Play > Link Device, then type the 8-digit code below:");
        ImGui::Spacing();
        ImGui::TextColored(ImVec4(0.68f, 0.84f, 1.0f, 1.0f), "Target PS5 IP: %s", ipBuf_);
        ImGui::Spacing();

        ImGui::Text("8-Digit PS5 Pairing PIN:");
        ImGui::SetNextItemWidth(210);
        ImGui::InputText("##wiz_pin", pinBuf_, sizeof(pinBuf_), ImGuiInputTextFlags_CharsDecimal);

        uint32_t parsedPin = 0;
        std::string pinErr;
        bool pinValid = ps5_codec::ValidatePin8(pinBuf_, parsedPin, pinErr);
        ImGui::SameLine();

        ImGui::BeginDisabled(busy_.load() || !pinValid);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.64f, 0.36f, 1.0f));
        if (ImGui::Button(busy_.load() ? "Pairing with PS5..." : "Link PS5 Now", ImVec2(190, 28))) {
            StartPairPs5(ctrl, parsedPin, onLog);
        }
        ImGui::PopStyleColor();
        ImGui::EndDisabled();

        if (std::strlen(pinBuf_) > 0 && !pinValid) {
            ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.36f, 1.0f), "%s", pinErr.c_str());
        }

        auto snap = GetInlineSnapshot();
        if (!snap.pairStatus.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.35f, 0.96f, 0.62f, 1.0f), "%s", snap.pairStatus.c_str());
        }
        if (!snap.pairErr.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.42f, 1.0f), "%s", snap.pairErr.c_str());
        }
        if (ctrl.HasRegisteredPs5() && snap.pairStatus.empty()) {
            Ps5Credentials c = ctrl.GetCredsCopy();
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(0.42f, 0.88f, 1.0f, 1.0f),
                               "Already paired with %s (%s) in Windows DPAPI vault.",
                               c.serverNickname.c_str(), c.ps5Ip.c_str());
            c.SecureWipe();
        }
    }

    void RenderStep5QualityAndTest(RealGta6Controller& ctrl, const std::function<void(const std::string&)>& onLog) {
        ImGui::Text("Resolution:");
        ImGui::SameLine();
        if (ImGui::RadioButton("1080p##wr1", settings_.res1080p)) settings_.res1080p = true;
        ImGui::SameLine();
        if (ImGui::RadioButton("720p##wr2", !settings_.res1080p)) settings_.res1080p = false;

        ImGui::SameLine(250);
        ImGui::Text("FPS:");
        ImGui::SameLine();
        if (ImGui::RadioButton("60 FPS##wf1", settings_.fps == 60)) settings_.fps = 60;
        ImGui::SameLine();
        if (ImGui::RadioButton("30 FPS##wf2", settings_.fps == 30)) settings_.fps = 30;

        ImGui::Spacing();
        ImGui::Text("Codec:");
        ImGui::SameLine();
        if (ImGui::RadioButton("H.264 (Recommended)##wc1", !settings_.useHevc)) settings_.useHevc = false;
        ImGui::SameLine();
        if (ImGui::RadioButton("HEVC (H.265)##wc2", settings_.useHevc)) settings_.useHevc = true;

        ImGui::Spacing();
        ImGui::SetNextItemWidth(340);
        ImGui::SliderInt("Bitrate##wbr", &settings_.bitrateMbps, 5, 50, "%d Mbps");
        ImGui::Checkbox("Supersampled 1080p -> 720p (Lanczos)", &settings_.supersample720p);
        ImGui::Checkbox("Show Live Stream Stats HUD", &settings_.showStreamStats);
        ImGui::Checkbox("Put PS5 in Rest Mode on Disconnect", &settings_.sleepOnDisconnect);

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::BeginDisabled(busy_.load());
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.12f, 0.50f, 0.94f, 1.0f));
        if (ImGui::Button(busy_.load() ? "Testing PS5..." : "Run Connection Test", ImVec2(220, 30))) {
            StartConnectionTest(ctrl, onLog);
        }
        ImGui::PopStyleColor();
        ImGui::EndDisabled();

        auto snap = GetInlineSnapshot();
        if (!snap.testSummary.empty()) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.03f, 0.05f, 0.09f, 0.92f));
            ImGui::BeginChild("wiz_test_box", ImVec2(-1, 115), true);
            ImGui::TextColored(snap.testPassed ? ImVec4(0.42f, 0.96f, 0.64f, 1.0f) : ImVec4(1.0f, 0.72f, 0.36f, 1.0f),
                               "%s", snap.testSummary.c_str());
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }
    }

    bool wizardOpen_ = false;
    int  step_ = 1;

    RealGta6Settings settings_;
    char ipBuf_[64] = "";
    char accountIdBuf_[64] = "";
    char pinBuf_[16] = "";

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

        HGDIOBJ oldF = SelectObject(mem, fBold);
        SetTextColor(mem, RGB(105, 208, 255));
        char line1[128];
        std::snprintf(line1, sizeof(line1), "PS5 LIVE  |  %s  |  %s",
                      st.resLabel.c_str(), st.codecLabel.c_str());
        RECT r1{ 11, 6, kPillW - 10, 25 };
        DrawTextA(mem, line1, -1, &r1, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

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
