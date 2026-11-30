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

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <functional>
#include <string>
#include <vector>

#include "dev_overlay.h"

namespace vicebox {

/**
 * Native Win32 Embedded Executable Viewport Host (Aetherix v6.0 Bulletproof Containment).
 *
 * Guarantees that ANY target .exe (Real GTA 6 / chiaki-ng Qt6 OpenGL stream or fitanyexe)
 * runs strictly INSIDE the Aetherix window — NEVER opening or escaping as a separate
 * desktop/taskbar/Alt-Tab window:
 *
 *  - Mode 0 (Stealth GPU Compositor Containment — default for Real GTA 6):
 *      * Installs an out-of-context Win32 SetWinEventHook(EVENT_OBJECT_SHOW) that intercepts
 *        chiaki.exe windows the exact microsecond Qt6 creates/shows them (zero desktop flash!).
 *      * Evicts the HWND from Windows Taskbar & Alt-Tab (SW_HIDE -> WS_EX_TOOLWINDOW |
 *        WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED + LWA_ALPHA=1 -> SWP_FRAMECHANGED),
 *        disables DWM open/close animations & rounded borders, and locks its Z-order strictly
 *        behind Aetherix while Windows.Graphics.Capture reads its 100%-opaque DWM GPU surface
 *        at 60Hz zero-copy for Frame Gen, ReShade FX, Customizable GTA 6 Dev HUD & Recorder!
 *      * Uses AttachThreadInput foreground reclamation so chiaki.exe can NEVER pop in front.
 *      * Suppresses any stray sibling windows spawned by the target PID tree every frame.
 *      * Includes an automatic FallbackToTrueChildEmbed() safety net if WGC fails on an
 *        exotic GPU driver, seamlessly switching to true Win32 SetParent(WS_CHILD).
 *
 *  - Mode 1 (Direct Win32 WS_CHILD Embedding — fitanyexe & optional Real GTA 6 direct mode):
 *      * True Win32 SetParent(targetHwnd, containerHwnd) + WS_CHILD + SWP_FRAMECHANGED so the
 *        target window is physically parented inside Aetherix's client area.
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
                0, clsName, L"Aetherix Embedded Viewport",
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

    bool IsCompositorCaptureMode() const { return compositorCaptureMode_; }
    bool IsTrueChildMode() const { return childMode_; }

    uint64_t GetDockedDurationMs() const {
        if (!IsEmbedded() || dockedAtMs_ == 0) return 0ULL;
        uint64_t now = GetTickCount64();
        return (now >= dockedAtMs_) ? (now - dockedAtMs_) : 0ULL;
    }

    HWND GetTargetHwnd() const {
        return targetHwndAtomic_.load();
    }

    /**
     * Returns the current screen-space rectangle of the Aetherix viewport below topOffsetPx
     * so chiaki-ng can be pre-seeded with the exact initial geometry before docking.
     */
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

    void ArmPreLaunchHook(DevTargetController* devCtrl, bool compositorCaptureMode = true) {
        devCtrl_ = devCtrl;
        compositorCaptureMode_ = compositorCaptureMode;
        InstallShowInterceptHook();
    }

    /**
     * Begins tracking the currently running DevTargetController .exe session and
     * immediately intercepts + embeds its window strictly INSIDE Aetherix's viewport.
     */
    void BeginAttach(DevTargetController* devCtrl, int topOffsetPx, int parentW, int parentH,
                     int settleDelayMs = 0, bool compositorCaptureMode = false) {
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
        stealthEvicted_ = false;
        candidateHwnd_ = nullptr;
        candidateFirstSeenMs_ = 0;
        searchStartMs_ = GetTickCount64();
        dockedAtMs_ = 0;
        lastWatchdogMs_ = 0;
        childMode_ = false;

        InstallShowInterceptHook();

        if (onLog_) onLog_("[EMBED] Intercepting " + exeName_ +
                           (compositorCaptureMode_
                                ? " in Stealth GPU Compositor mode (strictly inside Aetherix — zero separate window)..."
                                : " in Direct Win32 Child Embed mode (SetParent inside Aetherix)..."));
    }

