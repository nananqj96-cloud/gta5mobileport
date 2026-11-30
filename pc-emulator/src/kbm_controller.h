#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <winhttp.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "real_gta6_config.h"

namespace vicebox {

// ============================================================================
// Pure C++ ViGEmBus Virtual DualShock 4 Client (Zero External DLLs!)
// Verified byte-for-byte against nefarius/ViGEmClient BusShared.h + Common.h
// ============================================================================
namespace vigem_proto {

// {96E42B22-F5E9-42F8-B043-ED0F932F014F}
static const GUID kGuidDevInterfaceViGEm = {
    0x96E42B22, 0xF5E9, 0x42F8, { 0xB0, 0x43, 0xED, 0x0F, 0x93, 0x2F, 0x01, 0x4F }
};

static constexpr ULONG kCommonVersion = 0x0001;
static constexpr ULONG kIoctlBase     = 0x801;

static constexpr DWORD kIoctlPluginTarget     = CTL_CODE(FILE_DEVICE_BUS_EXTENDER, kIoctlBase + 0x000, METHOD_BUFFERED, FILE_WRITE_DATA);
static constexpr DWORD kIoctlUnplugTarget     = CTL_CODE(FILE_DEVICE_BUS_EXTENDER, kIoctlBase + 0x001, METHOD_BUFFERED, FILE_WRITE_DATA);
static constexpr DWORD kIoctlCheckVersion     = CTL_CODE(FILE_DEVICE_BUS_EXTENDER, kIoctlBase + 0x002, METHOD_BUFFERED, FILE_WRITE_DATA);
static constexpr DWORD kIoctlWaitDeviceReady  = CTL_CODE(FILE_DEVICE_BUS_EXTENDER, kIoctlBase + 0x003, METHOD_BUFFERED, FILE_WRITE_DATA);
static constexpr DWORD kIoctlDs4SubmitReport  = CTL_CODE(FILE_DEVICE_BUS_EXTENDER, kIoctlBase + 0x202, METHOD_BUFFERED, FILE_WRITE_DATA);

enum TargetType : ULONG {
    Xbox360Wired    = 0,
    DualShock4Wired = 2
};

struct CheckVersionReq {
    ULONG Size;
    ULONG Version;
};

struct PluginTargetReq {
    ULONG      Size;
    ULONG      SerialNo;
    TargetType TargetTypeVal;
    USHORT     VendorId;
    USHORT     ProductId;
};

struct UnplugTargetReq {
    ULONG Size;
    ULONG SerialNo;
};

struct WaitReadyReq {
    ULONG Size;
    ULONG SerialNo;
};

struct Ds4Report {
    BYTE   bThumbLX;
    BYTE   bThumbLY;
    BYTE   bThumbRX;
    BYTE   bThumbRY;
    USHORT wButtons;
    BYTE   bSpecial;
    BYTE   bTriggerL;
    BYTE   bTriggerR;
};

struct Ds4SubmitReportReq {
    ULONG     Size;
    ULONG     SerialNo;
    Ds4Report Report;
};

enum Ds4Buttons : USHORT {
    DS4_SQUARE    = 1 << 4,
    DS4_CROSS     = 1 << 5,
    DS4_CIRCLE    = 1 << 6,
    DS4_TRIANGLE  = 1 << 7,
    DS4_L1        = 1 << 8,
    DS4_R1        = 1 << 9,
    DS4_L2_BTN    = 1 << 10,
    DS4_R2_BTN    = 1 << 11,
    DS4_SHARE     = 1 << 12,
    DS4_OPTIONS   = 1 << 13,
    DS4_L3        = 1 << 14,
    DS4_R3        = 1 << 15
};

enum Ds4Special : BYTE {
    DS4_PS       = 1 << 0,
    DS4_TOUCHPAD = 1 << 1
};

enum Ds4Dpad : USHORT {
    DPAD_N    = 0x0,
    DPAD_NE   = 0x1,
    DPAD_E    = 0x2,
    DPAD_SE   = 0x3,
    DPAD_S    = 0x4,
    DPAD_SW   = 0x5,
    DPAD_W    = 0x6,
    DPAD_NW   = 0x7,
    DPAD_NONE = 0x8
};

class ViGEmDs4Device {
public:
    ViGEmDs4Device() = default;
    ~ViGEmDs4Device() { Disconnect(); }

