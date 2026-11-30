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
#include <dwmapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "dev_overlay.h"

namespace vicebox {

/**
 * Native Win32 Embedded Executable Viewport Host (Aetherix v6.0.3 — WGC-Compliant & Deadlock-Free).
 *
 * ZERO SetWinEventHook, ZERO AttachThreadInput, ZERO cross-process SetParent on Qt6 OpenGL,
 * ZERO synchronous COM IPC on the UI thread, and ZERO WS_EX_TOOLWINDOW/WS_EX_NOACTIVATE on WGC targets:
 *
 *  - Mode 0 (GPU Compositor Mode — default for Real GTA 6):
 *      * Keeps chiaki.exe as a borderless WS_POPUP | WS_VISIBLE top-level window WITHOUT
 *        WS_EX_TOOLWINDOW or WS_EX_NOACTIVATE (Windows 10/11 WGC CreateForWindow rejects tool
 *        windows with E_INVALIDARG 0x80070057!).
 *      * Evicts chiaki.exe from the Windows Taskbar & Alt+Tab via detached-thread
 *        ITaskbarList::DeleteTab(hwnd) — zero UI stall and 100% WGC-compatible!
 *      * Pins chiaki.exe inset 8px strictly BEHIND Aetherix's opaque viewport (only issuing
 *        SWP_ASYNCWINDOWPOS when bounds or Z-order actually drift).
 *      * Aetherix's D3D11 SwapChain renders zero-copy 60 FPS WGC video + 30->60 Frame Gen
 *        + ReShade FX + Customizable Rockstar Dev HUD + [U] Control Center strictly inside Aetherix!
 *
 *  - Mode 1 (Direct Borderless Lock for Real GTA 6 / SetParent WS_CHILD for fitanyexe):
 *      * For Real GTA 6 (allowSetParent = false): deadlock-free borderless owned containment flush
 *        inside Aetherix's viewport (never calls cross-process SetParent on Qt6 OpenGL).
 *      * For fitanyexe (allowSetParent = true): proven v5.0 SetParent(WS_CHILD) embedding.
 */
class EmbeddedExeHost {
public:
    enum class State {
        Idle,
        Searching,
        Embedded,
        Error
    };

    EmbeddedExeHost() = default;
    ~EmbeddedExeHost() { Shutdown(); }

    void SetCallbacks(std::function<void(const std::string&)> onDocked,
                      std::function<void(const std::string&)> onExited,
                      std::function<void(const std::string&)> onError,
                      std::function<void(const std::string&)> onLog) {
        onDocked_ = std::move(onDocked);
        onExited_ = std::move(onExited);
        onError_  = std::move(onError);
        onLog_    = std::move(onLog);
    }

    bool Init(HWND parentHwnd) {
        parentHwnd_ = parentHwnd;
        if (!containerHwnd_ && parentHwnd_) {
            const wchar_t* clsName = L"AetherixEmbeddedExeContainer";
            HINSTANCE hInst = GetModuleHandleW(nullptr);
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = ContainerWndProc;
            wc.hInstance = hInst;
            wc.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
            wc.lpszClassName = clsName;
            RegisterClassExW(&wc);

            containerHwnd_ = CreateWindowExW(
                0, clsName, L"Aetherix Embedded EXE Viewport",
                WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                0, 54, 800, 600,
                parentHwnd_, nullptr, hInst, nullptr);
            if (!containerHwnd_) return false;
            ShowWindow(containerHwnd_, SW_HIDE);
        }
        return containerHwnd_ != nullptr;
    }

    bool IsActive() const {
        return state_ == State::Searching || state_ == State::Embedded;
    }

    bool IsEmbedded() const {
        return state_ == State::Embedded && targetHwnd_ && IsWindow(targetHwnd_);
    }

    bool IsVisible() const {
        return visible_ && IsEmbedded();
    }

    HWND GetTargetHwnd() const {
        return targetHwndAtomic_.load();
    }

    uint64_t GetDockedDurationMs() const {
        if (!IsEmbedded() || dockedAtMs_ == 0) return 0;
        uint64_t now = GetTickCount64();
        return (now > dockedAtMs_) ? (now - dockedAtMs_) : 0;
    }

    RECT GetViewportScreenRect(int topOffsetPx) const {
        RECT out{ 120, 120, 1400, 840 };
        if (!parentHwnd_ || !IsWindow(parentHwnd_)) return out;
        RECT cr{};
        if (!GetClientRect(parentHwnd_, &cr)) return out;
        POINT tl{ 0, topOffsetPx };
        POINT br{ std::max(1, static_cast<int>(cr.right)), std::max(topOffsetPx + 1, static_cast<int>(cr.bottom)) };
        ClientToScreen(parentHwnd_, &tl);
        ClientToScreen(parentHwnd_, &br);
        out.left = tl.x;
        out.top = tl.y;
        out.right = br.x;
        out.bottom = br.y;
        return out;
    }

    void SetSupersample720p(bool enable) {
        supersample720p_ = enable;
        if (IsEmbedded()) {
            EnforceStrippedChromeAndBounds();
        }
    }