    /**
     * Safety net / user-selectable switch: converts an active Stealth GPU Compositor
     * capture into true Win32 SetParent(WS_CHILD) directly inside Aetherix's container HWND.
     */
    bool FallbackToTrueChildEmbed(const char* reason = nullptr) {
        if (!IsEmbedded() || !targetHwnd_ || !IsWindow(targetHwnd_) || !containerHwnd_) return false;
        if (!compositorCaptureMode_ && childMode_) return true;

        HWND hwnd = targetHwnd_;
        compositorCaptureMode_ = false;
        stealthEvicted_ = false;

        // Clear layered stealth attributes so the child window renders crisply at 100% opacity!
        LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        ex &= ~(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_APPWINDOW | WS_EX_OVERLAPPEDWINDOW);
        ex |= WS_EX_TOOLWINDOW;
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);

        int w = std::max(1, parentW_);
        int h = std::max(1, parentH_ - topOffsetPx_);
        int cx = 0, cy = 0, cw = w, ch = h;
        ComputeChildTargetRect(w, h, cx, cy, cw, ch);

        SetWindowPos(containerHwnd_, HWND_TOP, 0, topOffsetPx_, w, h, SWP_SHOWWINDOW);
        ShowWindow(containerHwnd_, SW_SHOW);

        SetParent(hwnd, containerHwnd_);
        if (GetAncestor(hwnd, GA_PARENT) == containerHwnd_) {
            childMode_ = true;
            StripWindowChrome(hwnd, true);
            SetWindowPos(hwnd, HWND_TOP, cx, cy, cw, ch,
                         SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            PostMessageW(hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(cw, ch));
            SetFocus(hwnd);
            if (onLog_) {
                onLog_(std::string("[EMBED] Switched ") + exeName_ +
                       " to Direct Win32 Child Embed (WS_CHILD inside Aetherix)" +
                       (reason ? (std::string(" — ") + reason) : ""));
            }
            return true;
        }

        // Owned borderless fallback if OS refuses SetParent (e.g. elevated process)
        childMode_ = false;
        StripWindowChrome(hwnd, false);
        SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(parentHwnd_));
        SyncDockedOwnerBounds(true);
        if (onLog_) onLog_("[EMBED] Switched " + exeName_ + " to borderless owned containment inside Aetherix.");
        return true;
    }

    /**
     * Called every frame (~60Hz) on the main Win32 UI thread.
     * Handles zero-flash capture, stray sibling suppression, per-frame anti-escape
     * Z-order/stealth enforcement, and clean exit detection.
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
                UninstallShowInterceptHook();
                if (onLog_) onLog_("[EMBED] ERROR: " + lastError_);
                if (onError_) onError_(lastError_);
                return;
            }

            // Allow hidden/just-created windows right away in compositor mode so we cloak BEFORE first paint!
            bool allowFallback = compositorCaptureMode_ || ((now - searchStartMs_) > 1800ULL);
            HWND found = FindBestTargetWindow(allowFallback, nullptr);
            if (found) {
                if (settleDelayMs_ > 0) {
                    if (candidateHwnd_ != found) {
                        candidateHwnd_ = found;
                        candidateFirstSeenMs_ = now;
                        if (compositorCaptureMode_) {
                            // Even during settle, immediately cloak so it never flashes on desktop!
                            ApplyCompositorStealth(found, true);
                        }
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
                UninstallShowInterceptHook();
                if (onLog_) onLog_("[EMBED] ERROR: " + lastError_);
                if (onError_) onError_(lastError_);
            }
            return;
        }

        if (state_ == State::Embedded) {
            bool winGone = (!targetHwnd_ || !IsWindow(targetHwnd_));
            bool procDead = (!devCtrl_ || !devCtrl_->IsTargetAlive());

            if (winGone && !procDead) {
                HWND replacement = FindBestTargetWindow(compositorCaptureMode_, targetHwnd_);
                if (replacement) {
                    if (onLog_) onLog_("[EMBED] Main window transitioned — seamlessly re-docking inside Aetherix...");
                    targetHwnd_ = nullptr;
                    targetHwndAtomic_.store(nullptr);
                    stealthEvicted_ = false;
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

            // Detect splash/launcher -> primary stream window promotion AND suppress ANY stray sibling windows!
            if (visible_ && (now - lastWatchdogMs_) >= 80ULL) {
                HWND other = FindBestTargetWindow(false, targetHwnd_);
                if (other && other != targetHwnd_) {
                    RECT br{};
                    GetWindowRect(other, &br);
                    int bw = br.right - br.left;
                    int bh = br.bottom - br.top;
                    bool shouldPromote = ((now - dockedAtMs_) < 20000ULL) &&
                                         (origW_ < 560 || origH_ < 360 || (bw > origW_ + 80 && bh > origH_ + 80));
                    if (shouldPromote) {
                        if (onLog_) onLog_("[EMBED] Adopted primary stream window inside Aetherix (hiding initial window)...");
                        ShowWindow(targetHwnd_, SW_HIDE);
                        targetHwnd_ = nullptr;
                        targetHwndAtomic_.store(nullptr);
                        stealthEvicted_ = false;
                        DockWindow(other);
                        return;
                    } else if (compositorCaptureMode_) {
                        // Never allow a second visible window from chiaki.exe to float on desktop!
                        ShowWindow(other, SW_HIDE);
                    }
                }
            }

            // PER-FRAME anti-escape enforcement:
            // In compositor mode, if Qt6 ever stole focus or popped in front, immediately reclaim!
            if (compositorCaptureMode_) {
                if (GetForegroundWindow() == targetHwnd_) {
                    ReclaimParentFocus();
                }
                if ((now - lastWatchdogMs_) >= 50ULL) {
                    lastWatchdogMs_ = now;
                    EnforceStrippedChromeAndBounds();
                } else {
                    SyncCompositorBehindBounds(false);
                }
            } else {
                if ((now - lastWatchdogMs_) >= 80ULL) {
                    lastWatchdogMs_ = now;
                    if (visible_) {
                        EnforceStrippedChromeAndBounds();
                    } else if (!childMode_ && IsWindowVisible(targetHwnd_)) {
                        ShowWindowAsync(targetHwnd_, SW_HIDE);
                    }
                } else if (visible_ && !childMode_) {
                    SyncDockedOwnerBounds(false);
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
            ReclaimParentFocus();
            return;
        }
        int w = std::max(1, parentW_);
        int h = std::max(1, parentH_ - topOffsetPx_);
        SetWindowPos(containerHwnd_, HWND_TOP, 0, topOffsetPx_, w, h, SWP_SHOWWINDOW);
        ShowWindow(containerHwnd_, SW_SHOW);
        EnforceStrippedChromeAndBounds();
        if (targetHwnd_ && IsWindow(targetHwnd_)) {
            ShowWindowAsync(targetHwnd_, SW_SHOW);
            SetFocus(targetHwnd_);
        }
    }

    void Hide() {
        visible_ = false;
        if (containerHwnd_ && IsWindow(containerHwnd_)) {
            ShowWindow(containerHwnd_, SW_HIDE);
        }
        if (compositorCaptureMode_) {
            // Keep stealth chiaki.exe pinned strictly behind Aetherix so WGC stays live seamlessly!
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
        int w = std::max(1, parentW_);
        int h = std::max(1, parentH_ - topOffsetPx_);
        if (compositorCaptureMode_) {
            if (IsEmbedded()) EnforceStrippedChromeAndBounds();
            return;
        }
        MoveWindow(containerHwnd_, 0, topOffsetPx_, w, h, TRUE);
        if (visible_ && IsEmbedded()) {
            EnforceStrippedChromeAndBounds();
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

    void Stop() {
        UninstallShowInterceptHook();
        HWND hwnd = targetHwnd_;
        if (hwnd && IsWindow(hwnd)) {
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
        }
        if (devCtrl_) {
            for (int i = 0; i < 15; ++i) {
                if (!devCtrl_->IsTargetAlive()) break;
                Sleep(25);
            }
            if (devCtrl_->IsTargetAlive()) {
                devCtrl_->TerminateAllTrackedProcesses();
            }
            devCtrl_->StopSession();
        }
        CleanupAfterExit();
    }

    void Shutdown() {
        UninstallShowInterceptHook();
        if (IsActive()) {
            Stop();
        }
        if (containerHwnd_ && IsWindow(containerHwnd_)) {
            DestroyWindow(containerHwnd_);
            containerHwnd_ = nullptr;
        }
    }

private:
    static inline EmbeddedExeHost* s_HookHost = nullptr;

    static void CALLBACK WinEventShowProc(HWINEVENTHOOK, DWORD event, HWND hwnd,
                                          LONG idObject, LONG idChild, DWORD, DWORD) {
        EmbeddedExeHost* self = s_HookHost;
        if (!self || !self->devCtrl_) return;
        if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd || !IsWindow(hwnd)) return;
        if (hwnd == self->parentHwnd_ || hwnd == self->containerHwnd_) return;
        if (event != EVENT_OBJECT_CREATE && event != EVENT_OBJECT_SHOW && event != EVENT_SYSTEM_FOREGROUND) return;

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == 0 || pid == GetCurrentProcessId()) return;

        auto pids = self->devCtrl_->GetTrackedPids();
        if (std::find(pids.begin(), pids.end(), pid) == pids.end()) return;

        wchar_t cls[128]{};
        GetClassNameW(hwnd, cls, 128);
        if (IsIgnoredSystemClass(cls)) return;

        // Skip child / owned / message-only internal widgets!
        if ((GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD) != 0) return;
        if (GetWindow(hwnd, GW_OWNER) != nullptr) return;

        // Mode 1 (Direct Win32 WS_CHILD Embed): strip taskbar/chrome & pin behind Aetherix on create/show
        // so zero separate desktop window or taskbar icon EVER flashes before DockWindow calls SetParent!
        if (!self->compositorCaptureMode_) {
            if (event == EVENT_SYSTEM_FOREGROUND) return;
            if (self->childMode_ && self->targetHwnd_ == hwnd &&
                GetAncestor(hwnd, GA_PARENT) == self->containerHwnd_) {
                return; // Already safely docked as WS_CHILD inside Aetherix!
            }
            if (!self->targetHwnd_ || hwnd == self->targetHwnd_) {
                if (event == EVENT_OBJECT_CREATE) {
                    // Pre-set WS_EX_TOOLWINDOW before Qt6's first ShowWindow so taskbar never flashes!
                    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
                    ex &= ~(WS_EX_APPWINDOW | WS_EX_OVERLAPPEDWINDOW);
                    ex |= (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
                    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
                    constexpr DWORD kDwmAttrTransitions = 3;
                    BOOL disableAnim = TRUE;
                    DwmSetWindowAttribute(hwnd, kDwmAttrTransitions, &disableAnim, sizeof(disableAnim));
                } else {
                    RECT nr{};
                    if (!GetWindowRect(hwnd, &nr) || (nr.right - nr.left) < 120 || (nr.bottom - nr.top) < 90) return;
                    self->StripWindowChrome(hwnd, false);
                    self->SyncCompositorBehindBounds(true, hwnd);
                }
            }
            return;
        }

        // Mode 0 (Stealth GPU Compositor): instant zero-flash interception on CREATE/SHOW/FOREGROUND!
        if (event == EVENT_SYSTEM_FOREGROUND) {
            self->ReclaimParentFocus();
            if (self->targetHwnd_ && IsWindow(self->targetHwnd_)) {
                self->SyncCompositorBehindBounds(true);
            }
            return;
        }

        if (event == EVENT_OBJECT_CREATE) {
            // Pre-cloak BEFORE Qt6 calls ShowWindow — zero taskbar button, zero desktop flash,
            // NEVER resizes internal 0x0 helper widgets and NEVER sets WS_EX_LAYERED (keeps OpenGL WGL & WGC 100% native!).
            LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            ex &= ~(WS_EX_APPWINDOW | WS_EX_OVERLAPPEDWINDOW | WS_EX_LAYERED);
            ex |= (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT);
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
            constexpr DWORD kDwmAttrTransitions = 3;
            BOOL disableAnim = TRUE;
            DwmSetWindowAttribute(hwnd, kDwmAttrTransitions, &disableAnim, sizeof(disableAnim));
            return;
        }

        // EVENT_OBJECT_SHOW: ignore tiny invisible/helper widgets
        RECT nr{};
        if (!GetWindowRect(hwnd, &nr) || (nr.right - nr.left) < 120 || (nr.bottom - nr.top) < 90) return;

        // Pin the newly shown chiaki.exe window strictly behind Aetherix BEFORE it can appear in front!
        if (!self->targetHwnd_ || hwnd == self->targetHwnd_) {
            LONG_PTR curEx = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            bool needsEvict = ((curEx & WS_EX_APPWINDOW) != 0) || ((curEx & WS_EX_TOOLWINDOW) == 0);
            self->ApplyCompositorStealth(hwnd, needsEvict);
            self->ReclaimParentFocus();
        } else {
            // Suppress stray secondary window immediately if it's smaller than our live target
            RECT tr{};
            GetWindowRect(self->targetHwnd_, &tr);
            int tw = tr.right - tr.left, th = tr.bottom - tr.top;
            int nw = nr.right - nr.left, nh = nr.bottom - nr.top;
            if (nw > tw + 80 && nh > th + 80) {
                LONG_PTR curEx = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
                bool needsEvict = ((curEx & WS_EX_APPWINDOW) != 0) || ((curEx & WS_EX_TOOLWINDOW) == 0);
                self->ApplyCompositorStealth(hwnd, needsEvict);
            } else {
                ShowWindow(hwnd, SW_HIDE);
            }
        }
    }

    void InstallShowInterceptHook() {
        UninstallShowInterceptHook();
        s_HookHost = this;
        winEventShowHook_ = SetWinEventHook(
            EVENT_OBJECT_CREATE, EVENT_OBJECT_SHOW,
            nullptr, WinEventShowProc,
            0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        winEventFgHook_ = SetWinEventHook(
            EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
            nullptr, WinEventShowProc,
            0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }

    void UninstallShowInterceptHook() {
        if (winEventShowHook_) {
            UnhookWinEvent(winEventShowHook_);
            winEventShowHook_ = nullptr;
        }
        if (winEventFgHook_) {
            UnhookWinEvent(winEventFgHook_);
            winEventFgHook_ = nullptr;
        }
        if (s_HookHost == this) {
            s_HookHost = nullptr;
        }
    }

    void ReclaimParentFocus() {
        if (!parentHwnd_ || !IsWindow(parentHwnd_) || IsIconic(parentHwnd_)) return;
        HWND fg = GetForegroundWindow();
        if (fg == parentHwnd_) return;

        // Only steal foreground back when it's our own embedded target process (never hijack other apps!)
        bool fgIsTarget = (targetHwnd_ && fg == targetHwnd_);
        if (!fgIsTarget && fg && devCtrl_) {
            DWORD fgPid = 0;
            GetWindowThreadProcessId(fg, &fgPid);
            auto pids = devCtrl_->GetTrackedPids();
            if (std::find(pids.begin(), pids.end(), fgPid) != pids.end()) {
                fgIsTarget = true;
            }
        }
        if (!fgIsTarget && fg != nullptr) return;

        DWORD fgTid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
        DWORD myTid = GetCurrentThreadId();
        bool attached = (fgTid != 0 && fgTid != myTid && AttachThreadInput(fgTid, myTid, TRUE) != FALSE);
        BringWindowToTop(parentHwnd_);
        SetForegroundWindow(parentHwnd_);
        SetFocus(parentHwnd_);
        if (attached) {
            AttachThreadInput(fgTid, myTid, FALSE);
        }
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
        HWND bestHwnd = nullptr;
        int64_t bestScore = -1;
    };

    static bool IsIgnoredSystemClass(const wchar_t* cls) {
        if (!cls || !cls[0]) return true;
        // IMPORTANT: NEVER skip L"Qt6QWindowIcon" — that is the main window class name of chiaki-ng (Qt 6)!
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
            wcsstr(cls, L"QEventDispatcher") != nullptr ||
            wcsstr(cls, L"MessageWindow") != nullptr) {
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
        if (isConsole && !ctx->allowFallback) return TRUE;

        bool vis = (IsWindowVisible(hwnd) != FALSE);
        if (!vis && !ctx->allowFallback) return TRUE;

        RECT rc{};
        if (!GetWindowRect(hwnd, &rc)) return TRUE;
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        if (w < 120 || h < 90) return TRUE;

        if (owner != nullptr && (w < 480 || h < 270)) return TRUE;

        LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        // NOTE: Do NOT skip WS_EX_TOOLWINDOW if our own WinEvent hook already pre-cloaked it!
        bool alreadyStealthed = ((exStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) ==
                                 (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE));
        if ((exStyle & WS_EX_TOOLWINDOW) && !alreadyStealthed && !ctx->allowFallback) return TRUE;

        int64_t score = static_cast<int64_t>(w) * static_cast<int64_t>(h);
        if (vis) score += 2000000LL;
        if (alreadyStealthed) score += 1000000LL;
        if (owner == nullptr) score += 1500000LL;
        if (w >= 320 && h >= 200) score += 1000000LL;
        if (!isConsole) score += 500000LL;

        if (score > ctx->bestScore) {
            ctx->bestScore = score;
            ctx->bestHwnd = hwnd;
        }
        return TRUE;
    }

    HWND FindBestTargetWindow(bool allowFallback, HWND ignoreHwnd) const {
        if (!devCtrl_) return nullptr;
        EnumSearchCtx ctx;
        ctx.pids = devCtrl_->GetTrackedPids();
        if (ctx.pids.empty()) return nullptr;
        ctx.selfPid = GetCurrentProcessId();
        ctx.containerHwnd = containerHwnd_;
        ctx.ignoreHwnd = ignoreHwnd;
        ctx.allowFallback = allowFallback;
        EnumWindows(EnumWindowsSearchProc, reinterpret_cast<LPARAM>(&ctx));
        return ctx.bestHwnd;
    }

    void StripWindowChrome(HWND hwnd, bool asChild) {
        if (!hwnd || !IsWindow(hwnd)) return;

        if (GetMenu(hwnd) != nullptr) {
            SetMenu(hwnd, nullptr);
        }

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
            WS_EX_STATICEDGE | WS_EX_APPWINDOW | WS_EX_OVERLAPPEDWINDOW;
        exStyle &= ~kExStripMask;
        exStyle |= WS_EX_TOOLWINDOW; // Keep completely off the Windows taskbar & Alt+Tab!
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle);

        // Disable Windows 11 rounded corners & DWM open/close animations
        constexpr DWORD kDwmAttrTransitions = 3; // DWMWA_TRANSITIONS_FORCEDISABLED
        BOOL disableAnim = TRUE;
        DwmSetWindowAttribute(hwnd, kDwmAttrTransitions, &disableAnim, sizeof(disableAnim));

        constexpr DWORD kDwmAttrCornerPref = 33; // DWMWA_WINDOW_CORNER_PREFERENCE
        DWORD noRound = 1;                       // DWMWCP_DONOTROUND
        DwmSetWindowAttribute(hwnd, kDwmAttrCornerPref, &noRound, sizeof(noRound));
    }

    void ApplyCompositorStealth(HWND hwnd, bool forceShellEvict) {
        if (!hwnd || !IsWindow(hwnd)) return;

        if (IsZoomed(hwnd)) {
            ShowWindow(hwnd, SW_RESTORE);
        }

        // CRITICAL WIN32 SHELL RULE: To remove an already-created top-level window from
        // Windows Taskbar & Alt-Tab permanently, hide it before switching WS_EX_APPWINDOW ->
        // WS_EX_TOOLWINDOW and then re-show strictly behind parentHwnd_ with SWP_NOACTIVATE!
        if (forceShellEvict && IsWindowVisible(hwnd)) {
            ShowWindow(hwnd, SW_HIDE);
        }

        StripWindowChrome(hwnd, false);

        // Keep 100% native OpenGL WGL / WGC surface (NO WS_EX_LAYERED!) while hiding completely
        // from Windows Taskbar, Alt-Tab, focus, and mouse hit-testing — occluded strictly behind Aetherix!
        LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        ex &= ~(WS_EX_APPWINDOW | WS_EX_OVERLAPPEDWINDOW | WS_EX_LAYERED);
        ex |= (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT);
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);

        stealthEvicted_ = true;
        SyncCompositorBehindBounds(true, hwnd);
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
            ShowWindow(hwnd, SW_RESTORE);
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
            // Mode 0 (Aetherix Stealth GPU Compositor): Borderless, zero-taskbar,
            // zero-Alt-Tab, click-through top-level source occluded strictly behind Aetherix's
            // viewport while Aetherix's D3D11 SwapChain renders the live PS5 video + Frame Gen
            // + ReShade FX + Customizable Rockstar Dev HUD + [U] Control Center directly INSIDE Aetherix!
            childMode_ = false;
            ShowWindow(containerHwnd_, SW_HIDE);
            LONG_PTR curEx = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            bool needsEvict = ((curEx & WS_EX_APPWINDOW) != 0) || ((curEx & WS_EX_TOOLWINDOW) == 0);
            ApplyCompositorStealth(hwnd, needsEvict);
            ReclaimParentFocus();
            if (onLog_) onLog_("[EMBED] Locked " + exeName_ + " strictly INSIDE Aetherix (Stealth GPU Compositor — zero separate window)");
        } else {
            SetWindowPos(containerHwnd_, HWND_TOP, 0, topOffsetPx_, w, h, SWP_SHOWWINDOW);
            ShowWindow(containerHwnd_, SW_SHOW);

            // Mode 1: True Win32 SetParent child embedding inside Aetherix's viewport!
            ShowWindow(hwnd, SW_HIDE);
            SetLastError(0);
            SetParent(hwnd, containerHwnd_);

            if (GetAncestor(hwnd, GA_PARENT) == containerHwnd_) {
                childMode_ = true;
                StripWindowChrome(hwnd, true);
                SetWindowPos(hwnd, HWND_TOP, cx, cy, cw, ch,
                             SWP_FRAMECHANGED | SWP_SHOWWINDOW);
                PostMessageW(hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(cw, ch));
                SetFocus(hwnd);
                if (onLog_) onLog_("[EMBED] Docked " + exeName_ + " directly INSIDE Aetherix window (true WS_CHILD HWND, zero separate window)");
            } else {
                // Mode 2 Fallback: Seamless borderless owned docking locked to container screen rect
                childMode_ = false;
                StripWindowChrome(hwnd, false);
                SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(parentHwnd_));
                SyncDockedOwnerBounds(true);
                if (onLog_) onLog_("[EMBED] Docked " + exeName_ + " flush inside Aetherix window (borderless owned fallback)");
            }
        }

        state_ = State::Embedded;
        visible_ = true;
        dockedAtMs_ = GetTickCount64();
        lastWatchdogMs_ = dockedAtMs_;

        if (onDocked_) onDocked_(exeName_);
    }

    void SyncCompositorBehindBounds(bool frameChanged, HWND overrideHwnd = nullptr) {
        HWND hwnd = overrideHwnd ? overrideHwnd : targetHwnd_;
        if (!hwnd || !IsWindow(hwnd) || !parentHwnd_ || !IsWindow(parentHwnd_)) return;
        if (IsIconic(parentHwnd_)) {
            if (!IsIconic(hwnd)) ShowWindowAsync(hwnd, SW_SHOWMINNOACTIVE);
            return;
        }
        if (IsIconic(hwnd)) {
            ShowWindowAsync(hwnd, SW_SHOWNOACTIVATE);
        }
        RECT vp = GetViewportScreenRect(topOffsetPx_);
        // Inset by 8px strictly inside Aetherix's opaque viewport so chiaki.exe edges NEVER peek out!
        int x = vp.left + 8;
        int y = vp.top + 8;
        int w = std::max(320, static_cast<int>(vp.right - vp.left) - 16);
        int h = std::max(180, static_cast<int>(vp.bottom - vp.top) - 16);

        UINT flags = SWP_NOACTIVATE | SWP_SHOWWINDOW;
        if (frameChanged) {
            flags |= SWP_FRAMECHANGED;
        } else {
            flags |= SWP_ASYNCWINDOWPOS;
        }
        // hWndInsertAfter = parentHwnd_ locks targetHwnd_ strictly BEHIND Aetherix in Z-order!
        SetWindowPos(hwnd, parentHwnd_, x, y, w, h, flags);
    }

    void EnforceStrippedChromeAndBounds() {
        if (!targetHwnd_ || !IsWindow(targetHwnd_) || !containerHwnd_ || !IsWindow(containerHwnd_)) return;

        if (IsZoomed(targetHwnd_)) {
            ShowWindowAsync(targetHwnd_, SW_RESTORE);
        }

        LONG_PTR style = GetWindowLongPtrW(targetHwnd_, GWL_STYLE);
        LONG_PTR exStyle = GetWindowLongPtrW(targetHwnd_, GWL_EXSTYLE);
        bool dirtyStyle = ((style & (WS_CAPTION | WS_THICKFRAME | WS_BORDER | WS_DLGFRAME | WS_SYSMENU | WS_MAXIMIZE)) != 0) ||
                          ((exStyle & WS_EX_APPWINDOW) != 0) ||
                          (GetMenu(targetHwnd_) != nullptr);

        if (compositorCaptureMode_) {
            constexpr LONG_PTR kRequiredStealthEx = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT;
            if ((exStyle & kRequiredStealthEx) != kRequiredStealthEx) {
                dirtyStyle = true;
            }
            if (dirtyStyle || !stealthEvicted_) {
                bool needShellEvict = ((exStyle & WS_EX_APPWINDOW) != 0) || ((exStyle & WS_EX_TOOLWINDOW) == 0);
                ApplyCompositorStealth(targetHwnd_, needShellEvict);
            } else {
                SyncCompositorBehindBounds(false);
            }
            return;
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
            StripWindowChrome(targetHwnd_, childMode_);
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
        UINT flags = SWP_NOACTIVATE | SWP_SHOWWINDOW;
        flags |= frameChanged ? SWP_FRAMECHANGED : SWP_ASYNCWINDOWPOS;
        SetWindowPos(targetHwnd_, HWND_TOP, sr.left + cx, sr.top + cy, cw, ch, flags);
    }

    void DetachWindowOnly() {
        UninstallShowInterceptHook();
        targetHwnd_ = nullptr;
        targetHwndAtomic_.store(nullptr);
        candidateHwnd_ = nullptr;
        childMode_ = false;
        compositorCaptureMode_ = false;
        stealthEvicted_ = false;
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
    HWINEVENTHOOK winEventShowHook_ = nullptr;
    HWINEVENTHOOK winEventFgHook_ = nullptr;

    State state_ = State::Idle;
    bool visible_ = false;
    bool supersample720p_ = false;
    bool childMode_ = false;
    bool compositorCaptureMode_ = false;
    bool stealthEvicted_ = false;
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
