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
#include "kbm_focus_policy.h"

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
                    if (!SyncIoctl(h, kIoctlWaitDeviceReady, &wr, sizeof(wr))) {
                        // Old drivers do not implement WAIT_DEVICE_READY; other
                        // failures must not masquerade as a working controller.
                        DWORD error = GetLastError();
                        if (error != ERROR_INVALID_PARAMETER) {
                            UnplugTargetReq unplug{ sizeof(UnplugTargetReq), ser };
                            SyncIoctl(h, kIoctlUnplugTarget, &unplug, sizeof(unplug));
                            continue;
                        }
                    }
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
                    // The OVERLAPPED and input buffer must remain alive until
                    // cancellation completes, even when the wait times out.
                    GetOverlappedResult(h, &ov, &br, TRUE);
                    SetLastError(ERROR_TIMEOUT);
                    ok = FALSE;
                }
            }
        }
        DWORD error = ok ? ERROR_SUCCESS : GetLastError();
        CloseHandle(ov.hEvent);
        if (!ok) SetLastError(error);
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
        QueryPerformanceFrequency(&qpf_);
        if (qpf_.QuadPart <= 0) qpf_.QuadPart = 10000000LL;
        // Register Raw Mouse Input so we get silky 1000Hz relative deltas with zero Windows accel!
        RAWINPUTDEVICE rid{};
        rid.usUsagePage = 0x01; // HID_USAGE_PAGE_GENERIC
        rid.usUsage     = 0x02; // HID_USAGE_GENERIC_MOUSE
        rid.dwFlags     = RIDEV_INPUTSINK;
        rid.hwndTarget  = hostHwnd_;
        rawInputReady_ = RegisterRawInputDevices(&rid, 1, sizeof(rid)) != FALSE;
        rawInputError_ = rawInputReady_ ? 0 : GetLastError();
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = MouseShieldProc;
        wc.lpszClassName = L"AetherixKbmMouseShield";
        wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        RegisterClassExW(&wc);
        // A tiny almost-transparent input window sits under the pinned cursor.
        // Chiaki is a separate process in direct-window mode, so hiding the
        // cursor on the Aetherix UI thread alone cannot hide Chiaki's cursor.
        mouseShield_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            wc.lpszClassName, L"", WS_POPUP, 0, 0, 12, 12, hostHwnd_, nullptr, wc.hInstance, nullptr);
        if (mouseShield_) SetLayeredWindowAttributes(mouseShield_, 0, 1, LWA_ALPHA);
        vigemInstalledCache_.store(vigem_proto::ViGEmDs4Device::IsDriverInstalled());
    }

    void Shutdown() {
        SetMouseLocked(false);
        if (mouseShield_) { DestroyWindow(mouseShield_); mouseShield_ = nullptr; }
        StopLoop();
        vigem_.Disconnect();
        if (installThread_.joinable()) installThread_.join();
    }

    void RefreshViGEmStatus() {
        vigemInstalledCache_.store(vigem_proto::ViGEmDs4Device::IsDriverInstalled());
    }

    bool IsViGEmInstalled() const { return vigemInstalledCache_.load(); }
    bool IsMouseLocked() const { return mouseLocked_.load(); }
    bool IsRawInputReady() const { return rawInputReady_; }
    DWORD RawInputError() const { return rawInputError_; }

    bool IsGameForeground() const {
        HWND fg = GetForegroundWindow();
        if (!fg) return false;
        HWND ch = targetChiakiHwnd_.load();
        HWND root = GetAncestor(fg, GA_ROOT);
        return fg == hostHwnd_ || root == hostHwnd_ ||
               (ch && (fg == ch || root == ch || IsChild(ch, fg)));
    }
    bool IsInstallingViGEm() const { return installingVigem_.load(); }

    std::string GetInstallStatus() const {
        std::lock_guard<std::mutex> lk(installMu_);
        return installMsg_;
    }

    void SetTargetChiakiHwnd(HWND chiakiHwnd) {
        targetChiakiHwnd_.store(chiakiHwnd);
    }

    void SyncConfig(const RealGta6OverlayConfig& cfg, bool sessionLive, bool uOverlayOpen) {
        {
            std::lock_guard<std::mutex> lk(cfgMu_);
            cfg_ = cfg;
            sessionLive_ = sessionLive;
            uOverlayOpen_ = uOverlayOpen;
        } // Never join the worker while holding the mutex it reads.

        bool shouldRun = (sessionLive && cfg.kbmEnabled);
        if (shouldRun && !running_.load()) {
            StartLoop();
        } else if (!shouldRun && running_.load()) {
            StopLoop();
        }
    }

    // Call from Win32 WndProc on WM_INPUT, including while unlocked: raw
    // button-down events are not lost if Chiaki receives a fast click between frames.
    void OnRawInput(LPARAM lParam) {
        UINT sz = sizeof(RAWINPUT);
        RAWINPUT ri{};
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, &ri, &sz, sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1)) {
            return;
        }
        if (ri.header.dwType == RIM_TYPEMOUSE) {
            if (!mouseLocked_.load()) {
                if (ri.data.mouse.usButtonFlags & (RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN)) {
                    GetCursorPos(&pendingClickPoint_);
                    pendingClickWindow_ = WindowFromPoint(pendingClickPoint_);
                    pendingClickTime_ = GetTickCount64();
                    pendingClick_ = true;
                }
                return;
            }
            ++rawMousePackets_;
            float dx = 0.0f;
            float dy = 0.0f;
            if (!(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
                dx = static_cast<float>(ri.data.mouse.lLastX);
                dy = static_cast<float>(ri.data.mouse.lLastY);
                hasLastAbs_ = false;
            } else {
                // Support touchpads / Parsec / RDP / virtual mice cleanly
                LONG ax = ri.data.mouse.lLastX;
                LONG ay = ri.data.mouse.lLastY;
                if (hasLastAbs_) {
                    dx = static_cast<float>(ax - lastAbsX_) * 0.06f;
                    dy = static_cast<float>(ay - lastAbsY_) * 0.06f;
                }
                lastAbsX_ = ax;
                lastAbsY_ = ay;
                hasLastAbs_ = true;
            }
            if (dx != 0.0f || dy != 0.0f) {
                // Guard against bogus cursor-teleport spikes (e.g. RDP/monitor switch) while preserving fast flicks
                dx = std::clamp(dx, -480.0f, 480.0f);
                dy = std::clamp(dy, -480.0f, 480.0f);
                const double tMs = NowQpcMs();
                std::lock_guard<std::mutex> lk(sampleMu_);
                // Preserve natural signed deltas (never wipe opposite-sign samples — wiping creates snap cliffs!)
                samples_[sampleHead_] = { tMs, dx, dy };
                sampleHead_ = (sampleHead_ + 1) % kSampleRingSize;
            }
        }
    }

    bool ConsumeGameClick(const RECT& viewport) {
        const bool pending = pendingClick_;
        pendingClick_ = false;
        HWND root = pendingClickWindow_ ? GetAncestor(pendingClickWindow_, GA_ROOT) : nullptr;
        HWND chiaki = targetChiakiHwnd_.load();
        return KbmAcceptClick(pending, PtInRect(&viewport, pendingClickPoint_) != FALSE,
                              root && (root == hostHwnd_ || root == chiaki),
                              GetTickCount64() - pendingClickTime_);
    }

    unsigned long long RawMousePackets() const { return rawMousePackets_.load(); }
    DWORD MouseCaptureError() const { return mouseCaptureError_; }

    void ClearMouseSamples() {
        std::lock_guard<std::mutex> lk(sampleMu_);
        samples_.fill(MouseSample{});
        sampleHead_ = 0;
        hasLastAbs_ = false;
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
                // Lock OS cursor strictly to a tiny 2x2 center point inside the viewport so
                // shooting (LMB) & aiming (RMB) can NEVER hit header buttons, taskbar, or another monitor!
                int cx = (r.left + r.right) / 2;
                int cy = (r.top + r.bottom) / 2;
                RECT centerPin{ cx - 1, cy - 1, cx + 1, cy + 1 };
                if (!ClipCursor(&centerPin)) {
                    mouseCaptureError_ = GetLastError();
                    mouseLocked_.store(false);
                    return;
                }
                mouseCaptureError_ = 0;
                if (mouseShield_) {
                    SetWindowPos(mouseShield_, HWND_TOP, cx - 6, cy - 6, 12, 12,
                                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
                }
                SetCursorPos(cx, cy);
                SetCursor(nullptr);
            }
            if (!wasLocked) {
                cursorHideCalls_ = 0;
                do { ++cursorHideCalls_; } while (ShowCursor(FALSE) >= 0);
                ClearMouseSamples();
            }
        } else {
            if (wasLocked) {
                ClipCursor(nullptr);
                if (mouseShield_) ShowWindow(mouseShield_, SW_HIDE);
                while (cursorHideCalls_ > 0) { ShowCursor(TRUE); --cursorHideCalls_; }
                ClearMouseSamples();
            }
        }
    }

    void UpdateClipRectIfLocked(const RECT& clipRect) {
        if (!mouseLocked_.load()) return;
        if (clipRect.right <= clipRect.left || clipRect.bottom <= clipRect.top) return;
        const bool moved = clipRect.left != clipRect_.left || clipRect.top != clipRect_.top ||
            clipRect.right != clipRect_.right || clipRect.bottom != clipRect_.bottom;
        clipRect_ = clipRect;
        int cx = (clipRect_.left + clipRect_.right) / 2;
        int cy = (clipRect_.top + clipRect_.bottom) / 2;
        RECT centerPin{ cx - 1, cy - 1, cx + 1, cy + 1 };
        if (moved) ClipCursor(&centerPin);
        // The direct-mode watchdog can raise Chiaki above this window. Reassert
        // the shield only while the game is foreground, without activating it.
        if (mouseShield_ && IsGameForeground())
            SetWindowPos(mouseShield_, HWND_TOP, cx - 6, cy - 6, 12, 12, SWP_NOACTIVATE | SWP_SHOWWINDOW);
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
                installMsg_ = "Installing ViGEmBus v1.22.0 silently (accept UAC prompt — takes ~4 seconds)...";
            }
            SHELLEXECUTEINFOW sei{};
            sei.cbSize       = sizeof(sei);
            sei.fMask        = SEE_MASK_NOCLOSEPROCESS;
            sei.lpVerb       = L"runas";
            sei.lpFile       = exePath.c_str();
            sei.lpParameters = L"/passive /norestart";
            sei.nShow        = SW_SHOWNORMAL;
            if (ShellExecuteExW(&sei) && sei.hProcess) {
                WaitForSingleObject(sei.hProcess, 180000);
                CloseHandle(sei.hProcess);
            }
            bool nowInstalled = vigem_proto::ViGEmDs4Device::IsDriverInstalled();
            vigemInstalledCache_.store(nowInstalled);
            {
                std::lock_guard<std::mutex> lk(installMu_);
                installMsg_ = nowInstalled
                    ? "ViGEmBus v1.22.0 READY! True 360-degree Minecraft-smooth analog mouse look is now LIVE!"
                    : "Installer closed. Click 'Refresh' after setup finishes to activate 360-degree analog mouse.";
            }
            installingVigem_.store(false);
        });
    }