    static bool IsDriverInstalled() {
        HDEVINFO devInfo = SetupDiGetClassDevsW(
            &kGuidDevInterfaceViGEm, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (devInfo == INVALID_HANDLE_VALUE) return false;
        SP_DEVICE_INTERFACE_DATA iface{};
        iface.cbSize = sizeof(iface);
        bool found = (SetupDiEnumDeviceInterfaces(devInfo, nullptr, &kGuidDevInterfaceViGEm, 0, &iface) != FALSE);
        SetupDiDestroyDeviceInfoList(devInfo);
        return found;
    }

    bool Connect() {
        Disconnect();
        HDEVINFO devInfo = SetupDiGetClassDevsW(
            &kGuidDevInterfaceViGEm, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (devInfo == INVALID_HANDLE_VALUE) return false;

        SP_DEVICE_INTERFACE_DATA iface{};
        iface.cbSize = sizeof(iface);
        bool opened = false;

        for (DWORD idx = 0; SetupDiEnumDeviceInterfaces(devInfo, nullptr, &kGuidDevInterfaceViGEm, idx, &iface); ++idx) {
            DWORD reqLen = 0;
            SetupDiGetDeviceInterfaceDetailW(devInfo, &iface, nullptr, 0, &reqLen, nullptr);
            if (reqLen == 0) continue;
            std::vector<uint8_t> buf(reqLen);
            auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
            detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
            if (!SetupDiGetDeviceInterfaceDetailW(devInfo, &iface, detail, reqLen, nullptr, nullptr)) continue;

            HANDLE h = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr);
            if (h == INVALID_HANDLE_VALUE) continue;

            CheckVersionReq ver{ sizeof(CheckVersionReq), kCommonVersion };
            if (!SyncIoctl(h, kIoctlCheckVersion, &ver, sizeof(ver))) {
                CloseHandle(h);
                continue;
            }

            // Try serials 1..4 in case another app already owns serial 1
            for (ULONG ser = 1; ser <= 4; ++ser) {
                PluginTargetReq plug{};
                plug.Size          = sizeof(PluginTargetReq);
                plug.SerialNo      = ser;
                plug.TargetTypeVal = DualShock4Wired;
                plug.VendorId      = 0x054C; // Sony
                plug.ProductId     = 0x09CC; // DualShock 4 v2 (natively recognized by chiaki-ng SDL!)
                if (SyncIoctl(h, kIoctlPluginTarget, &plug, sizeof(plug))) {
                    WaitReadyReq wr{ sizeof(WaitReadyReq), ser };
                    SyncIoctl(h, kIoctlWaitDeviceReady, &wr, sizeof(wr));
                    hBus_ = h;
                    serial_ = ser;
                    opened = true;
                    break;
                }
            }
            if (opened) break;
            CloseHandle(h);
        }

        SetupDiDestroyDeviceInfoList(devInfo);
        if (opened) {
            Ds4Report neutral{};
            neutral.bThumbLX = 0x80;
            neutral.bThumbLY = 0x80;
            neutral.bThumbRX = 0x80;
            neutral.bThumbRY = 0x80;
            neutral.wButtons = DPAD_NONE;
            SubmitReport(neutral);
        }
        return opened;
    }

    void Disconnect() {
        if (hBus_ != INVALID_HANDLE_VALUE) {
            if (serial_ != 0) {
                UnplugTargetReq unplug{ sizeof(UnplugTargetReq), serial_ };
                SyncIoctl(hBus_, kIoctlUnplugTarget, &unplug, sizeof(unplug));
            }
            CloseHandle(hBus_);
            hBus_ = INVALID_HANDLE_VALUE;
            serial_ = 0;
        }
    }

    bool IsConnected() const { return hBus_ != INVALID_HANDLE_VALUE && serial_ != 0; }

    bool SubmitReport(const Ds4Report& rep) {
        if (!IsConnected()) return false;
        Ds4SubmitReportReq req{};
        req.Size     = sizeof(Ds4SubmitReportReq);
        req.SerialNo = serial_;
        req.Report   = rep;
        return SyncIoctl(hBus_, kIoctlDs4SubmitReport, &req, sizeof(req));
    }

private:
    static bool SyncIoctl(HANDLE h, DWORD code, void* inBuf, DWORD inLen) {
        OVERLAPPED ov{};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ov.hEvent) return false;
        DWORD br = 0;
        BOOL ok = DeviceIoControl(h, code, inBuf, inLen, nullptr, 0, &br, &ov);
        if (!ok) {
            if (GetLastError() == ERROR_IO_PENDING) {
                DWORD wait = WaitForSingleObject(ov.hEvent, 1500);
                if (wait == WAIT_OBJECT_0) {
                    ok = GetOverlappedResult(h, &ov, &br, FALSE);
                } else {
                    CancelIoEx(h, &ov);
                    ok = FALSE;
                }
            }
        }
        CloseHandle(ov.hEvent);
        return ok != FALSE;
    }