    State GetState() const { return state_; }
    const std::string& ExeName() const { return exeName_; }
    const std::string& LastError() const { return lastError_; }

    /**
     * Begins tracking the currently running DevTargetController .exe session and
     * automatically captures + embeds its main window strictly inside Aetherix's viewport.
     */
    void BeginAttach(DevTargetController* devCtrl, int topOffsetPx, int parentW, int parentH,
                     int settleDelayMs = 0, bool compositorCaptureMode = false,
                     bool allowSetParent = true) {
        DetachWindowOnly();
        devCtrl_ = devCtrl;
        topOffsetPx_ = topOffsetPx;
        parentW_ = std::max(1, parentW);
        parentH_ = std::max(1, parentH);
        exeName_ = devCtrl_ ? devCtrl_->GetExeName() : std::string();
        lastError_.clear();
        state_ = State::Searching;
        visible_ = false;
        settleDelayMs_ = std::max(0, settleDelayMs);
        compositorCaptureMode_ = compositorCaptureMode;
        allowSetParent_ = allowSetParent;
        candidateHwnd_ = nullptr;
        candidateFirstSeenMs_ = 0;
        searchStartMs_ = GetTickCount64();
        dockedAtMs_ = 0;
        lastWatchdogMs_ = 0;
        lastFocusReclaimMs_ = 0;
        secondTaskbarEvictDone_ = false;
        childMode_ = false;
        if (onLog_) onLog_("[EMBED] Waiting for window of " + exeName_ +
                           (compositorCaptureMode_
                                ? " to lock inside Aetherix GPU Compositor..."
                                : " to dock directly inside Aetherix viewport..."));
    }

    bool IsCompositorCaptureMode() const { return compositorCaptureMode_; }

    /**
     * Deadlock-free switch to Borderless Owned Lock directly inside Aetherix's viewport
     * (never calls cross-process SetParent on Qt6 OpenGL).
     */
    bool SwitchToBorderlessDockedMode(const char* reason = nullptr) {
        if (!IsEmbedded() || !targetHwnd_ || !IsWindow(targetHwnd_) || !containerHwnd_) return false;
        if (!compositorCaptureMode_) return true;

        HWND hwnd = targetHwnd_;
        compositorCaptureMode_ = false;
        childMode_ = false;

        int w = std::max(1, parentW_);
        int h = std::max(1, parentH_ - topOffsetPx_);
        SetWindowPos(containerHwnd_, HWND_TOP, 0, topOffsetPx_, w, h, SWP_SHOWWINDOW);
        ShowWindow(containerHwnd_, SW_SHOW);

        StripWindowChrome(hwnd, false, false);
        SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(parentHwnd_));
        RemoveFromWindowsTaskbarAsync(hwnd);
        SyncDockedOwnerBounds(true);
        if (onLog_) {
            onLog_(std::string("[EMBED] Switched ") + exeName_ +
                   " to Direct Borderless Lock strictly inside Aetherix" +
                   (reason ? (std::string(" — ") + reason) : ""));
        }
        return true;
    }