private:
    static LRESULT CALLBACK MouseShieldProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg == WM_SETCURSOR) { SetCursor(nullptr); return TRUE; }
        if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) return 0;
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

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

    double NowQpcMs() const {
        LARGE_INTEGER c{};
        QueryPerformanceCounter(&c);
        return static_cast<double>(c.QuadPart) * 1000.0 / static_cast<double>(qpf_.QuadPart);
    }

    void InputLoop() {
        // 500 Hz (2ms) Adaptive Two-Stage Smooth Mouse-to-Analog Translator (v2)
        // Raised-Cosine velocity kernel + One-Euro adaptive low-pass + progressive soft-knee curve
        // + C1 soft saturation shoulder + output stick slew filter. Zero snappy jumps across 125Hz..8000Hz mice!
        timeBeginPeriod(1);
        double tPrev = NowQpcMs();
        float filtVx = 0.0f;
        float filtVy = 0.0f;
        float smoothRx = 0.0f;
        float smoothRy = 0.0f;
        // 60Hz frame-aligned Sigma-Delta accumulators for the zero-driver keyboard fallback
        double lastFallbackTickMs = tPrev;
        float sdAccumX = 0.0f;
        float sdAccumY = 0.0f;

        auto toStickByte = [](float v) -> BYTE {
            if (std::fabs(v) < 0.002f) return 128;
            return static_cast<BYTE>(std::clamp<long>(std::lround(128.0f + v * 127.0f), 0L, 255L));
        };

        double nextViGEmRetryMs = 0.0;

        while (!stopWorker_.load()) {
            const double tNow = NowQpcMs();
            const float dtSec = std::clamp(static_cast<float>((tNow - tPrev) * 0.001), 0.0005f, 0.025f);
            tPrev = tNow;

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
                filtVx = filtVy = 0.0f;
                smoothRx = smoothRy = 0.0f;
                sdAccumX = sdAccumY = 0.0f;
                Sleep(16);
                continue;
            }

            // Decide active backend: ViGEmBus Virtual DS4 (True 360° Analog) vs Built-In Bridge
            bool wantViGEm = (cfg.kbmBackend == 2) || (cfg.kbmBackend == 0 && vigemInstalledCache_.load());
            if (wantViGEm && !vigem_.IsConnected() && tNow >= nextViGEmRetryMs) {
                nextViGEmRetryMs = tNow + 5000.0;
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
            HWND ch = targetChiakiHwnd_.load();
            bool activeInput = IsGameForeground() && !uOpen;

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

            // Two-Stage Continuous Velocity -> Smooth Progressive Analog Stick Translator
            const bool aiming = pressed[static_cast<int>(PadAction::L2)];
            const float ads = aiming ? cfg.mouseAdsMult : 1.0f;

            if (activeInput && mouseLocked_.load()) {
                const float sm = std::clamp(cfg.mouseSmoothing, 0.0f, 1.0f);
                // Stage 1: Full raised-cosine window (C1 smooth to 0 at boundary — zero cliff drops!)
                const double winMs = 22.0 + static_cast<double>(sm) * 42.0; // 22ms .. 64ms (default ~34.6ms)
                const float effWindowSec = static_cast<float>(0.5 * winMs * 0.001);

                float sumX = 0.0f;
                float sumY = 0.0f;
                {
                    std::lock_guard<std::mutex> lk(sampleMu_);
                    for (const auto& s : samples_) {
                        if (s.timeMs <= 0.0) continue;
                        double age = tNow - s.timeMs;
                        if (age < 0.0 || age > winMs) continue;
                        float u = static_cast<float>(age / winMs);
                        float w = 0.5f * (1.0f + std::cos(3.14159265f * u));
                        sumX += s.dx * w;
                        sumY += s.dy * w;
                    }
                }
                if (cfg.mouseInvertY) sumY = -sumY;

                // True physical mouse velocity in HID counts per second (100% polling-rate independent!)
                const float rawVx = sumX / std::max(0.006f, effWindowSec);
                const float rawVy = sumY / std::max(0.006f, effWindowSec);
                const float rawSpeed = std::sqrt(rawVx * rawVx + rawVy * rawVy);

                // Stage 2: Adaptive One-Euro-style velocity filter
                // Slow micro-aim gets steadier damping; fast sweeps track cleanly; release settles smoothly!
                const float baseTau = 0.008f + sm * 0.036f; // ~18.8ms at default sm=0.30
                float tauVel = baseTau;
                if (rawSpeed < 25.0f) {
                    tauVel = 0.012f + sm * 0.028f; // Smooth natural thumb release (zero abrupt snap-to-0!)
                } else {
                    float speedT = std::clamp((rawSpeed - 250.0f) / 2200.0f, 0.0f, 1.0f);
                    tauVel = baseTau * (1.35f - 0.80f * speedT); // 1.35x steady on micro-aim -> 0.55x on flicks
                }
                const float alphaV = 1.0f - std::exp(-dtSec / std::max(0.003f, tauVel));
                filtVx += (rawVx - filtVx) * alphaV;
                filtVy += (rawVy - filtVy) * alphaV;
                if (rawSpeed < 1.5f && (filtVx * filtVx + filtVy * filtVy) < 2.25f) {
                    filtVx = 0.0f;
                    filtVy = 0.0f;
                }

                // Stage 3: Calibrated proportional mapping (full slow -> medium -> fast range, zero 0->50% snap!)
                // 3400 counts/sec (~57 px/frame at 60Hz) = full 1.0 stick at Master Sens 100%
                const float master = std::clamp(cfg.mouseMasterSens, 0.10f, 6.00f);
                constexpr float kFullStickCps = 3400.0f;
                const float nx = (filtVx * master * cfg.mouseSensX * ads) / kFullStickCps;
                const float ny = (filtVy * master * cfg.mouseSensY * ads) / kFullStickCps;
                const float mag = std::sqrt(nx * nx + ny * ny);

                float targetRx = 0.0f;
                float targetRy = 0.0f;
                if (mag > 0.003f) {
                    // Progressive smoothstep anti-deadzone ramp over [0.003 .. 0.090]:
                    // Clears console ~12% deadzone smoothly on deliberate micro-aim without snapping!
                    float tDz = std::clamp((mag - 0.003f) / 0.087f, 0.0f, 1.0f);
                    float smoothDz = tDz * tDz * (3.0f - 2.0f * tDz);
                    float effDz = std::clamp(cfg.mouseDeadzone, 0.0f, 0.35f) * smoothDz;

                    // C1-continuous soft saturation shoulder above 0.75 (smooth glide to 1.0 on fast flicks!)
                    float softMag = (mag <= 0.75f)
                        ? mag
                        : (0.75f + 0.25f * std::tanh((mag - 0.75f) * 4.0f));

                    // Progressive response curve (1.0=linear, 1.15=silky micro-aim, >1.3=precision, <1.0=snappier)
                    float curveExp = std::clamp(cfg.mouseCurve, 0.50f, 2.00f);
                    float curved = std::pow(std::clamp(softMag, 0.0f, 1.0f), curveExp);
                    float outMag = std::clamp(effDz + (1.0f - effDz) * curved, 0.0f, 1.0f);
                    targetRx = (nx / mag) * outMag;
                    targetRy = (ny / mag) * outMag;
                }

                // Stage 4: Light output stick slew filter removes residual step edges
                const float tauOut = 0.006f + sm * 0.018f; // ~11.4ms at default sm=0.30
                const float alphaO = 1.0f - std::exp(-dtSec / std::max(0.003f, tauOut));
                smoothRx += (targetRx - smoothRx) * alphaO;
                smoothRy += (targetRy - smoothRy) * alphaO;
                if (targetRx == 0.0f && targetRy == 0.0f && (smoothRx * smoothRx + smoothRy * smoothRy) < 0.000016f) {
                    smoothRx = 0.0f;
                    smoothRy = 0.0f;
                }
                smoothRx = std::clamp(smoothRx, -1.0f, 1.0f);
                smoothRy = std::clamp(smoothRy, -1.0f, 1.0f);
            } else {
                filtVx = filtVy = 0.0f;
                smoothRx = smoothRy = 0.0f;
                sdAccumX = sdAccumY = 0.0f;
            }

            // Submit to active backend!
            if (useViGEm) {
                ReleaseAllChiakiKeys();
                vigem_proto::Ds4Report rep{};
                rep.bThumbLX = toStickByte(lx);
                rep.bThumbLY = toStickByte(ly);
                rep.bThumbRX = toStickByte(smoothRx);
                rep.bThumbRY = toStickByte(smoothRy);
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
                // Built-In Zero-Driver Fallback: 60Hz Frame-Aligned Sigma-Delta Modulator
                // Holds each pulse for a full 16.67ms PS5 frame so chiaki-ng never aliases or snaps!
                for (int i = 0; i < kPadActionCount; ++i) {
                    if (pressed[i] != prevChiakiDown_[i]) {
                        PostChiakiKey(ch, GetPadActionMeta(static_cast<PadAction>(i)).chiakiVk, pressed[i]);
                        prevChiakiDown_[i] = pressed[i];
                    }
                }

                if ((tNow - lastFallbackTickMs) >= 16.667) {
                    lastFallbackTickMs = tNow;

                    bool rsR = false, rsL = false, rsD = false, rsU = false;
                    if (std::fabs(smoothRx) < 0.045f) {
                        sdAccumX = 0.0f;
                    } else {
                        sdAccumX = std::clamp(sdAccumX + smoothRx, -1.25f, 1.25f);
                        if (sdAccumX >= 0.50f)       { rsR = true; sdAccumX -= 1.0f; }
                        else if (sdAccumX <= -0.50f) { rsL = true; sdAccumX += 1.0f; }
                    }
                    if (std::fabs(smoothRy) < 0.045f) {
                        sdAccumY = 0.0f;
                    } else {
                        sdAccumY = std::clamp(sdAccumY + smoothRy, -1.25f, 1.25f);
                        if (sdAccumY >= 0.50f)       { rsD = true; sdAccumY -= 1.0f; }
                        else if (sdAccumY <= -0.50f) { rsU = true; sdAccumY += 1.0f; }
                    }

                    if (rsR != prevRsRight_) { PostChiakiKey(ch, kChiakiRsRightVk, rsR); prevRsRight_ = rsR; }
                    if (rsL != prevRsLeft_)  { PostChiakiKey(ch, kChiakiRsLeftVk,  rsL); prevRsLeft_  = rsL; }
                    if (rsD != prevRsDown_)  { PostChiakiKey(ch, kChiakiRsDownVk,  rsD); prevRsDown_  = rsD; }
                    if (rsU != prevRsUp_)    { PostChiakiKey(ch, kChiakiRsUpVk,    rsU); prevRsUp_    = rsU; }
                }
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
                    ? "ViGEmBus 500Hz Smooth Analog Mouse (Two-Stage One-Euro LIVE)"
                    : "60Hz Sigma-Delta Fallback (Click 1-Click ViGEmBus for True Smooth Analog!)";
            }

            Sleep(2);
        }

        ReleaseAllChiakiKeys();
        vigem_.Disconnect();
        timeEndPeriod(1);
    }

    struct MouseSample {
        double timeMs = 0.0;
        float  dx     = 0.0f;
        float  dy     = 0.0f;
    };
    static constexpr size_t kSampleRingSize = 512;

    HWND hostHwnd_ = nullptr;
    LARGE_INTEGER qpf_{};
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
    HWND mouseShield_ = nullptr;
    POINT pendingClickPoint_{};
    HWND pendingClickWindow_ = nullptr;
    ULONGLONG pendingClickTime_ = 0;
    bool pendingClick_ = false; // UI thread only
    std::atomic<unsigned long long> rawMousePackets_{0};
    DWORD mouseCaptureError_ = 0;
    bool rawInputReady_ = false;
    DWORD rawInputError_ = 0;
    int cursorHideCalls_ = 0; // ShowCursor's counter belongs to the UI thread

    std::atomic<bool> vigemInstalledCache_{ false };

    std::mutex sampleMu_;
    std::array<MouseSample, kSampleRingSize> samples_{};
    size_t sampleHead_ = 0;
    bool   hasLastAbs_ = false;
    LONG   lastAbsX_   = 0;
    LONG   lastAbsY_   = 0;
    RECT   clipRect_{};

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