    HANDLE hBus_   = INVALID_HANDLE_VALUE;
    ULONG  serial_ = 0;
};

} // namespace vigem_proto

// Live snapshot for the visual DualSense diagram in the U-key GUI!
struct VirtualPadState {
    float lx = 0.0f; // -1..+1
    float ly = 0.0f; // -1..+1 (up = -1, down = +1)
    float rx = 0.0f; // -1..+1
    float ry = 0.0f; // -1..+1
    float l2 = 0.0f; // 0..1
    float r2 = 0.0f; // 0..1
    std::array<bool, kPadActionCount> pressed{};
    bool mouseLocked      = false;
    bool usingViGEm       = false;
    bool vigemInstalled   = false;
    std::string backendStatus = "Standby";
};

class KbmControllerEngine {
public:
    KbmControllerEngine() = default;
    ~KbmControllerEngine() { Shutdown(); }

    void Init(HWND hostHwnd) {
        hostHwnd_ = hostHwnd;
        // Register Raw Mouse Input so we get silky 1000Hz relative deltas with zero Windows accel!
        RAWINPUTDEVICE rid{};
        rid.usUsagePage = 0x01; // HID_USAGE_PAGE_GENERIC
        rid.usUsage     = 0x02; // HID_USAGE_GENERIC_MOUSE
        rid.dwFlags     = RIDEV_INPUTSINK;
        rid.hwndTarget  = hostHwnd_;
        RegisterRawInputDevices(&rid, 1, sizeof(rid));
        vigemInstalledCache_.store(vigem_proto::ViGEmDs4Device::IsDriverInstalled());
    }

    void Shutdown() {
        SetMouseLocked(false);
        StopLoop();
        vigem_.Disconnect();
        if (installThread_.joinable()) installThread_.join();
    }

    void RefreshViGEmStatus() {
        vigemInstalledCache_.store(vigem_proto::ViGEmDs4Device::IsDriverInstalled());
    }

    bool IsViGEmInstalled() const { return vigemInstalledCache_.load(); }
    bool IsMouseLocked() const { return mouseLocked_.load(); }
    bool IsInstallingViGEm() const { return installingVigem_.load(); }

    std::string GetInstallStatus() const {
        std::lock_guard<std::mutex> lk(installMu_);
        return installMsg_;
    }

    void SetTargetChiakiHwnd(HWND chiakiHwnd) {
        targetChiakiHwnd_.store(chiakiHwnd);
    }

    void SyncConfig(const RealGta6OverlayConfig& cfg, bool sessionLive, bool uOverlayOpen) {
        std::lock_guard<std::mutex> lk(cfgMu_);
        cfg_ = cfg;
        sessionLive_ = sessionLive;
        uOverlayOpen_ = uOverlayOpen;

        bool shouldRun = (sessionLive && cfg.kbmEnabled);
        if (shouldRun && !running_.load()) {
            StartLoop();
        } else if (!shouldRun && running_.load()) {
            StopLoop();
        }
    }

    // Call from Win32 WndProc on WM_INPUT
    void OnRawInput(LPARAM lParam) {
        if (!mouseLocked_.load()) return;
        UINT sz = sizeof(RAWINPUT);
        RAWINPUT ri{};
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, &ri, &sz, sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1)) {
            return;
        }
        if (ri.header.dwType == RIM_TYPEMOUSE) {
            if (!(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
                LONG dx = ri.data.mouse.lLastX;
                LONG dy = ri.data.mouse.lLastY;
                if (dx != 0 || dy != 0) {
                    rawDxAccum_.fetch_add(dx, std::memory_order_relaxed);
                    rawDyAccum_.fetch_add(dy, std::memory_order_relaxed);
                }
            }
        }
    }

    void SetMouseLocked(bool lock, const RECT* clipRect = nullptr) {
        bool wasLocked = mouseLocked_.exchange(lock);
        if (lock) {
            RECT r{};
            if (clipRect && (clipRect->right > clipRect->left) && (clipRect->bottom > clipRect->top)) {
                r = *clipRect;
            } else if (hostHwnd_ && IsWindow(hostHwnd_)) {
                RECT cr{};
                GetClientRect(hostHwnd_, &cr);
                POINT tl{ cr.left, cr.top + 54 };
                POINT br{ cr.right, cr.bottom };
                ClientToScreen(hostHwnd_, &tl);
                ClientToScreen(hostHwnd_, &br);
                r = { tl.x, tl.y, br.x, br.y };
            }
            if (r.right > r.left && r.bottom > r.top) {
                clipRect_ = r;
                // Lock OS cursor strictly to a tiny 4x4 center point inside the viewport so
                // shooting (LMB) & aiming (RMB) can NEVER hit header buttons, taskbar, or another monitor!
                int cx = (r.left + r.right) / 2;
                int cy = (r.top + r.bottom) / 2;
                RECT centerPin{ cx - 2, cy - 2, cx + 2, cy + 2 };
                ClipCursor(&centerPin);
                SetCursorPos(cx, cy);
            }
            if (!wasLocked) {
                while (ShowCursor(FALSE) >= 0) {}
                rawDxAccum_.store(0);
                rawDyAccum_.store(0);
            }
        } else {
            if (wasLocked) {
                ClipCursor(nullptr);
                while (ShowCursor(TRUE) < 0) {}
            }
        }
    }