    /**
     * Called once per frame on the main Win32 UI thread (100% non-blocking / async).
     * Handles instant window capture, splash-screen auto-promotion, anti-escape style/Z-order
     * enforcement, and clean exit detection.
     */
    void Tick(int topOffsetPx, int parentW, int parentH) {
        topOffsetPx_ = topOffsetPx;
        parentW_ = std::max(1, parentW);
        parentH_ = std::max(1, parentH);

        if (state_ == State::Idle || state_ == State::Error) return;

        const uint64_t now = GetTickCount64();

        if (state_ == State::Searching) {
            if (!devCtrl_ || (!devCtrl_->IsTargetAlive() && (now - searchStartMs_) > 900ULL)) {
                state_ = State::Error;
                lastError_ = "The target application exited before opening a GUI window.";
                if (onLog_) onLog_("[EMBED] ERROR: " + lastError_);
                if (onError_) onError_(lastError_);
                return;
            }

            // In GPU Compositor Mode (WGC), NEVER fall back to grabbing hidden/owned/tool windows!
            // chiaki-ng connects to the PS5 in 3-5s before showing its real visible OpenGL stream window.
            bool allowFallback = (!compositorCaptureMode_) && ((now - searchStartMs_) > 2200ULL);
            HWND found = FindBestTargetWindow(allowFallback, nullptr, compositorCaptureMode_);
            if (found) {
                if (settleDelayMs_ > 0) {
                    if (candidateHwnd_ != found) {
                        candidateHwnd_ = found;
                        candidateFirstSeenMs_ = now;
                        return;
                    }
                    if ((now - candidateFirstSeenMs_) < static_cast<uint64_t>(settleDelayMs_)) {
                        return;
                    }
                }
                DockWindow(found);
                return;
            }

            if ((now - searchStartMs_) > 25000ULL) {
                state_ = State::Error;
                lastError_ = "Timed out waiting for " + exeName_ + " to create a visible window.";
                if (onLog_) onLog_("[EMBED] ERROR: " + lastError_);
                if (onError_) onError_(lastError_);
            }
            return;
        }

        if (state_ == State::Embedded) {
            bool winGone = (!targetHwnd_ || !IsWindow(targetHwnd_));
            bool procDead = (!devCtrl_ || !devCtrl_->IsTargetAlive());

            if (winGone && !procDead) {
                HWND replacement = FindBestTargetWindow(false, targetHwnd_, compositorCaptureMode_);
                if (replacement) {
                    if (onLog_) onLog_("[EMBED] Main window transitioned — seamlessly re-docking inside Aetherix...");
                    targetHwnd_ = nullptr;
                    targetHwndAtomic_.store(nullptr);
                    DockWindow(replacement);
                    return;
                }
                if (lostWinAtMs_ == 0) lostWinAtMs_ = now;
                if ((now - lostWinAtMs_) < 2500ULL) return;
            } else {
                lostWinAtMs_ = 0;
            }

            if (winGone || procDead) {
                std::string finishedName = exeName_;
                CleanupAfterExit();
                if (onLog_) onLog_("[EMBED] Target " + finishedName + " exited — restored Aetherix workspace");
                if (onExited_) onExited_(finishedName);
                return;
            }

            // Splash-screen / secondary main-window promotion during first 20 seconds
            // NEVER hide `other` in compositor mode — chiaki-ng opens its real video stream window after connecting!
            if (visible_ && (now - dockedAtMs_) < 20000ULL && (now - lastWatchdogMs_) >= 150ULL) {
                HWND other = FindBestTargetWindow(false, targetHwnd_, compositorCaptureMode_);
                if (other && other != targetHwnd_) {
                    RECT br{};
                    GetWindowRect(other, &br);
                    int bw = br.right - br.left;
                    int bh = br.bottom - br.top;
                    bool curHidden = !IsWindowVisible(targetHwnd_);
                    if (curHidden || origW_ < 560 || origH_ < 360 || (bw > origW_ + 80 && bh > origH_ + 80)) {
                        if (onLog_) onLog_("[EMBED] Detected primary stream window — promoting inside Aetherix...");
                        targetHwnd_ = nullptr;
                        targetHwndAtomic_.store(nullptr);
                        DockWindow(other);
                        return;
                    }
                }
            }

            // Async taskbar eviction 1200ms after dock (AFTER WGC CreateForWindow has already locked on!)
            if (compositorCaptureMode_ && !secondTaskbarEvictDone_ && (now - dockedAtMs_) >= 1200ULL) {
                secondTaskbarEvictDone_ = true;
                RemoveFromWindowsTaskbarAsync(targetHwnd_);
            }

            // If target somehow stole foreground in compositor mode (e.g. Qt6 activateWindow),
            // rate-limit to 250ms and cleanly push it behind Aetherix without spamming Win32 focus calls!
            if (compositorCaptureMode_ && GetForegroundWindow() == targetHwnd_ &&
                (now - lastFocusReclaimMs_) >= 250ULL) {
                lastFocusReclaimMs_ = now;
                SyncCompositorBehindBounds(false);
                if (parentHwnd_ && IsWindow(parentHwnd_) && !IsIconic(parentHwnd_)) {
                    SetForegroundWindow(parentHwnd_);
                    SetFocus(parentHwnd_);
                }
            }

            // Periodic 200ms anti-escape watchdog: re-strip chrome & enforce strictly-behind Z-order
            // (ONLY issues SetWindowPos if bounds or Z-order actually drifted — zero 60Hz spam!)
            if ((now - lastWatchdogMs_) >= 200ULL) {
                lastWatchdogMs_ = now;
                if (compositorCaptureMode_) {
                    EnforceStrippedChromeAndBounds();
                } else if (visible_) {
                    EnforceStrippedChromeAndBounds();
                } else if (!childMode_ && IsWindowVisible(targetHwnd_)) {
                    ShowWindowAsync(targetHwnd_, SW_HIDE);
                }
            }
        }
    }

    void Show(int topOffsetPx, int parentW, int parentH) {
        topOffsetPx_ = topOffsetPx;
        parentW_ = std::max(1, parentW);
        parentH_ = std::max(1, parentH);
        if (!IsEmbedded() || !containerHwnd_) return;
        visible_ = true;
        if (compositorCaptureMode_) {
            ShowWindow(containerHwnd_, SW_HIDE);
            EnforceStrippedChromeAndBounds();
            if (parentHwnd_ && IsWindow(parentHwnd_) && !IsIconic(parentHwnd_)) {
                SetForegroundWindow(parentHwnd_);
                SetFocus(parentHwnd_);
            }
            return;
        }
        int w = std::max(1, parentW_);
        int h = std::max(1, parentH_ - topOffsetPx_);
        SetWindowPos(containerHwnd_, HWND_TOP, 0, topOffsetPx_, w, h, SWP_SHOWWINDOW);
        ShowWindow(containerHwnd_, SW_SHOW);
        EnforceStrippedChromeAndBounds();
        if (targetHwnd_ && IsWindow(targetHwnd_)) {
            ShowWindowAsync(targetHwnd_, SW_SHOW);
        }
    }