    void UpdateClipRectIfLocked(const RECT& clipRect) {
        if (!mouseLocked_.load()) return;
        if (clipRect.right <= clipRect.left || clipRect.bottom <= clipRect.top) return;
        clipRect_ = clipRect;
        int cx = (clipRect_.left + clipRect_.right) / 2;
        int cy = (clipRect_.top + clipRect_.bottom) / 2;
        RECT centerPin{ cx - 2, cy - 2, cx + 2, cy + 2 };
        ClipCursor(&centerPin);
    }

    VirtualPadState GetLiveState() const {
        std::lock_guard<std::mutex> lk(stateMu_);
        VirtualPadState st = liveState_;
        st.mouseLocked    = mouseLocked_.load();
        st.vigemInstalled = vigemInstalledCache_.load();
        return st;
    }

    // 1-Click Official ViGEmBus v1.22.0 Installer from nefarius/ViGEmBus GitHub Releases
    void StartInstallViGEmBus() {
        if (installingVigem_.exchange(true)) return;
        if (installThread_.joinable()) installThread_.join();
        {
            std::lock_guard<std::mutex> lk(installMu_);
            installMsg_ = "Downloading official ViGEmBus v1.22.0 signed driver from GitHub...";
        }
        installThread_ = std::thread([this]() {
            wchar_t tmpDir[MAX_PATH]{};
            GetTempPathW(MAX_PATH, tmpDir);
            std::wstring exePath = std::wstring(tmpDir) + L"ViGEmBus_1.22.0_x64_x86_arm64.exe";

            bool ok = DownloadFileHttps(
                L"github.com",
                L"/nefarius/ViGEmBus/releases/download/v1.22.0/ViGEmBus_1.22.0_x64_x86_arm64.exe",
                exePath);

            if (!ok) {
                std::lock_guard<std::mutex> lk(installMu_);
                installMsg_ = "Download failed — check internet or install ViGEmBus manually from GitHub.";
                installingVigem_.store(false);
                return;
            }
            {
                std::lock_guard<std::mutex> lk(installMu_);
                installMsg_ = "Launching ViGEmBus installer (accept UAC prompt to enable analog mouse look)...";
            }
            SHELLEXECUTEINFOW sei{};
            sei.cbSize = sizeof(sei);
            sei.fMask  = SEE_MASK_NOCLOSEPROCESS;
            sei.lpVerb = L"runas";
            sei.lpFile = exePath.c_str();
            sei.nShow  = SW_SHOWNORMAL;
            if (ShellExecuteExW(&sei) && sei.hProcess) {
                WaitForSingleObject(sei.hProcess, 180000);
                CloseHandle(sei.hProcess);
            }
            bool nowInstalled = vigem_proto::ViGEmDs4Device::IsDriverInstalled();
            vigemInstalledCache_.store(nowInstalled);
            {
                std::lock_guard<std::mutex> lk(installMu_);
                installMsg_ = nowInstalled
                    ? "ViGEmBus v1.22.0 installed! Full 360° analog DualShock 4 mouse look is now ACTIVE!"
                    : "Installer closed. Click 'Refresh Status' after setup completes.";
            }
            installingVigem_.store(false);
        });
    }

private:
    static bool DownloadFileHttps(const wchar_t* host, const wchar_t* path, const std::wstring& destPath) {
        HINTERNET hSession = WinHttpOpen(L"ViceBoxX-ViGEmInstaller/3.4",
                                         WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                         WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hSession) return false;
        DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(hSession, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));

        HINTERNET hConn = WinHttpConnect(hSession, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!hConn) { WinHttpCloseHandle(hSession); return false; }

        HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (!hReq) { WinHttpCloseHandle(hConn); WinHttpCloseHandle(hSession); return false; }