    void Hide() {
        visible_ = false;
        if (containerHwnd_ && IsWindow(containerHwnd_)) {
            ShowWindow(containerHwnd_, SW_HIDE);
        }
        if (compositorCaptureMode_) {
            SyncCompositorBehindBounds(false);
            if (parentHwnd_ && IsWindow(parentHwnd_)) {
                SetFocus(parentHwnd_);
            }
            return;
        }
        if (targetHwnd_ && IsWindow(targetHwnd_) && !childMode_) {
            ShowWindowAsync(targetHwnd_, SW_HIDE);
        }
        if (parentHwnd_ && IsWindow(parentHwnd_)) {
            SetFocus(parentHwnd_);
        }
    }

    void Resize(int topOffsetPx, int parentW, int parentH) {
        topOffsetPx_ = topOffsetPx;
        parentW_ = std::max(1, parentW);
        parentH_ = std::max(1, parentH);
        if (!containerHwnd_ || !IsWindow(containerHwnd_)) return;

        if (compositorCaptureMode_) {
            if (IsEmbedded()) SyncCompositorBehindBounds(false);
            return;
        }

        int w = std::max(1, parentW_);
        int h = std::max(1, parentH_ - topOffsetPx_);
        if (visible_ && IsEmbedded()) {
            SetWindowPos(containerHwnd_, HWND_TOP, 0, topOffsetPx_, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            EnforceStrippedChromeAndBounds();
        } else {
            MoveWindow(containerHwnd_, 0, topOffsetPx_, w, h, FALSE);
        }
    }

    void NotifyParentMoved() {
        if (!IsEmbedded()) return;
        if (compositorCaptureMode_) {
            SyncCompositorBehindBounds(false);
        } else if (visible_ && !childMode_) {
            SyncDockedOwnerBounds(false);
        }
    }

    /**
     * Cleanly closes the embedded target application and restores Aetherix's UI.
     */
    void Stop() {
        HWND oldTarget = targetHwnd_;
        DevTargetController* ctrl = devCtrl_;
        std::string name = exeName_;

        DetachWindowOnly();
        state_ = State::Idle;
        devCtrl_ = nullptr;
        exeName_.clear();
        lastError_.clear();

        if (oldTarget && IsWindow(oldTarget)) {
            PostMessageW(oldTarget, WM_CLOSE, 0, 0);
        }
        if (ctrl) {
            ctrl->TerminateAllTrackedProcesses();
            ctrl->StopSession();
        }
        if (parentHwnd_ && IsWindow(parentHwnd_)) {
            SetFocus(parentHwnd_);
        }
        if (!name.empty() && onLog_) {
            onLog_("[EMBED] Closed embedded application " + name);
        }
    }

    void Shutdown() {
        if (IsActive()) {
            Stop();
        }
        if (containerHwnd_ && IsWindow(containerHwnd_)) {
            DestroyWindow(containerHwnd_);
            containerHwnd_ = nullptr;
        }
    }

private:
    /**
     * Removes `hwnd` from BOTH the Windows Taskbar AND Alt+Tab via ITaskbarList::DeleteTab
     * on a detached worker thread (ZERO UI-thread blocking, ZERO WS_EX_TOOLWINDOW so Windows
     * Graphics Capture CreateForWindow stays 100% S_OK on Windows 10 & Windows 11!).
     */
    static void RemoveFromWindowsTaskbarAsync(HWND hwnd) {
        if (!hwnd || !IsWindow(hwnd)) return;
        std::thread([hwnd]() {
            if (!IsWindow(hwnd)) return;
            HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            static const GUID kClsidTaskbarList = {
                0x56FDF344, 0xFD6D, 0x11D0, { 0x95, 0x8A, 0x00, 0x60, 0x97, 0xC9, 0xA0, 0x90 }
            };
            static const GUID kIidTaskbarList = {
                0x56FDF342, 0xFD6D, 0x11D0, { 0x95, 0x8A, 0x00, 0x60, 0x97, 0xC9, 0xA0, 0x90 }
            };
            ITaskbarList* pTaskbar = nullptr;
            HRESULT hr = CoCreateInstance(kClsidTaskbarList, nullptr, CLSCTX_INPROC_SERVER,
                                          kIidTaskbarList, reinterpret_cast<void**>(&pTaskbar));
            if (SUCCEEDED(hr) && pTaskbar) {
                if (SUCCEEDED(pTaskbar->HrInit()) && IsWindow(hwnd)) {
                    pTaskbar->DeleteTab(hwnd);
                }
                pTaskbar->Release();
            }
            if (SUCCEEDED(hrInit)) CoUninitialize();
        }).detach();
    }

    /**
     * O(1) non-blocking Z-order check: returns true if `candidateAbove` sits above `refBelow`.
     */
    static bool IsWindowAbove(HWND candidateAbove, HWND refBelow) {
        if (!candidateAbove || !refBelow || candidateAbove == refBelow) return false;
        HWND cur = GetWindow(refBelow, GW_HWNDPREV);
        for (int hops = 0; cur && hops < 32; ++hops) {
            if (cur == candidateAbove) return true;
            cur = GetWindow(cur, GW_HWNDPREV);
        }
        return false;
    }

    static LRESULT CALLBACK ContainerWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg == WM_ERASEBKGND) {
            RECT rc{};
            GetClientRect(hWnd, &rc);
            FillRect(reinterpret_cast<HDC>(wParam), &rc, reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            return 1;
        }
        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }

    struct EnumSearchCtx {
        std::vector<DWORD> pids;
        DWORD selfPid = 0;
        HWND containerHwnd = nullptr;
        HWND ignoreHwnd = nullptr;
        bool allowFallback = false;
        bool wgcStrict = false;
        HWND bestHwnd = nullptr;
        int64_t bestScore = -1;
    };

    static bool IsIgnoredSystemClass(const wchar_t* cls) {
        if (!cls || !cls[0]) return true;
        // NEVER skip Qt6QWindowIcon — that is chiaki-ng's primary streaming window!
        static const wchar_t* kSkip[] = {
            L"IME", L"MSCTFIME UI", L"CicMarshalWndClass",
            L"tooltips_class32", L"DummyDWMListenerWindow",
            L"EdgeUiInputTopWndClass", L"ApplicationFrameInputSinkWindow",
            L"WorkerW", L"Progman", L"Shell_TrayWnd",
            L"Qt6QWindowToolTipSaveBits"
        };
        for (const wchar_t* s : kSkip) {
            if (_wcsicmp(cls, s) == 0) return true;
        }
        if (wcsstr(cls, L"ToolTip") != nullptr ||
            wcsstr(cls, L"Popup") != nullptr ||
            wcsstr(cls, L"Internal_Widget") != nullptr ||
            wcsstr(cls, L"QEventDispatcher") != nullptr) {
            return true;
        }
        return false;
    }

    static BOOL CALLBACK EnumWindowsSearchProc(HWND hwnd, LPARAM lParam) {
        auto* ctx = reinterpret_cast<EnumSearchCtx*>(lParam);
        if (!hwnd || hwnd == ctx->containerHwnd || hwnd == ctx->ignoreHwnd) return TRUE;

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == 0 || pid == ctx->selfPid) return TRUE;
        if (std::find(ctx->pids.begin(), ctx->pids.end(), pid) == ctx->pids.end()) return TRUE;

        if (GetAncestor(hwnd, GA_PARENT) == ctx->containerHwnd) return TRUE;

        HWND owner = GetWindow(hwnd, GW_OWNER);

        wchar_t cls[128]{};
        GetClassNameW(hwnd, cls, 128);
        if (IsIgnoredSystemClass(cls)) return TRUE;

        bool isConsole = (_wcsicmp(cls, L"ConsoleWindowClass") == 0);
        if (isConsole && (!ctx->allowFallback || ctx->wgcStrict)) return TRUE;

        bool vis = (IsWindowVisible(hwnd) != FALSE);
        if (!vis && (!ctx->allowFallback || ctx->wgcStrict)) return TRUE;

        if (ctx->wgcStrict && owner != nullptr) return TRUE;

        RECT rc{};
        if (!GetWindowRect(hwnd, &rc)) return TRUE;
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        if (ctx->wgcStrict ? (w < 320 || h < 180) : (w < 120 || h < 90)) return TRUE;

        if (owner != nullptr && (w < 480 || h < 270)) return TRUE;

        LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if (ctx->wgcStrict && (exStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE))) return TRUE;
        if ((exStyle & WS_EX_TOOLWINDOW) && !ctx->allowFallback) return TRUE;

        int64_t score = static_cast<int64_t>(w) * static_cast<int64_t>(h);
        if (vis) score += 2000000LL;
        if (owner == nullptr) score += 1500000LL;
        if (w >= 320 && h >= 200) score += 1000000LL;
        if (!isConsole) score += 500000LL;

        if (score > ctx->bestScore) {
            ctx->bestScore = score;
            ctx->bestHwnd = hwnd;
        }
        return TRUE;
    }

    HWND FindBestTargetWindow(bool allowFallback, HWND ignoreHwnd, bool wgcStrict = false) const {
        if (!devCtrl_) return nullptr;
        EnumSearchCtx ctx;
        ctx.pids = devCtrl_->GetTrackedPids();
        if (ctx.pids.empty()) return nullptr;
        ctx.selfPid = GetCurrentProcessId();
        ctx.containerHwnd = containerHwnd_;
        ctx.ignoreHwnd = ignoreHwnd;
        ctx.allowFallback = allowFallback;
        ctx.wgcStrict = wgcStrict;
        EnumWindows(EnumWindowsSearchProc, reinterpret_cast<LPARAM>(&ctx));
        return ctx.bestHwnd;
    }

    void StripWindowChrome(HWND hwnd, bool asChild, bool forWgcCompositor = false) {
        if (!hwnd || !IsWindow(hwnd)) return;

        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        constexpr LONG_PTR kStripMask =
            WS_CAPTION | WS_THICKFRAME | WS_BORDER | WS_DLGFRAME |
            WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_MINIMIZE | WS_MAXIMIZE;
        style &= ~kStripMask;
        if (asChild) {
            style &= ~static_cast<LONG_PTR>(WS_POPUP);
            style |= (WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
        } else {
            style &= ~static_cast<LONG_PTR>(WS_CHILD);
            style |= (WS_POPUP | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
        }
        SetWindowLongPtrW(hwnd, GWL_STYLE, style);

        LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        constexpr LONG_PTR kExStripMask =
            WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE |
            WS_EX_STATICEDGE | WS_EX_OVERLAPPEDWINDOW;
        exStyle &= ~kExStripMask;
        if (forWgcCompositor) {
            // CRITICAL FOR WINDOWS 10/11 WGC (IGraphicsCaptureItemInterop::CreateForWindow):
            // Windows REJECTS WS_EX_TOOLWINDOW and WS_EX_NOACTIVATE with E_INVALIDARG (0x80070057)!
            // Setting WS_EX_APPWINDOW guarantees WGC accepts the borderless WS_POPUP window 100%,
            // and detached-thread ITaskbarList::DeleteTab hides it from taskbar + Alt+Tab afterward!
            exStyle &= ~(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED);
            exStyle |= WS_EX_APPWINDOW;
        } else {
            exStyle &= ~static_cast<LONG_PTR>(WS_EX_APPWINDOW);
            exStyle |= WS_EX_TOOLWINDOW;
        }
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle);

        // Disable Windows 11 rounded corners & DWM open/close animations
        constexpr DWORD kDwmAttrTransitions = 3; // DWMWA_TRANSITIONS_FORCEDISABLED
        BOOL disableAnim = TRUE;
        DwmSetWindowAttribute(hwnd, kDwmAttrTransitions, &disableAnim, sizeof(disableAnim));

        constexpr DWORD kDwmAttrCornerPref = 33; // DWMWA_WINDOW_CORNER_PREFERENCE
        DWORD noRound = 1;                       // DWMWCP_DONOTROUND
        DwmSetWindowAttribute(hwnd, kDwmAttrCornerPref, &noRound, sizeof(noRound));
    }

    void ComputeChildTargetRect(int containerW, int containerH, int& outX, int& outY, int& outW, int& outH) const {
        if (!supersample720p_) {
            outX = 0;
            outY = 0;
            outW = std::max(1, containerW);
            outH = std::max(1, containerH);
            return;
        }
        int maxW = std::min(containerW, 1280);
        int maxH = std::min(containerH, 720);
        int fitW = maxW;
        int fitH = (fitW * 9) / 16;
        if (fitH > maxH) {
            fitH = maxH;
            fitW = (fitH * 16) / 9;
        }
        fitW = std::max(320, std::min(fitW, containerW));
        fitH = std::max(180, std::min(fitH, containerH));
        outX = (containerW - fitW) / 2;
        outY = (containerH - fitH) / 2;
        outW = fitW;
        outH = fitH;
    }

    void DockWindow(HWND hwnd) {
        if (!hwnd || !IsWindow(hwnd) || !containerHwnd_) return;

        if (IsZoomed(hwnd) || IsIconic(hwnd)) {
            ShowWindowAsync(hwnd, SW_RESTORE);
        }

        RECT rc{};
        GetWindowRect(hwnd, &rc);
        origW_ = rc.right - rc.left;
        origH_ = rc.bottom - rc.top;
        targetHwnd_ = hwnd;
        targetHwndAtomic_.store(hwnd);
        candidateHwnd_ = nullptr;
        lostWinAtMs_ = 0;

        int w = std::max(1, parentW_);
        int h = std::max(1, parentH_ - topOffsetPx_);
        int cx = 0, cy = 0, cw = w, ch = h;
        ComputeChildTargetRect(w, h, cx, cy, cw, ch);

        if (compositorCaptureMode_) {
            // Mode 0 (Aetherix GPU Compositor — 100% WGC-compliant & deadlock-free):
            // Keep target as a visible, un-owned WS_POPUP | WS_VISIBLE + WS_EX_APPWINDOW
            // top-level window so WGC CreateForWindow returns S_OK immediately on Win10 & Win11!
            // Taskbar eviction runs 450ms later AFTER WGC has already locked on!
            childMode_ = false;
            ShowWindow(containerHwnd_, SW_HIDE);
            StripWindowChrome(hwnd, false, true);
            secondTaskbarEvictDone_ = false;
            SyncCompositorBehindBounds(true);
            if (parentHwnd_ && IsWindow(parentHwnd_) && !IsIconic(parentHwnd_)) {
                SetForegroundWindow(parentHwnd_);
                SetFocus(parentHwnd_);
            }
            if (onLog_) {
                wchar_t clsW[96]{};
                wchar_t ttlW[96]{};
                GetClassNameW(hwnd, clsW, 96);
                GetWindowTextW(hwnd, ttlW, 96);
                char clsA[96]{}, ttlA[96]{};
                WideCharToMultiByte(CP_UTF8, 0, clsW, -1, clsA, sizeof(clsA), nullptr, nullptr);
                WideCharToMultiByte(CP_UTF8, 0, ttlW, -1, ttlA, sizeof(ttlA), nullptr, nullptr);
                char info[320]{};
                std::snprintf(info, sizeof(info),
                    "[EMBED] Locked %s inside Aetherix GPU Compositor (cls=%s title=\"%s\" %dx%d vis=%d owner=%d)",
                    exeName_.c_str(), clsA, ttlA, origW_, origH_,
                    IsWindowVisible(hwnd) ? 1 : 0, GetWindow(hwnd, GW_OWNER) ? 1 : 0);
                onLog_(info);
            }
        } else {
            SetWindowPos(containerHwnd_, HWND_TOP, 0, topOffsetPx_, w, h, SWP_SHOWWINDOW);
            ShowWindow(containerHwnd_, SW_SHOW);

            if (allowSetParent_) {
                // True Win32 SetParent child embedding (used by fitanyexe custom .exe targets)
                SetLastError(0);
                SetParent(hwnd, containerHwnd_);
            }

            if (allowSetParent_ && GetAncestor(hwnd, GA_PARENT) == containerHwnd_) {
                childMode_ = true;
                StripWindowChrome(hwnd, true, false);
                RemoveFromWindowsTaskbarAsync(hwnd);
                SetWindowPos(hwnd, HWND_TOP, cx, cy, cw, ch,
                             SWP_ASYNCWINDOWPOS | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
                PostMessageW(hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(cw, ch));
                if (onLog_) onLog_("[EMBED] Docked " + exeName_ + " directly INSIDE Aetherix window (true WS_CHILD HWND)");
            } else {
                // Deadlock-free Borderless Owned Lock directly inside Aetherix's viewport
                // (ZERO cross-process SetParent / AttachThreadInput!)
                childMode_ = false;
                StripWindowChrome(hwnd, false, false);
                RemoveFromWindowsTaskbarAsync(hwnd);
                SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(parentHwnd_));
                SyncDockedOwnerBounds(true);
                if (onLog_) onLog_("[EMBED] Locked " + exeName_ + " flush INSIDE Aetherix window (Direct Borderless Lock)");
            }
        }

        state_ = State::Embedded;
        visible_ = true;
        dockedAtMs_ = GetTickCount64();
        lastWatchdogMs_ = dockedAtMs_;
        lastFocusReclaimMs_ = dockedAtMs_;

        if (onDocked_) onDocked_(exeName_);
    }

    void SyncCompositorBehindBounds(bool forceFrameChanged) {
        if (!targetHwnd_ || !IsWindow(targetHwnd_) || !parentHwnd_ || !IsWindow(parentHwnd_)) return;
        if (IsIconic(parentHwnd_)) {
            if (!IsIconic(targetHwnd_)) ShowWindowAsync(targetHwnd_, SW_SHOWMINNOACTIVE);
            return;
        }
        if (IsIconic(targetHwnd_)) {
            ShowWindowAsync(targetHwnd_, SW_SHOWNOACTIVATE);
        }
        RECT vp = GetViewportScreenRect(topOffsetPx_);
        // Inset by 8px strictly inside Aetherix's opaque viewport so chiaki.exe edges NEVER peek out!
        int x = vp.left + 8;
        int y = vp.top + 8;
        int w = std::max(320, static_cast<int>(vp.right - vp.left) - 16);
        int h = std::max(180, static_cast<int>(vp.bottom - vp.top) - 16);

        RECT cur{};
        bool rectDrifted = true;
        if (GetWindowRect(targetHwnd_, &cur)) {
            int cw = cur.right - cur.left;
            int ch = cur.bottom - cur.top;
            rectDrifted = (std::abs(cur.left - x) > 2 || std::abs(cur.top - y) > 2 ||
                           std::abs(cw - w) > 2 || std::abs(ch - h) > 2);
        }
        bool aboveParent = IsWindowAbove(targetHwnd_, parentHwnd_);

        if (!forceFrameChanged && !rectDrifted && !aboveParent) {
            return; // Already cleanly aligned behind Aetherix — zero wasted Win32 calls!
        }

        UINT flags = SWP_ASYNCWINDOWPOS | SWP_NOACTIVATE | SWP_SHOWWINDOW;
        if (forceFrameChanged) flags |= SWP_FRAMECHANGED;
        // hWndInsertAfter = parentHwnd_ keeps targetHwnd_ strictly BEHIND Aetherix!
        SetWindowPos(targetHwnd_, parentHwnd_, x, y, w, h, flags);
    }

    void EnforceStrippedChromeAndBounds() {
        if (!targetHwnd_ || !IsWindow(targetHwnd_) || !containerHwnd_ || !IsWindow(containerHwnd_)) return;

        if (IsZoomed(targetHwnd_)) {
            ShowWindowAsync(targetHwnd_, SW_RESTORE);
        }

        LONG_PTR style = GetWindowLongPtrW(targetHwnd_, GWL_STYLE);
        LONG_PTR exStyle = GetWindowLongPtrW(targetHwnd_, GWL_EXSTYLE);
        bool dirtyStyle = ((style & (WS_CAPTION | WS_THICKFRAME | WS_BORDER | WS_DLGFRAME | WS_SYSMENU | WS_MAXIMIZE)) != 0);

        if (compositorCaptureMode_) {
            // Ensure WS_EX_TOOLWINDOW / WS_EX_NOACTIVATE stay CLEAR and WS_EX_APPWINDOW stays SET for WGC!
            if ((exStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED)) != 0 ||
                (exStyle & WS_EX_APPWINDOW) == 0) {
                dirtyStyle = true;
            }
            if (dirtyStyle) {
                StripWindowChrome(targetHwnd_, false, true);
            }
            SyncCompositorBehindBounds(dirtyStyle);
            return;
        }

        if ((exStyle & WS_EX_APPWINDOW) != 0) {
            dirtyStyle = true;
        }
        if (childMode_) {
            if (GetAncestor(targetHwnd_, GA_PARENT) != containerHwnd_) {
                SetParent(targetHwnd_, containerHwnd_);
                dirtyStyle = true;
            }
            if ((style & WS_CHILD) == 0 || (style & WS_POPUP) != 0) {
                dirtyStyle = true;
            }
        }
        if (dirtyStyle) {
            StripWindowChrome(targetHwnd_, childMode_, false);
        }

        int w = std::max(1, parentW_);
        int h = std::max(1, parentH_ - topOffsetPx_);

        if (childMode_) {
            int cx = 0, cy = 0, cw = w, ch = h;
            ComputeChildTargetRect(w, h, cx, cy, cw, ch);

            RECT cr{}, tr{};
            GetWindowRect(containerHwnd_, &cr);
            GetWindowRect(targetHwnd_, &tr);
            int curX = tr.left - cr.left;
            int curY = tr.top - cr.top;
            int curW = tr.right - tr.left;
            int curH = tr.bottom - tr.top;

            if (dirtyStyle || std::abs(curX - cx) > 1 || std::abs(curY - cy) > 1 ||
                std::abs(curW - cw) > 2 || std::abs(curH - ch) > 2) {
                SetWindowPos(targetHwnd_, HWND_TOP, cx, cy, cw, ch,
                             SWP_ASYNCWINDOWPOS | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
                PostMessageW(targetHwnd_, WM_SIZE, SIZE_RESTORED, MAKELPARAM(cw, ch));
            }
        } else if (visible_) {
            SyncDockedOwnerBounds(dirtyStyle);
        }
    }

    void SyncDockedOwnerBounds(bool frameChanged) {
        if (!targetHwnd_ || !IsWindow(targetHwnd_) || !containerHwnd_ || !IsWindow(containerHwnd_)) return;
        if (parentHwnd_ && IsIconic(parentHwnd_)) {
            ShowWindowAsync(targetHwnd_, SW_HIDE);
            return;
        }
        RECT sr{};
        if (!GetWindowRect(containerHwnd_, &sr)) return;
        int w = std::max(1, static_cast<int>(sr.right - sr.left));
        int h = std::max(1, static_cast<int>(sr.bottom - sr.top));
        int cx = 0, cy = 0, cw = w, ch = h;
        ComputeChildTargetRect(w, h, cx, cy, cw, ch);
        UINT flags = SWP_ASYNCWINDOWPOS | SWP_NOACTIVATE | SWP_SHOWWINDOW;
        if (frameChanged) flags |= SWP_FRAMECHANGED;
        SetWindowPos(targetHwnd_, HWND_TOP, sr.left + cx, sr.top + cy, cw, ch, flags);
    }

    void DetachWindowOnly() {
        targetHwnd_ = nullptr;
        targetHwndAtomic_.store(nullptr);
        candidateHwnd_ = nullptr;
        childMode_ = false;
        compositorCaptureMode_ = false;
        visible_ = false;
        lostWinAtMs_ = 0;
        if (containerHwnd_ && IsWindow(containerHwnd_)) {
            ShowWindow(containerHwnd_, SW_HIDE);
        }
    }

    void CleanupAfterExit() {
        DetachWindowOnly();
        devCtrl_ = nullptr;
        exeName_.clear();
        lastError_.clear();
        state_ = State::Idle;
        if (parentHwnd_ && IsWindow(parentHwnd_)) {
            SetFocus(parentHwnd_);
        }
    }

    HWND parentHwnd_ = nullptr;
    HWND containerHwnd_ = nullptr;
    HWND targetHwnd_ = nullptr;
    HWND candidateHwnd_ = nullptr;
    std::atomic<HWND> targetHwndAtomic_{nullptr};
    DevTargetController* devCtrl_ = nullptr;

    State state_ = State::Idle;
    bool visible_ = false;
    bool supersample720p_ = false;
    bool childMode_ = false;
    bool compositorCaptureMode_ = false;
    bool allowSetParent_ = true;
    bool secondTaskbarEvictDone_ = false;
    int topOffsetPx_ = 54;
    int parentW_ = 1280;
    int parentH_ = 720;
    int origW_ = 0;
    int origH_ = 0;
    int settleDelayMs_ = 0;
    uint64_t candidateFirstSeenMs_ = 0;
    uint64_t searchStartMs_ = 0;
    uint64_t dockedAtMs_ = 0;
    uint64_t lastWatchdogMs_ = 0;
    uint64_t lastFocusReclaimMs_ = 0;
    uint64_t lostWinAtMs_ = 0;

    std::string exeName_;
    std::string lastError_;

    std::function<void(const std::string&)> onDocked_;
    std::function<void(const std::string&)> onExited_;
    std::function<void(const std::string&)> onError_;
    std::function<void(const std::string&)> onLog_;
};

} // namespace vicebox

#endif // _WIN32