        bool ok = false;
        if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(hReq, nullptr)) {
            DWORD status = 0, stLen = sizeof(status);
            WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &stLen, WINHTTP_NO_HEADER_INDEX);
            if (status == 200) {
                HANDLE hFile = CreateFileW(destPath.c_str(), GENERIC_WRITE, 0, nullptr,
                                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (hFile != INVALID_HANDLE_VALUE) {
                    uint8_t buf[32768];
                    DWORD avail = 0;
                    ok = true;
                    while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                        DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
                        DWORD rd = 0;
                        if (!WinHttpReadData(hReq, buf, toRead, &rd) || rd == 0) { ok = false; break; }
                        DWORD wr = 0;
                        if (!WriteFile(hFile, buf, rd, &wr, nullptr) || wr != rd) { ok = false; break; }
                    }
                    CloseHandle(hFile);
                }
            }
        }
        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSession);
        return ok;
    }

    void StartLoop() {
        StopLoop();
        stopWorker_.store(false);
        running_.store(true);
        worker_ = std::thread([this]() { InputLoop(); });
    }

    void StopLoop() {
        stopWorker_.store(true);
        if (worker_.joinable()) worker_.join();
        running_.store(false);
        ReleaseAllChiakiKeys();
        vigem_.Disconnect();
        std::lock_guard<std::mutex> lk(stateMu_);
        liveState_ = VirtualPadState{};
        liveState_.backendStatus = "Off";
    }

    static void PostChiakiKey(HWND hwnd, UINT vk, bool down) {
        if (!hwnd || !IsWindow(hwnd) || vk == 0) return;
        UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
        LPARAM lp = 1 | (static_cast<LPARAM>(scan & 0xFF) << 16);
        if (vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT ||
            vk == VK_PRIOR || vk == VK_NEXT || vk == VK_HOME || vk == VK_END ||
            vk == VK_INSERT || vk == VK_DELETE) {
            lp |= (1LL << 24); // Extended key flag
        }
        if (!down) {
            lp |= (1LL << 30) | (1LL << 31);
            PostMessageW(hwnd, WM_KEYUP, static_cast<WPARAM>(vk), lp);
        } else {
            PostMessageW(hwnd, WM_KEYDOWN, static_cast<WPARAM>(vk), lp);
        }
    }

    void ReleaseAllChiakiKeys() {
        HWND ch = targetChiakiHwnd_.load();
        for (int i = 0; i < kPadActionCount; ++i) {
            if (prevChiakiDown_[i]) {
                PostChiakiKey(ch, GetPadActionMeta(static_cast<PadAction>(i)).chiakiVk, false);
                prevChiakiDown_[i] = false;
            }
        }
        if (prevRsUp_)    { PostChiakiKey(ch, kChiakiRsUpVk,    false); prevRsUp_ = false; }
        if (prevRsDown_)  { PostChiakiKey(ch, kChiakiRsDownVk,  false); prevRsDown_ = false; }
        if (prevRsLeft_)  { PostChiakiKey(ch, kChiakiRsLeftVk,  false); prevRsLeft_ = false; }
        if (prevRsRight_) { PostChiakiKey(ch, kChiakiRsRightVk, false); prevRsRight_ = false; }
    }

    static bool IsVkDown(uint32_t vk) {
        if (vk == 0 || vk > 254) return false;
        return (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0;
    }

    void InputLoop() {
        // 250 Hz (4ms) ultra-responsive GTA VI Mouse+Keyboard -> Controller translation engine
        timeBeginPeriod(1);
        LARGE_INTEGER qpf{}, qpcPrev{};
        QueryPerformanceFrequency(&qpf);
        QueryPerformanceCounter(&qpcPrev);
        auto nowMs = [&]() -> double {
            LARGE_INTEGER c{};
            QueryPerformanceCounter(&c);
            return static_cast<double>(c.QuadPart) * 1000.0 / static_cast<double>(qpf.QuadPart);
        };

        double prevTickMs = nowMs();
        double lastMoveMs = 0.0;
        float velX = 0.0f;      // Smoothed pixels per 16.67ms frame
        float velY = 0.0f;
        float smoothRx = 0.0f;
        float smoothRy = 0.0f;
        // Built-In Zero-Driver pixel-accumulator state (eliminates 8ms PWM jitter!)
        float accKeyX = 0.0f;
        float accKeyY = 0.0f;

        while (!stopWorker_.load()) {
            const double tNow = nowMs();
            const float dtMs = std::clamp(static_cast<float>(tNow - prevTickMs), 1.0f, 32.0f);
            prevTickMs = tNow;

            RealGta6OverlayConfig cfg;
            bool live = false;
            bool uOpen = false;
            {
                std::lock_guard<std::mutex> lk(cfgMu_);
                cfg = cfg_;
                live = sessionLive_;
                uOpen = uOverlayOpen_;
            }

            if (!live || !cfg.kbmEnabled) {
                velX = velY = smoothRx = smoothRy = accKeyX = accKeyY = 0.0f;
                Sleep(16);
                continue;
            }

            // Decide active backend: ViGEmBus Virtual DS4 vs Zero-Driver Built-In Chiaki Bridge
            bool wantViGEm = (cfg.kbmBackend == 2) || (cfg.kbmBackend == 0 && vigemInstalledCache_.load());
            if (wantViGEm && !vigem_.IsConnected()) {
                if (vigem_proto::ViGEmDs4Device::IsDriverInstalled()) {
                    vigemInstalledCache_.store(true);
                    vigem_.Connect();
                } else {
                    vigemInstalledCache_.store(false);
                }
            } else if (!wantViGEm && vigem_.IsConnected()) {
                vigem_.Disconnect();
            }
            const bool useViGEm = vigem_.IsConnected();

            // Check whether input should actively drive the game right now
            HWND fg = GetForegroundWindow();
            HWND ch = targetChiakiHwnd_.load();
            bool appFocused = (fg == hostHwnd_ || (ch && fg == ch));
            bool activeInput = appFocused && !uOpen;

            std::array<bool, kPadActionCount> pressed{};
            if (activeInput) {
                for (int i = 0; i < kPadActionCount; ++i) {
                    uint32_t vk = cfg.bindings[i];
                    if ((vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON) && !mouseLocked_.load()) {
                        pressed[i] = false;
                    } else {
                        pressed[i] = IsVkDown(vk);
                    }
                }
            }

            // Compute Left Stick from WASD bindings
            float lx = (pressed[static_cast<int>(PadAction::LStickRight)] ? 1.0f : 0.0f) -
                       (pressed[static_cast<int>(PadAction::LStickLeft)]  ? 1.0f : 0.0f);
            float ly = (pressed[static_cast<int>(PadAction::LStickDown)]  ? 1.0f : 0.0f) -
                       (pressed[static_cast<int>(PadAction::LStickUp)]    ? 1.0f : 0.0f);
            float lLen = std::sqrt(lx * lx + ly * ly);
            if (lLen > 1.0f) { lx /= lLen; ly /= lLen; }

            // Continuous timestamped mouse velocity estimator (butter-smooth across 125Hz..1000Hz mice!)
            int dx = rawDxAccum_.exchange(0, std::memory_order_relaxed);
            int dy = rawDyAccum_.exchange(0, std::memory_order_relaxed);

            const bool aiming = pressed[static_cast<int>(PadAction::L2)];
            const float ads = aiming ? cfg.mouseAdsMult : 1.0f;

            if (activeInput && mouseLocked_.load()) {
                if (dx != 0 || dy != 0) {
                    // Instantaneous speed in pixels per 60Hz frame (16.67ms)
                    // Use gap since last move (clamped 4..18ms) so 125Hz mice don't double-spike or stutter!
                    float gapMs = (lastMoveMs > 0.0) ? std::clamp(static_cast<float>(tNow - lastMoveMs), 4.0f, 18.0f) : 8.0f;
                    lastMoveMs = tNow;

                    float instVx = (static_cast<float>(dx) / gapMs) * 16.667f;
                    float instVy = (static_cast<float>(dy) / gapMs) * 16.667f;
                    if (cfg.mouseInvertY) instVy = -instVy;

                    // Cancel residual opposite velocity immediately on direction reversal for crisp flicks!
                    if (velX * instVx < 0.0f) velX = 0.0f;
                    if (velY * instVy < 0.0f) velY = 0.0f;

                    float blend = std::clamp(0.82f - cfg.mouseSmoothing * 0.60f, 0.25f, 0.92f);
                    velX = velX + (instVx - velX) * blend;
                    velY = velY + (instVy - velY) * blend;

                    // Feed pixel-accumulator for zero-driver mode with instant reversal snap
                    float sdx = static_cast<float>(dx) * cfg.mouseSensX * ads;
                    float sdy = static_cast<float>(cfg.mouseInvertY ? -dy : dy) * cfg.mouseSensY * ads;
                    if (accKeyX * sdx < 0.0f) accKeyX = 0.0f;
                    if (accKeyY * sdy < 0.0f) accKeyY = 0.0f;
                    accKeyX = std::clamp(accKeyX + sdx, -42.0f, 42.0f);
                    accKeyY = std::clamp(accKeyY + sdy, -42.0f, 42.0f);
                } else {
                    double idleMs = (lastMoveMs > 0.0) ? (tNow - lastMoveMs) : 999.0;
                    if (idleMs <= 16.0) {
                        // Inter-poll coast window for 125Hz/250Hz mice: hold momentum smoothly!
                        velX *= 0.93f;
                        velY *= 0.93f;
                    } else {
                        // Mouse genuinely stopped: crisp zero snap with zero floaty drift!
                        velX *= 0.45f;
                        velY *= 0.45f;
                        if (std::fabs(velX) < 0.15f) velX = 0.0f;
                        if (std::fabs(velY) < 0.15f) velY = 0.0f;
                    }
                }

                // True GTA Console Radial Deadzone Jump + Natural Non-Linear Response Curve
                // 26 px/frame at sens=1.0 -> full 100% stick; subtle 3px swipes clear GTA's ~22% deadzone cleanly!
                float nx = (velX * cfg.mouseSensX * ads) / 26.0f;
                float ny = (velY * cfg.mouseSensY * ads) / 26.0f;
                float mag = std::sqrt(nx * nx + ny * ny);
                if (mag > 0.012f) {
                    float dz = std::clamp(cfg.mouseDeadzone, 0.0f, 0.40f);
                    float curved = std::pow(std::min(mag, 1.0f), 0.62f);
                    float boosted = std::min(1.0f, dz + (1.0f - dz) * curved);
                    smoothRx = std::clamp((nx / mag) * boosted, -1.0f, 1.0f);
                    smoothRy = std::clamp((ny / mag) * boosted, -1.0f, 1.0f);
                } else {
                    smoothRx = 0.0f;
                    smoothRy = 0.0f;
                }
            } else {
                velX = velY = smoothRx = smoothRy = accKeyX = accKeyY = 0.0f;
            }

            // Submit to active backend!
            if (useViGEm) {
                ReleaseAllChiakiKeys();
                vigem_proto::Ds4Report rep{};
                rep.bThumbLX = static_cast<BYTE>(std::clamp(static_cast<int>(128.0f + lx * 127.0f), 0, 255));
                rep.bThumbLY = static_cast<BYTE>(std::clamp(static_cast<int>(128.0f + ly * 127.0f), 0, 255));
                rep.bThumbRX = static_cast<BYTE>(std::clamp(static_cast<int>(128.0f + smoothRx * 127.0f), 0, 255));
                rep.bThumbRY = static_cast<BYTE>(std::clamp(static_cast<int>(128.0f + smoothRy * 127.0f), 0, 255));
                rep.bTriggerL = pressed[static_cast<int>(PadAction::L2)] ? 255 : 0;
                rep.bTriggerR = pressed[static_cast<int>(PadAction::R2)] ? 255 : 0;

                // D-Pad 8-way hat
                bool du = pressed[static_cast<int>(PadAction::DpadUp)];
                bool dd = pressed[static_cast<int>(PadAction::DpadDown)];
                bool dl = pressed[static_cast<int>(PadAction::DpadLeft)];
                bool dr = pressed[static_cast<int>(PadAction::DpadRight)];
                USHORT dpad = vigem_proto::DPAD_NONE;
                if (du && dr) dpad = vigem_proto::DPAD_NE;
                else if (du && dl) dpad = vigem_proto::DPAD_NW;
                else if (dd && dr) dpad = vigem_proto::DPAD_SE;
                else if (dd && dl) dpad = vigem_proto::DPAD_SW;
                else if (du) dpad = vigem_proto::DPAD_N;
                else if (dd) dpad = vigem_proto::DPAD_S;
                else if (dl) dpad = vigem_proto::DPAD_W;
                else if (dr) dpad = vigem_proto::DPAD_E;
                rep.wButtons = dpad;

                if (pressed[static_cast<int>(PadAction::Cross)])    rep.wButtons |= vigem_proto::DS4_CROSS;
                if (pressed[static_cast<int>(PadAction::Circle)])   rep.wButtons |= vigem_proto::DS4_CIRCLE;
                if (pressed[static_cast<int>(PadAction::Square)])   rep.wButtons |= vigem_proto::DS4_SQUARE;
                if (pressed[static_cast<int>(PadAction::Triangle)]) rep.wButtons |= vigem_proto::DS4_TRIANGLE;
                if (pressed[static_cast<int>(PadAction::L1)])       rep.wButtons |= vigem_proto::DS4_L1;
                if (pressed[static_cast<int>(PadAction::R1)])       rep.wButtons |= vigem_proto::DS4_R1;
                if (pressed[static_cast<int>(PadAction::L2)])       rep.wButtons |= vigem_proto::DS4_L2_BTN;
                if (pressed[static_cast<int>(PadAction::R2)])       rep.wButtons |= vigem_proto::DS4_R2_BTN;
                if (pressed[static_cast<int>(PadAction::L3)])       rep.wButtons |= vigem_proto::DS4_L3;
                if (pressed[static_cast<int>(PadAction::R3)])       rep.wButtons |= vigem_proto::DS4_R3;
                if (pressed[static_cast<int>(PadAction::Options)])  rep.wButtons |= vigem_proto::DS4_OPTIONS;
                if (pressed[static_cast<int>(PadAction::Share)])    rep.wButtons |= vigem_proto::DS4_SHARE;
                if (pressed[static_cast<int>(PadAction::Touchpad)]) rep.bSpecial |= vigem_proto::DS4_TOUCHPAD;
                if (pressed[static_cast<int>(PadAction::PsButton)]) rep.bSpecial |= vigem_proto::DS4_PS;
                vigem_.SubmitReport(rep);
            } else if (ch && IsWindow(ch)) {
                // Zero-Driver Built-In Chiaki Key Bridge: smooth continuous impulse-hold mouse look (ZERO PWM flicker!)
                for (int i = 0; i < kPadActionCount; ++i) {
                    if (pressed[i] != prevChiakiDown_[i]) {
                        PostChiakiKey(ch, GetPadActionMeta(static_cast<PadAction>(i)).chiakiVk, pressed[i]);
                        prevChiakiDown_[i] = pressed[i];
                    }
                }

                // Drain accumulated mouse displacement smoothly while holding right-stick continuously
                const float drain = 0.85f * dtMs;
                const float engageThresh = 2.0f;
                const float releaseThresh = 0.45f;

                bool rsR = prevRsRight_;
                bool rsL = prevRsLeft_;
                if (accKeyX >= engageThresh)       { rsR = true;  rsL = false; }
                else if (accKeyX <= -engageThresh) { rsL = true;  rsR = false; }
                else if (std::fabs(accKeyX) <= releaseThresh) { rsR = false; rsL = false; }

                bool rsD = prevRsDown_;
                bool rsU = prevRsUp_;
                if (accKeyY >= engageThresh)       { rsD = true;  rsU = false; }
                else if (accKeyY <= -engageThresh) { rsU = true;  rsD = false; }
                else if (std::fabs(accKeyY) <= releaseThresh) { rsD = false; rsU = false; }

                if (accKeyX > 0.0f) accKeyX = std::max(0.0f, accKeyX - drain);
                else if (accKeyX < 0.0f) accKeyX = std::min(0.0f, accKeyX + drain);
                if (accKeyY > 0.0f) accKeyY = std::max(0.0f, accKeyY - drain);
                else if (accKeyY < 0.0f) accKeyY = std::min(0.0f, accKeyY + drain);

                if (rsR != prevRsRight_) { PostChiakiKey(ch, kChiakiRsRightVk, rsR); prevRsRight_ = rsR; }
                if (rsL != prevRsLeft_)  { PostChiakiKey(ch, kChiakiRsLeftVk,  rsL); prevRsLeft_  = rsL; }
                if (rsD != prevRsDown_)  { PostChiakiKey(ch, kChiakiRsDownVk,  rsD); prevRsDown_  = rsD; }
                if (rsU != prevRsUp_)    { PostChiakiKey(ch, kChiakiRsUpVk,    rsU); prevRsUp_    = rsU; }
            }

            // Publish live virtual pad telemetry for visual DualSense UI
            {
                std::lock_guard<std::mutex> lk(stateMu_);
                liveState_.lx = lx;
                liveState_.ly = ly;
                liveState_.rx = smoothRx;
                liveState_.ry = smoothRy;
                liveState_.l2 = pressed[static_cast<int>(PadAction::L2)] ? 1.0f : 0.0f;
                liveState_.r2 = pressed[static_cast<int>(PadAction::R2)] ? 1.0f : 0.0f;
                liveState_.pressed = pressed;
                liveState_.usingViGEm = useViGEm;
                liveState_.backendStatus = useViGEm
                    ? "ViGEmBus Virtual DualShock 4 (Full 360 Analog Mouse Look)"
                    : "Built-In Zero-Driver Impulse Bridge (Install ViGEmBus for True Analog)";
            }

            Sleep(4);
        }

        ReleaseAllChiakiKeys();
        vigem_.Disconnect();
        timeEndPeriod(1);
    }

    HWND hostHwnd_ = nullptr;
    std::atomic<HWND> targetChiakiHwnd_{ nullptr };

    std::mutex cfgMu_;
    RealGta6OverlayConfig cfg_;
    bool sessionLive_ = false;
    bool uOverlayOpen_ = false;

    mutable std::mutex stateMu_;
    VirtualPadState liveState_;

    std::atomic<bool> running_{ false };
    std::atomic<bool> stopWorker_{ false };
    std::atomic<bool> mouseLocked_{ false };
    std::atomic<bool> vigemInstalledCache_{ false };
    std::atomic<int>  rawDxAccum_{ 0 };
    std::atomic<int>  rawDyAccum_{ 0 };
    RECT clipRect_{};

    vigem_proto::ViGEmDs4Device vigem_;
    std::array<bool, kPadActionCount> prevChiakiDown_{};
    bool prevRsUp_ = false, prevRsDown_ = false, prevRsLeft_ = false, prevRsRight_ = false;
    std::thread worker_;

    std::atomic<bool> installingVigem_{ false };
    mutable std::mutex installMu_;
    std::string installMsg_;
    std::thread installThread_;
};

} // namespace vicebox

#endif // _WIN32
