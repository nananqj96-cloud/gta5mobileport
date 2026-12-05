#define NOMINMAX
#define WIN32_LEAN_AND_MEAN

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <windowsx.h>
#include <objbase.h>
#include <dwmapi.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <dxgi.h>
#include <dxgi1_5.h>

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"

#include "sound_engine.h"
#include "particles.h"
#include "hw_monitor.h"
#include "local_server.h"
#include "launcher.h"
#include "dev_library.h"
#include "webview_host.h"
#include "exe_embed_host.h"
#include "ps5_wizard_ui.h"
#include "real_gta6_config.h"
#include "gpu_stream_compositor.h"
#include "kbm_controller.h"
#include "media_recorder.h"
#include "real_gta6_overlay_ui.h"
#include "frame_gen_pacing.h"
#include "saas_theme.h"
#include "ui_draw.h"
#include "saas_views.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif

#define IDI_APP_ICON 101

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

using namespace vicebox;

// ==================== DIRECT3D 11 STATE ====================
static ID3D11Device*            g_pd3dDevice = nullptr;
static ID3D11DeviceContext*     g_pd3dDeviceContext = nullptr;
static IDXGISwapChain*          g_pSwapChain = nullptr;
static ID3D11RenderTargetView*  g_mainRenderTargetView = nullptr;
static UINT                     g_ResizeWidth = 0;
static UINT                     g_ResizeHeight = 0;
static HWND                     g_hWnd = nullptr;

// Header & SaaS Sidebar interactive hit regions (screen-client coords updated each frame for WM_NCHITTEST)
static constexpr int kHeaderHeight = 52;
static constexpr float kSidebarWidth = 236.0f;
static float g_NavLeftX = 300.0f;
static float g_NavRightX = 820.0f;
static float g_RightControlsMinX = 880.0f;

// Embedded WebView2 Viewport Host, Embedded .EXE Host (fitanyexe) & v3.4 Real GTA 6 Pipeline State
static vicebox::EmbeddedViewportHost*     g_ViewportHost = nullptr;
static vicebox::EmbeddedExeHost*          g_ExeHost      = nullptr;
static vicebox::KbmControllerEngine*      g_KbmEngine    = nullptr;
static vicebox::RealGta6OverlayConfig*    g_OverlayCfg   = nullptr;
static vicebox::RealGta6OverlayUi*        g_OverlayUi    = nullptr;
static bool g_IsRealGta6Live = false;
// True when DXGI supports tearing present (needed for Frame Gen targets above 60 FPS).
static bool g_AllowTearing = false;
static std::wstring g_LastStartupError;
static bool g_BorderlessFs = false;
static WINDOWPLACEMENT g_PrevPlacement = { sizeof(WINDOWPLACEMENT) };

static int ActiveViewportTopOffset() {
    return g_BorderlessFs ? 0 : kHeaderHeight;
}

static void SyncViewportBounds() {
    if (!g_hWnd) return;
    RECT rc{};
    if (GetClientRect(g_hWnd, &rc)) {
        const int top = ActiveViewportTopOffset();
        const int w = rc.right - rc.left;
        const int h = rc.bottom - rc.top;
        if (g_ViewportHost) g_ViewportHost->Resize(top, w, h);
        if (g_ExeHost)      g_ExeHost->Resize(top, w, h);
    }
}

static void SetBorderlessFullscreen(HWND hWnd, bool enable) {
    if (!hWnd || g_BorderlessFs == enable) return;
    if (enable) {
        g_PrevPlacement.length = sizeof(WINDOWPLACEMENT);
        GetWindowPlacement(hWnd, &g_PrevPlacement);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST), &mi)) {
            g_BorderlessFs = true;
            SetWindowLongW(hWnd, GWL_STYLE, WS_POPUP | WS_CLIPCHILDREN | WS_VISIBLE);
            SetWindowPos(hWnd, HWND_TOP,
                         mi.rcMonitor.left, mi.rcMonitor.top,
                         mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top,
                         SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        }
    } else {
        g_BorderlessFs = false;
        SetWindowLongW(hWnd, GWL_STYLE,
                       WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN | WS_VISIBLE);
        SetWindowPlacement(hWnd, &g_PrevPlacement);
        SetWindowPos(hWnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    SyncViewportBounds();
}

static void ExpandWindowForViewport(HWND hWnd) {
    if (!hWnd || g_BorderlessFs || IsZoomed(hWnd)) return;
    RECT rc{};
    if (!GetWindowRect(hWnd, &rc)) return;
    int curW = rc.right - rc.left;
    int curH = rc.bottom - rc.top;
    if (curW >= 1280 && curH >= 760) return;

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST), &mi)) return;
    int workW = mi.rcWork.right - mi.rcWork.left;
    int workH = mi.rcWork.bottom - mi.rcWork.top;
    int newW = std::min(1380, std::max(curW, workW - 36));
    int newH = std::min(840, std::max(curH, workH - 36));
    int newX = mi.rcWork.left + (workW - newW) / 2;
    int newY = mi.rcWork.top + (workH - newH) / 2;
    SetWindowPos(hWnd, nullptr, newX, newY, newW, newH, SWP_NOZORDER | SWP_NOACTIVATE);
}

static void CreateRenderTarget() {
    ID3D11Texture2D* pBackBuffer = nullptr;
    if (SUCCEEDED(g_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer))) && pBackBuffer) {
        g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetView);
        pBackBuffer->Release();
    }
}

static void CleanupRenderTarget() {
    if (g_mainRenderTargetView) {
        g_mainRenderTargetView->Release();
        g_mainRenderTargetView = nullptr;
    }
}

static bool CreateDeviceD3D(HWND hWnd, std::string& outGpuName) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    g_AllowTearing = false;
    {
        IDXGIFactory1* f1 = nullptr;
        IDXGIFactory5* f5 = nullptr;
        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&f1))) && SUCCEEDED(f1->QueryInterface(IID_PPV_ARGS(&f5)))) {
            BOOL allow = FALSE;
            if (SUCCEEDED(f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof(allow))) && allow) {
                g_AllowTearing = true;
            }
        }
        if (f5) f5->Release();
        if (f1) f1->Release();
    }
    const UINT baseSwapFlags = sd.Flags;
    if (g_AllowTearing) sd.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    // Tearing (uncapped Frame Gen above 60 FPS) only works with a flip-model swapchain.
    sd.SwapEffect = g_AllowTearing ? DXGI_SWAP_EFFECT_FLIP_DISCARD : DXGI_SWAP_EFFECT_DISCARD;

    UINT createFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevels[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };

    HRESULT res = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createFlags,
        featureLevels, 2, D3D11_SDK_VERSION,
        &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    if (FAILED(res) && (sd.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)) {
        // Some drivers reject the tearing swapchain flag. Retry without it (tearing is optional).
        sd.Flags = baseSwapFlags;
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        g_AllowTearing = false;
        res = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createFlags,
            featureLevels, 2, D3D11_SDK_VERSION,
            &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    }
    if (FAILED(res)) {
        // Fallback if GPU driver doesn't expose VIDEO_SUPPORT
        createFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        res = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createFlags,
            featureLevels, 2, D3D11_SDK_VERSION,
            &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    }
    if (res == DXGI_ERROR_UNSUPPORTED) {
        res = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            featureLevels, 2, D3D11_SDK_VERSION,
            &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    }
    if (FAILED(res)) {
        g_LastStartupError = L"Could not create the Direct3D 11 device or swapchain (HRESULT 0x" +
                             std::to_wstring(static_cast<unsigned long>(res)) + L"). Update your GPU driver.";
        return false;
    }

    // Enable D3D11 multithread protection so WGC, GPU VideoProcessor, and Hardware H.264 MFT share the device safely
    ID3D11Multithread* d3dMt = nullptr;
    if (SUCCEEDED(g_pd3dDeviceContext->QueryInterface(IID_PPV_ARGS(&d3dMt))) && d3dMt) {
        d3dMt->SetMultithreadProtected(TRUE);
        d3dMt->Release();
    }

    IDXGIDevice* dxgiDev = nullptr;
    if (SUCCEEDED(g_pd3dDevice->QueryInterface(IID_PPV_ARGS(&dxgiDev))) && dxgiDev) {
        IDXGIAdapter* adapter = nullptr;
        if (SUCCEEDED(dxgiDev->GetAdapter(&adapter)) && adapter) {
            DXGI_ADAPTER_DESC desc{};
            if (SUCCEEDED(adapter->GetDesc(&desc))) {
                std::string name = WideToUtf8(desc.Description);
                if (!name.empty()) outGpuName = name;
            }
            adapter->Release();
        }
        dxgiDev->Release();
    }

    CreateRenderTarget();
    return true;
}

static void CleanupDeviceD3D() {
    CleanupRenderTarget();
    if (g_pSwapChain) { g_pSwapChain->Release(); g_pSwapChain = nullptr; }
    if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = nullptr; }
    if (g_pd3dDevice) { g_pd3dDevice->Release(); g_pd3dDevice = nullptr; }
}

// ==================== WIN32 FRAMELESS WNDPROC ====================
static LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_INPUT) {
        if (g_KbmEngine) g_KbmEngine->OnRawInput(lParam);
        // Windows requires DefWindowProc for foreground raw-input cleanup.
        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }
    const bool mouseLocked = (g_KbmEngine && g_KbmEngine->IsMouseLocked());
    if (msg == WM_SETCURSOR && mouseLocked) {
        SetCursor(nullptr);
        return TRUE;
    }
    // Foreground is checked after the message queue drains, not during
    // WM_ACTIVATEAPP: at that point GetForegroundWindow can still be stale.
    // While mouse is locked for KBM gameplay, block ImGui mouse hits & titlebar drag so
    // shooting (LMB) and aiming (RMB) NEVER click UI buttons or drag ViceBox X!
    bool swallowMouseForGame = mouseLocked && (
        msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_LBUTTONDBLCLK ||
        msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP || msg == WM_RBUTTONDBLCLK ||
        msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP || msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL ||
        msg == WM_XBUTTONDOWN || msg == WM_XBUTTONUP);
    if (swallowMouseForGame) {
        return 0;
    }

    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam))
        return true;

    switch (msg) {
        case WM_NCCALCSIZE:
            if (wParam == TRUE) {
                if (IsZoomed(hWnd)) {
                    auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
                    HMONITOR mon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
                    MONITORINFO mi{};
                    mi.cbSize = sizeof(mi);
                    if (GetMonitorInfoW(mon, &mi)) {
                        params->rgrc[0] = mi.rcWork;
                    }
                }
                return 0;
            }
            break;

        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = 1000;
            mmi->ptMinTrackSize.y = 650;
            return 0;
        }

        case WM_NCHITTEST: {
            if (g_BorderlessFs || mouseLocked) return HTCLIENT;
            POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ScreenToClient(hWnd, &pt);
            RECT rc{};
            GetClientRect(hWnd, &rc);
            const int w = rc.right - rc.left;
            const int h = rc.bottom - rc.top;
            const int border = 6;

            if (!IsZoomed(hWnd)) {
                bool left   = pt.x < border;
                bool right  = pt.x >= w - border;
                bool top    = pt.y < border;
                bool bottom = pt.y >= h - border;
                if (top && left) return HTTOPLEFT;
                if (top && right) return HTTOPRIGHT;
                if (bottom && left) return HTBOTTOMLEFT;
                if (bottom && right) return HTBOTTOMRIGHT;
                if (left) return HTLEFT;
                if (right) return HTRIGHT;
                if (top) return HTTOP;
                if (bottom) return HTBOTTOM;
            }

            if (pt.y >= 0 && pt.y < kHeaderHeight) {
                float fx = static_cast<float>(pt.x);
                bool inNav = (fx >= g_NavLeftX && fx <= g_NavRightX);
                bool inRight = (fx >= g_RightControlsMinX);
                if (!inNav && !inRight) {
                    return HTCAPTION;
                }
            }
            return HTCLIENT;
        }

        case WM_MOVE:
            if (g_ViewportHost) g_ViewportHost->NotifyParentMoved();
            if (g_ExeHost)      g_ExeHost->NotifyParentMoved();
            return 0;

        case WM_WINDOWPOSCHANGED:
            if (g_ViewportHost) g_ViewportHost->NotifyParentMoved();
            if (g_ExeHost)      g_ExeHost->NotifyParentMoved();
            break; // Let DefWindowProcW dispatch WM_SIZE & WM_MOVE normally

        case WM_SIZE:
            if (wParam == SIZE_MINIMIZED) {
                if (g_ExeHost) g_ExeHost->NotifyParentMoved();
                return 0;
            }
            g_ResizeWidth = static_cast<UINT>(LOWORD(lParam));
            g_ResizeHeight = static_cast<UINT>(HIWORD(lParam));
            SyncViewportBounds();
            return 0;

        case WM_SYSCOMMAND:
            if ((wParam & 0xfff0) == SC_KEYMENU) return 0;
            break;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

static bool IsFoxxyUsername(const std::string& name) {
    std::string s = name;
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    if (s.size() != 5) return false;
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s == "foxxy";
}

// ==================== APPLICATION STATE ====================
enum class AppScreen { Login, Dashboard };

struct AppState {
    AppScreen screen = AppScreen::Login;
    int activeTab = 0; // 0-5 workspace, 6 Foxxy suite, 7 Dev Mode, 8 Supermarket
    int updatesFilterIdx = 0;
    int logFilterIdx = 0;
    char logSearchBuf[64] = "";
    float btnOvRealGta6Hover = 0.0f;
    float btnOvEmuHover = 0.0f;

    // Login state
    char gamertagBuf[64] = "";
    char passkeyBuf[64] = "";
    char devPathBuf[1024] = "";
    bool showPasskey = false;
    bool authenticating = false;
    float authTimer = 0.0f;
    std::string authError;
    float loginShakeT = 0.0f;
    std::string signedInUser;
    bool isFoxxyDev = false;

    // Smooth screen & tab animation values
    float loginFade = 0.0f;
    float dashFade = 0.0f;
    float tabPillX = 0.0f;
    float tabPillW = 110.0f;
    float tabSlideAlpha = 1.0f;
    float card5Hover = 0.0f;
    float card6Hover = 0.0f;
    float btnLoginHover = 0.0f;
    float btnLaunch5Hover = 0.0f;
    float btnGta6Hover = 0.0f;
    float btnAllModeHover = 0.0f;
    float btnDevBrowseHover = 0.0f;
    float btnDevLaunchHover = 0.0f;
    float btnDevAllHover = 0.0f;
    float gta6ShakeT = 0.0f;
    float hdrBtnHover[4] = {};

    // Toast notification
    std::string toastMsg;
    ImVec4 toastCol = Palette::VicePink;
    float toastTimer = 0.0f;
    float toastSlide = 0.0f;

    // Launch Sequence overlay
    bool launching = false;
    bool launchDispatched = false;
    bool strictEmbeddedLaunch = false;
    bool customExeSession = false;
    bool autoCrossPending = false;
    bool quickConnectLoading = false;
    ULONGLONG quickConnectRevealAt = 0;
    HWND autoCrossHwnd = nullptr;
    ULONGLONG autoCrossReleaseAt = 0;
    float launchProgress = 0.0f;
    float launchOverlayAlpha = 0.0f;
    std::string launchTargetUrl;
    std::string launchBannerTitle;
    std::string launchSubtitle;
    std::string launchViewportStatus;
    ImVec4 launchAccent = Palette::Emerald;

    // Config, hardware, server bridge, logs
    EmulatorConfig config;
    PcHardwareInfo hw;
    HwSnapshot liveHw;
    std::vector<std::string> logs;
    int lastInputChars = 0;
    uint16_t serverPort = 0;

    void PushLog(const std::string& line) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        char ts[24];
        std::snprintf(ts, sizeof(ts), "[%02u:%02u:%02u] ", st.wHour, st.wMinute, st.wSecond);
        logs.push_back(std::string(ts) + line);
        if (logs.size() > 160) logs.erase(logs.begin());
    }

    bool realGta6ReadyCache = false;
    float btnRealGta6Hover = 0.0f;

    RealGta6Settings BuildRealGta6Settings() const {
        RealGta6Settings rs{};
        rs.res1080p          = config.realGta6Res1080p;
        rs.fps               = (config.realGta6Fps == 30) ? 30 : 60;
        rs.bitrateMbps       = std::clamp(config.realGta6BitrateMbps, 5, 50);
        rs.useHevc           = config.realGta6UseHevc;
        rs.supersample720p   = config.realGta6Supersample720p;
        rs.showStreamStats   = config.realGta6ShowStats;
        rs.sleepOnDisconnect = config.realGta6SleepOnDisconnect;
        return rs;
    }

    void ApplyRealGta6Settings(const RealGta6Settings& rs) {
        config.realGta6Res1080p          = rs.res1080p;
        config.realGta6Fps               = (rs.fps == 30) ? 30 : 60;
        config.realGta6BitrateMbps       = std::clamp(rs.bitrateMbps, 5, 50);
        config.realGta6UseHevc           = rs.useHevc;
        config.realGta6Supersample720p   = rs.supersample720p;
        config.realGta6ShowStats         = rs.showStreamStats;
        config.realGta6SleepOnDisconnect = rs.sleepOnDisconnect;
    }

    void ShowToast(const std::string& msg, ImVec4 accent) {
        toastMsg = msg;
        toastCol = accent;
        toastTimer = 4.2f;
    }

    void SyncToShared(SharedEmulatorState& s, std::mutex& mu, const char* forceEmulatedGame = nullptr) const {
        std::lock_guard<std::mutex> lk(mu);
        s.consoleTarget      = (config.consoleTarget == 3) ? "devos" : (config.consoleTarget == 2) ? "viceos" : ((config.consoleTarget == 1) ? "xbox" : "ps5");
        if (forceEmulatedGame) s.emulatedGame = forceEmulatedGame;
        if (!signedInUser.empty()) s.profileName = signedInUser;
        s.psPlusTier         = config.psPlusTier;
        s.showDebugHud       = config.showDebugHud;
        s.enableCheatMenu    = config.enableCheatMenu;
        s.motionBlur         = config.motionBlur;
        s.motionBlurStrength = config.motionBlurStrength;
        s.optimizationMode   = config.optimizationMode;
        s.lookSensitivity    = config.lookSensitivity;
        s.resIndex           = config.resIndex;
        s.gta5Mode           = config.gta5Mode;
        s.isFoxxyDev            = isFoxxyDev;
        s.devGta6Enabled        = isFoxxyDev && (config.devGta6Enabled || config.devFitAnyExe);
        s.devFitAnyExe          = isFoxxyDev && config.devFitAnyExe;
        s.devGta6ExePath        = config.devGta6ExePath;
        s.devFullOverlay        = config.devFullOverlay;
        s.devFakeFpsEnabled     = config.devFakeFpsEnabled;
        s.devFakeFpsLimit       = config.devFakeFpsLimit;
        s.customGta5PlayPath    = BuildLocalGta5PlayPath(config);
    }

    void PullFromSharedIfDirty(SharedEmulatorState& s, std::mutex& mu) {
        bool dirty = false;
        {
            std::lock_guard<std::mutex> lk(mu);
            if (s.configDirtyFromWeb) {
                s.configDirtyFromWeb = false;
                dirty = true;
                config.consoleTarget      = (s.consoleTarget == "devos") ? 3 : (s.consoleTarget == "viceos") ? 2 : ((s.consoleTarget == "xbox") ? 1 : 0);
                config.psPlusTier         = s.psPlusTier;
                config.showDebugHud       = s.showDebugHud;
                config.enableCheatMenu    = s.enableCheatMenu;
                config.motionBlur         = s.motionBlur;
                config.motionBlurStrength = s.motionBlurStrength;
                config.optimizationMode   = s.optimizationMode;
                config.lookSensitivity    = std::max(20, std::min(300, s.lookSensitivity));
                if (!s.profileName.empty() && s.profileName != signedInUser) {
                    signedInUser = s.profileName;
                }
                s.customGta5PlayPath    = BuildLocalGta5PlayPath(config);
            }
        }
        if (dirty) {
            SaveConfig(config);
            PushLog("[SYNC] Updated config live from Console Dashboard Settings");
        }
    }
};

// ==================== FONT BUNDLE ====================
struct FontSet {
    ImFont* regular = nullptr;
    ImFont* bold = nullptr;
    ImFont* subtitle = nullptr;
    ImFont* title = nullptr;
    ImFont* hero = nullptr;
    ImFont* mono = nullptr;
};

static FontSet LoadSystemFonts(ImGuiIO& io) {
    FontSet fs;
    static const ImWchar kGlyphRanges[] = {
        0x0020, 0x00FF,
        0x2000, 0x206F,
        0,
    };
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    cfg.OversampleV = 2;
    cfg.PixelSnapH = true;

    const char* segoeReg  = "C:\\Windows\\Fonts\\segoeui.ttf";
    const char* segoeSemi = "C:\\Windows\\Fonts\\seguisb.ttf";
    const char* segoeBold = "C:\\Windows\\Fonts\\segoeuib.ttf";
    const char* consola   = "C:\\Windows\\Fonts\\consola.ttf";

    auto tryLoad = [&](const char* path, float px) -> ImFont* {
        DWORD attr = GetFileAttributesA(path);
        if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            return io.Fonts->AddFontFromFileTTF(path, px, &cfg, kGlyphRanges);
        }
        return nullptr;
    };

    fs.regular  = tryLoad(segoeReg, 16.0f);
    fs.bold     = tryLoad(segoeSemi, 16.0f);
    if (!fs.bold) fs.bold = tryLoad(segoeBold, 16.0f);
    fs.subtitle = tryLoad(segoeBold, 21.0f);
    fs.title    = tryLoad(segoeBold, 27.0f);
    fs.hero     = tryLoad(segoeBold, 34.0f);
    fs.mono     = tryLoad(consola, 14.0f);

    if (!fs.regular) fs.regular = io.Fonts->AddFontDefault();
    if (!fs.bold) fs.bold = fs.regular;
    if (!fs.subtitle) fs.subtitle = fs.bold;
    if (!fs.title) fs.title = fs.bold;
    if (!fs.hero) fs.hero = fs.title;
    if (!fs.mono) fs.mono = fs.regular;
    return fs;
}

static void ApplyCleanObsidianStyle() {
    ApplyActiveSaasImGuiStyle();
}

static const ImVec4 kPs5Blue   = ImVec4(0.26f, 0.58f, 1.00f, 1.0f); // Sirius Cosmic Blue
static const ImVec4 kDevGold   = ImVec4(1.00f, 0.80f, 0.30f, 1.0f); // Solar Starlight Gold
static const ImVec4 kDevGoldDk = ImVec4(0.70f, 0.46f, 0.12f, 1.0f);

static ImVec4 GetConsoleAccent(int target) {
    if (target == 3) return kDevGold;
    if (target == 2) return Palette::NebulaViolet; // ViceOS Neo Cosmic Violet
    if (target == 1) return Palette::Emerald;      // Xbox Aurora Emerald
    return Palette::CosmicBlue;                    // PS5 Sirius Cosmic Blue
}

static const char* GetConsoleRoute(int target) {
    if (target == 3) return "/devos/";
    if (target == 2) return "/viceos/";
    if (target == 1) return "/xbox/";
    return "/ps5/";
}

static const char* GetConsoleTag(int target) {
    if (target == 3) return "DEV MODE";
    if (target == 2) return "VICEOS NEO";
    if (target == 1) return "XBOX";
    return "PS5";
}

// ==================== SAAS PERSISTENT LEFT NAVIGATION SIDEBAR ====================
static void RenderSaasSidebar(AppState& app, const FontSet& fonts, SoundEngine& sfx,
                              ParticleSystem& particles, SharedEmulatorState& shared, std::mutex& sharedMu,
                              EmbeddedViewportHost& viewportHost, EmbeddedExeHost& exeHost,
                              RealGta6Controller& realGta6, RealGta6OverlayConfig& overlayCfg,
                              KbmControllerEngine& kbmEngine,
                              float winH, float dt, float time) {
    if (app.screen != AppScreen::Dashboard || viewportHost.IsVisible() || exeHost.IsVisible() || g_BorderlessFs) {
        return;
    }

    const SaasTheme& th = GetActiveTheme();
    const float alpha = app.dashFade;
    if (alpha < 0.02f) return;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 s0(0.0f, 0.0f), s1(kSidebarWidth, winH);

    // Sidebar Obsidian Backdrop + Right Hairline Divider
    dl->AddRectFilled(s0, s1, ColAlpha(th.sidebarBg, alpha));
    dl->AddLine(ImVec2(kSidebarWidth - 1.0f, 0.0f), ImVec2(kSidebarWidth - 1.0f, winH),
                ColAlpha(th.borderHairline, alpha), 1.0f);
    // Subtle top accent gradient bar along sidebar top
    dl->AddRectFilledMultiColor(
        ImVec2(0.0f, 0.0f), ImVec2(kSidebarWidth, 2.5f),
        ColAlpha(th.accentPrimary, alpha), ColAlpha(th.accentSecondary, alpha),
        ColAlpha(th.accentSecondary, alpha), ColAlpha(th.accentPrimary, alpha));

    // Brand Lockup Header (aligned to kHeaderHeight)
    const bool pcPort = overlayCfg.pcPortShowcaseMode;
    DrawAetherixLogo(dl, ImVec2(28.0f, 26.0f), 13.0f, time, alpha);
    ImGui::PushFont(fonts.bold);
    dl->AddText(ImVec2(50.0f, 11.0f), ColAlpha(th.textPrimary, alpha),
                pcPort ? "GTA VI PC" : "Aetherix");
    ImGui::PopFont();
    ImGui::PushFont(fonts.mono);
    dl->AddText(ImVec2(50.0f, 29.0f), ColAlpha(th.accentSecondary, 0.90f * alpha), "v6.0 STUDIO");
    ImGui::PopFont();
    dl->AddLine(ImVec2(14.0f, static_cast<float>(kHeaderHeight) - 1.0f),
                ImVec2(kSidebarWidth - 14.0f, static_cast<float>(kHeaderHeight) - 1.0f),
                ColAlpha(th.borderHairline, alpha), 1.0f);

    // Gamepad L1 / R1 quick tab switching
    const int navTabs[] = {0, 1, 2, 8, 3, 4, 5, 7, 6};
    const int navCount = app.isFoxxyDev ? 9 : 8;
    if (!app.launching) {
        int direction = ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) ? -1 :
                        (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) ? 1 : 0);
        if (direction) {
            int pos = 0;
            for (int i = 0; i < navCount; ++i) if (navTabs[i] == app.activeTab) pos = i;
            app.activeTab = navTabs[(pos + direction + navCount) % navCount];
            app.tabSlideAlpha = 0.0f;
            sfx.Play(SfxId::TabSwitch, 0.80f);
        }
    }

    float y = static_cast<float>(kHeaderHeight) + 14.0f;
    const float padX = 12.0f;
    const float itemW = kSidebarWidth - padX * 2.0f;

    auto drawSectionTitle = [&](const char* lbl) {
        ImGui::PushFont(fonts.mono);
        dl->AddText(nullptr, 10.5f, ImVec2(padX + 10.0f, y), ColAlpha(th.textMuted, 0.90f * alpha), lbl);
        ImGui::PopFont();
        y += 18.0f;
    };

    auto drawNavItem = [&](int tabIdx, const char* id, const char* label, const char* badgeText, ImVec4 badgeCol, int iconKind) {
        const bool active = (app.activeTab == tabIdx);
        ImVec2 bp(padX, y);
        ImVec2 bpMax(padX + itemW, y + 36.0f);
        ImGui::SetCursorPos(bp);
        bool clicked = ImGui::InvisibleButton(id, ImVec2(itemW, 36.0f));
        bool hov = ImGui::IsItemHovered();
        bool foc = ImGui::IsItemFocused();

        if (active) {
            dl->AddRectFilled(bp, bpMax, ColAlpha(th.SidebarActiveBg(), alpha), 9.0f);
            dl->AddRect(bp, bpMax, ColAlpha(ImVec4(th.accentPrimary.x, th.accentPrimary.y, th.accentPrimary.z, 0.42f), alpha), 9.0f);
            // Crisp vertical SaaS active accent pill on left edge
            dl->AddRectFilled(ImVec2(bp.x + 2.0f, bp.y + 8.0f), ImVec2(bp.x + 5.0f, bpMax.y - 8.0f),
                              ColAlpha(th.accentPrimary, alpha), 2.0f);
        } else if (hov || foc) {
            dl->AddRectFilled(bp, bpMax, ColAlpha(th.surfaceRaised, 0.82f * alpha), 9.0f);
            if (foc) dl->AddRect(bp, bpMax, ColAlpha(th.accentSecondary, 0.80f * alpha), 9.0f);
        }

        // Minimal crisp geometric SaaS sidebar icon
        ImVec2 ic(bp.x + 20.0f, bp.y + 18.0f);
        ImU32 iconCol = ColAlpha(active ? th.accentPrimary : (hov ? th.textPrimary : th.textMuted), alpha);
        if (iconKind == 0) { // Overview 2x2 grid
            dl->AddRectFilled(ImVec2(ic.x - 5.5f, ic.y - 5.5f), ImVec2(ic.x - 1.0f, ic.y - 1.0f), iconCol, 1.5f);
            dl->AddRectFilled(ImVec2(ic.x + 1.0f, ic.y - 5.5f), ImVec2(ic.x + 5.5f, ic.y - 1.0f), iconCol, 1.5f);
            dl->AddRectFilled(ImVec2(ic.x - 5.5f, ic.y + 1.0f), ImVec2(ic.x - 1.0f, ic.y + 5.5f), iconCol, 1.5f);
            dl->AddRectFilled(ImVec2(ic.x + 1.0f, ic.y + 1.0f), ImVec2(ic.x + 5.5f, ic.y + 5.5f), iconCol, 1.5f);
        } else if (iconKind == 1) { // Real GTA 6 play diamond
            dl->AddTriangleFilled(ImVec2(ic.x - 4.0f, ic.y - 5.5f), ImVec2(ic.x + 6.0f, ic.y), ImVec2(ic.x - 4.0f, ic.y + 5.5f), iconCol);
        } else if (iconKind == 2) { // Emulators console screen
            dl->AddRect(ImVec2(ic.x - 6.0f, ic.y - 4.5f), ImVec2(ic.x + 6.0f, ic.y + 3.5f), iconCol, 2.0f, 0, 1.5f);
            dl->AddLine(ImVec2(ic.x - 3.0f, ic.y + 5.5f), ImVec2(ic.x + 3.0f, ic.y + 5.5f), iconCol, 1.5f);
        } else if (iconKind == 3) { // Updates sparkle star
            DrawStarSparkle(dl, ic, 6.0f, active ? th.accentSecondary : th.textMuted, alpha);
        } else if (iconKind == 4) { // Settings & Themes sliders
            dl->AddLine(ImVec2(ic.x - 6.0f, ic.y - 3.5f), ImVec2(ic.x + 6.0f, ic.y - 3.5f), iconCol, 1.4f);
            dl->AddCircleFilled(ImVec2(ic.x - 2.0f, ic.y - 3.5f), 2.3f, iconCol, 8);
            dl->AddLine(ImVec2(ic.x - 6.0f, ic.y + 3.5f), ImVec2(ic.x + 6.0f, ic.y + 3.5f), iconCol, 1.4f);
            dl->AddCircleFilled(ImVec2(ic.x + 2.5f, ic.y + 3.5f), 2.3f, iconCol, 8);
        } else if (iconKind == 5) { // Logs terminal prompt >_
            dl->AddLine(ImVec2(ic.x - 5.0f, ic.y - 3.5f), ImVec2(ic.x - 1.0f, ic.y), iconCol, 1.5f);
            dl->AddLine(ImVec2(ic.x - 1.0f, ic.y), ImVec2(ic.x - 5.0f, ic.y + 3.5f), iconCol, 1.5f);
            dl->AddLine(ImVec2(ic.x + 0.5f, ic.y + 3.5f), ImVec2(ic.x + 5.5f, ic.y + 3.5f), iconCol, 1.5f);
        } else { // Dev shield
            dl->AddCircle(ic, 5.5f, iconCol, 12, 1.5f);
            dl->AddCircleFilled(ic, 2.0f, iconCol, 8);
        }

        ImGui::PushFont(active ? fonts.bold : fonts.regular);
        dl->AddText(ImVec2(bp.x + 36.0f, bp.y + 9.0f),
                    ColAlpha(active ? th.textPrimary : (hov ? th.textPrimary : th.textSecondary), alpha), label);
        ImGui::PopFont();

        if (badgeText && badgeText[0] != '\0') {
            ImVec2 bsz = fonts.mono->CalcTextSizeA(10.0f, 999.0f, 0.0f, badgeText);
            float bw = bsz.x + 10.0f;
            ImVec2 tag0(bpMax.x - bw - 8.0f, bp.y + 9.0f);
            ImVec2 tag1(bpMax.x - 8.0f, bp.y + 27.0f);
            dl->AddRectFilled(tag0, tag1, ColAlpha(ImVec4(badgeCol.x, badgeCol.y, badgeCol.z, 0.18f), alpha), 5.0f);
            dl->AddRect(tag0, tag1, ColAlpha(badgeCol, 0.55f * alpha), 5.0f);
            dl->AddText(fonts.mono, 10.0f, ImVec2(tag0.x + 5.0f, tag0.y + 3.5f), ColAlpha(badgeCol, alpha), badgeText);
        }

        if (clicked && app.activeTab != tabIdx) {
            app.activeTab = tabIdx;
            app.tabSlideAlpha = 0.0f;
            sfx.Play(SfxId::TabSwitch, 0.78f);
            particles.EmitBurst(ImVec2(bp.x + itemW * 0.5f, bp.y + 18.0f), 8, th.accentPrimary, th.accentSecondary);
        }
        y += 40.0f;
    };

    const bool isPs5BgLive = exeHost.IsEmbedded() && realGta6.IsSessionActive();
    const char* rg6Badge = isPs5BgLive ? "LIVE" : (app.realGta6ReadyCache ? "READY" : "SETUP");
    ImVec4 rg6BadgeCol   = isPs5BgLive ? th.success : (app.realGta6ReadyCache ? th.accentSecondary : th.warning);

    drawSectionTitle("WORKSPACE");
    drawNavItem(0, "##snav_ov",   "Overview",                   nullptr,  th.accentPrimary, 0);
    drawNavItem(1, "##snav_rg6",  pcPort ? "GTA VI PC" : "Real GTA 6", rg6Badge, rg6BadgeCol, 1);
    drawNavItem(2, "##snav_emu",  "Emulators",                  GetConsoleTag(app.config.consoleTarget), th.accentSecondary, 2);

    y += 10.0f;
    drawSectionTitle("PLATFORM");
    drawNavItem(3, "##snav_upd",  "Updates",                    "v6.0",   th.accentPrimary, 3);
    drawNavItem(4, "##snav_cfg",  "Settings & Themes",          nullptr,  th.accentPrimary, 4);
    drawNavItem(5, "##snav_log",  "System Logs",                nullptr,  th.textMuted,     5);

    if (app.isFoxxyDev) {
        y += 10.0f;
        drawSectionTitle("DEVELOPER");
        drawNavItem(6, "##snav_dev", "Developer Suite", "DEV", kDevGold, 6);
    }

    // ---- BOTTOM DOCKED FOOTER: Live Telemetry + 5-Theme Quick Dots + Operator Profile ----
    const float profileH = 54.0f;
    const float themeStripH = 42.0f;
    const float hwMiniH = 74.0f;
    const float footerPad = 10.0f;
    const float profileY = winH - profileH - footerPad;
    const float themeY = profileY - themeStripH - 8.0f;
    const float hwY = themeY - hwMiniH - 8.0f;

    // Compact Live Telemetry Card (only if vertical space allows)
    if (hwY > y + 10.0f) {
        ImVec2 h0(padX, hwY), h1(padX + itemW, hwY + hwMiniH);
        dl->AddRectFilled(h0, h1, ColAlpha(th.surfaceSubtle, alpha), 10.0f);
        dl->AddRect(h0, h1, ColAlpha(th.borderHairline, alpha), 10.0f);

        ImGui::PushFont(fonts.mono);
        dl->AddCircleFilled(ImVec2(h0.x + 13.0f, h0.y + 15.0f), 3.0f, ColAlpha(th.success, alpha), 8);
        dl->AddText(nullptr, 11.0f, ImVec2(h0.x + 22.0f, h0.y + 9.0f), ColAlpha(th.textSecondary, alpha), "ENGINE TELEMETRY");

        char line1[64], line2[64];
        std::snprintf(line1, sizeof(line1), "GPU %.0f%%   CPU %.0f%%", app.liveHw.gpuPct, app.liveHw.cpuPct);
        std::snprintf(line2, sizeof(line2), "RAM %.1fGB  %s",
                      app.liveHw.ramUsedGb, kbmEngine.IsViGEmInstalled() ? "500Hz DS4" : "KBM Ready");
        dl->AddText(nullptr, 11.5f, ImVec2(h0.x + 11.0f, h0.y + 28.0f), ColAlpha(th.textPrimary, alpha), line1);
        dl->AddText(nullptr, 11.5f, ImVec2(h0.x + 11.0f, h0.y + 47.0f), ColAlpha(th.accentSecondary, 0.92f * alpha), line2);
        ImGui::PopFont();
    }

    // 5-Theme Instant Swatch Bar
    if (themeY > y + 6.0f) {
        ImVec2 t0(padX, themeY), t1(padX + itemW, themeY + themeStripH);
        dl->AddRectFilled(t0, t1, ColAlpha(th.surfaceSubtle, alpha), 10.0f);
        dl->AddRect(t0, t1, ColAlpha(th.borderHairline, alpha), 10.0f);

        dl->AddText(fonts.mono, 10.5f, ImVec2(t0.x + 10.0f, t0.y + 14.0f), ColAlpha(th.textMuted, alpha), "THEME");
        const int curThemeIdx = GetActiveSaasThemeIndex();
        float dx = t1.x - 16.0f - (kSaasThemeCount - 1) * 24.0f;
        for (int ti = 0; ti < kSaasThemeCount; ++ti) {
            ImVec2 dc(dx + ti * 24.0f, t0.y + 21.0f);
            ImGui::SetCursorPos(ImVec2(dc.x - 9.0f, dc.y - 9.0f));
            char did[24];
            std::snprintf(did, sizeof(did), "##sbar_th_%d", ti);
            bool clicked = ImGui::InvisibleButton(did, ImVec2(18.0f, 18.0f));
            bool hov = ImGui::IsItemHovered();
            const SaasTheme& tt = GetSaasThemeByIndex(ti);
            if (ti == curThemeIdx || hov) {
                dl->AddCircle(dc, 8.2f, ColAlpha(ti == curThemeIdx ? tt.textPrimary : tt.accentPrimary, alpha), 16, 1.5f);
            }
            dl->AddCircleFilled(dc, 5.8f, ColAlpha(tt.accentPrimary, alpha), 14);
            dl->AddCircleFilled(ImVec2(dc.x + 2.0f, dc.y + 1.5f), 2.5f, ColAlpha(tt.accentSecondary, alpha), 10);
            if (hov) ImGui::SetTooltip("Switch Theme: %s (%s)", tt.name, tt.tagline);
            if (clicked && ti != curThemeIdx) {
                SetActiveSaasTheme(ti);
                overlayCfg.uiTheme = ti;
                overlayCfg.Save();
                sfx.Play(SfxId::TabSwitch, 0.72f);
                app.ShowToast(std::string("Theme: ") + tt.name, tt.accentPrimary);
            }
        }
    }

    // Operator Profile Footer Card + Sign Out Button
    {
        ImVec2 p0(padX, profileY), p1(padX + itemW, profileY + profileH);
        dl->AddRectFilled(p0, p1, ColAlpha(th.surfaceBase, alpha), 11.0f);
        dl->AddRect(p0, p1, ColAlpha(th.borderHairline, alpha), 11.0f);

        // Initials avatar circle
        ImVec2 avC(p0.x + 24.0f, p0.y + profileH * 0.5f);
        ImVec4 avCol = app.isFoxxyDev ? kDevGold : th.accentPrimary;
        dl->AddCircleFilled(avC, 15.0f, ColAlpha(ImVec4(avCol.x, avCol.y, avCol.z, 0.22f), alpha), 20);
        dl->AddCircle(avC, 15.0f, ColAlpha(avCol, 0.72f * alpha), 20, 1.2f);
        char initCh[3] = { 'V', '\0', '\0' };
        if (!app.signedInUser.empty()) initCh[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(app.signedInUser[0])));
        ImVec2 isz = fonts.bold->CalcTextSizeA(15.0f, 999.0f, 0.0f, initCh);
        dl->AddText(fonts.bold, 15.0f, ImVec2(avC.x - isz.x * 0.5f, avC.y - isz.y * 0.5f), ColAlpha(th.textPrimary, alpha), initCh);

        std::string uname = app.signedInUser.empty() ? "Operator" : app.signedInUser;
        if (uname.size() > 12) uname = uname.substr(0, 11) + ".";
        ImGui::PushFont(fonts.bold);
        dl->AddText(ImVec2(p0.x + 46.0f, p0.y + 10.0f), ColAlpha(th.textPrimary, alpha), uname.c_str());
        ImGui::PopFont();
        ImGui::PushFont(fonts.mono);
        dl->AddText(nullptr, 10.5f, ImVec2(p0.x + 46.0f, p0.y + 30.0f),
                    ColAlpha(app.isFoxxyDev ? kDevGold : th.textMuted, alpha),
                    app.isFoxxyDev ? "ROOT DEVKIT" : "PRO WORKSPACE");
        ImGui::PopFont();

        // Compact Sign Out button on right
        ImVec2 so0(p1.x - 36.0f, p0.y + 13.0f);
        ImGui::SetCursorPos(so0);
        bool signOut = ImGui::InvisibleButton("##sidebar_signout", ImVec2(28.0f, 28.0f));
        bool soHov = ImGui::IsItemHovered();
        dl->AddRectFilled(so0, ImVec2(so0.x + 28.0f, so0.y + 28.0f),
                          ColAlpha(soHov ? ImVec4(0.88f, 0.20f, 0.30f, 0.30f) : th.surfaceSubtle, alpha), 7.0f);
        dl->AddRect(so0, ImVec2(so0.x + 28.0f, so0.y + 28.0f),
                    ColAlpha(soHov ? th.danger : th.borderHairline, alpha), 7.0f);
        // Simple sign-out arrow icon
        ImU32 arrCol = ColAlpha(soHov ? th.textPrimary : th.textMuted, alpha);
        ImVec2 ac(so0.x + 14.0f, so0.y + 14.0f);
        dl->AddLine(ImVec2(ac.x - 4.0f, ac.y), ImVec2(ac.x + 4.5f, ac.y), arrCol, 1.5f);
        dl->AddLine(ImVec2(ac.x + 1.5f, ac.y - 3.5f), ImVec2(ac.x + 4.5f, ac.y), arrCol, 1.5f);
        dl->AddLine(ImVec2(ac.x + 1.5f, ac.y + 3.5f), ImVec2(ac.x + 4.5f, ac.y), arrCol, 1.5f);

        if (soHov) ImGui::SetTooltip("Sign out (%s)", app.signedInUser.c_str());
        if (signOut) {
            sfx.Play(SfxId::TabSwitch, 0.80f);
            if (g_BorderlessFs) SetBorderlessFullscreen(g_hWnd, false);
            if (realGta6.IsSessionActive()) realGta6.Disconnect(false);
            if (exeHost.IsActive()) exeHost.Stop();
            if (viewportHost.HasActiveSession()) viewportHost.StopSession();
            app.screen = AppScreen::Login;
            app.loginFade = 0.0f;
            app.passkeyBuf[0] = '\0';
            app.authenticating = false;
            app.isFoxxyDev = false;
            if (app.activeTab == 6) app.activeTab = 0;
            app.authError.clear();
            app.SyncToShared(shared, sharedMu, "gta5");
            app.PushLog("[AUTH] Operator signed out");
        }
    }
}

// ==================== TOP FRAMELESS SAAS UTILITY HEADER ====================
static void RenderHeaderBar(AppState& app, const FontSet& fonts, SoundEngine& sfx,
                            ParticleSystem& particles, LocalHttpServer& server,
                            SharedEmulatorState& shared, std::mutex& sharedMu,
                            EmbeddedViewportHost& viewportHost, EmbeddedExeHost& exeHost,
                            RealGta6Controller& realGta6,
                            GpuStreamCompositor& gpuCompositor,
                            RealGta6OverlayConfig& overlayCfg,
                            RealGta6OverlayUi& overlayUi,
                            KbmControllerEngine& kbmEngine,
                            ViceBoxMediaRecorder& mediaRecorder,
                            float winW, float dt, float time) {
    if (g_BorderlessFs) return;
    const SaasTheme& th = GetActiveTheme();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const bool anyLiveViewport = viewportHost.IsVisible() || exeHost.IsVisible();
    const bool isPs5StreamLive = exeHost.IsVisible() && realGta6.IsSessionActive();
    const bool pcPort = overlayCfg.pcPortShowcaseMode;
    const bool hasSidebar = (app.screen == AppScreen::Dashboard && !anyLiveViewport);
    const float barX = hasSidebar ? kSidebarWidth : 0.0f;

    ImVec2 p0(barX, 0.0f), p1(winW, static_cast<float>(kHeaderHeight));
    dl->AddRectFilled(p0, p1, ColAlpha(th.headerBg, 1.0f));
    dl->AddLine(ImVec2(barX, p1.y - 1.0f), ImVec2(winW, p1.y - 1.0f), ColAlpha(th.borderHairline, 1.0f), 1.0f);

    if (!hasSidebar) {
        dl->AddRectFilledMultiColor(
            ImVec2(0, 0), ImVec2(winW, 2.0f),
            ColAlpha(th.accentPrimary, 0.95f), ColAlpha(th.accentSecondary, 0.95f),
            ColAlpha(th.accentTertiary, 0.90f), ColAlpha(th.accentPrimary, 0.95f));
        DrawAetherixLogo(dl, ImVec2(26.0f, 26.0f), 12.5f, time, 1.0f);
        ImGui::PushFont(fonts.bold);
        dl->AddText(ImVec2(48.0f, 10.0f), ColAlpha(th.textPrimary, 1.0f),
                    (isPs5StreamLive && pcPort) ? "Grand Theft Auto VI" : "Aetherix");
        ImGui::PopFont();
        ImGui::PushFont(fonts.mono);
        const char* subHdr = isPs5StreamLive
            ? (pcPort ? "PC PORT · RAGE 9 DX12" : "REAL GTA 6 · LIVE INSIDE AETHERIX")
            : (exeHost.IsVisible()
                   ? "EMBEDDED .EXE VIEWPORT"
                   : (viewportHost.IsVisible() ? "LIVE EMBEDDED VIEWPORT" : "AETHERIX STUDIO · v6.0"));
        dl->AddText(nullptr, 11.5f, ImVec2(48.0f, 29.0f), ColAlpha(th.textMuted, 0.95f), subHdr);
        ImGui::PopFont();
    } else {
        // SaaS Breadcrumb Header inside workspace
        static const char* kCrumbSection[9] = { "Workspace", "Workspace", "Workspace", "Platform", "Platform", "Platform", "Developer", "Workspace", "Workspace" };
        static const char* kCrumbPage[9]    = { "Overview", "Real GTA 6", "Emulators", "Updates", "Settings & Themes", "System Logs", "Developer Suite", "Dev Mode", "Supermarket" };
        int tIdx = std::clamp(app.activeTab, 0, 8);
        const char* pageName = (tIdx == 1 && pcPort) ? "GTA VI PC" : kCrumbPage[tIdx];

        float cx = barX + 24.0f;
        ImGui::PushFont(fonts.regular);
        dl->AddText(ImVec2(cx, 18.0f), ColAlpha(th.textMuted, app.dashFade), kCrumbSection[tIdx]);
        cx += ImGui::CalcTextSize(kCrumbSection[tIdx]).x + 10.0f;
        dl->AddText(ImVec2(cx, 18.0f), ColAlpha(th.textMuted, 0.55f * app.dashFade), "/");
        cx += 16.0f;
        ImGui::PopFont();

        ImGui::PushFont(fonts.bold);
        dl->AddText(ImVec2(cx, 18.0f), ColAlpha(th.textPrimary, app.dashFade), pageName);
        ImGui::PopFont();
    }

    // Center Controls:
    //   1) Real GTA 6 Live Stream Toolbar (100% preserved v4.0 actions!)
    //   2) Console / fitanyexe Live Viewport Toolbar
    //   3) Clean drag-friendly space on SaaS Dashboard (nav lives cleanly in left sidebar!)
    if (app.screen == AppScreen::Dashboard && isPs5StreamLive) {
        struct Ps5Btn { const char* id; const char* lbl; float w; ImVec4 col; int action; };
        const bool isRec = mediaRecorder.IsRecording();
        const bool hasAnalog = kbmEngine.IsViGEmInstalled();
        char mouseLbl[32]{};
        if (!hasAnalog) {
            std::snprintf(mouseLbl, sizeof(mouseLbl), "%s", kbmEngine.IsInstallingViGEm() ? "INSTALLING..." : "360 MOUSE");
        } else {
            std::snprintf(mouseLbl, sizeof(mouseLbl), "SENS %.0f%%", overlayCfg.mouseMasterSens * 100.0f);
        }
        const Ps5Btn btns[7] = {
            { "##ps5_back",  pcPort ? "< GTA VI" : "< WORKSPACE", 96.0f, th.textSecondary, 0 },
            { "##ps5_menu",  overlayUi.IsOpen() ? "CLOSE [U]" : "MENU [U]", 82.0f, th.accentPrimary, 4 },
            { "##ps5_mouse", mouseLbl, 88.0f, hasAnalog ? th.accentSecondary : th.warning, 6 },
            { "##ps5_hud",   overlayCfg.inWindowDevOverlay ? "DEV LOG: ON" : "DEV LOG", 92.0f, th.accentSecondary, 1 },
            { "##ps5_rec",   isRec ? "STOP REC" : "REC [F9]", 78.0f, isRec ? th.danger : th.success, 5 },
            { "##ps5_full",  "FULL", 52.0f, th.warning, 2 },
            { "##ps5_disc",  pcPort ? "EXIT" : "DISCONNECT", 86.0f, th.danger, 3 }
        };
        float totalW = 0.0f;
        for (int i = 0; i < 7; ++i) totalW += btns[i].w + (i > 0 ? 5.0f : 0.0f);
        float startX = (winW - totalW) * 0.5f;
        if (startX < 230.0f) startX = 230.0f;
        g_NavLeftX = startX - 8.0f;
        g_NavRightX = startX + totalW + 8.0f;

        dl->AddRectFilled(ImVec2(startX - 6.0f, 8.0f), ImVec2(startX + totalW + 6.0f, 44.0f),
                          ColAlpha(th.surfaceBase, 0.96f), 10.0f);
        dl->AddRect(ImVec2(startX - 6.0f, 8.0f), ImVec2(startX + totalW + 6.0f, 44.0f),
                    ColAlpha(th.borderStrong, 0.85f), 10.0f);

        float curX = startX;
        ImGui::PushFont(fonts.mono);
        for (int i = 0; i < 7; ++i) {
            const auto& b = btns[i];
            ImVec2 bp(curX, 12.0f);
            ImGui::SetCursorPos(bp);
            bool clicked = ImGui::InvisibleButton(b.id, ImVec2(b.w, 28.0f));
            bool hov = ImGui::IsItemHovered();
            dl->AddRectFilled(bp, ImVec2(bp.x + b.w, bp.y + 28.0f),
                              ColAlpha(ImVec4(b.col.x, b.col.y, b.col.z, hov ? 0.34f : 0.14f), 1.0f), 7.0f);
            dl->AddRect(bp, ImVec2(bp.x + b.w, bp.y + 28.0f),
                        ColAlpha(b.col, hov ? 0.95f : 0.45f), 7.0f, 0, 1.0f);
            ImVec2 ts = ImGui::CalcTextSize(b.lbl);
            dl->AddText(ImVec2(bp.x + (b.w - ts.x) * 0.5f, bp.y + (28.0f - ts.y) * 0.5f),
                        ColAlpha(th.textPrimary, 1.0f), b.lbl);

            if (clicked) {
                sfx.Play(SfxId::Click, 0.70f);
                if (b.action == 0) {
                    kbmEngine.SetMouseLocked(false);
                    overlayUi.SetOpen(false);
                    exeHost.Hide();
                    app.activeTab = 1;
                    app.ShowToast(pcPort ? "GTA VI running in background — click RESUME anytime"
                                         : "PS5 stream kept live in background — click RESUME anytime", th.accentSecondary);
                } else if (b.action == 1) {
                    overlayCfg.inWindowDevOverlay = !overlayCfg.inWindowDevOverlay;
                    overlayCfg.Save();
                } else if (b.action == 2) {
                    SetBorderlessFullscreen(g_hWnd, !g_BorderlessFs);
                } else if (b.action == 3) {
                    kbmEngine.SetMouseLocked(false);
                    overlayUi.SetOpen(false);
                    if (mediaRecorder.IsRecording()) mediaRecorder.StopRecording();
                    if (g_BorderlessFs) SetBorderlessFullscreen(g_hWnd, false);
                    realGta6.Disconnect(true);
                    app.activeTab = 1;
                    app.ShowToast(pcPort ? "Exited Grand Theft Auto VI cleanly"
                                         : (app.config.realGta6SleepOnDisconnect
                                                ? "Disconnected PS5 & requested Rest Mode"
                                                : "Disconnected PS5 Remote Play cleanly"),
                                  th.accentSecondary);
                } else if (b.action == 4) {
                    overlayUi.ToggleOpen();
                    if (overlayUi.IsOpen()) kbmEngine.SetMouseLocked(false);
                } else if (b.action == 6) {
                    kbmEngine.SetMouseLocked(false);
                    if (!hasAnalog && !kbmEngine.IsInstallingViGEm()) {
                        kbmEngine.StartInstallViGEmBus();
                        app.ShowToast("Installing ViGEmBus v1.22.0 (~4s) for true 360-degree Minecraft mouse turning!", th.accentPrimary);
                    } else {
                        overlayUi.SetOpen(true);
                    }
                } else if (b.action == 5) {
                    if (mediaRecorder.IsRecording()) {
                        mediaRecorder.StopRecording();
                        { auto st = mediaRecorder.GetStatus(); app.ShowToast(st.lastError.empty() ? "Recording saved: " + st.lastSavedPath : "Recorder error: " + st.lastError, st.lastError.empty() ? th.success : th.danger); }
                    } else {
                        int rw = gpuCompositor.GetOutputWidth();
                        int rh = gpuCompositor.GetOutputHeight();
                        if (rw < 320 || rh < 180) { rw = 1920; rh = 1080; }
                        rw &= ~1; rh &= ~1;
                        if (!mediaRecorder.StartRecording(g_pd3dDevice, rw, rh, overlayCfg)) {
                            app.ShowToast("Recorder error: " + mediaRecorder.GetStatus().lastError, th.danger);
                        } else {
                            auto st = mediaRecorder.GetStatus();
                            app.PushLog("[RECORDER] Started " + std::to_string(rw) + "x" + std::to_string(rh) +
                                        " @ " + std::to_string(overlayCfg.recFps) + " FPS [" + st.encoderLabel + "]");
                            app.ShowToast("Recording started (" + std::to_string(overlayCfg.recFps) + " FPS " + st.encoderLabel + ")", th.success);
                        }
                    }
                }
            }
            if (hov) {
                if (b.action == 0) ImGui::SetTooltip(pcPort ? "Return to GTA VI Hub (keeps game running)" : "Return to Workspace (keeps PS5 connected)");
                else if (b.action == 1) ImGui::SetTooltip("Toggle In-Window Black RAGE 9 Dev Log Console [F10]");
                else if (b.action == 2) ImGui::SetTooltip("Toggle Edge-to-Edge Fullscreen [F11]");
                else if (b.action == 3) ImGui::SetTooltip(pcPort ? "Close GTA VI session cleanly" : "Disconnect PS5 Remote Play cleanly");
                else if (b.action == 4) ImGui::SetTooltip("Open Control Center (Minecraft Mouse, Frame Gen, ReShade, Dev Log, Recorder) [U]");
                else if (b.action == 5) ImGui::SetTooltip("Start / Stop 60 FPS Hardware MP4 Recorder with DualSense Mic [F9]");
                else if (b.action == 6) ImGui::SetTooltip(hasAnalog ? "Open Minecraft Mouse Sensitivity & Controls (Live hotkeys: [ and ])"
                                                                    : "1-Click Install signed ViGEmBus (~4s) for TRUE 360-degree Minecraft-smooth mouse look!");
            }
            curX += b.w + 5.0f;
        }
        ImGui::PopFont();
    } else if (app.screen == AppScreen::Dashboard && anyLiveViewport) {
        struct VpBtn { const char* id; const char* lbl; float w; ImVec4 col; int action; };
        const bool isExeLive = exeHost.IsVisible();
        const VpBtn btns[7] = {
            { "##vp_back",   "< WORKSPACE", 96.0f, th.textSecondary, 0 },
            { "##vp_ps5",    "PS5",        48.0f, kPs5Blue,          1 },
            { "##vp_xbox",   "XBOX",       54.0f, Palette::Emerald,  2 },
            { "##vp_viceos", "VICEOS",     64.0f, th.accentSecondary,3 },
            { "##vp_gta5",   "GTA V",      58.0f, th.accentTertiary, 4 },
            { "##vp_full",   "FULLSCREEN", 88.0f, th.warning,  5 },
            { "##vp_stop",   isExeLive ? "STOP .EXE" : "STOP",
                             isExeLive ? 78.0f : 52.0f, th.danger, 6 }
        };
        float totalW = 0.0f;
        for (int i = 0; i < 7; ++i) totalW += btns[i].w + (i > 0 ? 5.0f : 0.0f);
        float startX = (winW - totalW) * 0.5f;
        if (startX < 230.0f) startX = 230.0f;
        g_NavLeftX = startX - 8.0f;
        g_NavRightX = startX + totalW + 8.0f;

        dl->AddRectFilled(ImVec2(startX - 6.0f, 8.0f), ImVec2(startX + totalW + 6.0f, 44.0f),
                          ColAlpha(th.surfaceBase, 0.95f), 10.0f);
        dl->AddRect(ImVec2(startX - 6.0f, 8.0f), ImVec2(startX + totalW + 6.0f, 44.0f),
                    ColAlpha(th.borderStrong, 0.85f), 10.0f);

        float curX = startX;
        ImGui::PushFont(fonts.mono);
        for (int i = 0; i < 7; ++i) {
            const auto& b = btns[i];
            ImVec2 bp(curX, 12.0f);
            ImGui::SetCursorPos(bp);
            bool clicked = ImGui::InvisibleButton(b.id, ImVec2(b.w, 28.0f));
            bool hov = ImGui::IsItemHovered();
            bool isActiveConsole = !isExeLive && (
                (b.action == 1 && app.config.consoleTarget == 0) ||
                (b.action == 2 && app.config.consoleTarget == 1) ||
                (b.action == 3 && app.config.consoleTarget == 2));
            float bgAlpha = hov ? 0.34f : (isActiveConsole ? 0.22f : 0.11f);
            float brdAlpha = hov ? 0.90f : (isActiveConsole ? 0.65f : 0.32f);
            dl->AddRectFilled(bp, ImVec2(bp.x + b.w, bp.y + 28.0f),
                              ColAlpha(ImVec4(b.col.x, b.col.y, b.col.z, bgAlpha), 1.0f), 7.0f);
            dl->AddRect(bp, ImVec2(bp.x + b.w, bp.y + 28.0f),
                        ColAlpha(b.col, brdAlpha), 7.0f, 0, isActiveConsole ? 1.4f : 1.0f);
            ImVec2 ts = ImGui::CalcTextSize(b.lbl);
            dl->AddText(ImVec2(bp.x + (b.w - ts.x) * 0.5f, bp.y + (28.0f - ts.y) * 0.5f),
                        ColAlpha((hov || isActiveConsole || b.action >= 4) ? th.textPrimary : th.textSecondary, 1.0f),
                        b.lbl);

            if (clicked) {
                sfx.Play(SfxId::Click, 0.70f);
                if (b.action == 0) {
                    if (isExeLive) {
                        exeHost.Hide();
                        app.ShowToast("Embedded .exe hidden in background — click RESUME .EXE anytime", th.accentTertiary);
                    } else {
                        viewportHost.Hide();
                        app.ShowToast("Viewport paused in background — click RESUME GAME anytime", th.accentSecondary);
                    }
                } else if (b.action >= 1 && b.action <= 3) {
                    if (exeHost.IsActive()) {
                        exeHost.Stop();
                        std::lock_guard<std::mutex> lk(sharedMu);
                        shared.fitExeState = "idle";
                    }
                    int newCt = b.action - 1;
                    app.config.consoleTarget = newCt;
                    SaveConfig(app.config);
                    app.SyncToShared(shared, sharedMu);
                    std::string u = server.BaseUrl() + GetConsoleRoute(newCt);
                    RECT rc{}; GetClientRect(g_hWnd, &rc);
                    viewportHost.OpenUrl(u, ActiveViewportTopOffset(), rc.right - rc.left, rc.bottom - rc.top);
                    app.PushLog(std::string("[VIEWPORT] Live switched console to ") + GetConsoleTag(newCt));
                } else if (b.action == 4) {
                    if (exeHost.IsActive()) {
                        exeHost.Stop();
                        std::lock_guard<std::mutex> lk(sharedMu);
                        shared.fitExeState = "idle";
                    }
                    app.SyncToShared(shared, sharedMu, "gta5");
                    std::string u = server.BaseUrl() + BuildLocalGta5PlayPath(app.config) + "&vbx_from=" +
                        (app.config.consoleTarget == 2 ? "viceos" : (app.config.consoleTarget == 1 ? "xbox" : "ps5"));
                    RECT rc{}; GetClientRect(g_hWnd, &rc);
                    viewportHost.OpenUrl(u, ActiveViewportTopOffset(), rc.right - rc.left, rc.bottom - rc.top);
                    app.PushLog("[VIEWPORT] Direct GTA V WebGPU launch inside embedded viewport -> " + u);
                } else if (b.action == 5) {
                    SetBorderlessFullscreen(g_hWnd, !g_BorderlessFs);
                } else if (b.action == 6) {
                    if (g_BorderlessFs) SetBorderlessFullscreen(g_hWnd, false);
                    if (isExeLive) {
                        std::string stoppedName = exeHost.ExeName();
                        exeHost.Stop();
                        std::string retRoute;
                        {
                            std::lock_guard<std::mutex> lk(sharedMu);
                            shared.fitExeState = "idle";
                            retRoute = (shared.fitExeReturnConsole == "xbox") ? "/xbox/"
                                     : (shared.fitExeReturnConsole == "viceos" ? "/viceos/" : "/ps5/");
                        }
                        RECT rc{}; GetClientRect(g_hWnd, &rc);
                        viewportHost.OpenUrl(server.BaseUrl() + retRoute, ActiveViewportTopOffset(),
                                             rc.right - rc.left, rc.bottom - rc.top);
                        app.PushLog("[FITANYEXE] Stopped embedded .exe (" + stoppedName + ") & restored console UI");
                        app.ShowToast("Stopped embedded .exe — returned to console UI", th.accentTertiary);
                    } else {
                        viewportHost.StopSession();
                        app.PushLog("[VIEWPORT] Stopped embedded emulator viewport");
                        app.ShowToast("Embedded Emulator Viewport stopped", th.textSecondary);
                    }
                }
            }
            curX += b.w + 5.0f;
        }
        ImGui::PopFont();
    } else {
        // Entire open header bar between sidebar & right controls is smoothly draggable!
        g_NavLeftX = -10.0f;
        g_NavRightX = -10.0f;
    }

    // Right Utility Controls: Window Controls + SFX Toggle + Active Theme Chip + Resume Session Pill
    float rightX = winW - 12.0f;

    auto drawWinBtn = [&](const char* id, int idx, float btnW, ImVec4 hoverCol, auto drawIcon) -> bool {
        rightX -= btnW;
        ImVec2 bp(rightX, 11.0f);
        ImGui::SetCursorPos(bp);
        bool clicked = ImGui::InvisibleButton(id, ImVec2(btnW, 30.0f));
        bool hov = ImGui::IsItemHovered();
        app.hdrBtnHover[idx] = ExpLerp(app.hdrBtnHover[idx], hov ? 1.0f : 0.0f, 16.0f, dt);
        if (app.hdrBtnHover[idx] > 0.01f) {
            dl->AddRectFilled(bp, ImVec2(bp.x + btnW, bp.y + 30.0f),
                              ColAlpha(hoverCol, 0.85f * app.hdrBtnHover[idx]), 7.0f);
        }
        drawIcon(ImVec2(bp.x + btnW * 0.5f, bp.y + 15.0f),
                 ColAlpha(LerpColor(th.textMuted, th.textPrimary, app.hdrBtnHover[idx]), 1.0f));
        rightX -= 4.0f;
        return clicked;
    };

    if (drawWinBtn("##win_close", 0, 32.0f, th.danger,
                   [&](ImVec2 c, ImU32 col) {
                       dl->AddLine(ImVec2(c.x - 4.2f, c.y - 4.2f), ImVec2(c.x + 4.2f, c.y + 4.2f), col, 1.5f);
                       dl->AddLine(ImVec2(c.x + 4.2f, c.y - 4.2f), ImVec2(c.x - 4.2f, c.y + 4.2f), col, 1.5f);
                   })) {
        PostMessageW(g_hWnd, WM_CLOSE, 0, 0);
    }

    if (drawWinBtn("##win_max", 1, 32.0f, th.surfaceRaised,
                   [&](ImVec2 c, ImU32 col) {
                       dl->AddRect(ImVec2(c.x - 4.2f, c.y - 4.2f), ImVec2(c.x + 4.2f, c.y + 4.2f), col, 1.5f, 0, 1.4f);
                   })) {
        sfx.Play(SfxId::Click, 0.55f);
        ShowWindow(g_hWnd, IsZoomed(g_hWnd) ? SW_RESTORE : SW_MAXIMIZE);
    }

    if (drawWinBtn("##win_min", 2, 32.0f, th.surfaceRaised,
                   [&](ImVec2 c, ImU32 col) {
                       dl->AddLine(ImVec2(c.x - 4.5f, c.y + 2.0f), ImVec2(c.x + 4.5f, c.y + 2.0f), col, 1.5f);
                   })) {
        sfx.Play(SfxId::Click, 0.55f);
        ShowWindow(g_hWnd, SW_MINIMIZE);
    }

    // SFX Toggle Chip
    rightX -= 6.0f;
    const char* sfxLbl = sfx.IsMuted() ? "SFX OFF" : "SFX ON";
    ImVec2 sfxTs = fonts.mono->CalcTextSizeA(11.5f, 999.0f, 0.0f, sfxLbl);
    float sfxW = sfxTs.x + 18.0f;
    rightX -= sfxW;
    ImGui::SetCursorPos(ImVec2(rightX, 12.0f));
    if (ImGui::InvisibleButton("##sfx_toggle", ImVec2(sfxW, 28.0f))) {
        sfx.ToggleMute();
        if (!sfx.IsMuted()) sfx.Play(SfxId::Click, 0.7f);
    }
    bool sfxHov = ImGui::IsItemHovered();
    app.hdrBtnHover[3] = ExpLerp(app.hdrBtnHover[3], sfxHov ? 1.0f : 0.0f, 14.0f, dt);
    dl->AddRectFilled(ImVec2(rightX, 12.0f), ImVec2(rightX + sfxW, 40.0f),
                      ColAlpha(sfxHov ? th.surfaceRaised : th.surfaceBase, 0.92f), 7.0f);
    dl->AddRect(ImVec2(rightX, 12.0f), ImVec2(rightX + sfxW, 40.0f),
                ColAlpha(sfx.IsMuted() ? th.borderHairline : th.accentSecondary, sfx.IsMuted() ? 1.0f : (0.40f + 0.35f * app.hdrBtnHover[3])), 7.0f);
    dl->AddText(fonts.mono, 11.5f, ImVec2(rightX + 9.0f, 12.0f + (28.0f - sfxTs.y) * 0.5f),
                ColAlpha(sfx.IsMuted() ? th.textMuted : th.textPrimary, 1.0f), sfxLbl);

    // Active Theme Pill (Dashboard & Login — click to cycle theme or open Theme Studio!)
    if (!anyLiveViewport) {
        rightX -= 8.0f;
        ImVec2 thTs = fonts.mono->CalcTextSizeA(11.5f, 999.0f, 0.0f, th.name);
        float thW = thTs.x + 30.0f;
        rightX -= thW;
        ImVec2 tp(rightX, 12.0f);
        ImGui::SetCursorPos(tp);
        bool thClick = ImGui::InvisibleButton("##hdr_theme_pill", ImVec2(thW, 28.0f));
        bool thHov = ImGui::IsItemHovered();
        dl->AddRectFilled(tp, ImVec2(tp.x + thW, tp.y + 28.0f),
                          ColAlpha(thHov ? th.surfaceRaised : th.surfaceBase, 0.94f), 7.0f);
        dl->AddRect(tp, ImVec2(tp.x + thW, tp.y + 28.0f),
                    ColAlpha(thHov ? th.accentPrimary : th.borderHairline, 1.0f), 7.0f);
        dl->AddCircleFilled(ImVec2(tp.x + 12.0f, tp.y + 14.0f), 4.0f, ColAlpha(th.accentPrimary, 1.0f), 10);
        dl->AddText(fonts.mono, 11.5f, ImVec2(tp.x + 22.0f, tp.y + (28.0f - thTs.y) * 0.5f),
                    ColAlpha(th.textPrimary, 1.0f), th.name);
        if (thHov) ImGui::SetTooltip("Active Theme: %s — Click to cycle to next SaaS theme", th.name);
        if (thClick) {
            int nextIdx = (GetActiveSaasThemeIndex() + 1) % kSaasThemeCount;
            SetActiveSaasTheme(nextIdx);
            overlayCfg.uiTheme = nextIdx;
            overlayCfg.Save();
            sfx.Play(SfxId::TabSwitch, 0.72f);
            app.ShowToast(std::string("Switched theme to ") + GetActiveTheme().name, GetActiveTheme().accentPrimary);
        }
    }

    // 1-Click RESUME Pill when a live PS5 stream / .exe / Console session is alive in background
    if (app.screen == AppScreen::Dashboard && !anyLiveViewport) {
        const bool canResumeExe = exeHost.IsEmbedded() && !exeHost.IsVisible();
        const bool canResumePs5 = canResumeExe && realGta6.IsSessionActive();
        const bool canResumeVp  = !canResumeExe && !viewportHost.IsVisible() && !exeHost.IsVisible() && viewportHost.HasActiveSession();
        if (canResumeExe || canResumeVp) {
            rightX -= 8.0f;
            const char* resLbl = canResumePs5 ? "RESUME PS5" : (canResumeExe ? "RESUME .EXE" : "RESUME GAME");
            ImVec2 rTs = fonts.mono->CalcTextSizeA(11.5f, 999.0f, 0.0f, resLbl);
            float rW = rTs.x + 22.0f;
            rightX -= rW;
            ImVec2 rp(rightX, 12.0f);
            ImGui::SetCursorPos(rp);
            bool clickedRes = ImGui::InvisibleButton("##resume_vp_btn", ImVec2(rW, 28.0f));
            bool rHov = ImGui::IsItemHovered();
            float pulse = 0.65f + 0.35f * std::sin(time * 4.0f);
            ImVec4 rCol = canResumePs5 ? th.accentPrimary : (canResumeExe ? th.accentTertiary : th.success);
            dl->AddRectFilled(rp, ImVec2(rp.x + rW, rp.y + 28.0f),
                              ColAlpha(ImVec4(rCol.x, rCol.y, rCol.z, rHov ? 0.38f : (0.18f + 0.08f * pulse)), 1.0f), 7.0f);
            dl->AddRect(rp, ImVec2(rp.x + rW, rp.y + 28.0f),
                        ColAlpha(rCol, rHov ? 1.0f : (0.65f + 0.25f * pulse)), 7.0f, 0, 1.3f);
            dl->AddText(fonts.mono, 11.5f, ImVec2(rp.x + 11.0f, rp.y + (28.0f - rTs.y) * 0.5f),
                        ColAlpha(th.textPrimary, 1.0f), resLbl);
            if (clickedRes) {
                sfx.Play(SfxId::Launch, 0.75f);
                RECT rc{}; GetClientRect(g_hWnd, &rc);
                if (canResumeExe) {
                    viewportHost.Hide();
                    exeHost.Show(ActiveViewportTopOffset(), rc.right - rc.left, rc.bottom - rc.top);
                } else {
                    viewportHost.Show(ActiveViewportTopOffset(), rc.right - rc.left, rc.bottom - rc.top);
                }
            }
            if (rHov) ImGui::SetTooltip(canResumePs5 ? "Return to your live PS5 screen inside Aetherix"
                                                     : (canResumeExe ? "Return to your embedded .exe inside Aetherix"
                                                                     : "Return to your live embedded Console / GTA V session"));
        }
    }

    g_RightControlsMinX = rightX - 10.0f;
}

// ==================== SCREEN 1: SAAS SPLIT-SCREEN OPERATOR SIGN-IN ====================
static void RenderLoginScreen(AppState& app, const FontSet& fonts, SoundEngine& sfx,
                              ParticleSystem& particles, SharedEmulatorState& shared, std::mutex& sharedMu,
                              RealGta6OverlayConfig& overlayCfg,
                              float winW, float winH, float dt, float time) {
    const SaasTheme& th = GetActiveTheme();
    app.loginFade = ExpLerp(app.loginFade, 1.0f, 6.5f, dt);
    if (app.loginShakeT > 0.0f) app.loginShakeT = std::max(0.0f, app.loginShakeT - dt * 2.8f);
    float shakeX = (app.loginShakeT > 0.0f) ? std::sin(app.loginShakeT * 38.0f) * app.loginShakeT * 11.0f : 0.0f;

    float alpha = app.loginFade;
    float slideY = (1.0f - EaseOutCubic(app.loginFade)) * 20.0f;

    const float cardW = std::min(860.0f, winW - 56.0f);
    const float cardH = 492.0f;
    ImVec2 cMin((winW - cardW) * 0.5f + shakeX, kHeaderHeight + (winH - kHeaderHeight - cardH) * 0.5f + slideY);
    ImVec2 cMax(cMin.x + cardW, cMin.y + cardH);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    DrawGlassCard(dl, cMin, cMax, 18.0f, th.accentPrimary, 0.34f + 0.10f * std::sin(time * 1.4f), alpha, false);

    // Sleek top gradient hairline
    dl->AddRectFilledMultiColor(
        ImVec2(cMin.x + 20.0f, cMin.y + 1.0f), ImVec2(cMax.x - 20.0f, cMin.y + 3.5f),
        ColAlpha(th.accentPrimary, alpha), ColAlpha(th.accentSecondary, alpha),
        ColAlpha(th.accentTertiary, alpha), ColAlpha(th.accentPrimary, alpha));

    // ---- LEFT SHOWCASE PANEL (43%) ----
    const float leftW = cardW * 0.43f;
    ImVec2 lMax(cMin.x + leftW, cMax.y);
    dl->AddRectFilled(ImVec2(cMin.x + 1.0f, cMin.y + 3.0f), ImVec2(lMax.x, lMax.y - 1.0f),
                      ColAlpha(th.sidebarBg, 0.84f * alpha), 17.0f, ImDrawFlags_RoundCornersLeft);
    dl->AddLine(ImVec2(lMax.x, cMin.y + 12.0f), ImVec2(lMax.x, cMax.y - 12.0f),
                ColAlpha(th.borderHairline, alpha), 1.0f);

    float lx = cMin.x + 30.0f;
    float ly = cMin.y + 32.0f;

    DrawAetherixLogo(dl, ImVec2(lx + 22.0f, ly + 22.0f), 20.0f, time, alpha);
    ImGui::PushFont(fonts.title);
    dl->AddText(ImVec2(lx + 54.0f, ly + 3.0f), ColAlpha(th.textPrimary, alpha), "Aetherix");
    ImGui::PopFont();
    ImGui::PushFont(fonts.mono);
    dl->AddText(nullptr, 11.5f, ImVec2(lx + 54.0f, ly + 33.0f), ColAlpha(th.accentSecondary, 0.94f * alpha),
                "SAAS WORKSPACE  //  v5.0");
    ImGui::PopFont();
    ly += 72.0f;

    DrawStatusPill(dl, ImVec2(lx, ly), "ENGINE ONLINE · D3D11 SM5.0", th.success, alpha, true);
    ly += 42.0f;

    ImGui::PushFont(fonts.subtitle);
    dl->AddText(ImVec2(lx, ly), ColAlpha(th.textPrimary, alpha), "Next-Gen Console &\nPS5 Streaming Suite");
    ImGui::PopFont();
    ly += 56.0f;

    static const char* kFeats[4][2] = {
        { "500 Hz Smooth Mouse", "Minecraft-smooth analog look + [ / ] live sens" },
        { "30->60 FPS Frame Gen", "Custom HLSL optical-flow + ReShade FX shaders" },
        { "Direct PS5 Remote Play", "In-window stream + DPAPI vault + 60 FPS MP4" },
        { "5 Pro SaaS Themes", "Instant live theme engine persisted across boots" }
    };
    for (int f = 0; f < 4; ++f) {
        ImVec4 fc = (f % 2 == 0) ? th.accentPrimary : th.accentSecondary;
        dl->AddCircleFilled(ImVec2(lx + 5.0f, ly + 8.0f), 3.2f, ColAlpha(fc, alpha), 10);
        ImGui::PushFont(fonts.bold);
        dl->AddText(nullptr, 13.5f, ImVec2(lx + 16.0f, ly), ColAlpha(th.textPrimary, alpha), kFeats[f][0]);
        ImGui::PopFont();
        dl->AddText(nullptr, 12.0f, ImVec2(lx + 16.0f, ly + 17.0f), ColAlpha(th.textMuted, alpha),
                    kFeats[f][1], nullptr, leftW - 60.0f);
        ly += 46.0f;
    }

    // Bottom of left panel: 5 instant SaaS theme swatch dots right on the login portal!
    float themeRowY = cMax.y - 44.0f;
    dl->AddLine(ImVec2(lx, themeRowY - 12.0f), ImVec2(lMax.x - 28.0f, themeRowY - 12.0f),
                ColAlpha(th.borderHairline, alpha), 1.0f);
    dl->AddText(fonts.mono, 11.0f, ImVec2(lx, themeRowY + 4.0f), ColAlpha(th.textMuted, alpha), "THEME");
    const int curThemeIdx = GetActiveSaasThemeIndex();
    for (int ti = 0; ti < kSaasThemeCount; ++ti) {
        const SaasTheme& tt = GetSaasThemeByIndex(ti);
        ImVec2 dc(lx + 64.0f + ti * 28.0f, themeRowY + 10.0f);
        ImGui::SetCursorPos(ImVec2(dc.x - 10.0f, dc.y - 10.0f));
        char lid[24];
        std::snprintf(lid, sizeof(lid), "##login_th_%d", ti);
        bool clicked = ImGui::InvisibleButton(lid, ImVec2(20.0f, 20.0f));
        bool hov = ImGui::IsItemHovered();
        if (ti == curThemeIdx || hov) {
            dl->AddCircle(dc, 8.8f, ColAlpha(ti == curThemeIdx ? tt.textPrimary : tt.accentPrimary, alpha), 16, 1.5f);
        }
        dl->AddCircleFilled(dc, 6.2f, ColAlpha(tt.accentPrimary, alpha), 14);
        dl->AddCircleFilled(ImVec2(dc.x + 2.0f, dc.y + 1.5f), 2.5f, ColAlpha(tt.accentSecondary, alpha), 10);
        if (hov) ImGui::SetTooltip("%s — %s", tt.name, tt.tagline);
        if (clicked && ti != curThemeIdx) {
            SetActiveSaasTheme(ti);
            overlayCfg.uiTheme = ti;
            overlayCfg.Save();
            sfx.Play(SfxId::TabSwitch, 0.72f);
        }
    }

    // ---- RIGHT AUTHENTICATION FORM PANEL (57%) ----
    const float rightX0 = lMax.x;
    const float rightW  = cardW - leftW;

    if (app.authenticating) {
        app.authTimer += dt;
        ImVec2 spinC(rightX0 + rightW * 0.5f, cMin.y + 210.0f);
        DrawSpinnerRing(dl, spinC, 34.0f, 3.8f, time, app.isFoxxyDev ? kDevGold : th.accentPrimary, th.accentSecondary, alpha);

        const char* stage = (app.authTimer < 0.28f) ? "Verifying Workspace Session..."
                          : (app.authTimer < 0.60f) ? (app.isFoxxyDev ? "Unlocking Foxxy Developer Suite..." : "Initializing SaaS Command Center...")
                                                    : "Access Granted — Launching Workspace...";
        ImGui::PushFont(fonts.bold);
        ImVec2 stSz = ImGui::CalcTextSize(stage);
        dl->AddText(ImVec2(rightX0 + (rightW - stSz.x) * 0.5f, cMin.y + 270.0f), ColAlpha(th.textPrimary, alpha), stage);
        ImGui::PopFont();

        ImGui::PushFont(fonts.mono);
        std::string opLine = "OPERATOR: " + app.signedInUser + (app.isFoxxyDev ? "  [DEV ACCESS]" : "");
        ImVec2 opSz = ImGui::CalcTextSize(opLine.c_str());
        dl->AddText(ImVec2(rightX0 + (rightW - opSz.x) * 0.5f, cMin.y + 300.0f),
                    ColAlpha(app.isFoxxyDev ? kDevGold : th.success, 0.94f * alpha), opLine.c_str());
        ImGui::PopFont();

        if (app.authTimer >= 0.85f) {
            app.authenticating = false;
            app.screen = AppScreen::Dashboard;
            app.activeTab = 0; // Land on the new Overview Command Dashboard!
            app.dashFade = 0.0f;
            app.tabSlideAlpha = 0.0f;
            app.SyncToShared(shared, sharedMu, "gta5");
            sfx.Play(SfxId::LoginSuccess, 0.90f);
            particles.EmitBurst(spinC, 26, app.isFoxxyDev ? kDevGold : th.accentPrimary, th.accentSecondary);
            app.PushLog("[AUTH] Operator '" + app.signedInUser + "' signed in");
            if (app.isFoxxyDev) {
                app.PushLog("[DEV] Foxxy Developer Mode unlocked — Developer Suite enabled in sidebar");
                app.ShowToast("Welcome Foxxy! Developer Suite unlocked in the left sidebar.", kDevGold);
            }
        }
        return;
    }

    const float padX = 42.0f;
    const float fieldX = rightX0 + padX;
    const float fieldW = rightW - padX * 2.0f;
    float y = cMin.y + 48.0f;

    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);

    ImGui::PushFont(fonts.title);
    dl->AddText(ImVec2(fieldX, y), ColAlpha(th.textPrimary, alpha), "Sign in to Workspace");
    ImGui::PopFont();
    y += 34.0f;
    dl->AddText(nullptr, 13.5f, ImVec2(fieldX, y), ColAlpha(th.textSecondary, alpha),
                "Enter your Gamertag or PSN ID to launch Aetherix.");
    y += 42.0f;

    ImGui::PushFont(fonts.bold);
    dl->AddText(nullptr, 13.5f, ImVec2(fieldX, y), ColAlpha(th.textSecondary, alpha), "Gamertag / PSN ID");
    ImGui::PopFont();
    y += 22.0f;

    ImGui::SetCursorPos(ImVec2(fieldX, y));
    ImGui::SetNextItemWidth(fieldW);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    bool enter1 = ImGui::InputTextWithHint("##gamertag", "e.g. ViceOperator",
                                           app.gamertagBuf, sizeof(app.gamertagBuf),
                                           ImGuiInputTextFlags_EnterReturnsTrue);
    y += 54.0f;

    ImGui::PushFont(fonts.bold);
    dl->AddText(nullptr, 13.5f, ImVec2(fieldX, y), ColAlpha(th.textSecondary, alpha), "Passkey");
    ImGui::PopFont();
    y += 22.0f;

    ImGui::SetCursorPos(ImVec2(fieldX, y));
    ImGui::SetNextItemWidth(fieldW - 68.0f);
    ImGuiInputTextFlags passFlags = ImGuiInputTextFlags_EnterReturnsTrue;
    if (!app.showPasskey) passFlags |= ImGuiInputTextFlags_Password;
    bool enter2 = ImGui::InputTextWithHint("##passkey", "Enter your passkey",
                                           app.passkeyBuf, sizeof(app.passkeyBuf), passFlags);

    int totalChars = static_cast<int>(std::strlen(app.gamertagBuf) + std::strlen(app.passkeyBuf));
    if (totalChars != app.lastInputChars) {
        float pitch = 0.94f + 0.12f * static_cast<float>((totalChars * 7) % 10) / 10.0f;
        sfx.Play(SfxId::KeyType, 0.55f, pitch);
        app.lastInputChars = totalChars;
    }

    ImGui::SetCursorPos(ImVec2(fieldX + fieldW - 60.0f, y));
    if (ImGui::Button(app.showPasskey ? "Hide" : "Show", ImVec2(60.0f, 38.0f))) {
        app.showPasskey = !app.showPasskey;
        sfx.Play(SfxId::Click, 0.55f);
    }
    ImGui::PopStyleVar();
    y += 52.0f;

    ImGui::SetCursorPos(ImVec2(fieldX, y));
    if (ImGui::Checkbox("Remember operator profile on this PC", &app.config.rememberSession)) {
        sfx.Play(SfxId::Click, 0.50f);
    }
    y += 40.0f;

    if (!app.authError.empty()) {
        dl->AddText(ImVec2(fieldX, y - 6.0f), ColAlpha(th.danger, alpha), app.authError.c_str());
    }

    ImGui::SetCursorPos(ImVec2(fieldX, cMax.y - 84.0f));
    ImVec2 btnCenter{};
    ImGui::PushFont(fonts.bold);
    ImVec4 btnDark(th.accentPrimary.x * 0.58f, th.accentPrimary.y * 0.58f, th.accentPrimary.z * 0.65f, 1.0f);
    bool submit = DrawNeonButton("##btn_signin", "Continue to Aetherix", ImVec2(fieldW, 44.0f),
                                 btnDark, th.accentPrimary, app.btnLoginHover, dt, sfx, false, alpha, &btnCenter);
    ImGui::PopFont();

    if (submit || enter1 || enter2 || ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false)) {
        std::string gt(app.gamertagBuf);
        std::string pk(app.passkeyBuf);
        while (!gt.empty() && (gt.front() == ' ' || gt.front() == '\t')) gt.erase(gt.begin());
        while (!gt.empty() && (gt.back() == ' ' || gt.back() == '\t')) gt.pop_back();

        bool isDevLogin = IsFoxxyUsername(gt);
        if (gt.empty() || (!isDevLogin && pk.empty())) {
            app.authError = "Enter your Gamertag and Passkey to continue.";
            app.loginShakeT = 1.0f;
            sfx.Play(SfxId::Locked, 0.85f);
        } else {
            app.authError.clear();
            app.signedInUser = gt;
            app.isFoxxyDev = isDevLogin;
            std::snprintf(app.devPathBuf, sizeof(app.devPathBuf), "%s", app.config.devGta6ExePath.c_str());
            app.config.savedGamertag = app.config.rememberSession ? gt : "";
            SaveConfig(app.config);
            app.authenticating = true;
            app.authTimer = 0.0f;
            if (enter1 || enter2) sfx.Play(SfxId::Click, 0.80f);
            particles.EmitBurst(btnCenter, 16, app.isFoxxyDev ? kDevGold : th.accentPrimary, th.accentSecondary);
        }
    }

    ImGui::PopStyleVar();
}

// ==================== TAB 0: SAAS OVERVIEW COMMAND DASHBOARD ====================
static void RenderOverviewTab(AppState& app, const FontSet& fonts, SoundEngine& sfx,
                              ParticleSystem& particles,
                              EmbeddedViewportHost& viewportHost, EmbeddedExeHost& exeHost,
                              RealGta6Controller& realGta6, RealGta6OverlayConfig& overlayCfg,
                              KbmControllerEngine& kbmEngine,
                              float areaX, float areaY, float areaW, float areaH,
                              float dt, float time, float alpha) {
    const SaasTheme& th = GetActiveTheme();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float padX = 28.0f;
    const float x = areaX + padX;
    const float w = std::max(560.0f, areaW - padX * 2.0f);
    const float topY = areaY + 18.0f + (1.0f - alpha) * 10.0f;
    const bool pcPort = overlayCfg.pcPortShowcaseMode;
    const bool isPs5BgLive = exeHost.IsEmbedded() && realGta6.IsSessionActive();

    // Greeting Header
    std::string greet = "Welcome back, " + (app.signedInUser.empty() ? std::string("Operator") : app.signedInUser);
    ImGui::PushFont(fonts.title);
    dl->AddText(ImVec2(x, topY), ColAlpha(th.textPrimary, alpha), greet.c_str());
    ImGui::PopFont();
    dl->AddText(nullptr, 13.5f, ImVec2(x, topY + 33.0f), ColAlpha(th.textSecondary, alpha),
                "Launch Real GTA 6, switch console hypervisors, tune 500 Hz mouse input, or customize your SaaS theme.");

    DrawStatusPill(dl, ImVec2(x + w - 188.0f, topY + 6.0f), "VICEBOX X v5.0 SAAS", th.accentPrimary, alpha, true);

    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);

    // ---- 1. HERO LAUNCH BANNER ----
    const float heroY = topY + 62.0f;
    const float heroH = 122.0f;
    ImVec2 h0(x, heroY), h1(x + w, heroY + heroH);
    DrawGlassCard(dl, h0, h1, 14.0f, th.accentPrimary, 0.28f + 0.08f * std::sin(time * 1.6f), alpha, false);
    dl->AddRectFilledMultiColor(
        ImVec2(h0.x + 1.0f, h0.y + 1.0f), ImVec2(h1.x - 1.0f, h1.y - 1.0f),
        ColAlpha(ImVec4(th.accentPrimary.x, th.accentPrimary.y, th.accentPrimary.z, 0.14f), alpha),
        ColAlpha(ImVec4(th.accentSecondary.x, th.accentSecondary.y, th.accentSecondary.z, 0.08f), alpha),
        ColAlpha(ImVec4(th.accentSecondary.x, th.accentSecondary.y, th.accentSecondary.z, 0.02f), alpha),
        ColAlpha(ImVec4(th.accentPrimary.x, th.accentPrimary.y, th.accentPrimary.z, 0.04f), alpha));

    float hx = h0.x + 22.0f;
    float hy = h0.y + 16.0f;
    DrawSaasTag(dl, ImVec2(hx, hy), isPs5BgLive ? "SESSION LIVE" : "FEATURED WORKSPACE",
                isPs5BgLive ? th.success : th.accentSecondary, alpha, fonts.mono);

    ImGui::PushFont(fonts.subtitle);
    dl->AddText(ImVec2(hx, hy + 26.0f), ColAlpha(th.textPrimary, alpha),
                pcPort ? "Grand Theft Auto VI — RAGE 9 DX12 Command Hub"
                       : "Real GTA 6 — Direct PS5 Remote Play + 500 Hz Mouse & Frame Gen");
    ImGui::PopFont();

    dl->AddText(nullptr, 13.0f, ImVec2(hx, hy + 53.0f), ColAlpha(th.textSecondary, alpha),
                "D3D11 HLSL 30->60 FPS Frame Gen  ·  ReShade FX  ·  60 FPS MP4 Recorder  ·  Jet-Black RAGE 9 Dev Console [F10]");

    // Hero CTA buttons on right
    ImVec2 ctaCenter{};
    ImGui::SetCursorPos(ImVec2(h1.x - 366.0f, h0.y + 40.0f));
    ImGui::PushFont(fonts.bold);
    ImVec4 pDark(th.accentPrimary.x * 0.56f, th.accentPrimary.y * 0.56f, th.accentPrimary.z * 0.64f, 1.0f);
    bool goRg6 = DrawNeonButton("##ov_go_rg6",
                                isPs5BgLive ? "Resume Live Stream" : (pcPort ? "Open GTA VI Hub" : "Open Real GTA 6"),
                                ImVec2(190.0f, 40.0f), pDark, th.accentPrimary,
                                app.btnOvRealGta6Hover, dt, sfx, false, alpha, &ctaCenter);
    ImGui::PopFont();
    if (goRg6) {
        if (isPs5BgLive) {
            RECT rc{}; GetClientRect(g_hWnd, &rc);
            viewportHost.Hide();
            exeHost.Show(ActiveViewportTopOffset(), rc.right - rc.left, rc.bottom - rc.top);
        } else {
            app.activeTab = 1;
            app.tabSlideAlpha = 0.0f;
        }
        particles.EmitBurst(ctaCenter, 14, th.accentPrimary, th.accentSecondary);
    }

    ImGui::SetCursorPos(ImVec2(h1.x - 166.0f, h0.y + 40.0f));
    if (ImGui::Button("What's New v5.0", ImVec2(146.0f, 40.0f))) {
        app.activeTab = 3;
        app.tabSlideAlpha = 0.0f;
        sfx.Play(SfxId::TabSwitch, 0.75f);
    }

    // ---- 2. FOUR LIVE SAAS KPI TELEMETRY CARDS ----
    const float kpiY = heroY + heroH + 14.0f;
    const float kpiH = 98.0f;
    const float kpiGap = 12.0f;
    const float kpiW = (w - kpiGap * 3.0f) * 0.25f;

    char kVal1[48], kSub1[64];
    std::snprintf(kVal1, sizeof(kVal1), "%.0f%%", app.liveHw.gpuPct);
    std::string gpuS = app.liveHw.gpuName.empty() ? app.hw.gpuName : app.liveHw.gpuName;
    if (gpuS.size() > 22) gpuS = gpuS.substr(0, 20) + "..";
    std::snprintf(kSub1, sizeof(kSub1), "%s", gpuS.c_str());
    DrawSaasKpiCard(dl, ImVec2(x, kpiY), ImVec2(x + kpiW, kpiY + kpiH),
                    "GPU / COMPOSITOR", kVal1, kSub1, th.accentPrimary,
                    static_cast<float>(app.liveHw.gpuPct) / 100.0f, alpha, fonts.title, fonts.mono);

    char kVal2[48], kSub2[64];
    double ramTot = app.liveHw.ramTotalGb > 0.1 ? app.liveHw.ramTotalGb : app.hw.totalRamGb;
    std::snprintf(kVal2, sizeof(kVal2), "%.0f%% CPU", app.liveHw.cpuPct);
    std::snprintf(kSub2, sizeof(kSub2), "RAM %.1f / %.1f GB", app.liveHw.ramUsedGb, ramTot);
    DrawSaasKpiCard(dl, ImVec2(x + (kpiW + kpiGap), kpiY), ImVec2(x + (kpiW + kpiGap) + kpiW, kpiY + kpiH),
                    "SYSTEM LOAD", kVal2, kSub2, th.accentSecondary,
                    static_cast<float>(app.liveHw.cpuPct) / 100.0f, alpha, fonts.title, fonts.mono);

    char kVal3[48], kSub3[64];
    const bool hasVigem = kbmEngine.IsViGEmInstalled();
    std::snprintf(kVal3, sizeof(kVal3), "%.0f%% Sens", overlayCfg.mouseMasterSens * 100.0f);
    std::snprintf(kSub3, sizeof(kSub3), "%s", hasVigem ? "500Hz Analog DS4 Active" : "Click [U] for 360 Mouse");
    DrawSaasKpiCard(dl, ImVec2(x + 2.0f * (kpiW + kpiGap), kpiY), ImVec2(x + 2.0f * (kpiW + kpiGap) + kpiW, kpiY + kpiH),
                    "MOUSE TRANSLATOR", kVal3, kSub3, hasVigem ? th.success : th.warning,
                    std::clamp(overlayCfg.mouseMasterSens / 3.0f, 0.10f, 1.0f), alpha, fonts.title, fonts.mono);

    char kVal4[48], kSub4[64];
    std::snprintf(kVal4, sizeof(kVal4), "%s", isPs5BgLive ? "Streaming" : (app.realGta6ReadyCache ? "Paired" : "Standby"));
    std::snprintf(kSub4, sizeof(kSub4), "%s", isPs5BgLive ? "In-window PS5 active" : (app.realGta6ReadyCache ? "DPAPI vault verified" : "Open Real GTA 6 to pair"));
    DrawSaasKpiCard(dl, ImVec2(x + 3.0f * (kpiW + kpiGap), kpiY), ImVec2(x + w, kpiY + kpiH),
                    "PS5 REMOTE PLAY", kVal4, kSub4,
                    isPs5BgLive ? th.success : (app.realGta6ReadyCache ? th.accentSecondary : th.warning),
                    isPs5BgLive ? 1.0f : (app.realGta6ReadyCache ? 0.72f : 0.22f), alpha, fonts.title, fonts.mono);

    // ---- 3. BOTTOM TWO-COLUMN SAAS WORKSPACE PANELS ----
    const float botY = kpiY + kpiH + 14.0f;
    const float botH = std::max(210.0f, (areaY + areaH) - botY - 16.0f);
    const float colGap = 14.0f;
    const float leftColW = w * 0.56f;
    const float rightColW = w - leftColW - colGap;

    // Left Card: Quick Launch Destinations
    {
        ImVec2 c0(x, botY), c1(x + leftColW, botY + botH);
        DrawGlassCard(dl, c0, c1, 13.0f, th.accentSecondary, 0.10f, alpha, false);
        ImGui::PushFont(fonts.bold);
        dl->AddText(ImVec2(c0.x + 18.0f, c0.y + 14.0f), ColAlpha(th.textPrimary, alpha), "Quick Navigation");
        ImGui::PopFont();
        dl->AddLine(ImVec2(c0.x + 18.0f, c0.y + 39.0f), ImVec2(c1.x - 18.0f, c0.y + 39.0f),
                    ColAlpha(th.borderHairline, alpha), 1.0f);

        struct QRow { const char* id; const char* title; const char* sub; const char* tag; ImVec4 col; int targetTab; };
        const QRow rows[4] = {
            { "##q_rg6", pcPort ? "GTA VI PC Port" : "Real GTA 6 (PS5 Remote Play)",
              "Stream your PS5 in-window with Frame Gen, ReShade & 500Hz Mouse",
              isPs5BgLive ? "LIVE" : "PS5", th.accentPrimary, 1 },
            { "##q_emu", "Console Emulators (PS5 / Xbox / ViceOS)",
              "Launch GTA V or ViceOS Neo inside the embedded WebGPU viewport",
              GetConsoleTag(app.config.consoleTarget), th.accentSecondary, 2 },
            { "##q_upd", "Product Updates & Changelog",
              "Explore everything new in Aetherix v6.0 & prior engine builds",
              "v6.0", th.success, 3 },
            { "##q_cfg", app.isFoxxyDev ? "Foxxy Developer Suite" : "Settings & Theme Studio",
              app.isFoxxyDev ? "fitanyexe .EXE embedder, Dev Overlay & Fake FPS Limiter"
                             : "Switch SaaS themes, RAGE engine presets & PC enhancements",
              app.isFoxxyDev ? "DEV" : "5 THEMES", app.isFoxxyDev ? kDevGold : th.accentTertiary,
              app.isFoxxyDev ? 6 : 4 }
        };

        float ry = c0.y + 48.0f;
        float rowH = std::min(42.0f, (botH - 60.0f) / 4.0f - 4.0f);
        for (int i = 0; i < 4; ++i) {
            ImVec2 r0(c0.x + 14.0f, ry), r1(c1.x - 14.0f, ry + rowH);
            ImGui::SetCursorPos(r0);
            bool clicked = ImGui::InvisibleButton(rows[i].id, ImVec2(r1.x - r0.x, rowH));
            bool hov = ImGui::IsItemHovered();
            dl->AddRectFilled(r0, r1, ColAlpha(hov ? th.surfaceRaised : th.surfaceSubtle, alpha), 8.0f);
            dl->AddRect(r0, r1, ColAlpha(hov ? rows[i].col : th.borderHairline, (hov ? 0.65f : 1.0f) * alpha), 8.0f);

            dl->AddCircleFilled(ImVec2(r0.x + 14.0f, r0.y + rowH * 0.5f), 3.5f, ColAlpha(rows[i].col, alpha), 10);
            ImGui::PushFont(fonts.bold);
            dl->AddText(nullptr, 13.5f, ImVec2(r0.x + 26.0f, r0.y + 5.0f), ColAlpha(th.textPrimary, alpha), rows[i].title);
            ImGui::PopFont();
            if (rowH >= 36.0f) {
                dl->AddText(nullptr, 11.8f, ImVec2(r0.x + 26.0f, r0.y + 21.0f), ColAlpha(th.textMuted, alpha),
                            rows[i].sub, nullptr, (r1.x - r0.x) - 108.0f);
            }
            float tw = DrawSaasTag(dl, ImVec2(r1.x - 78.0f, r0.y + (rowH - 20.0f) * 0.5f),
                                   rows[i].tag, rows[i].col, alpha, fonts.mono);
            (void)tw;

            if (clicked) {
                app.activeTab = rows[i].targetTab;
                app.tabSlideAlpha = 0.0f;
                sfx.Play(SfxId::TabSwitch, 0.78f);
            }
            ry += rowH + 6.0f;
        }
    }

    // Right Card: Live Theme Studio Quick-Switcher
    {
        ImVec2 c0(x + leftColW + colGap, botY), c1(x + w, botY + botH);
        DrawGlassCard(dl, c0, c1, 13.0f, th.accentPrimary, 0.14f, alpha, false);
        ImGui::PushFont(fonts.bold);
        dl->AddText(ImVec2(c0.x + 18.0f, c0.y + 14.0f), ColAlpha(th.textPrimary, alpha), "SaaS Theme Studio");
        ImGui::PopFont();
        DrawSaasTag(dl, ImVec2(c1.x - 108.0f, c0.y + 13.0f), "LIVE SWITCH", th.accentPrimary, alpha, fonts.mono);
        dl->AddLine(ImVec2(c0.x + 18.0f, c0.y + 39.0f), ImVec2(c1.x - 18.0f, c0.y + 39.0f),
                    ColAlpha(th.borderHairline, alpha), 1.0f);

        const int curIdx = GetActiveSaasThemeIndex();
        float ty = c0.y + 47.0f;
        float rowH = std::min(34.0f, (botH - 60.0f) / static_cast<float>(kSaasThemeCount) - 4.0f);
        for (int ti = 0; ti < kSaasThemeCount; ++ti) {
            const SaasTheme& tt = GetSaasThemeByIndex(ti);
            const bool sel = (ti == curIdx);
            ImVec2 r0(c0.x + 14.0f, ty), r1(c1.x - 14.0f, ty + rowH);
            ImGui::SetCursorPos(r0);
            char oid[24];
            std::snprintf(oid, sizeof(oid), "##ov_th_%d", ti);
            bool clicked = ImGui::InvisibleButton(oid, ImVec2(r1.x - r0.x, rowH));
            bool hov = ImGui::IsItemHovered();

            dl->AddRectFilled(r0, r1, ColAlpha(sel ? th.SidebarActiveBg() : (hov ? th.surfaceRaised : th.surfaceSubtle), alpha), 8.0f);
            dl->AddRect(r0, r1, ColAlpha(sel ? tt.accentPrimary : th.borderHairline, (sel ? 0.85f : 1.0f) * alpha), 8.0f);

            dl->AddCircleFilled(ImVec2(r0.x + 15.0f, r0.y + rowH * 0.5f), 5.0f, ColAlpha(tt.accentPrimary, alpha), 12);
            dl->AddCircleFilled(ImVec2(r0.x + 27.0f, r0.y + rowH * 0.5f), 4.0f, ColAlpha(tt.accentSecondary, alpha), 12);

            ImGui::PushFont(sel ? fonts.bold : fonts.regular);
            dl->AddText(nullptr, 13.5f, ImVec2(r0.x + 40.0f, r0.y + (rowH - 14.0f) * 0.5f),
                        ColAlpha(sel ? th.textPrimary : th.textSecondary, alpha), tt.name);
            ImGui::PopFont();

            const char* lbl = sel ? "ACTIVE" : tt.badge;
            ImVec2 lsz = fonts.mono->CalcTextSizeA(10.5f, 999.0f, 0.0f, lbl);
            dl->AddText(fonts.mono, 10.5f, ImVec2(r1.x - lsz.x - 12.0f, r0.y + (rowH - lsz.y) * 0.5f),
                        ColAlpha(sel ? th.success : th.textMuted, alpha), lbl);

            if (clicked && !sel) {
                SetActiveSaasTheme(ti);
                overlayCfg.uiTheme = ti;
                overlayCfg.Save();
                sfx.Play(SfxId::TabSwitch, 0.72f);
                app.ShowToast(std::string("Theme switched to ") + tt.name, tt.accentPrimary);
            }
            ty += rowH + 5.0f;
        }
    }

    ImGui::PopStyleVar();
}

// ==================== HELPER TO LAUNCH CONSOLE / UPDATES / FITANYEXE ====================
static void TriggerConsoleLaunch(AppState& app, LocalHttpServer& server,
                                 SharedEmulatorState& shared, std::mutex& sharedMu,
                                 SoundEngine& sfx, ParticleSystem& particles, ImVec2 burstPos,
                                 const char* emulatedGame, bool openGta6UpdatesPage = false,
                                 bool launchFitAnyExeDirect = false) {
    if (!server.IsRunning()) {
        app.ShowToast("Local emulator server failed to bind port.", Palette::VicePink);
        return;
    }

    if (launchFitAnyExeDirect) {
        app.SyncToShared(shared, sharedMu, "gta6");
        std::string fromTag = (app.config.consoleTarget == 2) ? "viceos"
                            : ((app.config.consoleTarget == 1) ? "xbox" : "ps5");
        app.launchTargetUrl = server.BaseUrl() + "/gta6/boot?mode=fitanyexe&vbx_from=" + fromTag;
        app.launchBannerTitle = "BOOTING GTA VI  ·  FITANYEXE EMBED";
        app.launchSubtitle = "Playing Embedded GTA VI Intro .MP4 -> Embedding Selected .EXE Inside Emulator GUI";
        app.launchAccent = Palette::VicePink;
    } else if (openGta6UpdatesPage) {
        app.SyncToShared(shared, sharedMu, "gta5");
        app.launchTargetUrl = server.BaseUrl() + "/updates/gta6";
        app.launchBannerTitle = "CYBERLEEKS GTA VI UPDATES";
        app.launchSubtitle = "Opening Live GTA VI Development Status & Port Tracker...";
        app.launchAccent = Palette::VicePink;
    } else {
        app.SyncToShared(shared, sharedMu, emulatedGame);
        int ct = std::max(0, std::min(3, app.config.consoleTarget));
        app.launchTargetUrl = server.BaseUrl() + GetConsoleRoute(ct);
        app.launchBannerTitle = (ct == 3) ? "BOOTING DEV MODE" : (ct == 2) ? "BOOTING VICEOS NEO CUSTOM EMULATOR"
                              : (ct == 1 ? "BOOTING XBOX DASHX360 EMULATOR" : "BOOTING PLAYSTATION 5 EMULATOR");
        std::string mountName = (std::strcmp(emulatedGame, "all") == 0)
                              ? "ALL MODE (GTA V + GTA VI · Experimental)"
                              : (std::strcmp(emulatedGame, "gta6") == 0 ? "GTA VI (Foxxy Dev)" : "Grand Theft Auto V");
        std::string shellPrefix = (ct == 3) ? "Dev Mode · Opening library · " : (ct == 2) ? "ViceOS Neo Custom OS · Mounting "
                                : (ct == 1 ? "Xbox Series X Native · Mounting " : "Xbox-to-PS5 Port · Mounting ");
        app.launchSubtitle = shellPrefix + mountName;
        app.launchAccent = (std::strcmp(emulatedGame, "all") == 0) ? kDevGold : GetConsoleAccent(ct);
    }

    app.strictEmbeddedLaunch = false;
    app.launching = true;
    app.launchDispatched = false;
    app.launchProgress = 0.0f;
    app.launchViewportStatus.clear();
    sfx.Play(SfxId::Launch, 0.95f);
    particles.EmitBurst(burstPos, 30, app.launchAccent, Palette::Cyan);
    app.PushLog("[LAUNCH] " + app.launchBannerTitle + " -> " + app.launchTargetUrl);
}

// ==================== TAB 2: CONSOLE & EMULATOR SELECTOR ====================
static void RenderEmulatorsTab(AppState& app, const FontSet& fonts, SoundEngine& sfx,
                               ParticleSystem& particles, LocalHttpServer& server,
                               EmbeddedViewportHost& viewportHost, EmbeddedExeHost& exeHost,
                               RealGta6Controller& realGta6, SharedEmulatorState& shared, std::mutex& sharedMu,
                               float areaX, float areaY, float areaW, float areaH,
                               float dt, float time, float alpha) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float padX = 28.0f;
    const float marginX = areaX + padX;
    const float contentW = std::max(560.0f, areaW - padX * 2.0f);
    const float winW = areaX + areaW;
    const float winH = areaY + areaH;
    const float topY = areaY + 16.0f + (1.0f - alpha) * 10.0f;
    const int ct = std::max(0, std::min(3, app.config.consoleTarget));
    const ImVec4 activeConCol = GetConsoleAccent(ct);

    // Top Hero Row + 3-Way Console Target Switcher (PS5 | XBOX | VICEOS NEO)
    ImGui::PushFont(fonts.mono);
    const char* activeBanner = (ct == 3) ? "ACTIVE CONSOLE: DEV MODE  ·  CUSTOM GAMES + WORKSPACE" : (ct == 2)
        ? "ACTIVE CONSOLE: VICEOS NEO (CUSTOM OS)  ·  NEO-GLASS + QUICK DECK + DUAL-LAUNCH"
        : (ct == 1
            ? "ACTIVE CONSOLE: XBOX SERIES X / 360 (NATIVE)  ·  DASHX360 METRO + BLADES + JAILBREAK"
            : "ACTIVE CONSOLE: PLAYSTATION 5 (XBOX-TO-PS5 PORT)  ·  PS5_ONLINE + SETTINGS + JAILBREAK");
    dl->AddText(ImVec2(marginX, topY), ColAlpha(activeConCol, 0.95f * alpha), activeBanner);
    ImGui::PopFont();

    ImGui::PushFont(fonts.title);
    dl->AddText(ImVec2(marginX, topY + 17.0f), ColAlpha(GetActiveTheme().textPrimary, alpha), "Console Emulators");
    ImGui::PopFont();

    // Right-aligned 3-Way Console Switcher Pills (PS5 | XBOX | VICEOS NEO)
    {
        const float swW = std::min(500.0f, contentW * 0.66f);
        const float swH = 34.0f;
        ImVec2 sw0(marginX + contentW - swW, topY + 17.0f);
        dl->AddRectFilled(sw0, ImVec2(sw0.x + swW, sw0.y + swH),
                          ColAlpha(ImVec4(0.030f, 0.032f, 0.088f, 0.90f), alpha), 11.0f);
        dl->AddRect(sw0, ImVec2(sw0.x + swW, sw0.y + swH),
                    ColAlpha(ImVec4(0.64f, 0.74f, 1.0f, 0.18f), alpha), 11.0f);

        const char* cLabels[4] = { "PS5", "XBOX", "VICEOS", "DEV MODE" };
        const ImVec4 cCols[4] = { kPs5Blue, Palette::Emerald, ImVec4(0.00f, 0.90f, 1.00f, 1.0f), kDevGold };
        const float segW = (swW - 8.0f) / 4.0f;
        ImGui::PushFont(fonts.bold);
        for (int c = 0; c < 4; ++c) {
            ImVec2 bp(sw0.x + 4.0f + c * segW, sw0.y + 3.0f);
            ImGui::SetCursorPos(bp);
            char cid[24];
            std::snprintf(cid, sizeof(cid), "##console_sel_%d", c);
            if (!app.launching && ImGui::InvisibleButton(cid, ImVec2(segW, swH - 6.0f))) {
                if (app.config.consoleTarget != c) {
                    app.config.consoleTarget = c;
                    SaveConfig(app.config);
                    app.SyncToShared(shared, sharedMu);
                    sfx.Play(SfxId::TabSwitch, 0.85f);
                    particles.EmitBurst(ImVec2(bp.x + segW * 0.5f, bp.y + 14.0f), 14, cCols[c], Palette::VicePink);
                    app.PushLog(std::string("[CONSOLE] Switched target to ") + kConsoleNames[c]);
                }
            }
            bool sel = (app.config.consoleTarget == c);
            bool hov = ImGui::IsItemHovered();
            bool foc = ImGui::IsItemFocused();
            if (sel || hov || foc) {
                dl->AddRectFilled(bp, ImVec2(bp.x + segW, bp.y + swH - 6.0f),
                                  ColAlpha(ImVec4(cCols[c].x, cCols[c].y, cCols[c].z, sel ? 0.30f : 0.14f), alpha), 7.0f);
                if (sel || foc) {
                    dl->AddRect(bp, ImVec2(bp.x + segW, bp.y + swH - 6.0f),
                                ColAlpha(foc ? Palette::Cyan : cCols[c], 0.90f * alpha), 7.0f, 0, foc ? 2.0f : 1.3f);
                }
            }
            ImVec2 ts = ImGui::CalcTextSize(cLabels[c]);
            dl->AddText(ImVec2(bp.x + (segW - ts.x) * 0.5f, bp.y + (swH - 6.0f - ts.y) * 0.5f),
                        ColAlpha(sel ? Palette::TextHi : Palette::TextMid, alpha), cLabels[c]);
        }
        ImGui::PopFont();
    }

    const float gap = 22.0f;
    const float cardW = (contentW - gap) * 0.5f;
    const float cardsTop = topY + 60.0f;
    const float statusBarH = 44.0f;
    const float allBarH = 68.0f;
    const float allBarY = winH - statusBarH - 12.0f - 10.0f - allBarH;
    const float cardH = std::max(336.0f, allBarY - cardsTop - 12.0f);

    // ------------------------------------------------------------------
    // CARD 1: GTA V EMULATOR (PS5 / XBOX / VICEOS NEO + PC ENHANCEMENTS)
    // ------------------------------------------------------------------
    {
        float lift = app.card5Hover * 4.5f;
        ImVec2 cMin(marginX, cardsTop - lift);
        ImVec2 cMax(cMin.x + cardW, cMin.y + cardH);

        ImVec2 mp = ImGui::GetMousePos();
        bool inCard5 = !app.launching && mp.x >= cMin.x && mp.x <= cMax.x && mp.y >= cardsTop - 6.0f && mp.y <= cardsTop + cardH;
        app.card5Hover = ExpLerp(app.card5Hover, inCard5 ? 1.0f : 0.0f, 11.0f, dt);

        ImVec4 c5Accent = activeConCol;
        DrawGlassCard(dl, cMin, cMax, 16.0f, c5Accent, app.card5Hover, alpha, false);

        float bannerH = std::min(134.0f, cardH * 0.32f);
        ImVec2 bMin(cMin.x + 1.0f, cMin.y + 1.0f);
        ImVec2 bMax(cMax.x - 1.0f, cMin.y + bannerH);
        DrawGta5BannerArt(dl, bMin, bMax, time, app.card5Hover, alpha);

        const char* pill5 = (ct == 3) ? "READY · DEV MODE" : (ct == 2) ? "READY · VICEOS NEO" : (ct == 1 ? "READY · XBOX NATIVE" : "READY · PS5 PORT");
        DrawStatusPill(dl, ImVec2(cMin.x + 18.0f, cMin.y + 14.0f), pill5, c5Accent, alpha, true);
        ImGui::PushFont(fonts.mono);
        const char* tag5 = (ct == 3) ? "DEV MODE OS" : (ct == 2) ? "VICEOS CUSTOM UI" : (ct == 1 ? "DASHX360 UI" : "PS5_ONLINE UI");
        ImVec2 t5s = ImGui::CalcTextSize(tag5);
        dl->AddText(ImVec2(cMax.x - t5s.x - 18.0f, cMin.y + 19.0f), ColAlpha(Palette::TextHi, 0.86f * alpha), tag5);
        ImGui::PopFont();

        float y = cMin.y + bannerH + 8.0f;
        ImGui::PushFont(fonts.title);
        dl->AddText(ImVec2(cMin.x + 22.0f, y), ColAlpha(Palette::TextHi, alpha), ct == 3 ? "DEV MODE CONSOLE" : "GTA V EMULATOR");
        ImGui::PopFont();
        y += 28.0f;

        const char* desc5 = (ct == 3) ? "Boot the Dev Mode dashboard and custom game library" : (ct == 2)
            ? "Boots ViceOS Neo Custom Console OS with GTA V"
            : (ct == 1 ? "Boots Xbox DashX360 (Metro & Blades) with GTA V"
                       : "Boots PlayStation 5 Home UI (Xbox->PS5 Port) with GTA V");
        dl->AddText(ImVec2(cMin.x + 22.0f, y), ColAlpha(Palette::TextMid, alpha), desc5);
        y += 24.0f;

        // Live PC Enhancement Badges
        std::vector<std::string> specs5;
        specs5.push_back(app.config.enableCheatMenu ? "Cheat Menu ON" : "Cheat Menu OFF");
        specs5.push_back(app.config.showDebugHud ? "Real HW HUD" : "HUD Hidden");
        if (app.config.optimizationMode) specs5.push_back("Opt Mode ON");
        else if (app.config.motionBlur) specs5.push_back("Motion Blur ON");
        else specs5.push_back("DualSense/Xbox");

        float sx = cMin.x + 22.0f;
        ImGui::PushFont(fonts.mono);
        for (const auto& sp : specs5) {
            ImVec2 ss = ImGui::CalcTextSize(sp.c_str());
            float pw = ss.x + 16.0f;
            dl->AddRectFilled(ImVec2(sx, y), ImVec2(sx + pw, y + 24.0f),
                              ColAlpha(ImVec4(c5Accent.x, c5Accent.y, c5Accent.z, 0.12f), alpha), 6.0f);
            dl->AddRect(ImVec2(sx, y), ImVec2(sx + pw, y + 24.0f),
                        ColAlpha(c5Accent, 0.34f * alpha), 6.0f);
            dl->AddText(ImVec2(sx + 8.0f, y + 5.0f), ColAlpha(Palette::TextHi, 0.92f * alpha), sp.c_str());
            sx += pw + 8.0f;
        }
        ImGui::PopFont();
        y += 36.0f;

        // Inline GTA V Launch Mode Selector Pills
        ImGui::PushFont(fonts.mono);
        dl->AddText(ImVec2(cMin.x + 22.0f, y), ColAlpha(Palette::TextDim, alpha), "GTA V LAUNCH MODE");
        ImGui::PopFont();
        y += 20.0f;

        float pillGap = 6.0f;
        float pillW = (cardW - 44.0f - pillGap * 3.0f) * 0.25f;
        ImGui::PushFont(fonts.mono);
        for (int m = 0; m < 4; ++m) {
            ImVec2 pp(cMin.x + 22.0f + m * (pillW + pillGap), y);
            ImGui::SetCursorPos(pp);
            char mid[24];
            std::snprintf(mid, sizeof(mid), "##g5mode_%d", m);
            if (!app.launching && ImGui::InvisibleButton(mid, ImVec2(pillW, 28.0f))) {
                if (app.config.gta5Mode != m) {
                    app.config.gta5Mode = m;
                    SaveConfig(app.config);
                    app.SyncToShared(shared, sharedMu);
                    sfx.Play(SfxId::Click, 0.65f);
                }
            }
            bool sel = (app.config.gta5Mode == m);
            bool hov = !app.launching && ImGui::IsItemHovered();
            bool foc = !app.launching && ImGui::IsItemFocused();
            dl->AddRectFilled(pp, ImVec2(pp.x + pillW, pp.y + 28.0f),
                              ColAlpha(sel ? ImVec4(c5Accent.x, c5Accent.y, c5Accent.z, 0.24f)
                                           : ((hov || foc) ? ImVec4(0.12f, 0.16f, 0.24f, 0.90f)
                                                           : ImVec4(0.04f, 0.06f, 0.10f, 0.85f)), alpha), 7.0f);
            dl->AddRect(pp, ImVec2(pp.x + pillW, pp.y + 28.0f),
                        ColAlpha(foc ? Palette::Cyan : (sel ? c5Accent : ImVec4(1, 1, 1, hov ? 0.22f : 0.09f)), alpha), 7.0f, 0, foc ? 2.0f : 1.0f);

            const char* shortLbl[4] = { "TITLE", "STORY", "SANDBOX", "VICE MAP" };
            ImVec2 ls = ImGui::CalcTextSize(shortLbl[m]);
            dl->AddText(ImVec2(pp.x + (pillW - ls.x) * 0.5f, pp.y + (28.0f - ls.y) * 0.5f),
                        ColAlpha(sel ? Palette::TextHi : Palette::TextMid, alpha), shortLbl[m]);
        }
        ImGui::PopFont();

        // Primary CTA Button -> Opens PS5, Xbox, or ViceOS Neo UI with GTA V mounted!
        ImGui::SetCursorPos(ImVec2(cMin.x + 22.0f, cMax.y - 62.0f));
        ImVec2 btnC{};
        ImGui::PushFont(fonts.bold);
        const char* launchLbl = (ct == 3) ? "BOOT DEV MODE" : (ct == 2) ? "BOOT VICEOS NEO  (GTA V)"
                              : (ct == 1 ? "BOOT XBOX EMULATOR  (GTA V)" : "BOOT PS5 EMULATOR  (GTA V)");
        ImVec4 btnDark = (ct == 2) ? ImVec4(0.05f, 0.34f, 0.56f, 1.0f)
                       : (ct == 1 ? Palette::EmeraldDeep : ImVec4(0.03f, 0.26f, 0.62f, 1.0f));
        bool launchClicked = !app.launching && DrawNeonButton(
            "##launch_gta5", launchLbl, ImVec2(cardW - 44.0f, 44.0f),
            btnDark, c5Accent, app.btnLaunch5Hover, dt, sfx, false, alpha, &btnC);
        ImGui::PopFont();

        if (launchClicked) {
            TriggerConsoleLaunch(app, server, shared, sharedMu, sfx, particles, btnC, "gta5", false);
        }
    }

    // ------------------------------------------------------------------
    // CARD 2: GTA VI EMULATOR (CYBERLEEKS UPDATES OR FOXXY DEV MOUNT)
    // ------------------------------------------------------------------
    {
        if (app.gta6ShakeT > 0.0f) app.gta6ShakeT = std::max(0.0f, app.gta6ShakeT - dt * 3.0f);
        float shakeX = (app.gta6ShakeT > 0.0f) ? std::sin(app.gta6ShakeT * 42.0f) * app.gta6ShakeT * 8.0f : 0.0f;

        const bool fitExeActive = app.isFoxxyDev && app.config.devFitAnyExe && IsExeFilePath(app.config.devGta6ExePath);
        const bool devGta6Ready = app.isFoxxyDev && (app.config.devGta6Enabled || app.config.devFitAnyExe);

        float lift = app.card6Hover * (devGta6Ready ? 4.5f : 2.8f);
        ImVec2 cMin(marginX + cardW + gap + shakeX, cardsTop - lift);
        ImVec2 cMax(cMin.x + cardW, cMin.y + cardH);

        ImVec2 mp = ImGui::GetMousePos();
        bool inCard6 = !app.launching && mp.x >= cMin.x && mp.x <= cMax.x && mp.y >= cardsTop - 6.0f && mp.y <= cardsTop + cardH;
        app.card6Hover = ExpLerp(app.card6Hover, inCard6 ? 1.0f : 0.0f, 11.0f, dt);

        ImVec4 c6Accent = fitExeActive ? Palette::VicePink : (devGta6Ready ? kDevGold : Palette::VicePink);
        DrawGlassCard(dl, cMin, cMax, 16.0f, c6Accent, app.card6Hover, alpha, !devGta6Ready);

        float bannerH = std::min(134.0f, cardH * 0.32f);
        ImVec2 bMin(cMin.x + 1.0f, cMin.y + 1.0f);
        ImVec2 bMax(cMax.x - 1.0f, cMin.y + bannerH);
        DrawGta6BannerArt(dl, bMin, bMax, time, app.card6Hover, alpha);

        DrawStatusPill(dl, ImVec2(cMin.x + 18.0f, cMin.y + 14.0f),
                       fitExeActive ? "FOXXY DEV · FITANYEXE EMBED"
                                    : (devGta6Ready ? "FOXXY DEV · GTA VI ACTIVE" : "IN DEVELOPMENT · CYBERLEEKS"),
                       c6Accent, alpha, true);
        ImGui::PushFont(fonts.mono);
        const char* tag6 = fitExeActive ? "IN-GUI .EXE + .MP4" : (devGta6Ready ? "CUSTOM .EXE HOOK" : "XBOX PORT WIP");
        ImVec2 t6s = ImGui::CalcTextSize(tag6);
        dl->AddText(ImVec2(cMax.x - t6s.x - 18.0f, cMin.y + 19.0f), ColAlpha(Palette::Cyan, 0.88f * alpha), tag6);
        ImGui::PopFont();

        float y = cMin.y + bannerH + 8.0f;
        ImGui::PushFont(fonts.title);
        dl->AddText(ImVec2(cMin.x + 22.0f, y), ColAlpha(Palette::TextHi, 0.94f * alpha), "GTA VI EMULATOR");
        ImGui::PopFont();
        y += 28.0f;

        dl->AddText(ImVec2(cMin.x + 22.0f, y), ColAlpha(Palette::TextMid, 0.92f * alpha),
                    fitExeActive ? "fitanyexe Armed — GTA VI Intro .MP4 -> Selected .EXE Embedded Inside GUI"
                                 : (devGta6Ready ? "Developer Override Active — Launch GTA VI inside Console UI"
                                                 : "Grand Theft Auto VI — Use REAL GTA 6 Tab for Direct PS5 Stream"));
        y += 24.0f;

        const char* specs6[3] = {
            fitExeActive ? "GTA VI INTRO .MP4" : "RAGE9 XBSX",
            fitExeActive ? "IN-VIEWPORT .EXE" : (devGta6Ready ? "Console-Only Exec" : "PS5 Port Pending"),
            fitExeActive ? "CHROME STRIPPED" : "Cyberleeks CL-0.94"
        };
        float sx = cMin.x + 22.0f;
        ImGui::PushFont(fonts.mono);
        for (const char* sp : specs6) {
            ImVec2 ss = ImGui::CalcTextSize(sp);
            float pw = ss.x + 16.0f;
            dl->AddRectFilled(ImVec2(sx, y), ImVec2(sx + pw, y + 24.0f),
                              ColAlpha(ImVec4(c6Accent.x, c6Accent.y, c6Accent.z, 0.12f), alpha), 6.0f);
            dl->AddRect(ImVec2(sx, y), ImVec2(sx + pw, y + 24.0f),
                        ColAlpha(c6Accent, 0.34f * alpha), 6.0f);
            dl->AddText(ImVec2(sx + 8.0f, y + 5.0f), ColAlpha(Palette::TextHi, 0.88f * alpha), sp);
            sx += pw + 8.0f;
        }
        ImGui::PopFont();
        y += 36.0f;

        ImVec2 boxMin(cMin.x + 22.0f, y);
        ImVec2 boxMax(cMax.x - 22.0f, cMax.y - 80.0f);
        if (boxMax.y > boxMin.y + 34.0f) {
            dl->AddRectFilled(boxMin, boxMax, ColAlpha(ImVec4(0.035f, 0.042f, 0.075f, 0.82f), alpha), 9.0f);
            dl->AddRect(boxMin, boxMax, ColAlpha(ImVec4(c6Accent.x, c6Accent.y, c6Accent.z, 0.28f), alpha), 9.0f);
            std::string boxTxt;
            if (fitExeActive) {
                std::string fn = app.config.devGta6ExePath;
                if (fn.size() > 54) fn = "..." + fn.substr(fn.size() - 51);
                boxTxt = "fitanyexe Target: " + fn + "\nPlaying GTA VI inside PS5/Xbox/ViceOS plays the embedded intro .mp4 first, then embeds your .exe directly INSIDE Aetherix.";
            } else if (devGta6Ready) {
                std::string fn = app.config.devGta6ExePath.empty() ? "(No file picked — configure in DEVELOPER tab)" : app.config.devGta6ExePath;
                if (fn.size() > 54) fn = "..." + fn.substr(fn.size() - 51);
                boxTxt = "Dev Target: " + fn + "\nBoots console UI with GTA VI mounted; enable 'fitanyexe' in DEVELOPER tab.";
            } else if (app.isFoxxyDev) {
                boxTxt = "Foxxy Dev Mode Unlocked! Use the REAL GTA 6 tab for direct PS5 Remote Play or DEVELOPER tab for fitanyexe.";
            } else {
                boxTxt = "Want to play on your own PS5 directly inside Aetherix? Open the REAL GTA 6 tab in the sidebar!\nOr click below for Cyberleeks GTA 6 Updates.";
            }
            dl->AddText(nullptr, 14.5f, ImVec2(boxMin.x + 14.0f, boxMin.y + 10.0f),
                        ColAlpha(Palette::TextMid, 0.94f * alpha),
                        boxTxt.c_str(), nullptr, (boxMax.x - boxMin.x) - 24.0f);
        }

        ImGui::SetCursorPos(ImVec2(cMin.x + 22.0f, cMax.y - 62.0f));
        ImVec2 btnC6{};
        ImGui::PushFont(fonts.bold);
        const char* cta6 = fitExeActive
            ? (ct == 2 ? "BOOT VICEOS NEO  (FITANYEXE)"
                       : (ct == 1 ? "BOOT XBOX UI  (FITANYEXE)" : "BOOT PS5 UI  (FITANYEXE)"))
            : (devGta6Ready
                   ? (ct == 2 ? "BOOT VICEOS NEO  (GTA VI DEV)"
                              : (ct == 1 ? "BOOT XBOX UI  (GTA VI DEV)" : "BOOT PS5 UI  (GTA VI DEV)"))
                   : "OPEN REAL GTA 6 TAB  (LIVE PS5 IN-WINDOW)");
        bool click6 = !app.launching && DrawNeonButton(
            "##btn_gta6", cta6, ImVec2(cardW - 44.0f, 44.0f),
            fitExeActive ? ImVec4(0.68f, 0.12f, 0.42f, 1.0f)
                         : (devGta6Ready ? kDevGoldDk : ImVec4(0.06f, 0.34f, 0.78f, 1.0f)),
            fitExeActive ? Palette::VicePink : (devGta6Ready ? kDevGold : kPs5Blue),
            app.btnGta6Hover, dt, sfx, false, alpha, &btnC6);
        ImGui::PopFont();

        if (click6) {
            if (devGta6Ready) {
                if (app.config.devGta6ExePath.empty()) {
                    app.activeTab = 6;
                    app.tabSlideAlpha = 0.0f;
                    app.ShowToast("Pick a Windows .exe inside DEVELOPER settings first!", kDevGold);
                    sfx.Play(SfxId::TabSwitch, 0.85f);
                } else {
                    TriggerConsoleLaunch(app, server, shared, sharedMu, sfx, particles, btnC6, "gta6", false);
                }
            } else {
                app.activeTab = 1;
                app.tabSlideAlpha = 0.0f;
                sfx.Play(SfxId::TabSwitch, 0.85f);
                particles.EmitBurst(btnC6, 18, kPs5Blue, Palette::Cyan);
            }
        }
    }

    // ------------------------------------------------------------------
    // NEW MODE BANNER: ALL MODE (GTA V + GTA VI SIMULTANEOUS · MIGHT BE BUGGY)
    // ------------------------------------------------------------------
    {
        ImVec2 aMin(marginX, allBarY);
        ImVec2 aMax(marginX + contentW, allBarY + allBarH);
        dl->AddRectFilledMultiColor(
            aMin, aMax,
            ColAlpha(ImVec4(0.16f, 0.11f, 0.02f, 0.90f), alpha),
            ColAlpha(ImVec4(0.18f, 0.04f, 0.14f, 0.90f), alpha),
            ColAlpha(ImVec4(0.11f, 0.04f, 0.16f, 0.92f), alpha),
            ColAlpha(ImVec4(0.11f, 0.07f, 0.02f, 0.92f), alpha));
        dl->AddRect(aMin, aMax, ColAlpha(kDevGold, 0.62f * alpha), 13.0f, 0, 1.3f);

        ImGui::PushFont(fonts.bold);
        dl->AddText(ImVec2(aMin.x + 18.0f, aMin.y + 12.0f), ColAlpha(Palette::TextHi, alpha),
                    "ALL MODE  —  GTA V + GTA VI AT THE SAME TIME");
        ImGui::PopFont();

        DrawStatusPill(dl, ImVec2(aMin.x + 392.0f, aMin.y + 9.0f),
                       "EXPERIMENTAL · MIGHT BE BUGGY", kDevGold, alpha, true);

        dl->AddText(nullptr, 13.5f, ImVec2(aMin.x + 18.0f, aMin.y + 39.0f),
                    ColAlpha(ImVec4(1.0f, 0.90f, 0.66f, 0.94f), alpha),
                    "Unlocks BOTH Grand Theft Auto V and Grand Theft Auto VI simultaneously in your selected Console UI. May be buggy or increase GPU/RAM load.");

        const float btnW = 258.0f;
        ImGui::SetCursorPos(ImVec2(aMax.x - btnW - 14.0f, aMin.y + (allBarH - 42.0f) * 0.5f));
        ImVec2 allBtnC{};
        char allLbl[64];
        std::snprintf(allLbl, sizeof(allLbl), "BOOT %s  (ALL MODE)", GetConsoleTag(ct));
        ImGui::PushFont(fonts.bold);
        bool clickAll = !app.launching && DrawNeonButton(
            "##btn_all_mode", allLbl, ImVec2(btnW, 42.0f),
            kDevGoldDk, kDevGold, app.btnAllModeHover, dt, sfx, false, alpha, &allBtnC);
        ImGui::PopFont();

        if (clickAll) {
            app.PushLog("[ALL MODE] Experimental dual-title launch (GTA V + GTA VI) — might be buggy!");
            app.ShowToast("ALL MODE (Might be buggy): Mounting both GTA V & GTA VI simultaneously!", kDevGold);
            TriggerConsoleLaunch(app, server, shared, sharedMu, sfx, particles, allBtnC, "all", false);
        }
    }

    // ------------------------------------------------------------------
    // BOTTOM LIVE REAL PC HARDWARE & LOCAL SERVER TELEMETRY BAR
    // ------------------------------------------------------------------
    {
        float barY = winH - statusBarH - 12.0f;
        ImVec2 bMin(marginX, barY);
        ImVec2 bMax(marginX + contentW, barY + statusBarH);
        dl->AddRectFilled(bMin, bMax, ColAlpha(ImVec4(0.048f, 0.064f, 0.112f, 0.90f), alpha), 12.0f);
        dl->AddRect(bMin, bMax, ColAlpha(ImVec4(1, 1, 1, 0.08f), alpha), 12.0f);

        ImVec2 dotC(bMin.x + 22.0f, bMin.y + statusBarH * 0.5f);
        float pulse = 0.55f + 0.45f * std::sin(time * 3.2f);
        dl->AddCircleFilled(dotC, 6.5f, ColAlpha(Palette::Emerald, 0.25f * pulse * alpha), 14);
        dl->AddCircleFilled(dotC, 3.2f, ColAlpha(Palette::Emerald, alpha), 12);

        ImGui::PushFont(fonts.mono);
        char hwLine[320];
        std::string gpuShort = app.liveHw.gpuName.empty() ? app.hw.gpuName : app.liveHw.gpuName;
        if (gpuShort.size() > 24) gpuShort = gpuShort.substr(0, 22) + "..";
        std::snprintf(hwLine, sizeof(hwLine),
                      "GPU: %s (%.0f%%) | VRAM: %.0fMB | CPU: %.1f%% | RAM: %.1f/%.1fGB | :%u",
                      gpuShort.c_str(), app.liveHw.gpuPct, app.liveHw.vramUsedMb,
                      app.liveHw.cpuPct, app.liveHw.ramUsedGb,
                      app.liveHw.ramTotalGb > 0.1 ? app.liveHw.ramTotalGb : app.hw.totalRamGb,
                      static_cast<unsigned>(app.serverPort));
        dl->AddText(ImVec2(bMin.x + 38.0f, bMin.y + (statusBarH - 14.0f) * 0.5f),
                    ColAlpha(Palette::TextMid, alpha), hwLine);
        ImGui::PopFont();


    }
}

// ==================== TAB 1: REAL GTA 6 — DIRECT IN-WINDOW PS5 REMOTE PLAY ====================
static void RenderRealGta6Tab(AppState& app, const FontSet& fonts, SoundEngine& sfx,
                              ParticleSystem& particles, EmbeddedViewportHost& viewportHost,
                              EmbeddedExeHost& exeHost, DevTargetController& devCtrl,
                              RealGta6Controller& realGta6, Ps5WizardUi& ps5Wizard,
                              RealGta6OverlayConfig& overlayCfg, RealGta6OverlayUi& overlayUi,
                              float areaX, float areaY, float areaW, float areaH, float dt, float alpha) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float padX = 28.0f;
    const float marginX = areaX + padX;
    const float contentW = std::max(560.0f, areaW - padX * 2.0f);
    const float winH = areaY + areaH;
    const float topY = areaY + 16.0f + (1.0f - alpha) * 10.0f;

    Ps5Credentials ps5Creds = realGta6.GetCredsCopy();
    const bool ps5Paired = ps5Creds.IsComplete();
    app.realGta6ReadyCache = ps5Paired;
    ps5Wizard.SyncFromCreds(ps5Creds);

    const RealGta6StatusSnapshot st = realGta6.GetStatus();
    const bool isConnecting = realGta6.IsConnecting();
    const bool isLiveBg = exeHost.IsEmbedded() && realGta6.IsSessionActive();
    const bool streamConfirmed = st.stats.connected;
    const bool chiakiInstalled = !RealGta6Controller::FindChiakiExePathW().empty();
    const auto wizSnap = ps5Wizard.GetInlineSnapshot();
    const bool pcPort = overlayCfg.pcPortShowcaseMode;

    ImGui::PushFont(fonts.mono);
    dl->AddText(ImVec2(marginX, topY), ColAlpha(pcPort ? Palette::VicePink : Palette::Cyan, 0.92f * alpha),
                pcPort
                    ? "GRAND THEFT AUTO VI  ·  NATIVE RAGE 9 DX12 PC PORT  ·  KBM + 30->60 FRAME GEN + RESHADE + RECORDER [PRESS U]"
                    : "DIRECT PS5 REMOTE PLAY  ·  GPU COMPOSITOR  ·  KBM + 30->60 FRAME GEN + RESHADE + RECORDER [PRESS U]");
    ImGui::PopFont();

    ImGui::PushFont(fonts.title);
    dl->AddText(ImVec2(marginX, topY + 17.0f), ColAlpha(Palette::TextHi, alpha),
                pcPort ? "Grand Theft Auto VI" : "Real GTA 6");
    ImGui::PopFont();

    // Right-aligned live status badge in header row
    {
        std::string badgeTxt = pcPort
            ? (isLiveBg ? "GTA VI RUNNING IN BACKGROUND  ·  RAGE 9 DX12"
                        : (ps5Paired ? "RAGE 9 ENGINE READY  ·  60 FPS DX12 PC BUILD"
                                     : "SETUP REQUIRED  ·  CONFIGURE BELOW"))
            : (isLiveBg
                ? ((streamConfirmed ? "STREAM HANDSHAKE COMPLETE  ·  " : "CHIAKI WINDOW OPEN · CONNECTING  ·  ") + ps5Creds.serverNickname)
                : (ps5Paired ? ("PS5 PAIRED  ·  " + ps5Creds.serverNickname + " (" + ps5Creds.ps5Ip + ")")
                             : "NOT PAIRED YET  ·  PAIR YOUR PS5 BELOW"));
        ImVec4 badgeCol = isLiveBg ? Palette::Emerald : (ps5Paired ? (pcPort ? Palette::VicePink : kPs5Blue) : kDevGold);
        ImVec2 bsz = ImGui::CalcTextSize(badgeTxt.c_str());
        DrawStatusPill(dl, ImVec2(marginX + contentW - bsz.x - 36.0f, topY + 20.0f),
                       badgeTxt.c_str(), badgeCol, alpha, true);
    }

    const float boxTop = topY + 54.0f;
    const float boxH = std::max(440.0f, winH - boxTop - 14.0f);
    ImVec2 p0(marginX, boxTop), p1(marginX + contentW, boxTop + boxH);
    DrawGlassCard(dl, p0, p1, 16.0f, isLiveBg ? Palette::Emerald : (pcPort ? Palette::VicePink : kPs5Blue), 0.28f, alpha, false);

    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    ImGui::SetCursorPos(ImVec2(p0.x + 12.0f, p0.y + 10.0f));
    ImGui::BeginChild("##real_gta6_scroll", ImVec2(contentW - 24.0f, boxH - 20.0f), false);

    ImDrawList* cdl = ImGui::GetWindowDrawList();
    const ImVec2 winOrig = ImGui::GetWindowPos();
    const float scrollY = ImGui::GetScrollY();
    const float x = 10.0f;
    const float w = std::max(640.0f, ImGui::GetContentRegionAvail().x - 20.0f);
    float y = 6.0f;

    auto SPos = [&](float lx, float ly) {
        return ImVec2(winOrig.x + lx, winOrig.y + ly - scrollY);
    };

    bool cfgChanged = false;

    // =========================================================================
    // 1. PRIMARY ACTION CARD — DIRECT CONNECT TO REAL PS5 INSIDE VICEBOX WINDOW
    // =========================================================================
    {
        const bool hasErr = (st.phase == RealGta6Phase::Error && !st.error.empty());
        const float heroH = hasErr ? 250.0f : (isConnecting ? 132.0f : 108.0f);
        ImVec2 h0 = SPos(x, y), h1 = SPos(x + w, y + heroH);
        cdl->AddRectFilled(h0, h1, ColAlpha(ImVec4(0.042f, 0.036f, 0.125f, 0.88f), alpha), 13.0f);
        cdl->AddRect(h0, h1, ColAlpha(isLiveBg ? Palette::Emerald : (hasErr ? ImVec4(1.0f, 0.34f, 0.40f, 1.0f) : (pcPort ? Palette::VicePink : Palette::NebulaViolet)), 0.78f * alpha), 13.0f, 0, 1.5f);

        float hx = x + 16.0f;
        float hy = y + 12.0f;

        ImGui::PushFont(fonts.subtitle);
        cdl->AddText(SPos(hx, hy), ColAlpha(Palette::TextHi, alpha),
                     pcPort
                         ? (isLiveBg ? "Grand Theft Auto VI Active & Ready"
                                     : (isConnecting ? "Initializing RAGE 9 DX12 Runtime..."
                                                     : "Launch Grand Theft Auto VI Directly Inside Aetherix"))
                         : (isLiveBg ? (streamConfirmed ? "PS5 stream handshake complete" : "Chiaki window open · Connecting to PS5...")
                                     : (isConnecting ? "Connecting Directly to Your PS5..."
                                                     : "Stream Your Real PS5 Strictly Inside This Aetherix Window")));
        ImGui::PopFont();
        hy += 26.0f;

        cdl->AddText(nullptr, 13.5f, SPos(hx, hy), ColAlpha(Palette::TextMid, 0.94f * alpha),
                     "Press [U] anytime for Keyboard+Mouse Mapper, 30->60 FPS Frame Gen, ReShade FX, In-Window Dev HUD & 60 FPS Recorder.");
        hy += 24.0f;

        ImGui::SetCursorPos(ImVec2(hx, hy));
        if (isLiveBg) {
            ImVec2 btnC{};
            ImGui::PushFont(fonts.bold);
            bool resumeClick = DrawNeonButton("##rg6_resume",
                                              pcPort ? "RESUME GRAND THEFT AUTO VI" : "SHOW LIVE PS5 SCREEN IN WINDOW",
                                              ImVec2(300.0f, 38.0f), ImVec4(0.06f, 0.46f, 0.28f, 1.0f),
                                              Palette::Emerald, app.btnRealGta6Hover, dt, sfx, false, alpha, &btnC);
            ImGui::PopFont();
            if (resumeClick) {
                RECT rc{}; GetClientRect(g_hWnd, &rc);
                viewportHost.Hide();
                exeHost.Show(ActiveViewportTopOffset(), rc.right - rc.left, rc.bottom - rc.top);
            }
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.50f, 0.14f, 0.48f, 0.92f));
            if (ImGui::Button("Controls & FX [U]", ImVec2(158.0f, 38.0f))) {
                sfx.Play(SfxId::Click, 0.72f);
                overlayUi.ToggleOpen();
            }
            ImGui::PopStyleColor();
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.14f, 0.22f, 0.95f));
            if (ImGui::Button(pcPort ? "Exit Game" : "Disconnect PS5", ImVec2(140.0f, 38.0f))) {
                realGta6.Disconnect(true);
                sfx.Play(SfxId::Click, 0.75f);
                app.ShowToast(pcPort ? "Exited Grand Theft Auto VI cleanly." : "Disconnected PS5 Remote Play cleanly.", kPs5Blue);
            }
            ImGui::PopStyleColor();
        } else if (isConnecting) {
            ImGui::SetNextItemWidth(w - 170.0f);
            ImGui::ProgressBar(std::clamp(st.progress, 0.05f, 0.99f), ImVec2(w - 170.0f, 28.0f),
                               pcPort ? "Loading RAGE 9 Shaders & Assets..." : st.message.c_str());
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.66f, 0.16f, 0.22f, 0.95f));
            if (ImGui::Button("Cancel", ImVec2(120.0f, 28.0f))) {
                realGta6.Disconnect(false);
                sfx.Play(SfxId::Click, 0.70f);
                app.ShowToast(pcPort ? "Cancelled launch." : "Cancelled PS5 connection.", kDevGold);
            }
            ImGui::PopStyleColor();
            hy += 34.0f;
            ImGui::PushFont(fonts.mono);
            cdl->AddText(SPos(hx, hy), ColAlpha(Palette::Cyan, 0.92f * alpha),
                         pcPort ? "RAGE 9 DX12 Pipeline initializing..." : st.message.c_str());
            ImGui::PopFont();
        } else {
            ImVec2 btnC{};
            ImGui::PushFont(fonts.bold);
            const char* connLbl = pcPort
                ? (ps5Paired ? "PLAY GRAND THEFT AUTO VI  (DX12)" : "COMPLETE SETUP BELOW TO PLAY")
                : (ps5Paired ? "CONNECT TO PS5  (PLAY IN THIS WINDOW)" : "PAIR YOUR PS5 BELOW TO CONNECT");
            bool connClick = DrawNeonButton("##rg6_connect",
                                            connLbl,
                                            ImVec2(328.0f, 38.0f),
                                            ps5Paired ? (pcPort ? ImVec4(0.56f, 0.12f, 0.46f, 1.0f) : ImVec4(0.06f, 0.34f, 0.78f, 1.0f))
                                                      : ImVec4(0.16f, 0.20f, 0.28f, 1.0f),
                                            ps5Paired ? (pcPort ? Palette::VicePink : kPs5Blue) : Palette::TextDim,
                                            app.btnRealGta6Hover, dt, sfx, !ps5Paired, alpha, &btnC);
            ImGui::PopFont();
            if (connClick && ps5Paired) {
                // Close any fake console WebView2 viewport cleanly before connecting directly!
                if (viewportHost.IsVisible()) viewportHost.Hide();
                if (exeHost.IsActive() && !realGta6.IsSessionActive()) exeHost.Stop();
                ExpandWindowForViewport(g_hWnd);
                RECT vpRect = exeHost.GetViewportScreenRect(ActiveViewportTopOffset());
                std::string err;
                if (realGta6.StartDirectConnect(app.BuildRealGta6Settings(), vpRect, err)) {
                    sfx.Play(SfxId::Launch, 0.90f);
                    particles.EmitBurst(btnC, 22, pcPort ? Palette::VicePink : kPs5Blue, Palette::Cyan);
                    app.PushLog("[REALGTA6] Starting strictly-contained in-window Real GTA 6 session inside Aetherix...");
                } else {
                    app.ShowToast(err, Palette::VicePink);
                }
            }

            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.50f, 0.14f, 0.48f, 0.92f));
            if (ImGui::Button("Controls & FX [U]", ImVec2(156.0f, 38.0f))) {
                sfx.Play(SfxId::Click, 0.72f);
                overlayUi.ToggleOpen();
            }
            ImGui::PopStyleColor();
            if (!pcPort) {
                ImGui::SameLine();
                ImGui::BeginDisabled(ps5Wizard.IsBusy());
                if (ImGui::Button(ps5Wizard.IsBusy() ? "Testing..." : "Test PS5 Ping", ImVec2(124.0f, 38.0f))) {
                    sfx.Play(SfxId::Click, 0.70f);
                    ps5Wizard.StartConnectionTest(realGta6, [&](const std::string& m) { app.PushLog(m); });
                }
                ImGui::SameLine();
                if (ImGui::Button("5-Step Wizard", ImVec2(126.0f, 38.0f))) {
                    sfx.Play(SfxId::Click, 0.75f);
                    ps5Wizard.OpenWizard(app.BuildRealGta6Settings(), ps5Creds);
                }
                ImGui::EndDisabled();
            }
        }

        if (hasErr) {
            float errY = y + heroH - 140.0f;
            cdl->AddRectFilled(SPos(hx, errY), SPos(x + w - 16.0f, errY + 130.0f),
                               ColAlpha(ImVec4(0.32f, 0.06f, 0.09f, 0.92f), alpha), 7.0f);
            cdl->AddText(nullptr, 13.0f, SPos(hx + 10.0f, errY + 8.0f),
                         ColAlpha(ImVec4(1.0f, 0.56f, 0.56f, 1.0f), alpha),
                         st.error.c_str(), nullptr, w - 135.0f);
            ImGui::SetCursorPos(ImVec2(x + w - 98.0f, errY + 18.0f));
            if (ImGui::Button("Dismiss##rg6err", ImVec2(76.0f, 26.0f))) {
                realGta6.ClearError();
            }
        }

        y += heroH + 14.0f;
    }

    // =========================================================================
    // 2. TWO-COLUMN INLINE SETUP (LEFT) & STREAM QUALITY SETTINGS (RIGHT)
    // =========================================================================
    const float colGap = 16.0f;
    const float colW = (w - colGap) * 0.5f;
    const float panelH = 445.0f;

    // LEFT PANEL: PS5 Pairing & Engine Setup (Everything Inline!)
    {
        ImVec2 l0 = SPos(x, y), l1 = SPos(x + colW, y + panelH);
        cdl->AddRectFilled(l0, l1, ColAlpha(ImVec4(0.028f, 0.030f, 0.082f, 0.86f), alpha), 13.0f);
        cdl->AddRect(l0, l1, ColAlpha(kPs5Blue, 0.36f * alpha), 12.0f);

        float lx = x + 16.0f;
        float lw = colW - 32.0f;
        float ly = y + 12.0f;

        ImGui::PushFont(fonts.subtitle);
        cdl->AddText(SPos(lx, ly), ColAlpha(Palette::TextHi, alpha), "1. PS5 Setup & Local Pairing");
        ImGui::PopFont();
        ly += 28.0f;

        // 1A. Official chiaki-ng Engine Status
        ImGui::PushFont(fonts.mono);
        cdl->AddText(SPos(lx, ly), ColAlpha(Palette::TextMid, alpha), "ENGINE (OFFICIAL CHIAKI-NG v1.10.1)");
        ImGui::PopFont();
        ly += 18.0f;

        if (chiakiInstalled) {
            cdl->AddText(SPos(lx, ly + 4.0f), ColAlpha(Palette::Emerald, alpha),
                         "[READY] Official chiaki-ng v1.10.1 installed & SHA-256 verified.");
            ly += 28.0f;
        } else {
            ImGui::SetCursorPos(ImVec2(lx, ly));
            ImGui::BeginDisabled(ps5Wizard.IsBusy());
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.10f, 0.46f, 0.90f, 0.95f));
            if (ImGui::Button(ps5Wizard.IsBusy() ? "Downloading & Verifying..." : "Download Official chiaki-ng (~113 MB)", ImVec2(lw, 28.0f))) {
                ps5Wizard.StartDownloadChiaki([&](const std::string& m) { app.PushLog(m); });
            }
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
            ly += 32.0f;
            if (wizSnap.downloadProg > 0.0f && wizSnap.downloadProg < 1.0f) {
                ImGui::SetCursorPos(ImVec2(lx, ly));
                ImGui::ProgressBar(wizSnap.downloadProg, ImVec2(lw, 16.0f), wizSnap.downloadMsg.c_str());
                ly += 20.0f;
            }
            if (!wizSnap.downloadErr.empty()) {
                cdl->AddText(nullptr, 12.5f, SPos(lx, ly), ColAlpha(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), alpha),
                             wizSnap.downloadErr.c_str(), nullptr, lw);
                ly += 20.0f;
            }
        }

        // 1B. LAN Scan & PS5 IP
        ImGui::PushFont(fonts.mono);
        cdl->AddText(SPos(lx, ly), ColAlpha(Palette::TextMid, alpha), "PS5 LOCAL IP ADDRESS (SAME WI-FI / ETHERNET)");
        ImGui::PopFont();
        ly += 18.0f;

        ImGui::SetCursorPos(ImVec2(lx, ly));
        ImGui::SetNextItemWidth(lw - 196.0f);
        ImGui::InputTextWithHint("##rg6_ip_in", "e.g. 192.168.1.50", ps5Wizard.IpBuf(), ps5Wizard.IpBufSize());
        ImGui::SameLine();
        ImGui::BeginDisabled(ps5Wizard.IsBusy());
        if (ImGui::Button("Scan LAN", ImVec2(92.0f, 26.0f))) {
            ps5Wizard.StartLanScan([&](const std::string& m) { app.PushLog(m); });
        }
        ImGui::SameLine();
        if (ImGui::Button("Verify IP", ImVec2(88.0f, 26.0f))) {
            if (std::strlen(ps5Wizard.IpBuf()) >= 7) ps5Wizard.StartVerifyIp(ps5Wizard.IpBuf());
        }
        ImGui::EndDisabled();
        ly += 30.0f;

        if (!wizSnap.hosts.empty()) {
            for (size_t i = 0; i < std::min<size_t>(2, wizSnap.hosts.size()); ++i) {
                const auto& h = wizSnap.hosts[i];
                const char* pst = (h.state == Ps5PowerState::Ready) ? "Awake"
                                : (h.state == Ps5PowerState::Standby) ? "Rest Mode" : "Online";
                char hLbl[192];
                std::snprintf(hLbl, sizeof(hLbl), "Select: %s (%s) - %s · %.1fms##lh%zu",
                              h.hostName.c_str(), h.ip.c_str(), pst, h.rttMs, i);
                ImGui::SetCursorPos(ImVec2(lx, ly));
                if (ImGui::SmallButton(hLbl)) {
                    std::snprintf(ps5Wizard.IpBuf(), ps5Wizard.IpBufSize(), "%s", h.ip.c_str());
                }
                ly += 22.0f;
            }
        } else if (!wizSnap.scanError.empty()) {
            cdl->AddText(nullptr, 12.0f, SPos(lx, ly), ColAlpha(ImVec4(1.0f, 0.65f, 0.36f, 1.0f), alpha),
                         wizSnap.scanError.c_str(), nullptr, lw);
            ly += 30.0f;
        }
        ly += 6.0f;

        // 1C. Base64 PSN Account ID (NOT Password)
        ImGui::PushFont(fonts.mono);
        cdl->AddText(SPos(lx, ly), ColAlpha(Palette::TextMid, alpha), "BASE64 PSN ACCOUNT ID (NOT YOUR PASSWORD)");
        ImGui::PopFont();
        ly += 18.0f;

        ImGui::SetCursorPos(ImVec2(lx, ly));
        ImGui::SetNextItemWidth(lw - 134.0f);
        ImGui::InputTextWithHint("##rg6_acct_in", "12-char Base64 ID (ends with =)",
                                 ps5Wizard.AccountIdBuf(), ps5Wizard.AccountIdBufSize());
        ImGui::SameLine();
        if (ImGui::Button("ID Guide", ImVec2(126.0f, 26.0f))) {
            ShellExecuteA(nullptr, "open", kChiakiWikiAccountUrl, nullptr, nullptr, SW_SHOWNORMAL);
        }
        ly += 28.0f;

        std::array<uint8_t, 8> tmpAcct{};
        std::string tmpB64, acctErr;
        bool acctValid = ps5_codec::ValidatePsnAccountId(ps5Wizard.AccountIdBuf(), tmpAcct, tmpB64, acctErr);
        SecureZeroMemory(tmpAcct.data(), tmpAcct.size());
        if (std::strlen(ps5Wizard.AccountIdBuf()) > 0) {
            cdl->AddText(nullptr, 12.5f, SPos(lx, ly),
                         ColAlpha(acctValid ? Palette::Emerald : ImVec4(1.0f, 0.50f, 0.45f, 1.0f), alpha),
                         acctValid ? "Valid 8-byte Base64 PSN Account ID!" : acctErr.c_str(), nullptr, lw);
            ly += 20.0f;
        } else {
            ly += 6.0f;
        }

        // 1D. 8-Digit PS5 Pairing PIN
        ImGui::PushFont(fonts.mono);
        cdl->AddText(SPos(lx, ly), ColAlpha(Palette::TextMid, alpha), "8-DIGIT PIN (PS5 SETTINGS > REMOTE PLAY > LINK DEVICE)");
        ImGui::PopFont();
        ly += 18.0f;

        ImGui::SetCursorPos(ImVec2(lx, ly));
        ImGui::SetNextItemWidth(lw - 196.0f);
        ImGui::InputTextWithHint("##rg6_pin_in", "8-digit PIN", ps5Wizard.PinBuf(), ps5Wizard.PinBufSize(),
                                 ImGuiInputTextFlags_CharsDecimal);
        uint32_t parsedPin = 0;
        std::string pinErr;
        bool pinValid = ps5_codec::ValidatePin8(ps5Wizard.PinBuf(), parsedPin, pinErr);
        bool canPair = !ps5Wizard.IsBusy() && pinValid && acctValid && (std::strlen(ps5Wizard.IpBuf()) >= 7);

        ImGui::SameLine();
        ImGui::BeginDisabled(!canPair);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.08f, 0.58f, 0.34f, 0.96f));
        if (ImGui::Button(ps5Wizard.IsBusy() ? "Pairing..." : "Pair & Encrypt (DPAPI)", ImVec2(188.0f, 26.0f))) {
            ps5Wizard.StartPairPs5(realGta6, parsedPin, [&](const std::string& m) { app.PushLog(m); });
        }
        ImGui::PopStyleColor();
        ImGui::EndDisabled();
        ly += 32.0f;

        if (!wizSnap.pairStatus.empty()) {
            cdl->AddText(nullptr, 12.5f, SPos(lx, ly), ColAlpha(Palette::Emerald, alpha),
                         wizSnap.pairStatus.c_str(), nullptr, lw);
            ly += 26.0f;
        } else if (!wizSnap.pairErr.empty()) {
            cdl->AddText(nullptr, 12.5f, SPos(lx, ly), ColAlpha(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), alpha),
                         wizSnap.pairErr.c_str(), nullptr, lw);
            ly += 28.0f;
        }

        // Forget PS5 button at bottom of left card
        ImGui::SetCursorPos(ImVec2(lx, y + panelH - 40.0f));
        ImGui::BeginDisabled(!ps5Paired);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.56f, 0.14f, 0.20f, 0.90f));
        if (ImGui::Button("Forget PS5 & Wipe Encrypted Keys", ImVec2(246.0f, 28.0f))) {
            realGta6.ForgetPs5();
            ps5Wizard.ClearMessagesAfterForget();
            app.realGta6ReadyCache = false;
            sfx.Play(SfxId::Click, 0.70f);
            app.ShowToast("Wiped Windows DPAPI PS5 vault and temporary chiaki-ng registry keys.", kDevGold);
        }
        ImGui::PopStyleColor();
        ImGui::EndDisabled();
    }

    // RIGHT PANEL: Stream Quality, Display & Connection Test Report
    {
        float rx0 = x + colW + colGap;
        ImVec2 r0 = SPos(rx0, y), r1 = SPos(rx0 + colW, y + panelH);
        cdl->AddRectFilled(r0, r1, ColAlpha(ImVec4(0.028f, 0.030f, 0.082f, 0.86f), alpha), 13.0f);
        cdl->AddRect(r0, r1, ColAlpha(Palette::Cyan, 0.34f * alpha), 12.0f);

        float rx = rx0 + 16.0f;
        float rw = colW - 32.0f;
        float ry = y + 12.0f;

        ImGui::PushFont(fonts.subtitle);
        cdl->AddText(SPos(rx, ry), ColAlpha(Palette::TextHi, alpha), "2. Stream Quality & Display");
        ImGui::PopFont();
        ry += 32.0f;

        ImGui::SetCursorPos(ImVec2(rx, ry));
        ImGui::Text("Resolution:");
        ImGui::SameLine(rx + 108.0f);
        if (ImGui::RadioButton("1080p##tabr1", app.config.realGta6Res1080p)) { app.config.realGta6Res1080p = true; cfgChanged = true; }
        ImGui::SameLine();
        if (ImGui::RadioButton("720p##tabr2", !app.config.realGta6Res1080p)) { app.config.realGta6Res1080p = false; cfgChanged = true; }
        ry += 30.0f;

        ImGui::SetCursorPos(ImVec2(rx, ry));
        ImGui::Text("Frame Rate:");
        ImGui::SameLine(rx + 108.0f);
        if (ImGui::RadioButton("60 FPS##tabf60", app.config.realGta6Fps == 60)) { app.config.realGta6Fps = 60; cfgChanged = true; }
        ImGui::SameLine();
        if (ImGui::RadioButton("30 FPS##tabf30", app.config.realGta6Fps == 30)) { app.config.realGta6Fps = 30; cfgChanged = true; }
        ry += 30.0f;

        ImGui::SetCursorPos(ImVec2(rx, ry));
        ImGui::Text("Video Codec:");
        ImGui::SameLine(rx + 108.0f);
        if (ImGui::RadioButton("H.264 (Fastest)##tabc1", !app.config.realGta6UseHevc)) { app.config.realGta6UseHevc = false; cfgChanged = true; }
        ImGui::SameLine();
        if (ImGui::RadioButton("HEVC (H.265)##tabc2", app.config.realGta6UseHevc)) { app.config.realGta6UseHevc = true; cfgChanged = true; }
        ry += 34.0f;

        ImGui::SetCursorPos(ImVec2(rx, ry));
        ImGui::SetNextItemWidth(rw);
        if (ImGui::SliderInt("##tab_rg6_br", &app.config.realGta6BitrateMbps, 5, 50, "Stream Bitrate: %d Mbps")) {
            cfgChanged = true;
        }
        ry += 38.0f;

        ImGui::SetCursorPos(ImVec2(rx, ry));
        if (ImGui::Checkbox("Supersampled 1080p -> 720p (Lanczos Crisp)##tabss", &app.config.realGta6Supersample720p)) {
            cfgChanged = true;
            exeHost.SetSupersample720p(app.config.realGta6Supersample720p);
        }
        ry += 28.0f;

        ImGui::SetCursorPos(ImVec2(rx, ry));
        if (ImGui::Checkbox("Show Live Stream Stats HUD (Ping / Mbps / FPS)##tabst", &app.config.realGta6ShowStats)) {
            cfgChanged = true;
        }
        ry += 28.0f;

        ImGui::SetCursorPos(ImVec2(rx, ry));
        if (ImGui::Checkbox("Put PS5 into Rest Mode on Disconnect##tabsl", &app.config.realGta6SleepOnDisconnect)) {
            cfgChanged = true;
        }
        ry += 36.0f;

        // Connection Test Output / Engine Technical Info Box
        float infoH = (y + panelH) - ry - 14.0f;
        cdl->AddRectFilled(SPos(rx, ry), SPos(rx + rw, ry + infoH),
                           ColAlpha(ImVec4(0.022f, 0.036f, 0.072f, 0.92f), alpha), 9.0f);
        cdl->AddRect(SPos(rx, ry), SPos(rx + rw, ry + infoH),
                     ColAlpha(wizSnap.testSummary.empty() ? kPs5Blue : (wizSnap.testPassed ? Palette::Emerald : kDevGold), 0.36f * alpha), 9.0f);

        ImGui::PushFont(fonts.mono);
        if (!wizSnap.testSummary.empty()) {
            cdl->AddText(nullptr, 12.5f, SPos(rx + 12.0f, ry + 10.0f),
                         ColAlpha(wizSnap.testPassed ? Palette::Emerald : kDevGold, alpha),
                         wizSnap.testSummary.c_str(), nullptr, rw - 24.0f);
        } else {
            cdl->AddText(nullptr, 12.5f, SPos(rx + 12.0f, ry + 10.0f), ColAlpha(Palette::Cyan, 0.94f * alpha),
                         "RENDERER:  OpenGL + Auto HW Video Decode\n"
                         "           (Zero Vulkan crash or popup relaunch)\n"
                         "DISPLAY:   Embedded directly INSIDE Aetherix\n"
                         "           Press F11 anytime for Fullscreen\n"
                         "SECURITY:  Windows DPAPI Encrypted Vault\n"
                         "           (No PSN password ever stored)",
                         nullptr, rw - 24.0f);
        }
        ImGui::PopFont();
    }

    if (cfgChanged) {
        SaveConfig(app.config);
    }

    ps5Creds.SecureWipe();

    ImGui::EndChild();
    ImGui::PopStyleVar();
}

// ==================== TAB 4: SETTINGS & THEME STUDIO ====================
static void RenderConfigTab(AppState& app, const FontSet& fonts, SoundEngine& sfx,
                            SharedEmulatorState& shared, std::mutex& sharedMu,
                            RealGta6OverlayConfig& overlayCfg, EmbeddedViewportHost& viewportHost,
                            EmbeddedExeHost& exeHost, RealGta6Controller& realGta6,
                            DevTargetController& devCtrl, float areaX, float areaY, float areaW, float areaH, float alpha) {
    const SaasTheme& th = GetActiveTheme();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float padX = 28.0f;
    const float marginX = areaX + padX;
    const float contentW = std::max(560.0f, areaW - padX * 2.0f);
    const float topY = areaY + 18.0f + (1.0f - alpha) * 10.0f;

    ImGui::PushFont(fonts.title);
    dl->AddText(ImVec2(marginX, topY), ColAlpha(th.textPrimary, alpha), "Settings & Theme Studio");
    ImGui::PopFont();
    dl->AddText(nullptr, 13.5f, ImVec2(marginX, topY + 33.0f), ColAlpha(th.textSecondary, alpha),
                "Switch live SaaS themes instantly or customize RAGE graphics, console shells & PC enhancements.");

    DrawStatusPill(dl, ImVec2(marginX + contentW - 196.0f, topY + 6.0f),
                   (std::string("THEME: ") + th.name).c_str(), th.accentPrimary, alpha, true);

    const float scrollTop = topY + 62.0f;
    const float scrollH = std::max(340.0f, (areaY + areaH) - scrollTop - 14.0f);

    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    ImGui::SetCursorPos(ImVec2(marginX, scrollTop));
    ImGui::BeginChild("##settings_saas_scroll", ImVec2(contentW, scrollH), false);

    ImDrawList* cdl = ImGui::GetWindowDrawList();
    const ImVec2 winOrig = ImGui::GetWindowPos();
    const float scY = ImGui::GetScrollY();
    const float availW = std::max(540.0f, ImGui::GetContentRegionAvail().x - 10.0f);
    auto SPos = [&](float lx, float ly) { return ImVec2(winOrig.x + lx, winOrig.y + ly - scY); };

    // Connect using the same saved settings and embedded host as the PS5 tab.
    {
        const float panelH = 92.0f;
        DrawGlassCard(cdl, SPos(0.0f, 0.0f), SPos(availW, panelH), 14.0f,
                      ImVec4(0.95f, 0.16f, 0.20f, 1.0f), 0.18f, alpha, false);
        cdl->AddText(SPos(18.0f, 12.0f), ColAlpha(th.textPrimary, alpha), "PS5 Remote Play quick launch");
        cdl->AddText(nullptr, 12.5f, SPos(18.0f, 37.0f), ColAlpha(th.textSecondary, alpha),
                     "Connect with your saved PS5 pairing and stream settings.");
        ImGui::SetCursorPos(ImVec2(std::max(18.0f, availW - 240.0f), 25.0f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.70f, 0.07f, 0.10f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.90f, 0.12f, 0.16f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.52f, 0.04f, 0.07f, 1.0f));
        const bool busy = realGta6.IsConnecting() || realGta6.IsSessionActive();
        ImGui::BeginDisabled(busy);
        if (ImGui::Button("LAUNCH CHIAKI", ImVec2(220.0f, 42.0f))) {
            if (!realGta6.GetCredsCopy().IsComplete()) {
                app.ShowToast("Pair your PS5 in the Real GTA 6 tab first.", kDevGold);
            } else if (exeHost.IsActive()) {
                app.ShowToast("Close the current embedded session first.", kDevGold);
            } else {
            if (viewportHost.IsVisible()) viewportHost.Hide();
            ExpandWindowForViewport(g_hWnd);
            RECT vpRect = exeHost.GetViewportScreenRect(ActiveViewportTopOffset());
            std::string err;
            if (realGta6.StartDirectConnect(app.BuildRealGta6Settings(), vpRect, err)) {
                app.autoCrossPending = true;
                app.PushLog("[PS5] Settings quick launch: connecting with saved settings; Cross queued.");
                app.ShowToast("Connecting to PS5 inside Aetherix...", Palette::Emerald);
                sfx.Play(SfxId::Launch, 0.90f);
            } else app.ShowToast(err, Palette::VicePink);
            }
        }
        ImGui::EndDisabled();
        ImGui::PopStyleColor(3);
    }

    // ---- SECTION 1: LIVE SAAS THEME STUDIO (5 PRO THEMES) ----
    {
        const float studioH = 158.0f;
        ImVec2 st0 = SPos(0.0f, 104.0f), st1 = SPos(availW, 104.0f + studioH);
        DrawGlassCard(cdl, st0, st1, 14.0f, th.accentPrimary, 0.16f, alpha, false);
        ImGui::PushFont(fonts.bold);
        cdl->AddText(SPos(18.0f, 116.0f), ColAlpha(th.textPrimary, alpha), "Workspace Theme Studio");
        ImGui::PopFont();
        cdl->AddText(nullptr, 12.5f, SPos(210.0f, 118.0f), ColAlpha(th.textMuted, alpha),
                     "Instant live re-skinning across Workspace, [U] Control Center, PS5 Wizard & Starfield");

        RenderThemeStudioStrip(
            cdl, SPos(14.0f, 140.0f), availW - 28.0f, overlayCfg, sfx,
            [&](const std::string& m, ImVec4 c) { app.ShowToast(m, c); },
            fonts.bold, fonts.mono, alpha);
    }

    bool changed = false;
    const float gap = 18.0f;
    const float colW = (availW - gap) * 0.5f;
    const float cardsTopLocal = 276.0f;
    const float cardH = 446.0f;

    // Left Glass Panel: GTA V Graphics & Performance
    {
        ImVec2 p0 = SPos(0.0f, cardsTopLocal), p1 = SPos(colW, cardsTopLocal + cardH);
        DrawGlassCard(cdl, p0, p1, 14.0f, th.accentPrimary, 0.14f, alpha, false);

        float lx = 22.0f;
        float w = colW - 44.0f;
        float ly = cardsTopLocal + 18.0f;

        ImGui::PushFont(fonts.subtitle);
        cdl->AddText(SPos(lx, ly), ColAlpha(th.textPrimary, alpha), "GTA V Graphics & RAGE Engine");
        ImGui::PopFont();
        ly += 34.0f;

        ImGui::PushFont(fonts.mono);
        cdl->AddText(SPos(lx, ly), ColAlpha(th.textSecondary, alpha), "GRAPHICS PRESET");
        ImGui::PopFont();
        ly += 20.0f;

        float pw = (w - 24.0f) / 5.0f;
        ImGui::PushFont(fonts.mono);
        for (int i = 0; i < 5; ++i) {
            ImVec2 bpLocal(lx + i * (pw + 6.0f), ly);
            ImVec2 bp = SPos(bpLocal.x, bpLocal.y);
            ImGui::SetCursorPos(bpLocal);
            char id[24];
            std::snprintf(id, sizeof(id), "##pre_%d", i);
            if (ImGui::InvisibleButton(id, ImVec2(pw, 30.0f))) {
                app.config.preset = i;
                if (i >= 3) app.config.shadowsIndex = 3;
                changed = true;
                sfx.Play(SfxId::Click, 0.65f);
            }
            bool sel = (app.config.preset == i);
            bool foc = ImGui::IsItemFocused();
            cdl->AddRectFilled(bp, ImVec2(bp.x + pw, bp.y + 30.0f),
                               ColAlpha(sel ? ImVec4(th.accentPrimary.x, th.accentPrimary.y, th.accentPrimary.z, 0.28f) : th.surfaceSubtle, alpha), 7.0f);
            cdl->AddRect(bp, ImVec2(bp.x + pw, bp.y + 30.0f),
                         ColAlpha(foc ? th.accentSecondary : (sel ? th.accentPrimary : th.borderHairline), alpha), 7.0f, 0, foc ? 2.0f : 1.0f);
            ImVec2 ts = ImGui::CalcTextSize(kPresetNames[i]);
            cdl->AddText(ImVec2(bp.x + (pw - ts.x) * 0.5f, bp.y + (30.0f - ts.y) * 0.5f),
                         ColAlpha(sel ? th.textPrimary : th.textSecondary, alpha), kPresetNames[i]);
        }
        ImGui::PopFont();
        ly += 44.0f;

        ImGui::PushFont(fonts.mono);
        cdl->AddText(SPos(lx, ly), ColAlpha(th.textSecondary, alpha), "RENDER RESOLUTION");
        ImGui::PopFont();
        ly += 20.0f;
        ImGui::SetCursorPos(ImVec2(lx, ly));
        ImGui::SetNextItemWidth(w);
        if (ImGui::Combo("##res_combo", &app.config.resIndex, kResNames, 4)) {
            changed = true;
            sfx.Play(SfxId::Click, 0.60f);
        }
        ly += 50.0f;

        ImGui::PushFont(fonts.mono);
        cdl->AddText(SPos(lx, ly), ColAlpha(th.textSecondary, alpha), "FRAME RATE TARGET");
        cdl->AddText(SPos(lx + w * 0.52f, ly), ColAlpha(th.textSecondary, alpha), "CASCADE SHADOWS");
        ImGui::PopFont();
        ly += 20.0f;
        ImGui::SetCursorPos(ImVec2(lx, ly));
        ImGui::SetNextItemWidth(w * 0.48f);
        if (ImGui::Combo("##fps_combo", &app.config.fpsIndex, kFpsNames, 3)) {
            changed = true;
            sfx.Play(SfxId::Click, 0.60f);
        }
        ImGui::SetCursorPos(ImVec2(lx + w * 0.52f, ly));
        ImGui::SetNextItemWidth(w * 0.48f);
        if (ImGui::Combo("##shd_combo", &app.config.shadowsIndex, kShadowNames, 4)) {
            changed = true;
            sfx.Play(SfxId::Click, 0.60f);
        }
        ly += 54.0f;

        ImGui::PushFont(fonts.mono);
        char rdLbl[64];
        if (app.config.renderDistance < 0) std::snprintf(rdLbl, sizeof(rdLbl), "RENDER DISTANCE: ENGINE DEFAULT");
        else std::snprintf(rdLbl, sizeof(rdLbl), "RENDER DISTANCE: %d / 100", app.config.renderDistance);
        cdl->AddText(SPos(lx, ly), ColAlpha(th.textSecondary, alpha), rdLbl);
        ImGui::PopFont();
        ly += 20.0f;
        ImGui::SetCursorPos(ImVec2(lx, ly));
        ImGui::SetNextItemWidth(w - 92.0f);
        if (ImGui::SliderInt("##rd_slider", &app.config.renderDistance, -1, 100,
                             app.config.renderDistance < 0 ? "Default" : "%d%%")) {
            changed = true;
        }
        ImGui::SetCursorPos(ImVec2(lx + w - 82.0f, ly));
        if (ImGui::Button("RESET", ImVec2(82.0f, 36.0f))) {
            app.config.renderDistance = -1;
            changed = true;
            sfx.Play(SfxId::Click, 0.55f);
        }
        ly += 52.0f;

        ImGui::PushFont(fonts.mono);
        cdl->AddText(SPos(lx, ly), ColAlpha(th.textSecondary, alpha), "PC LAUNCH VIEWPORT");
        ImGui::PopFont();
        ly += 20.0f;
        ImGui::SetCursorPos(ImVec2(lx, ly));
        ImGui::SetNextItemWidth(w);
        if (ImGui::Combo("##vp_combo", &app.config.viewportMode, kViewportNames, 4)) {
            changed = true;
            sfx.Play(SfxId::Click, 0.60f);
        }
    }

    // Right Glass Panel: Console Shell + Real PC Enhancement Suite
    {
        float rx0 = colW + gap;
        ImVec2 p0 = SPos(rx0, cardsTopLocal), p1 = SPos(rx0 + colW, cardsTopLocal + cardH);
        DrawGlassCard(cdl, p0, p1, 14.0f, th.accentSecondary, 0.14f, alpha, false);

        float lx = rx0 + 22.0f;
        float w = colW - 44.0f;
        float ly = cardsTopLocal + 18.0f;

        ImGui::PushFont(fonts.subtitle);
        cdl->AddText(SPos(lx, ly), ColAlpha(th.textPrimary, alpha), "Console UI & PC Enhancements");
        ImGui::PopFont();
        ly += 34.0f;

        ImGui::PushFont(fonts.mono);
        cdl->AddText(SPos(lx, ly), ColAlpha(th.textSecondary, alpha), "ACTIVE CONSOLE DASHBOARD");
        ImGui::PopFont();
        ly += 20.0f;
        ImGui::SetCursorPos(ImVec2(lx, ly));
        ImGui::SetNextItemWidth(w);
        if (ImGui::Combo("##console_combo", &app.config.consoleTarget, kConsoleNames, 4)) {
            changed = true;
            sfx.Play(SfxId::Click, 0.65f);
        }
        ly += 50.0f;

        cdl->AddLine(SPos(lx, ly), SPos(lx + w, ly), ColAlpha(th.borderHairline, alpha));
        ly += 14.0f;

        ImGui::SetCursorPos(ImVec2(lx, ly));
        if (ImGui::Checkbox("Optimization Mode (Keep Same Visuals)", &app.config.optimizationMode)) {
            changed = true;
            sfx.Play(SfxId::Click, 0.60f);
        }
        ly += 26.0f;
        cdl->AddText(nullptr, 12.8f, SPos(lx + 26.0f, ly), ColAlpha(th.textMuted, alpha),
                     "Locks discrete high-perf GPU, clamps HiDPI fillrate & trims hidden PostFX.");
        ly += 26.0f;

        ImGui::SetCursorPos(ImVec2(lx, ly));
        if (ImGui::Checkbox("Motion Blur (Directional GPU Smoothing)", &app.config.motionBlur)) {
            changed = true;
            sfx.Play(SfxId::Click, 0.60f);
        }
        ly += 30.0f;

        ImGui::SetCursorPos(ImVec2(lx + 26.0f, ly));
        ImGui::SetNextItemWidth(w - 26.0f);
        if (ImGui::SliderInt("##mblur_str", &app.config.motionBlurStrength, 0, 100, "Blur Intensity: %d%%")) {
            changed = true;
        }
        ly += 40.0f;

        ImGui::SetCursorPos(ImVec2(lx, ly));
        ImGui::SetNextItemWidth(w - 86.0f);
        if (ImGui::SliderInt("##look_sens", &app.config.lookSensitivity, 20, 300, "GTA V Sensitivity: %d%%")) {
            changed = true;
        }
        ImGui::SetCursorPos(ImVec2(lx + w - 78.0f, ly));
        if (ImGui::Button("100%", ImVec2(78.0f, 36.0f))) {
            app.config.lookSensitivity = 100;
            changed = true;
            sfx.Play(SfxId::Click, 0.55f);
        }
        ly += 44.0f;

        ImGui::SetCursorPos(ImVec2(lx, ly));
        if (ImGui::Checkbox("Real Hardware Debug HUD (CPU / GPU / VRAM / FPS)", &app.config.showDebugHud)) {
            changed = true;
            sfx.Play(SfxId::Click, 0.60f);
        }
        ly += 32.0f;

        ImGui::SetCursorPos(ImVec2(lx, ly));
        if (ImGui::Checkbox("In-Game Cheat Menu Overlay (F2 / L3+R3)", &app.config.enableCheatMenu)) {
            changed = true;
            sfx.Play(SfxId::Click, 0.60f);
        }
        ly += 36.0f;

        cdl->AddRectFilled(SPos(lx, ly), SPos(lx + w, ly + 44.0f), ColAlpha(th.surfaceSubtle, alpha), 9.0f);
        cdl->AddRect(SPos(lx, ly), SPos(lx + w, ly + 44.0f), ColAlpha(th.borderHairline, alpha), 9.0f);
        cdl->AddText(nullptr, 12.5f, SPos(lx + 12.0f, ly + 8.0f), ColAlpha(th.textSecondary, 0.94f * alpha),
                     "Mouse & Controller sensitivity, Motion Blur & toggles sync live\nwith PS5/Xbox Settings and GTA V in-game drawer (F2 / L3+R3).",
                     nullptr, w - 24.0f);
    }

    ImGui::SetCursorPos(ImVec2(0.0f, cardsTopLocal + cardH + 14.0f));
    ImGui::Dummy(ImVec2(availW, 4.0f));


    if (changed) {
        SaveConfig(app.config);
        app.SyncToShared(shared, sharedMu);
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
}

// ==================== PUBLIC DEV MODE: CUSTOM GAME LIBRARY ====================
static void RenderCustomDevTab(AppState& app, const FontSet& fonts, SoundEngine& sfx,
                               EmbeddedViewportHost& viewportHost, EmbeddedExeHost& exeHost,
                               RealGta6Controller& realGta6, DevTargetController& devCtrl,
                               SharedEmulatorState& shared, std::mutex& sharedMu,
                               float areaX, float areaY, float areaW, float areaH, float alpha) {
    const float margin = 28.0f;
    const float availW = std::max(480.0f, areaW - margin * 2.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    ImGui::SetCursorPos(ImVec2(areaX + margin, areaY + 18.0f));
    ImGui::BeginChild("##custom_dev_scroll", ImVec2(availW, std::max(300.0f, areaH - 36.0f)), false);
    bool changed = false;
    ImGui::TextUnformatted("EMULATOR MODE");
    const char* modeLabels[] = { "PS5", "XBOX", "VICEOS", "DEV MODE" };
    for (int i = 0; i < 4; ++i) {
        if (i) ImGui::SameLine();
        if (i == 3) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.52f, 0.32f, 0.08f, 1.0f));
        if (ImGui::Button(modeLabels[i], ImVec2(100.0f, 34.0f)) && i < 3) {
            app.config.consoleTarget = i;
            SaveConfig(app.config);
            app.SyncToShared(shared, sharedMu);
            app.activeTab = 2;
            app.tabSlideAlpha = 0.0f;
        }
        if (i == 3) ImGui::PopStyleColor();
    }
    ImGui::Separator();
    // Accessible to every user, independently of the Foxxy-only developer suite.
    ImGui::Spacing();
    ImGui::PushFont(fonts.subtitle);
    ImGui::TextUnformatted("Dev Mode  /  Custom Game Library");
    ImGui::PopFont();
    if (ImGui::Checkbox("Enable Dev Mode", &app.config.customDevMode)) changed = true;
    ImGui::SameLine();
    if (ImGui::Checkbox("Enable All by default", &app.config.customEnableAll)) changed = true;
    ImGui::TextWrapped("Only run HTML and executables you trust. Native EXEs are not sandboxed; some games cannot be embedded.");
    if (app.config.customDevMode) {
        static const std::filesystem::path libraryPath = std::filesystem::path(GetConfigFilePath()).parent_path() / L"custom_games.txt";
        static std::vector<DevGame> games = LoadDevLibrary(libraryPath);
        static char name[128] = {};
        static char content[65536] = {};
        static int kind = 0;
        static int editing = -1;
        static bool enabled = true;
        static bool initialize = true;
        if (initialize) { enabled = app.config.customEnableAll; initialize = false; }
        const char* types[] = { "Web link", "HTML source", "Windows .exe" };
        ImGui::SetNextItemWidth(300.0f);
        ImGui::InputTextWithHint("Name", "Game name", name, sizeof(name));
        ImGui::SetNextItemWidth(220.0f);
        ImGui::Combo("Type", &kind, types, 3);
        if (kind == 1) {
            ImGui::TextUnformatted("HTML source (saved locally)");
            ImGui::InputTextMultiline("##custom_content", content, sizeof(content), ImVec2(-1, 120));
        } else {
            ImGui::SetNextItemWidth(std::max(300.0f, availW - 165.0f));
            ImGui::InputTextWithHint("##custom_content", kind == 0 ? "https://..." : "C:\\Games\\game.exe", content, sizeof(content));
            if (kind == 2) {
                ImGui::SameLine();
                if (ImGui::Button("Browse...")) {
                    std::string picked = PickCustomFileDialog(g_hWnd);
                    if (!picked.empty()) std::snprintf(content, sizeof(content), "%s", picked.c_str());
                }
            }
        }
        ImGui::Checkbox("Entry enabled", &enabled);
        if (ImGui::Button(editing >= 0 ? "Save changes" : "Add game", ImVec2(140, 32))) {
            std::string value(content), gameName(name);
            bool valid = !gameName.empty() && !value.empty();
            if (kind == 0) valid = valid && (value.rfind("https://", 0) == 0 || value.rfind("http://", 0) == 0);
            if (kind == 2) valid = valid && IsExeFilePath(value);
            if (!valid) app.ShowToast("Enter a name and a valid URL, HTML, or .exe path.", kDevGold);
            else if (editing < 0 && games.size() >= 256) app.ShowToast("Library limit reached.", kDevGold);
            else {
                DevGame g{gameName, kind, value, enabled};
                auto updated = games;
                if (editing >= 0 && editing < static_cast<int>(updated.size())) updated[editing] = std::move(g);
                else updated.push_back(std::move(g));
                if (SaveDevLibrary(libraryPath, updated)) {
                    games = std::move(updated); editing = -1; name[0] = content[0] = 0;
                    enabled = app.config.customEnableAll;
                    app.ShowToast("Game saved to your library.", Palette::Emerald);
                } else app.ShowToast("Could not save the game library.", Palette::VicePink);
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("New", ImVec2(90, 32))) {
            editing = -1; name[0] = content[0] = 0; kind = 0; enabled = app.config.customEnableAll;
        }
        ImGui::Spacing();
        ImGui::TextUnformatted("YOUR LIBRARY");
        ImGui::SameLine();
        if (ImGui::Button("Enable all games")) {
            auto updated = games;
            for (auto& game : updated) game.enabled = true;
            if (SaveDevLibrary(libraryPath, updated)) games = std::move(updated);
            else app.ShowToast("Could not save the game library.", Palette::VicePink);
        }
        for (size_t i = 0; i < games.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            DevGame& g = games[i];
            ImGui::Separator();
            // An automatically generated initial is used as the fallback logo.
            ImGui::TextColored(Palette::Cyan, "[%c]", g.name.empty() ? '?' : g.name[0]);
            ImGui::SameLine();
            ImGui::Text("%s  |  %s%s", g.name.c_str(), types[g.kind], g.enabled ? "" : "  |  disabled");
            ImGui::BeginDisabled(!g.enabled || app.launching);
            if (ImGui::Button("Play")) {
                if (realGta6.IsSessionActive() || realGta6.IsConnecting() || exeHost.IsActive()) {
                    app.ShowToast("Close the current embedded session first.", kDevGold);
                } else if (g.kind == 2) {
                    std::string err;
                    ExpandWindowForViewport(g_hWnd);
                    RECT rc{}; GetClientRect(g_hWnd, &rc);
                    RECT target = exeHost.GetViewportScreenRect(ActiveViewportTopOffset());
                    if (devCtrl.LaunchExeWithArgs(g.content, "", err, true, nullptr, true, &target, false)) {
                        viewportHost.Hide();
                        app.customExeSession = true;
                        exeHost.BeginAttach(&devCtrl, ActiveViewportTopOffset(), rc.right - rc.left, rc.bottom - rc.top, 0, false);
                        app.PushLog("[DEV MODE] Starting trusted native game: " + g.name);
                    } else app.ShowToast(err, Palette::VicePink);
                } else {
                    std::string url = g.content;
                    bool htmlOk = true;
                    if (g.kind == 1) {
                        auto htmlPath = libraryPath.parent_path() / L"custom_game.html";
                        std::ofstream out(htmlPath, std::ios::binary | std::ios::trunc);
                        out.write(g.content.data(), static_cast<std::streamsize>(g.content.size()));
                        out.close(); htmlOk = static_cast<bool>(out);
                        url = FileUrlFromUtf8Path(htmlPath.u8string());
                    }
                    if (!htmlOk) app.ShowToast("Could not write local HTML file.", Palette::VicePink);
                    else {
                        app.strictEmbeddedLaunch = true;
                        app.launchTargetUrl = url;
                        app.launchBannerTitle = "BOOTING CUSTOM GAME";
                        app.launchSubtitle = "Preparing your embedded workspace...";
                        app.launchAccent = Palette::Cyan;
                        app.launchProgress = 0.0f; app.launchDispatched = false; app.launching = true;
                        sfx.Play(SfxId::Launch, 0.85f);
                    }
                }
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Edit")) {
                editing = static_cast<int>(i); kind = g.kind; enabled = g.enabled;
                std::snprintf(name, sizeof(name), "%s", g.name.c_str());
                std::snprintf(content, sizeof(content), "%s", g.content.c_str());
            }
            ImGui::SameLine();
            if (ImGui::Button("Remove")) {
                auto updated = games; updated.erase(updated.begin() + i);
                if (SaveDevLibrary(libraryPath, updated)) { games = std::move(updated); editing = -1; }
                else app.ShowToast("Could not save the game library.", Palette::VicePink);
                ImGui::PopID(); break;
            }
            ImGui::PopID();
        }
    }

    if (changed) SaveConfig(app.config);
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

static void RenderSupermarketTab(AppState& app, const FontSet& fonts, SoundEngine& sfx,
                                 LocalHttpServer& server, EmbeddedExeHost& exeHost,
                                 RealGta6Controller& realGta6,
                                 float areaX, float areaY, float areaW, float alpha) {
    const SaasTheme& th = GetActiveTheme();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float x = areaX + 28.0f, y = areaY + 28.0f;
    const float width = std::max(500.0f, areaW - 56.0f);
    DrawGlassCard(dl, ImVec2(x, y), ImVec2(x + width, y + 240.0f), 16.0f, Palette::VicePink, 0.3f, alpha, false);
    ImGui::PushFont(fonts.title);
    dl->AddText(ImVec2(x + 22.0f, y + 22.0f), ColAlpha(th.textPrimary, alpha), "Supermarket Simulator on Fire");
    ImGui::PopFont();
    dl->AddText(nullptr, 14.0f, ImVec2(x + 22.0f, y + 72.0f), ColAlpha(th.textSecondary, alpha),
                "Open-source 3D shop simulator by semenseredenko00-netizen (MIT).", nullptr, width - 44.0f);
    dl->AddText(nullptr, 13.0f, ImVec2(x + 22.0f, y + 98.0f), ColAlpha(th.textMuted, alpha),
                "WASD + mouse or controller sticks to move and look. E / Cross to interact.", nullptr, width - 44.0f);
    ImGui::SetCursorPos(ImVec2(x + 22.0f, y + 150.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.12f, 0.19f, 1.0f));
    ImGui::BeginDisabled(app.launching);
    if (ImGui::Button("PLAY SUPERMARKET", ImVec2(240.0f, 44.0f))) {
        if (!server.IsRunning()) app.ShowToast("Local server is unavailable.", Palette::VicePink);
        else if (realGta6.IsSessionActive() || realGta6.IsConnecting() || exeHost.IsActive())
            app.ShowToast("Close the current embedded session first.", kDevGold);
        else {
            app.strictEmbeddedLaunch = true;
            app.launchTargetUrl = server.BaseUrl() + "/vbx/supermarket_menu_v2.html";
            app.launchBannerTitle = "SUPERMARKET SIMULATOR";
            app.launchSubtitle = "Loading the open-source 3D shop simulator...";
            app.launchAccent = Palette::VicePink;
            app.launchProgress = 0.0f; app.launchDispatched = false; app.launching = true;
            sfx.Play(SfxId::Launch, 0.85f);
        }
    }
    ImGui::EndDisabled();
    ImGui::PopStyleColor();
}

// ==================== TAB 5: SAAS SYSTEM & DIAGNOSTIC LOGS ====================
static void RenderLogTab(AppState& app, const FontSet& fonts, SoundEngine& sfx,
                         float areaX, float areaY, float areaW, float areaH, float alpha) {
    const SaasTheme& th = GetActiveTheme();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float padX = 28.0f;
    const float marginX = areaX + padX;
    const float contentW = std::max(560.0f, areaW - padX * 2.0f);
    const float topY = areaY + 18.0f + (1.0f - alpha) * 10.0f;

    ImGui::PushFont(fonts.title);
    dl->AddText(ImVec2(marginX, topY), ColAlpha(th.textPrimary, alpha), "System Logs");
    ImGui::PopFont();
    dl->AddText(nullptr, 13.5f, ImVec2(marginX, topY + 33.0f), ColAlpha(th.textSecondary, alpha),
                "Real-time hypervisor telemetry, PS5 Remote Play events, 500 Hz KBM bridge & local proxy diagnostics.");

    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);

    // Top-right action buttons: Clear & Copy Log
    ImGui::SetCursorPos(ImVec2(marginX + contentW - 224.0f, topY + 6.0f));
    if (ImGui::Button("Clear", ImVec2(92.0f, 34.0f))) {
        app.logs.clear();
        app.PushLog("[HYPERVISOR] Log buffer cleared by operator");
        sfx.Play(SfxId::Click, 0.65f);
    }
    ImGui::SetCursorPos(ImVec2(marginX + contentW - 122.0f, topY + 6.0f));
    if (ImGui::Button("Copy Log", ImVec2(122.0f, 34.0f))) {
        std::string all;
        for (const auto& l : app.logs) all += l + "\n";
        ImGui::SetClipboardText(all.c_str());
        sfx.Play(SfxId::Click, 0.70f);
        app.ShowToast("System log copied to clipboard.", th.success);
    }

    // Filter Chips + Live Search Input Toolbar
    const float barY = topY + 62.0f;
    static const char* kLogCats[6] = { "ALL", "AUTH", "REALGTA6", "KBM", "HTTP", "DEV" };
    float fx = marginX;
    ImGui::PushFont(fonts.mono);
    for (int i = 0; i < 6; ++i) {
        ImVec2 ts = ImGui::CalcTextSize(kLogCats[i]);
        float cw = ts.x + 20.0f;
        ImVec2 cp(fx, barY);
        ImGui::SetCursorPos(cp);
        char fid[24];
        std::snprintf(fid, sizeof(fid), "##log_flt_%d", i);
        if (ImGui::InvisibleButton(fid, ImVec2(cw, 30.0f))) {
            app.logFilterIdx = i;
            sfx.Play(SfxId::Click, 0.60f);
        }
        bool sel = (app.logFilterIdx == i);
        bool hov = ImGui::IsItemHovered();
        dl->AddRectFilled(cp, ImVec2(cp.x + cw, cp.y + 30.0f),
                          ColAlpha(sel ? ImVec4(th.accentPrimary.x, th.accentPrimary.y, th.accentPrimary.z, 0.24f)
                                       : (hov ? th.surfaceRaised : th.surfaceBase), alpha), 7.0f);
        dl->AddRect(cp, ImVec2(cp.x + cw, cp.y + 30.0f),
                    ColAlpha(sel ? th.accentPrimary : th.borderHairline, (sel ? 0.85f : 1.0f) * alpha), 7.0f);
        dl->AddText(ImVec2(cp.x + 10.0f, cp.y + (30.0f - ts.y) * 0.5f),
                    ColAlpha(sel ? th.textPrimary : th.textSecondary, alpha), kLogCats[i]);
        fx += cw + 6.0f;
    }
    ImGui::PopFont();

    // Search input aligned to right of filter bar
    float searchW = std::min(240.0f, std::max(140.0f, (marginX + contentW) - fx - 12.0f));
    ImGui::SetCursorPos(ImVec2(marginX + contentW - searchW, barY - 2.0f));
    ImGui::SetNextItemWidth(searchW);
    ImGui::InputTextWithHint("##log_search", "Filter logs...", app.logSearchBuf, sizeof(app.logSearchBuf));

    const float boxTop = barY + 42.0f;
    const float boxH = std::max(300.0f, (areaY + areaH) - boxTop - 16.0f);
    ImVec2 p0(marginX, boxTop), p1(marginX + contentW, boxTop + boxH);
    DrawGlassCard(dl, p0, p1, 13.0f, th.accentSecondary, 0.12f, alpha, false);

    // Lowercase search query helper
    std::string qLower(app.logSearchBuf);
    for (char& ch : qLower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    const char* catNeedle = (app.logFilterIdx == 1) ? "[AUTH]"
                          : (app.logFilterIdx == 2) ? "[REALGTA6]"
                          : (app.logFilterIdx == 3) ? "[KBM]"
                          : (app.logFilterIdx == 4) ? "[HTTP]"
                          : (app.logFilterIdx == 5) ? "[DEV]" : nullptr;

    ImGui::SetCursorPos(ImVec2(p0.x + 16.0f, p0.y + 14.0f));
    ImGui::BeginChild("##log_scroll", ImVec2(contentW - 32.0f, boxH - 28.0f), false);
    ImGui::PushFont(fonts.mono);
    int shown = 0;
    for (const auto& line : app.logs) {
        if (catNeedle && line.find(catNeedle) == std::string::npos) continue;
        if (!qLower.empty()) {
            std::string low = line;
            for (char& ch : low) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (low.find(qLower) == std::string::npos) continue;
        }
        ImVec4 col = th.textSecondary;
        if (line.find("[AUTH]") != std::string::npos || line.find("[LAUNCH]") != std::string::npos) col = th.success;
        else if (line.find("[DEV]") != std::string::npos) col = kDevGold;
        else if (line.find("[REALGTA6]") != std::string::npos || line.find("[KBM]") != std::string::npos) col = th.accentPrimary;
        else if (line.find("[HTTP]") != std::string::npos || line.find("[CONSOLE]") != std::string::npos) col = th.accentSecondary;
        else if (line.find("ERROR") != std::string::npos || line.find("WARNING") != std::string::npos) col = th.warning;
        ImGui::TextColored(col, "%s", line.c_str());
        ++shown;
    }
    if (shown == 0) {
        ImGui::TextColored(th.textMuted, "No diagnostic log entries match the active filter.");
    }
    ImGui::PopFont();
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

// ==================== TAB 6: FOXXY SECRET DEVELOPER SUITE ====================
static void RenderDeveloperTab(AppState& app, const FontSet& fonts, SoundEngine& sfx,
                               ParticleSystem& particles, LocalHttpServer& server,
                               SharedEmulatorState& shared, std::mutex& sharedMu,
                               DevTargetController& devCtrl, EmbeddedExeHost& exeHost,
                               RealGta6Controller& realGta6,
                               RealGta6OverlayConfig& overlayCfg,
                               float areaX, float areaY, float areaW, float areaH, float dt, float alpha) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float padX = 28.0f;
    const float marginX = areaX + padX;
    const float contentW = std::max(560.0f, areaW - padX * 2.0f);
    const float winH = areaY + areaH;
    const float topY = areaY + 16.0f + (1.0f - alpha) * 10.0f;

    ImGui::PushFont(fonts.mono);
    dl->AddText(ImVec2(marginX, topY), ColAlpha(kDevGold, 0.95f * alpha),
                "FOXXY DEVELOPER ACCESS  ·  FITANYEXE IN-GUI .EXE  ·  DEV OVERLAY & FAKE FPS LIMITER");
    ImGui::PopFont();

    ImGui::PushFont(fonts.title);
    dl->AddText(ImVec2(marginX, topY + 17.0f), ColAlpha(Palette::TextHi, alpha), "Developer Settings");
    ImGui::PopFont();

    const float boxTop = topY + 52.0f;
    const float boxH = std::max(440.0f, winH - boxTop - 14.0f);
    ImVec2 p0(marginX, boxTop), p1(marginX + contentW, boxTop + boxH);
    DrawGlassCard(dl, p0, p1, 16.0f, app.config.devFitAnyExe ? Palette::VicePink : kDevGold, 0.30f, alpha, false);

    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    ImGui::SetCursorPos(ImVec2(p0.x + 12.0f, p0.y + 10.0f));
    ImGui::BeginChild("##dev_tab_scroll", ImVec2(contentW - 24.0f, boxH - 20.0f), false);

    ImDrawList* cdl = ImGui::GetWindowDrawList();
    const ImVec2 winOrig = ImGui::GetWindowPos();
    const float scrollY = ImGui::GetScrollY();
    const float x = 10.0f;
    const float w = std::max(600.0f, ImGui::GetContentRegionAvail().x - 20.0f);
    float y = 6.0f;

    auto SPos = [&](float lx, float ly) {
        return ImVec2(winOrig.x + lx, winOrig.y + ly - scrollY);
    };

    const bool hasExe = IsExeFilePath(app.config.devGta6ExePath);
    const DevTargetStatus devSt = devCtrl.GetStatus();

    DrawStatusPill(cdl, SPos(x, y), "OPERATOR: FOXXY  ·  ROOT DEVKIT", kDevGold, alpha, true);
    if (app.config.devFitAnyExe && hasExe) {
        DrawStatusPill(cdl, SPos(x + 264.0f, y), "FITANYEXE: ARMED (INTRO .MP4 + IN-GUI .EXE)", Palette::VicePink, alpha, true);
    } else if (hasExe) {
        DrawStatusPill(cdl, SPos(x + 264.0f, y), ".EXE TARGET ARMED (OVERLAY + FPS CAP READY)", Palette::Emerald, alpha, true);
    }
    y += 32.0f;

    bool devChanged = false;

    // =========================================================================
    // 1. FITANYEXE CARD — Play GTA VI Intro .MP4 -> Embed Any .EXE Inside ViceBox X GUI!
    // =========================================================================
    {
        const float fitCardH = 90.0f;
        ImVec2 e0 = SPos(x, y), e1 = SPos(x + w, y + fitCardH);
        cdl->AddRectFilled(e0, e1, ColAlpha(ImVec4(0.14f, 0.05f, 0.12f, 0.72f), alpha), 11.0f);
        cdl->AddRect(e0, e1, ColAlpha(app.config.devFitAnyExe ? Palette::VicePink : ImVec4(1, 1, 1, 0.16f), 0.72f * alpha), 11.0f, 0, 1.3f);

        float ex = x + 14.0f, ey = y + 10.0f;
        ImGui::SetCursorPos(ImVec2(ex, ey));
        if (ImGui::Checkbox("fitanyexe  —  Play GTA VI Intro .MP4 + Load Selected .EXE Inside Aetherix GUI", &app.config.devFitAnyExe)) {
            if (app.config.devFitAnyExe) app.config.devGta6Enabled = true;
            devChanged = true;
            sfx.Play(SfxId::Click, 0.80f);
            app.PushLog(std::string("[DEV] fitanyexe ") + (app.config.devFitAnyExe ? "ENABLED (GTA VI .mp4 intro -> in-GUI embedded .exe)" : "DISABLED"));
            app.ShowToast(app.config.devFitAnyExe
                              ? "fitanyexe ENABLED! GTA VI plays the intro .mp4 first, then embeds your .exe INSIDE Aetherix."
                              : "fitanyexe disabled. Selected .exe will launch in its normal external window.",
                          Palette::VicePink);
        }

        const float stripY = ey + 34.0f;
        cdl->AddRectFilled(SPos(ex, stripY), SPos(x + w - 14.0f, stripY + 36.0f),
                           ColAlpha(ImVec4(0.03f, 0.05f, 0.10f, 0.86f), alpha), 8.0f);
        cdl->AddRect(SPos(ex, stripY), SPos(x + w - 14.0f, stripY + 36.0f),
                     ColAlpha(app.config.devFitAnyExe ? Palette::VicePink : Palette::Cyan, 0.34f * alpha), 8.0f);

        const char* fitDesc = app.config.devFitAnyExe
            ? "ACTIVE: Plays embedded GTA VI intro .mp4 first -> captures target .exe -> strips titlebar/borders/menu/taskbar -> embeds directly inside Aetherix."
            : "OFF: Enable fitanyexe to play the GTA VI intro .mp4 first and host your selected .exe directly inside Aetherix without showing its external GUI frame.";
        ImGui::PushFont(fonts.mono);
        cdl->AddText(SPos(ex + 12.0f, stripY + 10.0f),
                     ColAlpha(app.config.devFitAnyExe ? Palette::TextHi : Palette::Cyan, alpha), fitDesc);
        ImGui::PopFont();
        y += fitCardH + 10.0f;
    }

    // 2. Toggle Custom .EXE GTA VI Emulation + File Picker
    ImGui::SetCursorPos(ImVec2(x, y));
    if (ImGui::Checkbox("Enable Custom GTA VI .EXE Emulation", &app.config.devGta6Enabled)) {
        devChanged = true;
        sfx.Play(SfxId::Click, 0.75f);
        app.PushLog(std::string("[DEV] GTA VI Dev Override ") + (app.config.devGta6Enabled ? "ENABLED" : "DISABLED"));
        app.ShowToast(app.config.devGta6Enabled ? "GTA VI Emulation ENABLED for Foxxy!" : "GTA VI Emulation disabled.", kDevGold);
    }
    y += 30.0f;

    float pathBoxW = w - 274.0f;
    ImGui::SetCursorPos(ImVec2(x, y + 2.0f));
    ImGui::SetNextItemWidth(pathBoxW);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    if (ImGui::InputTextWithHint("##dev_path_inp", "Browse any Windows .exe (for fitanyexe In-GUI Embed + Dev Overlay + FPS Cap) or any other file",
                                 app.devPathBuf, sizeof(app.devPathBuf))) {
        app.config.devGta6ExePath = app.devPathBuf;
        devChanged = true;
    }
    ImGui::PopStyleVar();

    ImGui::SetCursorPos(ImVec2(x + pathBoxW + 12.0f, y));
    ImGui::PushFont(fonts.bold);
    bool browseClick = DrawNeonButton("##dev_browse", "BROWSE FILE...", ImVec2(172.0f, 38.0f),
                                      kDevGoldDk, kDevGold, app.btnDevBrowseHover, dt, sfx, false, alpha);
    ImGui::PopFont();
    if (browseClick) {
        std::string picked = PickCustomFileDialog(g_hWnd);
        if (!picked.empty()) {
            app.config.devGta6ExePath = picked;
            std::snprintf(app.devPathBuf, sizeof(app.devPathBuf), "%s", picked.c_str());
            app.config.devGta6Enabled = true;
            devChanged = true;
            app.PushLog("[DEV] Bound GTA VI custom target file: " + picked);
            app.ShowToast(IsExeFilePath(picked)
                              ? (app.config.devFitAnyExe
                                     ? "Selected .EXE! fitanyexe will play GTA VI intro .mp4 & embed it inside Aetherix."
                                     : "Selected .EXE! Full Dev Overlay & Fake FPS Limiter armed on launch.")
                              : "Selected GTA VI target file! Launch it from inside the PS5 or Xbox UI.",
                          kDevGold);
        }
    }

    ImGui::SetCursorPos(ImVec2(x + pathBoxW + 192.0f, y));
    if (ImGui::Button("CLEAR", ImVec2(82.0f, 38.0f))) {
        app.config.devGta6ExePath.clear();
        app.devPathBuf[0] = '\0';
        devChanged = true;
        sfx.Play(SfxId::Click, 0.60f);
    }
    y += 48.0f;

    // 3. Two-Column DevKit Controls: Full-Screen Dev Overlay (Left) + Fake FPS Limiter (Right)
    float halfGap = 16.0f;
    float halfW = (w - halfGap) * 0.5f;
    float panelH = 136.0f;

    // Left Sub-Card: In-Window GTA VI Dev Overlay (Strictly Inside ViceBox X!)
    {
        ImVec2 c0 = SPos(x, y), c1 = SPos(x + halfW, y + panelH);
        cdl->AddRectFilled(c0, c1, ColAlpha(ImVec4(0.05f, 0.08f, 0.14f, 0.78f), alpha), 10.0f);
        cdl->AddRect(c0, c1, ColAlpha(Palette::Cyan, 0.36f * alpha), 10.0f);

        float cx = x + 14.0f, cy = y + 10.0f;
        ImGui::SetCursorPos(ImVec2(cx, cy));
        if (ImGui::Checkbox("In-Window Rockstar GTA 6 Dev Overlay (Inside Aetherix)", &overlayCfg.inWindowDevOverlay)) {
            app.config.devFullOverlay = false; // Never spawn fullscreen monitor overlay!
            devChanged = true;
            overlayCfg.Save();
            sfx.Play(SfxId::Click, 0.70f);
            app.PushLog(std::string("[DEV] In-Window Rockstar GTA 6 Dev Overlay ") + (overlayCfg.inWindowDevOverlay ? "ON" : "OFF"));
        }
        cy += 32.0f;
        cdl->AddText(nullptr, 13.0f, SPos(cx, cy), ColAlpha(Palette::TextMid, 0.94f * alpha),
                     "Customizable 8-module Rockstar Americas_1 / RAGE 9 DevKit HUD strictly\n"
                     "INSIDE Aetherix (jet-black RAGE 9 live console ON by default).\n"
                     "Press [F10] to toggle or [U] -> Dev Overlay Studio to customize.",
                     nullptr, halfW - 28.0f);
    }

    // Right Sub-Card: Fake FPS Limiter (Works on Real GTA 6 & Embedded .EXE!)
    {
        ImVec2 c0 = SPos(x + halfW + halfGap, y), c1 = SPos(x + halfW + halfGap + halfW, y + panelH);
        cdl->AddRectFilled(c0, c1, ColAlpha(ImVec4(0.10f, 0.07f, 0.02f, 0.72f), alpha), 10.0f);
        cdl->AddRect(c0, c1, ColAlpha(app.config.devFakeFpsEnabled ? kDevGold : ImVec4(1, 1, 1, 0.14f), 0.55f * alpha), 10.0f);

        float cx = x + halfW + halfGap + 14.0f, cy = y + 10.0f;
        ImGui::SetCursorPos(ImVec2(cx, cy));
        if (ImGui::Checkbox("Fake FPS Limiter (Real GTA 6 + Target .EXE)", &app.config.devFakeFpsEnabled)) {
            overlayCfg.fakeFpsEnabled = app.config.devFakeFpsEnabled;
            overlayCfg.Save();
            devChanged = true;
            sfx.Play(SfxId::Click, 0.70f);
            app.PushLog(std::string("[DEV] Fake FPS Cap ") +
                        (app.config.devFakeFpsEnabled ? ("ENABLED (" + std::to_string(app.config.devFakeFpsLimit) + " FPS max)") : "DISABLED"));
        }
        cy += 32.0f;

        ImGui::BeginDisabled(!app.config.devFakeFpsEnabled);
        ImGui::SetCursorPos(ImVec2(cx, cy));
        ImGui::SetNextItemWidth(halfW - 28.0f);
        if (ImGui::SliderInt("##dev_fake_fps", &app.config.devFakeFpsLimit, 5, 144, "Max Cap: %d FPS")) {
            overlayCfg.fakeFpsTarget = app.config.devFakeFpsLimit;
            overlayCfg.Save();
            devChanged = true;
        }
        cy += 38.0f;

        static const int kCaps[] = { 10, 15, 24, 30, 45, 60 };
        float btnGap = 6.0f;
        float btnW = (halfW - 28.0f - btnGap * 5.0f) / 6.0f;
        ImGui::PushFont(fonts.mono);
        for (int i = 0; i < 6; ++i) {
            ImGui::SetCursorPos(ImVec2(cx + i * (btnW + btnGap), cy));
            char bLbl[16];
            std::snprintf(bLbl, sizeof(bLbl), "%d##cap", kCaps[i]);
            if (ImGui::Button(bLbl, ImVec2(btnW, 26.0f))) {
                app.config.devFakeFpsLimit = kCaps[i];
                overlayCfg.fakeFpsTarget = kCaps[i];
                overlayCfg.Save();
                devChanged = true;
                sfx.Play(SfxId::Click, 0.55f);
            }
        }
        ImGui::PopFont();
        ImGui::EndDisabled();
    }
    y += panelH + 12.0f;

    if (devChanged) {
        app.config.devFullOverlay = false; // Dev overlays stay strictly INSIDE ViceBox X!
        SaveConfig(app.config);
        app.SyncToShared(shared, sharedMu);
        devCtrl.UpdateSettings(false, app.config.devFakeFpsEnabled, app.config.devFakeFpsLimit);
    }

    // 4. Live Status Strip
    if (exeHost.IsActive() && !realGta6.IsSessionActive()) {
        cdl->AddRectFilled(SPos(x, y), SPos(x + w, y + 46.0f),
                           ColAlpha(ImVec4(0.16f, 0.04f, 0.14f, 0.78f), alpha), 10.0f);
        cdl->AddRect(SPos(x, y), SPos(x + w, y + 46.0f),
                     ColAlpha(Palette::VicePink, 0.75f * alpha), 10.0f);
        char runLine[256];
        std::snprintf(runLine, sizeof(runLine),
                      "FITANYEXE ACTIVE: %s  ·  CHROME STRIPPED  ·  EMBEDDED INSIDE VICEBOX X VIEWPORT",
                      exeHost.ExeName().c_str());
        ImGui::PushFont(fonts.mono);
        cdl->AddText(SPos(x + 14.0f, y + 15.0f), ColAlpha(Palette::TextHi, alpha), runLine);
        ImGui::PopFont();

        ImGui::SetCursorPos(ImVec2(x + w - 188.0f, y + 7.0f));
        if (ImGui::Button("STOP EMBEDDED .EXE", ImVec2(176.0f, 32.0f))) {
            exeHost.Stop();
            {
                std::lock_guard<std::mutex> lk(sharedMu);
                shared.fitExeState = "idle";
            }
            sfx.Play(SfxId::Click, 0.70f);
            app.ShowToast("Stopped embedded .exe cleanly.", Palette::VicePink);
        }
    } else if (devSt.running) {
        cdl->AddRectFilled(SPos(x, y), SPos(x + w, y + 46.0f),
                           ColAlpha(ImVec4(0.05f, 0.16f, 0.10f, 0.72f), alpha), 10.0f);
        cdl->AddRect(SPos(x, y), SPos(x + w, y + 46.0f), ColAlpha(Palette::Emerald, 0.65f * alpha), 10.0f);
        char runLine[256];
        std::string capLabel = devSt.fakeFpsActive ? (std::to_string(devSt.fakeFpsLimit) + " MAX") : "OFF";
        std::snprintf(runLine, sizeof(runLine),
                      "ACTIVE TARGET: %s (PID %lu)  ·  OVERLAY: %s  ·  FPS CAP: %s",
                      devSt.exeName.c_str(), static_cast<unsigned long>(devSt.pid),
                      devSt.overlayVisible ? "FULLSCREEN ON" : "HIDDEN",
                      capLabel.c_str());
        ImGui::PushFont(fonts.mono);
        cdl->AddText(SPos(x + 14.0f, y + 15.0f), ColAlpha(Palette::TextHi, alpha), runLine);
        ImGui::PopFont();

        ImGui::SetCursorPos(ImVec2(x + w - 188.0f, y + 7.0f));
        if (ImGui::Button("DETACH OVERLAY / CAP", ImVec2(176.0f, 32.0f))) {
            devCtrl.StopSession();
            sfx.Play(SfxId::Click, 0.70f);
            app.ShowToast("Detached Dev Overlay & resumed target .exe cleanly.", Palette::Cyan);
        }
    } else {
        cdl->AddRectFilled(SPos(x, y), SPos(x + w, y + 46.0f),
                           ColAlpha(ImVec4(0.14f, 0.10f, 0.03f, 0.55f), alpha), 10.0f);
        cdl->AddRect(SPos(x, y), SPos(x + w, y + 46.0f),
                     ColAlpha(app.config.devFitAnyExe ? Palette::VicePink : kDevGold, 0.42f * alpha), 10.0f);
        cdl->AddText(nullptr, 13.0f, SPos(x + 14.0f, y + 8.0f), ColAlpha(Palette::TextHi, 0.92f * alpha),
                     app.config.devFitAnyExe
                         ? "FITANYEXE ARMED: Pressing Play on GTA VI inside PS5/Xbox/ViceOS (or below) plays the embedded GTA VI\n"
                           ".mp4 intro first, then embeds your selected .exe directly INSIDE Aetherix without showing its external GUI."
                         : "CONSOLE-UI LAUNCH RULE: Selected file launches when you press Play on Grand Theft Auto VI inside PS5, Xbox,\n"
                           "or ViceOS UI. (For real PS5 Remote Play, use the dedicated 'REAL GTA 6' tab in the top bar!)",
                     nullptr, w - 28.0f);
    }
    y += 56.0f;

    // 5. Action Buttons: Direct fitanyexe Launch + Console UI Mount + ALL Mode
    const int devCt = std::max(0, std::min(3, app.config.consoleTarget));
    const bool fitReady = app.config.devFitAnyExe && hasExe;
    const bool consoleGta6Ready = (app.config.devGta6Enabled || app.config.devFitAnyExe) && !app.config.devGta6ExePath.empty();
    float curBtnX = x;
    if (app.config.devFitAnyExe) {
        ImGui::SetCursorPos(ImVec2(curBtnX, y));
        ImVec2 bFitC{};
        ImGui::PushFont(fonts.bold);
        bool launchFit = !app.launching && DrawNeonButton(
            "##dev_launch_fitexe", "LAUNCH FITANYEXE (.MP4 + .EXE)",
            ImVec2(304.0f, 42.0f), ImVec4(0.68f, 0.12f, 0.42f, 1.0f), Palette::VicePink,
            app.btnDevLaunchHover, dt, sfx, !fitReady, alpha, &bFitC);
        ImGui::PopFont();
        if (launchFit) {
            if (!fitReady) {
                app.ShowToast("Pick a Windows .exe file above to launch with fitanyexe!", kDevGold);
            } else {
                TriggerConsoleLaunch(app, server, shared, sharedMu, sfx, particles, bFitC, "gta6", false, true);
            }
        }
        curBtnX += 318.0f;
    }

    char devBootLbl[80];
    std::snprintf(devBootLbl, sizeof(devBootLbl), "OPEN %s UI  (GTA VI MOUNTED)", GetConsoleTag(devCt));
    ImGui::SetCursorPos(ImVec2(curBtnX, y));
    ImVec2 bCenter{};
    ImGui::PushFont(fonts.bold);
    bool bootDevConsole = !app.launching && DrawNeonButton(
        "##dev_boot_console", devBootLbl,
        ImVec2(app.config.devFitAnyExe ? 286.0f : 360.0f, 42.0f), kDevGoldDk, kDevGold,
        app.config.devFitAnyExe ? app.btnDevBrowseHover : app.btnDevLaunchHover, dt, sfx,
        !consoleGta6Ready, alpha, &bCenter);
    ImGui::PopFont();

    if (bootDevConsole) {
        if (!consoleGta6Ready) {
            app.ShowToast("Pick a custom GTA VI .exe above first.", kDevGold);
        } else {
            TriggerConsoleLaunch(app, server, shared, sharedMu, sfx, particles, bCenter, "gta6", false);
        }
    }
    curBtnX += (app.config.devFitAnyExe ? 300.0f : 376.0f);

    ImGui::SetCursorPos(ImVec2(curBtnX, y));
    ImVec2 bAllCenter{};
    ImGui::PushFont(fonts.bold);
    bool bootDevAll = !app.launching && DrawNeonButton(
        "##dev_boot_all", "ALL MODE  (GTA V + VI)",
        ImVec2(std::max(210.0f, (x + w) - curBtnX), 42.0f), ImVec4(0.45f, 0.12f, 0.34f, 1.0f), Palette::VicePink,
        app.btnDevAllHover, dt, sfx, false, alpha, &bAllCenter);
    ImGui::PopFont();
    if (bootDevAll) {
        TriggerConsoleLaunch(app, server, shared, sharedMu, sfx, particles, bAllCenter, "all", false);
    }

    ImGui::Dummy(ImVec2(1.0f, y + 58.0f));
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

// ==================== CONSOLE HYPERVISOR LAUNCH OVERLAY ====================
static void RenderLaunchOverlay(AppState& app, const FontSet& fonts, SoundEngine& sfx,
                                ParticleSystem& particles, EmbeddedViewportHost& viewportHost,
                                float winW, float winH, float dt, float time) {
    app.launchOverlayAlpha = ExpLerp(app.launchOverlayAlpha, app.launching ? 1.0f : 0.0f, 10.0f, dt);
    if (app.launchOverlayAlpha < 0.01f) return;

    if (app.launching) {
        const bool useEmbedded = (app.strictEmbeddedLaunch || app.config.viewportMode <= 1) && viewportHost.IsSupportedBuild();
        app.launchProgress += dt * (useEmbedded ? 1.25f : 0.72f);
        if (app.launchProgress >= 1.0f && !app.launchDispatched) {
            app.launchDispatched = true;
            particles.EmitBurst(ImVec2(winW * 0.5f, winH * 0.5f), 26, app.launchAccent, Palette::Cyan);
            sfx.Play(SfxId::LoginSuccess, 0.75f);

            if (useEmbedded) {
                if (g_ExeHost && g_ExeHost->IsActive()) {
                    g_ExeHost->Stop();
                }
                ExpandWindowForViewport(g_hWnd);
                if (app.config.viewportMode == 1) {
                    SetBorderlessFullscreen(g_hWnd, true);
                }
                RECT rc{};
                GetClientRect(g_hWnd, &rc);
                bool ok = viewportHost.OpenUrl(app.launchTargetUrl, ActiveViewportTopOffset(),
                                               rc.right - rc.left, rc.bottom - rc.top);
                if (ok) {
                    app.launchViewportStatus = "Embedded Aetherix Viewport (WebView2)";
                    app.PushLog("[VIEWPORT] Mounted INSIDE Aetherix emulator viewport -> " + app.launchTargetUrl);
                    app.launching = false;
                    app.launchOverlayAlpha = 0.0f;
                    app.ShowToast("Running INSIDE Aetherix Viewport (F11 for Fullscreen)", app.launchAccent);
                    return;
                }
            }

            if (app.strictEmbeddedLaunch) {
                app.launching = false;
                app.ShowToast("WebView2 is required for an embedded game.", kDevGold);
                return;
            }
            // Fallback / User-selected External Window Mode
            app.launchViewportStatus = LaunchGameViewport(
                app.launchTargetUrl, app.config.viewportMode, app.config.optimizationMode);
            app.PushLog("[VIEWPORT] Launched via " + app.launchViewportStatus);
        }
        if (app.launchProgress >= 1.75f) {
            app.launching = false;
            app.ShowToast("Console Viewport active via " + app.launchViewportStatus, app.launchAccent);
        }
    }

    float a = app.launchOverlayAlpha;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(winW, winH), ColAlpha(ImVec4(0.02f, 0.03f, 0.06f, 0.78f), a));

    const float bw = 490.0f, bh = 290.0f;
    ImVec2 c0((winW - bw) * 0.5f, (winH - bh) * 0.5f);
    ImVec2 c1(c0.x + bw, c0.y + bh);
    DrawGlassCard(dl, c0, c1, 18.0f, app.launchAccent, 0.65f, a, false);

    DrawSpinnerRing(dl, ImVec2(c0.x + bw * 0.5f, c0.y + 88.0f), 36.0f, 4.2f, time, app.launchAccent, Palette::Cyan, a);

    float p = std::clamp(app.launchProgress, 0.0f, 1.0f);
    const char* title = app.launchDispatched ? "EMULATOR VIEWPORT ACTIVE" : app.launchBannerTitle.c_str();
    ImGui::PushFont(fonts.subtitle);
    ImVec2 tSz = ImGui::CalcTextSize(title);
    dl->AddText(ImVec2(c0.x + (bw - tSz.x) * 0.5f, c0.y + 144.0f), ColAlpha(Palette::TextHi, a), title);
    ImGui::PopFont();

    const bool useEmbedded = (app.strictEmbeddedLaunch || app.config.viewportMode <= 1) && viewportHost.IsSupportedBuild();
    const char* stage = (p < 0.35f) ? app.launchSubtitle.c_str()
                      : (p < 0.72f) ? "Syncing Local COOP/COEP Proxy & PC Enhancement Layer..."
                      : (p < 0.99f) ? (useEmbedded ? "Mounting Embedded WebGPU Emulator Viewport..."
                                                   : "Handing Off External WebGPU Console Viewport...")
                                    : "Console Viewport Active!";
    ImGui::PushFont(fonts.mono);
    ImVec2 sSz = ImGui::CalcTextSize(stage);
    dl->AddText(ImVec2(c0.x + (bw - sSz.x) * 0.5f, c0.y + 178.0f), ColAlpha(app.launchAccent, 0.94f * a), stage);
    ImGui::PopFont();

    float barW = bw - 84.0f;
    ImVec2 pb0(c0.x + 42.0f, c0.y + 218.0f);
    ImVec2 pb1(pb0.x + barW, pb0.y + 8.0f);
    dl->AddRectFilled(pb0, pb1, ColAlpha(ImVec4(1, 1, 1, 0.08f), a), 4.0f);
    float fillW = std::max(8.0f, barW * EaseOutCubic(p));
    dl->AddRectFilledMultiColor(
        pb0, ImVec2(pb0.x + fillW, pb1.y),
        ColAlpha(app.launchAccent, a), ColAlpha(Palette::Cyan, a),
        ColAlpha(Palette::Cyan, a), ColAlpha(app.launchAccent, a));
}

// ==================== FLOATING TOAST NOTIFICATION ====================
static void RenderToast(AppState& app, float winW, float winH, float dt) {
    if (app.toastTimer > 0.0f) {
        app.toastTimer = std::max(0.0f, app.toastTimer - dt);
    }
    app.toastSlide = ExpLerp(app.toastSlide, (app.toastTimer > 0.0f) ? 1.0f : 0.0f, 11.0f, dt);
    if (app.toastSlide < 0.01f || app.toastMsg.empty()) return;

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImVec2 ts = ImGui::CalcTextSize(app.toastMsg.c_str());
    float tw = ts.x + 42.0f;
    float th = 40.0f;
    float y = winH - 22.0f - th * app.toastSlide;
    ImVec2 p0((winW - tw) * 0.5f, y);
    ImVec2 p1(p0.x + tw, p0.y + th);

    const SaasTheme& thToast = GetActiveTheme();
    dl->AddRectFilled(p0, p1, ColAlpha(ImVec4(thToast.surfaceBase.x, thToast.surfaceBase.y, thToast.surfaceBase.z, 0.96f), app.toastSlide), 11.0f);
    dl->AddRect(p0, p1, ColAlpha(app.toastCol, 0.80f * app.toastSlide), 11.0f, 0, 1.3f);
    DrawStarSparkle(dl, ImVec2(p0.x + 16.0f, p0.y + th * 0.5f), 4.2f, app.toastCol, app.toastSlide);
    dl->AddText(ImVec2(p0.x + 28.0f, p0.y + (th - ts.y) * 0.5f), ColAlpha(thToast.textPrimary, app.toastSlide), app.toastMsg.c_str());
}

// ==================== WIN32 ENTRY POINT ====================
int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ImGui_ImplWin32_EnableDpiAwareness();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"AetherixStudioWindowClass";
    RegisterClassExW(&wc);

    RECT workArea{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    int screenW = workArea.right - workArea.left;
    int screenH = workArea.bottom - workArea.top;
    int winW = std::min(1280, std::max(1060, screenW - 60));
    int winH = std::min(760, std::max(660, screenH - 56));
    int posX = workArea.left + (screenW - winW) / 2;
    int posY = workArea.top + (screenH - winH) / 2;

    g_hWnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        wc.lpszClassName,
        L"Aetherix v6.0 — Next-Gen SaaS Console Studio (Real GTA 6 · Rockstar Dev Overlay · 500Hz Mouse · Frame Gen)",
        WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN,
        posX, posY, winW, winH,
        nullptr, nullptr, hInstance, nullptr);

    if (!g_hWnd) {
        if (SUCCEEDED(comHr)) CoUninitialize();
        return 1;
    }

    BOOL darkMode = TRUE;
    DwmSetWindowAttribute(g_hWnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));
    DWORD cornerPref = DWMWCP_ROUND;
    DwmSetWindowAttribute(g_hWnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));
    MARGINS shadowMargins{ 1, 1, 1, 1 };
    DwmExtendFrameIntoClientArea(g_hWnd, &shadowMargins);

    AppState app;
    app.hw = QueryPcHardware();
    LoadConfig(app.config);
    if (!app.config.savedGamertag.empty()) {
        std::snprintf(app.gamertagBuf, sizeof(app.gamertagBuf), "%s", app.config.savedGamertag.c_str());
    }
    if (!app.config.devGta6ExePath.empty()) {
        std::snprintf(app.devPathBuf, sizeof(app.devPathBuf), "%s", app.config.devGta6ExePath.c_str());
    }

    if (!CreateDeviceD3D(g_hWnd, app.hw.gpuName)) {
        MessageBoxW(nullptr, g_LastStartupError.empty() ? L"Aetherix could not start the graphics device." : g_LastStartupError.c_str(),
                    L"Aetherix failed to start", MB_OK | MB_ICONERROR);
        CleanupDeviceD3D();
        UnregisterClassW(wc.lpszClassName, hInstance);
        return 1;
    }

    // Start Real Windows Hardware Monitor (CPU%, GPU 3D%, VRAM MB, RAM GB)
    HwMonitor hwMonitor;
    hwMonitor.Start();

    // Initialize v3.4 Real GTA 6 Unified Overlay Config (all features toggleable, PC Port Showcase OFF by default!)
    RealGta6OverlayConfig overlayCfg;
    overlayCfg.Load();
    // Sync Fake FPS Limiter between Developer tab & Real GTA 6 U-key GUI
    if (overlayCfg.fakeFpsEnabled) {
        app.config.devFakeFpsEnabled = true;
        app.config.devFakeFpsLimit = overlayCfg.fakeFpsTarget;
    } else if (app.config.devFakeFpsEnabled) {
        overlayCfg.fakeFpsEnabled = true;
        overlayCfg.fakeFpsTarget = std::clamp(app.config.devFakeFpsLimit, 1, 60);
    }

    // Initialize Target .EXE Controller (dev overlays stay strictly INSIDE ViceBox X — never fullscreen!)
    DevTargetController devCtrl;
    devCtrl.Init(&hwMonitor);
    devCtrl.UpdateSettings(false, app.config.devFakeFpsEnabled, app.config.devFakeFpsLimit);

    // Initialize Native Win32 Embedded .EXE Viewport Host (supports both fitanyexe & v3.4 Real GTA 6 GPU Compositor mode)
    EmbeddedExeHost exeHost;
    g_ExeHost = &exeHost;
    exeHost.Init(g_hWnd);

    // Initialize Dedicated "Real GTA 6" Direct In-Window Official chiaki-ng Controller & Wizard
    RealGta6Controller realGta6;
    realGta6.Init(&devCtrl, &exeHost, [&](const std::string& logMsg) {
        app.PushLog(logMsg);
    });
    app.realGta6ReadyCache = realGta6.HasRegisteredPs5();

    Ps5WizardUi ps5Wizard;
    Ps5StreamStatsOverlay ps5StatsOverlay;
    ps5StatsOverlay.Init(g_hWnd);

    // Initialize v3.4 GPU Stream Compositor (WGC + 30->60 GTX 1050 Frame Gen + ReShade FX + Fake FPS Limiter)
    GpuStreamCompositor gpuCompositor;
    bool compOk = gpuCompositor.Init(g_pd3dDevice, g_pd3dDeviceContext);

    // Initialize v3.4 Keyboard+Mouse -> DualSense Controller Engine (ViGEmBus DS4 + Zero-Driver Bridge + Raw Input)
    KbmControllerEngine kbmEngine;
    kbmEngine.Init(g_hWnd);

    // Initialize v3.4 Hardware H.264/AAC MP4 Recorder + Auto DualSense Controller Mic Mixer
    ViceBoxMediaRecorder mediaRecorder;
    mediaRecorder.Init();

    // Initialize v3.4 In-Window Dev Telemetry Overlay & U-Key Control Center UI
    RealGta6OverlayUi overlayUi;

    g_KbmEngine  = &kbmEngine;
    g_OverlayCfg = &overlayCfg;
    g_OverlayUi  = &overlayUi;

    bool lastPcPortTitle = false;
    auto SyncWindowTitleForMode = [&]() {
        if (overlayCfg.pcPortShowcaseMode != lastPcPortTitle) {
            lastPcPortTitle = overlayCfg.pcPortShowcaseMode;
            SetWindowTextW(g_hWnd, lastPcPortTitle
                ? L"Grand Theft Auto VI — PC Port (Aetherix v6.0 · RAGE 9 DX12)"
                : L"Aetherix v6.0 — Next-Gen SaaS Console Studio (Real GTA 6 · Rockstar Dev Overlay · 500Hz Mouse · Frame Gen)");
        }
    };
    SyncWindowTitleForMode();

    auto ToggleRecordingAction = [&]() {
        if (mediaRecorder.IsRecording()) {
            mediaRecorder.StopRecording();
            std::string saved = mediaRecorder.GetStatus().lastSavedPath;
            app.PushLog("[RECORDER] Stopped recording -> " + saved);
            { auto st = mediaRecorder.GetStatus(); app.ShowToast(st.lastError.empty() ? "Recording saved: " + st.lastSavedPath : "Recorder error: " + st.lastError, st.lastError.empty() ? Palette::Emerald : Palette::VicePink); }
        } else {
            int rw = gpuCompositor.GetOutputWidth();
            int rh = gpuCompositor.GetOutputHeight();
            if (rw < 320 || rh < 180) { rw = 1920; rh = 1080; }
            rw &= ~1;
            rh &= ~1;
            if (!mediaRecorder.StartRecording(g_pd3dDevice, rw, rh, overlayCfg)) {
                std::string err = mediaRecorder.GetStatus().lastError;
                app.PushLog("[RECORDER] ERROR: " + err);
                app.ShowToast("Recorder error: " + err, ImVec4(1.0f, 0.34f, 0.40f, 1.0f));
            } else {
                auto st = mediaRecorder.GetStatus();
                app.PushLog("[RECORDER] Started " + std::to_string(rw) + "x" + std::to_string(rh) +
                            " @ " + std::to_string(overlayCfg.recFps) + " FPS [" + st.encoderLabel + "] (" +
                            (st.dualSenseMicUsed ? "DualSense Mic" : (overlayCfg.recMicAudio ? st.activeMicName : "No Mic")) + ")");
                app.ShowToast("Recording started (" + std::to_string(overlayCfg.recFps) + " FPS " + st.encoderLabel +
                              (st.dualSenseMicUsed ? " + DualSense Mic)" : ")"), Palette::Emerald);
            }
        }
    };

    // Start Embedded Local Console & GTA V COOP/COEP Proxy HTTP Server
    SharedEmulatorState sharedState;
    std::mutex sharedMu;
    app.SyncToShared(sharedState, sharedMu, "gta5");

    LocalHttpServer httpServer;
    bool serverOk = httpServer.Start(&hwMonitor, &sharedState, &sharedMu, &devCtrl);
    app.serverPort = httpServer.Port();

    // Initialize Embedded Microsoft Edge WebView2 Viewport Host (renders consoles + GTA V + fitanyexe intro inside ViceBox X!)
    EmbeddedViewportHost viewportHost;
    g_ViewportHost = &viewportHost;
    viewportHost.Init(g_hWnd, GetEmbeddedWebViewDir(), app.config.optimizationMode);
    viewportHost.SetCallbacks(
        [&](bool enterFs) {
            SetBorderlessFullscreen(g_hWnd, enterFs);
        },
        [&](const std::string& url) {
            if (g_BorderlessFs) SetBorderlessFullscreen(g_hWnd, false);
            viewportHost.StopSession();
            if (app.strictEmbeddedLaunch || url == "https://arcadino.com/game/supermarket-simulator/") {
                app.PushLog("[VIEWPORT] WebView2 unavailable; game was not opened externally.");
                app.ShowToast("Install WebView2 Runtime to play inside Aetherix.", kDevGold);
                return;
            }
            std::string via = LaunchGameViewport(url, 2, app.config.optimizationMode);
            app.PushLog("[VIEWPORT] WebView2 unavailable — opened external window via " + via);
            app.ShowToast("WebView2 runtime missing — opened in external window", kDevGold);
        },
        [&](const std::string& msg) {
            app.PushLog(msg);
        });

    // Only the bundled simulator document may request this action, never remote pages/iframes.
    viewportHost.SetGameMessageHandler([&](const std::wstring& source, const std::wstring& message) {
        const std::string trusted = httpServer.BaseUrl() + "/vbx/supermarket_menu_v2.html";
        const std::wstring trustedWide(trusted.begin(), trusted.end());
        if (source != trustedWide || message != L"aetherix:connect-ps5") return;
        if (realGta6.IsConnecting() || realGta6.IsSessionActive() || exeHost.IsActive()) {
            viewportHost.PostGameMessage(L"A session is already active. Close it first."); return;
        }
        if (!realGta6.GetCredsCopy().IsComplete()) {
            viewportHost.PostGameMessage(L"Pair your PS5 in the Real GTA 6 tab first."); return;
        }
        ExpandWindowForViewport(g_hWnd);
        RECT vpRect = exeHost.GetViewportScreenRect(ActiveViewportTopOffset());
        std::string err;
        if (realGta6.StartDirectConnect(app.BuildRealGta6Settings(), vpRect, err)) {
            app.autoCrossPending = true;
            app.quickConnectLoading = true;
            app.quickConnectRevealAt = 0;
            viewportHost.PostGameMessage(L"aetherix:connecting");
            app.PushLog("[PS5] Simulator controller settings requested saved PS5 connection; Cross queued.");
        } else {
            viewportHost.PostGameMessage(std::wstring(err.begin(), err.end()));
        }
    });

    HWND capturedChiakiHwnd = nullptr;

    exeHost.SetCallbacks(
        [&](const std::string& exeName) {
            if (realGta6.IsSessionActive()) {
                if (!app.quickConnectLoading) viewportHost.Hide();
                HWND tHwnd = exeHost.GetTargetHwnd();
                capturedChiakiHwnd = tHwnd;
                kbmEngine.SetTargetChiakiHwnd(tHwnd);
                if (compOk && tHwnd && exeHost.IsCompositorCaptureMode()) {
                    gpuCompositor.StartCapture(tHwnd);
                    std::string diag = gpuCompositor.GetLastWgcDiagnostic();
                    std::string extra = (!diag.empty() && diag != "OK") ? (" [" + diag + "]") : "";
                    app.PushLog("[COMPOSITOR] GPU capture active (" + gpuCompositor.GetTelemetry().backendLabel + extra +
                                ") — Frame Gen, ReShade FX, Customizable Rockstar Dev HUD & Recorder ready!");
                }
                app.ShowToast(overlayCfg.pcPortShowcaseMode
                                  ? "Grand Theft Auto VI live — Press [U] for KBM, Frame Gen, ReShade & Dev Studio"
                                  : "Chiaki window captured — waiting for PS5 stream handshake.",
                              overlayCfg.pcPortShowcaseMode ? Palette::VicePink : kPs5Blue);
            } else {
                {
                    std::lock_guard<std::mutex> lk(sharedMu);
                    sharedState.fitExeState = "embedded";
                    sharedState.fitExeName = exeName;
                    sharedState.fitExeError.clear();
                }
                viewportHost.Hide();
                app.ShowToast(exeName + " embedded INSIDE Aetherix viewport (F11 for Fullscreen)", Palette::VicePink);
            }
        },
        [&](const std::string& exeName) {
            // The worker may clear its active flag before the host sees the window exit.
            bool wasRealGta6 = realGta6.IsSessionActive() || capturedChiakiHwnd != nullptr;
            if (wasRealGta6) {
                capturedChiakiHwnd = nullptr;
                gpuCompositor.StopCapture();
                kbmEngine.SetMouseLocked(false);
                kbmEngine.SetTargetChiakiHwnd(nullptr);
                overlayUi.SetOpen(false);
                if (mediaRecorder.IsRecording()) mediaRecorder.StopRecording();
                realGta6.MarkStreamEnded();
                ps5StatsOverlay.Hide();
                if (g_BorderlessFs) SetBorderlessFullscreen(g_hWnd, false);
                app.activeTab = 1; // Return cleanly to the dedicated Real GTA 6 tab (NO fake console UI!)
                app.ShowToast(overlayCfg.pcPortShowcaseMode
                                  ? "Grand Theft Auto VI closed — returned to launcher"
                                  : "PS5 Remote Play disconnected — returned to Real GTA 6 tab", kPs5Blue);
            } else {
                if (app.customExeSession) {
                    app.customExeSession = false;
                    app.ShowToast(exeName + " closed.", Palette::Cyan);
                    return;
                }
                ps5StatsOverlay.Hide();
                std::string retRoute;
                {
                    std::lock_guard<std::mutex> lk(sharedMu);
                    sharedState.fitExeState = "idle";
                    std::string rcName = sharedState.fitExeReturnConsole;
                    retRoute = (rcName == "xbox") ? "/xbox/"
                             : (rcName == "viceos" ? "/viceos/" : "/ps5/");
                }
                if (g_BorderlessFs) SetBorderlessFullscreen(g_hWnd, false);
                RECT rc{};
                GetClientRect(g_hWnd, &rc);
                viewportHost.OpenUrl(httpServer.BaseUrl() + retRoute, ActiveViewportTopOffset(),
                                     rc.right - rc.left, rc.bottom - rc.top);
                app.ShowToast(exeName + " closed — returned to Aetherix", Palette::Cyan);
            }
        },
        [&](const std::string& errMsg) {
            if (realGta6.IsSessionActive()) {
                realGta6.MarkAttachError(errMsg);
            } else {
                if (app.customExeSession) {
                    devCtrl.StopSession();
                    app.customExeSession = false;
                    app.ShowToast("Game could not be embedded: " + errMsg, Palette::VicePink);
                }
                std::lock_guard<std::mutex> lk(sharedMu);
                sharedState.fitExeState = "error";
                sharedState.fitExeError = errMsg;
            }
        },
        [&](const std::string& logMsg) {
            app.PushLog(logMsg);
        });

    ShowWindow(g_hWnd, SW_SHOWDEFAULT);
    UpdateWindow(g_hWnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;

    FontSet fonts = LoadSystemFonts(io);
    SetActiveSaasTheme(overlayCfg.uiTheme);

    ImGui_ImplWin32_Init(g_hWnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);

    SoundEngine sfx;
    sfx.Init();
    sfx.Play(SfxId::Startup, 0.85f);

    ParticleSystem particles;
    particles.Init(static_cast<float>(winW), static_cast<float>(winH));

    app.PushLog(std::string("[HYPERVISOR] Aetherix v6.0 initialized (Theme: ") + GetActiveTheme().name +
                " | True In-Window Real GTA 6 Containment + Rockstar Dev Overlay Studio + 500Hz Mouse + Frame Gen + ReShade)");
    app.PushLog(compOk
                    ? "[COMPOSITOR] D3D11 HLSL Optical-Flow FrameGen & ReShade FX shader pipeline compiled cleanly"
                    : "[COMPOSITOR] WARNING: D3D11 shader compiler unavailable — compositor fallback");
    app.PushLog(kbmEngine.IsViGEmInstalled()
                    ? "[KBM] ViGEmBus driver detected — full 360-degree analog Virtual DualShock 4 ready!"
                    : "[KBM] Built-In Zero-Driver KBM->Controller Bridge ready (optional 1-click ViGEmBus installer in [U] menu)");
    app.PushLog(viewportHost.IsSupportedBuild()
                    ? "[VIEWPORT] Embedded Edge WebView2 Host compiled in (zero external DLLs, static loader)"
                    : "[VIEWPORT] WebView2 SDK not present in build — using external frameless window fallback");
    app.PushLog(app.realGta6ReadyCache
                    ? "[REALGTA6] Encrypted Windows DPAPI PS5 vault loaded (open REAL GTA 6 tab to connect in-window)"
                    : "[REALGTA6] PS5 Remote Play standby — open the top-level REAL GTA 6 tab to pair your PS5");
    app.PushLog("[D3D11] Active GPU: " + app.hw.gpuName);
    app.PushLog("[HWMON] Real Windows CPU/GPU/VRAM/RAM telemetry monitor started");
    if (serverOk) {
        app.PushLog("[HTTP] Embedded console & GTA V COOP/COEP proxy active at " + httpServer.BaseUrl());
        app.PushLog("[ASSETS] Mounted PS5_Online UI, DashX360 Metro+Blades, ViceOS Neo, GTA 6 Intro .MP4 & 29 game artworks");
    } else {
        app.PushLog("[HTTP] ERROR: Failed to start local server on 127.0.0.1");
    }

    auto prevClock = std::chrono::steady_clock::now();
    float elapsedTime = 0.0f;
    float hwPollAcc = 0.0f;
    bool prevF11Down  = false;
    bool prevUDown    = false;
    bool prevF8Down   = false;

    bool prevEscDown  = false;
    bool prevBrkLDown = false;
    bool prevBrkRDown = false;
    bool prevF9Down   = false;
    bool prevF10Down  = false;
    bool running = true;

    while (running) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) running = false;
        }
        if (!running) break;

        if (g_ResizeWidth != 0 && g_ResizeHeight != 0) {
            CleanupRenderTarget();
            g_pSwapChain->ResizeBuffers(0, g_ResizeWidth, g_ResizeHeight, DXGI_FORMAT_UNKNOWN, 0);
            g_ResizeWidth = g_ResizeHeight = 0;
            CreateRenderTarget();
            SyncViewportBounds();
        }

        // Check for fitanyexe attach or direct in-window Real GTA 6 GPU Compositor attach!
        {
            bool doFitAttach = false;
            {
                std::lock_guard<std::mutex> lk(sharedMu);
                if (sharedState.fitExePendingAttach) {
                    sharedState.fitExePendingAttach = false;
                    doFitAttach = true;
                }
            }
            if (doFitAttach) {
                ExpandWindowForViewport(g_hWnd);
                RECT rc{};
                GetClientRect(g_hWnd, &rc);
                exeHost.SetSupersample720p(false);
                exeHost.BeginAttach(&devCtrl, ActiveViewportTopOffset(), rc.right - rc.left, rc.bottom - rc.top,
                                    /*settleDelayMs=*/0, /*compositorCaptureMode=*/false);
            }
            if (realGta6.ConsumePendingAttach()) {
                ExpandWindowForViewport(g_hWnd);
                RECT rc{};
                GetClientRect(g_hWnd, &rc);
                exeHost.SetSupersample720p(app.config.realGta6Supersample720p);
                // Give Qt6/OpenGL 250ms to finish creating its swapchain cleanly, then lock inside Aetherix
                // with allowSetParent=false so cross-process SetParent can NEVER deadlock Qt6!
                const bool useCompositor = (overlayCfg.realGta6EmbedMode == 0);
                exeHost.BeginAttach(&devCtrl, ActiveViewportTopOffset(), rc.right - rc.left, rc.bottom - rc.top,
                                    /*settleDelayMs=*/250, /*compositorCaptureMode=*/useCompositor,
                                    /*allowSetParent=*/false);
            }
            if (exeHost.IsActive()) {
                RECT rc{};
                GetClientRect(g_hWnd, &rc);
                exeHost.Tick(ActiveViewportTopOffset(), rc.right - rc.left, rc.bottom - rc.top);
            }

            // Re-sync compositor if chiaki.exe promoted to a new primary window
            if (exeHost.IsEmbedded() && realGta6.IsSessionActive()) {
                HWND curHwnd = exeHost.GetTargetHwnd();
                if (curHwnd && curHwnd != capturedChiakiHwnd) {
                    capturedChiakiHwnd = curHwnd;
                    kbmEngine.SetTargetChiakiHwnd(curHwnd);
                    if (compOk && exeHost.IsCompositorCaptureMode()) {
                        gpuCompositor.StartCapture(curHwnd);
                        std::string diag = gpuCompositor.GetLastWgcDiagnostic();
                        std::string extra = (!diag.empty() && diag != "OK") ? (" [" + diag + "]") : "";
                        app.PushLog("[COMPOSITOR] Re-attached GPU capture (" + gpuCompositor.GetTelemetry().backendLabel + extra + ")");
                    }
                }
                // Deadlock-free black-screen safety net (ZERO SetParent — uses borderless owned lock!):
                // If neither WGC nor PrintWindow delivered a single video frame after 4.5s, show the
                // borderless OpenGL surface flush inside Aetherix so the player NEVER gets audio-only black screen!
                if (exeHost.IsCompositorCaptureMode() &&
                    exeHost.GetDockedDurationMs() > 4500ULL &&
                    !gpuCompositor.HasValidFrame()) {
                    gpuCompositor.StopCapture();
                    if (exeHost.SwitchToBorderlessDockedMode("No compositor frame after 4.5s — Direct Borderless Lock active")) {
                        app.ShowToast("Switched to Direct Borderless Lock inside Aetherix for instant PS5 video!", Palette::Cyan);
                    }
                }
            }

            // Queue Cross only after Chiaki reports the streaming handshake completed.
            // Its configured K key maps to Cross; do not touch the physical controller.
            if (app.autoCrossPending && realGta6.IsStreaming() && exeHost.IsEmbedded()) {
                HWND target = exeHost.GetTargetHwnd();
                if (target && IsWindow(target)) {
                    UINT vk = GetPadActionMeta(PadAction::Cross).chiakiVk;
                    LPARAM keyData = 1 | (static_cast<LPARAM>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC)) << 16);
                    if (PostMessageW(target, WM_KEYDOWN, vk, keyData)) {
                        app.autoCrossHwnd = target;
                        app.autoCrossReleaseAt = GetTickCount64() + 150;
                        app.PushLog("[PS5] Cross key posted after PS5 stream handshake (delivery not confirmed).");
                    } else app.ShowToast("Could not send Cross to Chiaki.", Palette::VicePink);
                    app.autoCrossPending = false;
                }
            }
            if (app.autoCrossReleaseAt && GetTickCount64() >= app.autoCrossReleaseAt) {
                UINT vk = GetPadActionMeta(PadAction::Cross).chiakiVk;
                LPARAM keyData = 1 | (static_cast<LPARAM>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC)) << 16) | (1LL << 30) | (1LL << 31);
                if (IsWindow(app.autoCrossHwnd)) PostMessageW(app.autoCrossHwnd, WM_KEYUP, vk, keyData);
                app.autoCrossReleaseAt = 0;
                app.autoCrossHwnd = nullptr;
            }
            if (!realGta6.IsSessionActive()) app.autoCrossPending = false;

            if (app.quickConnectLoading) {
                if (realGta6.IsStreaming() && exeHost.IsEmbedded() && !app.autoCrossPending && !app.quickConnectRevealAt)
                    app.quickConnectRevealAt = GetTickCount64() + 3000;
                if (app.quickConnectRevealAt && GetTickCount64() >= app.quickConnectRevealAt) {
                    app.quickConnectLoading = false;
                    app.quickConnectRevealAt = 0;
                    viewportHost.Hide();
                } else if (!realGta6.IsSessionActive()) {
                    app.quickConnectLoading = false;
                    app.quickConnectRevealAt = 0;
                    const auto status = realGta6.GetStatus();
                    std::string err = status.error.empty() ? "PS5 connection ended. Check the Real GTA 6 tab for details." : status.error;
                    viewportHost.PostGameMessage(std::wstring(err.begin(), err.end()));
                }
            }

            // Keep global Real GTA 6 live flag & KBM engine synchronized
            g_IsRealGta6Live = exeHost.IsVisible() && realGta6.IsSessionActive();
            kbmEngine.SyncConfig(overlayCfg, g_IsRealGta6Live, overlayUi.IsOpen());
            if (KbmMustRelease(kbmEngine.IsMouseLocked(), g_IsRealGta6Live, overlayCfg.kbmEnabled,
                               kbmEngine.IsGameForeground(), overlayUi.IsOpen(), app.quickConnectLoading)) {
                kbmEngine.SetMouseLocked(false);
            }
            if (kbmEngine.IsMouseLocked()) {
                kbmEngine.UpdateClipRectIfLocked(exeHost.GetViewportScreenRect(ActiveViewportTopOffset()));
            }

            // While an embedded PS5 stream or .exe is visible, disable ImGui Gamepad nav so DualSense/Xbox inputs
            // go strictly to the live game and never accidentally trigger launcher buttons!
            if (exeHost.IsVisible()) {
                io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;
            } else {
                io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
            }

            // Legacy floating PS5 stats window is permanently suppressed in v3.4 — all Dev HUDs render strictly INSIDE ViceBox X!
            ps5StatsOverlay.Hide();
        }

        // =========================================================================
        // GLOBAL IN-WINDOW HOTKEYS: [U] Control Center | [F8] Mouse Lock | [F9] Rec | [F10] In-Window Dev HUD | [F11] Fullscreen
        // =========================================================================
        const bool winFocused = kbmEngine.IsGameForeground();
        // RAWINPUTSINK receives button edges even when direct-mode Chiaki owns
        // the click and even if a quick click starts and ends between frames.
        RECT clickViewport = exeHost.GetViewportScreenRect(ActiveViewportTopOffset());
        bool gameClick = kbmEngine.ConsumeGameClick(clickViewport);
        if (gameClick && overlayCfg.kbmAutoCaptureMouse && !kbmEngine.IsMouseLocked() &&
            KbmMayCapture(g_IsRealGta6Live, overlayCfg.kbmEnabled, winFocused,
                          overlayUi.IsOpen() || overlayUi.IsRebinding(), app.quickConnectLoading)) {
            kbmEngine.SetMouseLocked(true, &clickViewport);
        }
        const bool inRealGta6Context = g_IsRealGta6Live || (app.screen == AppScreen::Dashboard);

        bool f11Down = ((GetAsyncKeyState(VK_F11) & 0x8000) != 0);
        if (f11Down && !prevF11Down &&
            (viewportHost.IsVisible() || exeHost.IsVisible()) &&
            (winFocused || exeHost.IsVisible())) {
            SetBorderlessFullscreen(g_hWnd, !g_BorderlessFs);
        }
        prevF11Down = f11Down;

        bool uDown = ((GetAsyncKeyState('U') & 0x8000) != 0);
        if (uDown && !prevUDown && winFocused && inRealGta6Context &&
            !io.WantTextInput && !overlayUi.IsRebinding()) {
            overlayUi.ToggleOpen();
            sfx.Play(SfxId::Click, 0.72f);
            if (overlayUi.IsOpen()) {
                kbmEngine.SetMouseLocked(false);
            }
        }
        prevUDown = uDown;

        bool f8Down   = ((GetAsyncKeyState(VK_F8) & 0x8000) != 0);
        bool escDown  = ((GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0);
        if (f8Down && !prevF8Down &&
            KbmMayCapture(g_IsRealGta6Live, overlayCfg.kbmEnabled, winFocused,
                          overlayUi.IsOpen() || overlayUi.IsRebinding(), app.quickConnectLoading)) {
            bool wantLock = !kbmEngine.IsMouseLocked();
            RECT vr = exeHost.GetViewportScreenRect(ActiveViewportTopOffset());
            kbmEngine.SetMouseLocked(wantLock, wantLock ? &vr : nullptr);
        }
        // Pressing [Esc] while mouse is locked releases cursor instantly — just like Minecraft!
        if (escDown && !prevEscDown && winFocused && g_IsRealGta6Live &&
            kbmEngine.IsMouseLocked() && !overlayUi.IsOpen() && !overlayUi.IsRebinding()) {
            kbmEngine.SetMouseLocked(false);
        }
        prevF8Down  = f8Down;
        prevEscDown = escDown;

        // Live in-game Mouse Sensitivity hotkeys: [ (-10%) and ] (+10%)!
        bool brkLDown = ((GetAsyncKeyState(VK_OEM_4) & 0x8000) != 0);
        bool brkRDown = ((GetAsyncKeyState(VK_OEM_6) & 0x8000) != 0);
        if (winFocused && inRealGta6Context && !io.WantTextInput && !overlayUi.IsRebinding()) {
            if (brkLDown && !prevBrkLDown) {
                overlayCfg.mouseMasterSens = std::clamp(overlayCfg.mouseMasterSens - 0.10f, 0.10f, 6.00f);
                overlayCfg.Save();
                char sb[64]{};
                std::snprintf(sb, sizeof(sb), "Mouse Sensitivity: %.0f%%  (Use [ / ] or [U] Menu)", overlayCfg.mouseMasterSens * 100.0f);
                app.ShowToast(sb, Palette::NebulaViolet);
            } else if (brkRDown && !prevBrkRDown) {
                overlayCfg.mouseMasterSens = std::clamp(overlayCfg.mouseMasterSens + 0.10f, 0.10f, 6.00f);
                overlayCfg.Save();
                char sb[64]{};
                std::snprintf(sb, sizeof(sb), "Mouse Sensitivity: %.0f%%  (Use [ / ] or [U] Menu)", overlayCfg.mouseMasterSens * 100.0f);
                app.ShowToast(sb, Palette::Cyan);
            }
        }
        prevBrkLDown = brkLDown;
        prevBrkRDown = brkRDown;

        bool f9Down = ((GetAsyncKeyState(VK_F9) & 0x8000) != 0);
        if (f9Down && !prevF9Down && winFocused && g_IsRealGta6Live && !overlayUi.IsRebinding()) {
            ToggleRecordingAction();
        }
        prevF9Down = f9Down;

        bool f10Down = ((GetAsyncKeyState(VK_F10) & 0x8000) != 0);
        if (f10Down && !prevF10Down && winFocused && inRealGta6Context && !overlayUi.IsRebinding()) {
            overlayCfg.inWindowDevOverlay = !overlayCfg.inWindowDevOverlay;
            overlayCfg.Save();
            sfx.Play(SfxId::Click, 0.65f);
            app.ShowToast(overlayCfg.inWindowDevOverlay ? "In-Window Dev Overlay ON" : "In-Window Dev Overlay OFF", Palette::Cyan);
        }
        prevF10Down = f10Down;

        auto nowClock = std::chrono::steady_clock::now();
        float dt = std::chrono::duration<float>(nowClock - prevClock).count();
        prevClock = nowClock;
        dt = std::clamp(dt, 0.001f, 0.05f);
        elapsedTime += dt;
        if (overlayCfg.fakeFpsEnabled && overlayCfg.fakeFpsTarget > 0) {
            float targetMs = 1000.0f / static_cast<float>(overlayCfg.fakeFpsTarget);
            float microVar = std::sin(elapsedTime * 11.3f) * 0.95f + std::cos(elapsedTime * 23.7f) * 0.55f;
            overlayUi.PushFrametimeSample(std::max(4.0f, targetMs + microVar));
        } else {
            overlayUi.PushFrametimeSample(dt * 1000.0f);
        }

        // Pull live real PC hardware metrics & any config edits made inside PS5/Xbox/ViceOS UI
        hwPollAcc += dt;
        if (hwPollAcc >= 0.45f) {
            hwPollAcc = 0.0f;
            app.liveHw = hwMonitor.Get();
            app.PullFromSharedIfDirty(sharedState, sharedMu);
        }

        // Update GPU Stream Compositor BEFORE ImGui so telemetry & frame timing are 100% current
        if (g_IsRealGta6Live && gpuCompositor.IsCapturing()) {
            gpuCompositor.UpdateFrame(overlayCfg);
        }
        const CompositorTelemetry compTel = gpuCompositor.GetTelemetry();

        ImGui_ImplDX11_NewFrame();
        if (kbmEngine.IsMouseLocked()) io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        else io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        const ImVec2 disp = io.DisplaySize;
        const bool anyChildViewport = viewportHost.IsVisible() || exeHost.IsVisible();
        const float vpTopF = static_cast<float>(ActiveViewportTopOffset());
        const float vpHF   = std::max(100.0f, disp.y - vpTopF);

        if (!anyChildViewport) {
            particles.UpdateAndRender(ImGui::GetBackgroundDrawList(), ImVec2(0, 0), disp, io.MousePos, dt, elapsedTime);
        }

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(disp);
        ImGui::Begin("##ViceBoxRoot", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus);

        RenderHeaderBar(app, fonts, sfx, particles, httpServer, sharedState, sharedMu, viewportHost, exeHost, realGta6,
                        gpuCompositor, overlayCfg, overlayUi, kbmEngine, mediaRecorder,
                        disp.x, dt, elapsedTime);

        if (exeHost.IsVisible()) {
            if (g_IsRealGta6Live && exeHost.IsCompositorCaptureMode() && !gpuCompositor.HasValidFrame()) {
                // Brief smooth spinner ONLY until the very first video frame renders (never stuck over live gameplay!)
                ImDrawList* dl = ImGui::GetWindowDrawList();
                ImVec2 center(disp.x * 0.5f, vpTopF + vpHF * 0.5f - 18.0f);
                DrawSpinnerRing(dl, center, 34.0f, 4.0f, elapsedTime,
                                overlayCfg.pcPortShowcaseMode ? Palette::VicePink : kPs5Blue, Palette::Cyan, 1.0f);
                ImGui::PushFont(fonts.subtitle);
                const char* ldTitle = overlayCfg.pcPortShowcaseMode
                    ? "INITIALIZING GRAND THEFT AUTO VI RAGE 9 VIEWPORT..."
                    : "LOCKING GPU COMPOSITOR TO LIVE REAL GTA 6 STREAM...";
                ImVec2 ts = ImGui::CalcTextSize(ldTitle);
                dl->AddText(ImVec2(center.x - ts.x * 0.5f, center.y + 52.0f),
                            ColAlpha(Palette::TextHi, 0.96f), ldTitle);
                ImGui::PopFont();
                ImGui::PushFont(fonts.mono);
                const char* ldSub = "Press [U] anytime for Keyboard+Mouse Mapper, 30->60 Frame Gen, ReShade FX & Recorder";
                ImVec2 ss = ImGui::CalcTextSize(ldSub);
                dl->AddText(ImVec2(center.x - ss.x * 0.5f, center.y + 84.0f),
                            ColAlpha(Palette::Cyan, 0.86f), ldSub);
                ImGui::PopFont();
            }
        } else if (viewportHost.IsVisible()) {
            // While WebView2 finishes spinning up (~200ms cold start), show a clean centered loader!
            if (!viewportHost.IsReady()) {
                ImDrawList* dl = ImGui::GetWindowDrawList();
                float vpTop = static_cast<float>(ActiveViewportTopOffset());
                float vpH = std::max(100.0f, disp.y - vpTop);
                ImVec2 center(disp.x * 0.5f, vpTop + vpH * 0.5f - 18.0f);
                DrawSpinnerRing(dl, center, 34.0f, 4.0f, elapsedTime,
                                GetConsoleAccent(app.config.consoleTarget), Palette::Cyan, 1.0f);
                ImGui::PushFont(fonts.subtitle);
                const char* ldTitle = "INITIALIZING EMBEDDED WEBGPU VIEWPORT...";
                ImVec2 ts = ImGui::CalcTextSize(ldTitle);
                dl->AddText(ImVec2(center.x - ts.x * 0.5f, center.y + 52.0f),
                            ColAlpha(Palette::TextHi, 0.96f), ldTitle);
                ImGui::PopFont();
                ImGui::PushFont(fonts.mono);
                const char* ldSub = "Microsoft Edge WebView2 · COOP/COEP + WebGPU + Gamepad + Pointer Lock";
                ImVec2 ss = ImGui::CalcTextSize(ldSub);
                dl->AddText(ImVec2(center.x - ss.x * 0.5f, center.y + 84.0f),
                            ColAlpha(Palette::Cyan, 0.86f), ldSub);
                ImGui::PopFont();
            }
        } else if (app.screen == AppScreen::Login && elapsedTime < 1.8f) {
            // First-run SaaS boot transition, before the login controls become interactive.
            ImDrawList* boot = ImGui::GetWindowDrawList();
            float fade = std::min(1.0f, std::min(elapsedTime * 3.0f, (1.8f - elapsedTime) * 3.0f));
            ImVec2 center(disp.x * 0.5f, disp.y * 0.5f - 15.0f);
            DrawSpinnerRing(boot, center, 34.0f, 4.0f, elapsedTime, Palette::Cyan, Palette::VicePink, fade);
            const char* label = "A E T H E R I X";
            ImVec2 size = ImGui::CalcTextSize(label);
            boot->AddText(ImVec2(center.x - size.x * 0.5f, center.y + 53.0f), ColAlpha(Palette::TextHi, fade), label);
        } else if (app.screen == AppScreen::Login) {
            RenderLoginScreen(app, fonts, sfx, particles, sharedState, sharedMu, overlayCfg, disp.x, disp.y, dt, elapsedTime);
        } else {
            app.dashFade = ExpLerp(app.dashFade, 1.0f, 7.5f, dt);
            app.tabSlideAlpha = ExpLerp(app.tabSlideAlpha, 1.0f, 10.5f, dt);
            float combinedA = app.dashFade * app.tabSlideAlpha;

            // Persistent 236px Left SaaS Navigation Rail
            RenderSaasSidebar(app, fonts, sfx, particles, sharedState, sharedMu,
                              viewportHost, exeHost, realGta6, overlayCfg, kbmEngine,
                              disp.y, dt, elapsedTime);

            // SaaS Main Workspace Canvas beside the persistent sidebar
            const float wsX = kSidebarWidth;
            const float wsY = static_cast<float>(kHeaderHeight);
            const float wsW = std::max(560.0f, disp.x - kSidebarWidth);
            const float wsH = std::max(460.0f, disp.y - wsY);

            if (app.activeTab == 0) {
                RenderOverviewTab(app, fonts, sfx, particles, viewportHost, exeHost, realGta6, overlayCfg, kbmEngine,
                                  wsX, wsY, wsW, wsH, dt, elapsedTime, combinedA);
            } else if (app.activeTab == 1) {
                RenderRealGta6Tab(app, fonts, sfx, particles, viewportHost, exeHost, devCtrl, realGta6, ps5Wizard,
                                  overlayCfg, overlayUi,
                                  wsX, wsY, wsW, wsH, dt, combinedA);
            } else if (app.activeTab == 2) {
                RenderEmulatorsTab(app, fonts, sfx, particles, httpServer, viewportHost, exeHost, realGta6, sharedState, sharedMu,
                                   wsX, wsY, wsW, wsH, dt, elapsedTime, combinedA);
            } else if (app.activeTab == 3) {
                RenderUpdatesTab(wsX, wsY, wsW, wsH, app.updatesFilterIdx, sfx,
                                 [&](int destTab) {
                                     app.activeTab = destTab;
                                     app.tabSlideAlpha = 0.0f;
                                 },
                                 fonts.title, fonts.subtitle, fonts.bold, fonts.mono, combinedA);
            } else if (app.activeTab == 4) {
                RenderConfigTab(app, fonts, sfx, sharedState, sharedMu, overlayCfg, viewportHost, exeHost, realGta6, devCtrl,
                                wsX, wsY, wsW, wsH, combinedA);
            } else if (app.activeTab == 5) {
                RenderLogTab(app, fonts, sfx, wsX, wsY, wsW, wsH, combinedA);
            } else if (app.activeTab == 7) {
                RenderCustomDevTab(app, fonts, sfx, viewportHost, exeHost, realGta6, devCtrl, sharedState, sharedMu,
                                   wsX, wsY, wsW, wsH, combinedA);
            } else if (app.activeTab == 8) {
                RenderSupermarketTab(app, fonts, sfx, httpServer, exeHost, realGta6,
                                     wsX, wsY, wsW, combinedA);
            } else if (app.activeTab == 6 && app.isFoxxyDev) {
                RenderDeveloperTab(app, fonts, sfx, particles, httpServer, sharedState, sharedMu,
                                   devCtrl, exeHost, realGta6, overlayCfg,
                                   wsX, wsY, wsW, wsH, dt, combinedA);
            }
        }

        if (!g_BorderlessFs) {
            ImGui::GetForegroundDrawList()->AddRect(
                ImVec2(0.5f, 0.5f), ImVec2(disp.x - 0.5f, disp.y - 0.5f),
                IM_COL32(255, 255, 255, 24), 8.0f, 0, 1.0f);
        }

        ImGui::End();

        // Render Customizable Rockstar GTA 6 / RAGE 9 Dev Overlay strictly INSIDE Aetherix!
        // Works live over Real GTA 6 AND in Live Dashboard Preview mode when customizing!
        const bool showDevOverlayPreview = !g_IsRealGta6Live && !anyChildViewport &&
                                           app.screen == AppScreen::Dashboard &&
                                           overlayCfg.inWindowDevOverlay && overlayCfg.devPreviewOnDashboard;
        if (g_IsRealGta6Live || showDevOverlayPreview) {
            const VirtualPadState padSnap = kbmEngine.GetLiveState();
            const RecorderStatus  recSnap = mediaRecorder.GetStatus();
            const auto ps5St = realGta6.GetStatus().stats;
            OverlayTelemetryInput hwIn{};
            hwIn.gpuPct       = static_cast<float>(app.liveHw.gpuPct);
            hwIn.vramUsedMb   = static_cast<float>(app.liveHw.vramUsedMb);
            hwIn.cpuPct       = static_cast<float>(app.liveHw.cpuPct);
            hwIn.ramUsedGb    = static_cast<float>(app.liveHw.ramUsedGb);
            hwIn.ramTotalGb   = static_cast<float>(app.liveHw.ramTotalGb > 0.1 ? app.liveHw.ramTotalGb : app.hw.totalRamGb);
            hwIn.pingMs       = ps5St.latencyMs;
            hwIn.streamMbps   = ps5St.bitrateMbps;
            hwIn.gpuName      = app.liveHw.gpuName.empty() ? app.hw.gpuName : app.liveHw.gpuName;
            hwIn.resLabel     = compTel.sourceWidth > 0
                ? (std::to_string(compTel.sourceWidth) + "x" + std::to_string(compTel.sourceHeight))
                : (app.config.realGta6Res1080p ? "1920x1080" : "1280x720");
            hwIn.codecLabel   = app.config.realGta6UseHevc ? "HEVC" : "H.264";
            hwIn.sessionLive  = g_IsRealGta6Live;
            hwIn.isDevAccount = app.isFoxxyDev;
            hwIn.timeSec      = elapsedTime;

            const float ovX = g_IsRealGta6Live ? 0.0f : kSidebarWidth;
            const float ovW = g_IsRealGta6Live ? disp.x : std::max(300.0f, disp.x - kSidebarWidth);
            overlayUi.RenderInWindowDevOverlay(overlayCfg, compTel, padSnap, recSnap, hwIn,
                                               ovX, vpTopF, ovW, vpHF, fonts.bold, fonts.mono);
            if (g_IsRealGta6Live) {
                overlayUi.RenderViewportQuickHints(overlayCfg, padSnap, recSnap,
                                                   0.0f, vpTopF, disp.x, vpHF, elapsedTime, fonts.mono);
            }
        }

        // Render [U] Key Real GTA 6 Control Center Overlay GUI (KBM Mapper, 30->60 Frame Gen, ReShade FX, Dev Log, Recorder)
        if (inRealGta6Context && overlayUi.IsOpen()) {
            bool ovChanged = overlayUi.RenderUKeyOverlayGui(
                overlayCfg, compTel, kbmEngine, mediaRecorder,
                ToggleRecordingAction,
                [&](const std::string& msg) { app.ShowToast(msg, Palette::Cyan); },
                0.0f, vpTopF, disp.x, vpHF, fonts.bold, fonts.mono);
            if (ovChanged) {
                overlayCfg.Save();
                mediaRecorder.UpdateLiveAudioControls(overlayCfg);
                SyncWindowTitleForMode();
                // Keep Developer tab Fake FPS Limiter in lockstep with U-key GUI!
                if (app.config.devFakeFpsEnabled != overlayCfg.fakeFpsEnabled ||
                    app.config.devFakeFpsLimit != overlayCfg.fakeFpsTarget) {
                    app.config.devFakeFpsEnabled = overlayCfg.fakeFpsEnabled;
                    app.config.devFakeFpsLimit = overlayCfg.fakeFpsTarget;
                    SaveConfig(app.config);
                    devCtrl.UpdateSettings(false, app.config.devFakeFpsEnabled, app.config.devFakeFpsLimit);
                }
            }
        }

        // Render optional 5-Step Guided PS5 Setup Wizard popup modal
        ps5Wizard.Render(
            realGta6,
            [&](const RealGta6Settings& rs) {
                app.ApplyRealGta6Settings(rs);
                app.realGta6ReadyCache = realGta6.HasRegisteredPs5();
                SaveConfig(app.config);
                app.ShowToast("PS5 settings saved! Click 'CONNECT TO PS5' to play inside Aetherix.", kPs5Blue);
            },
            [&](const std::string& m) { app.PushLog(m); });

        RenderLaunchOverlay(app, fonts, sfx, particles, viewportHost, disp.x, disp.y, dt, elapsedTime);
        if (!viewportHost.IsVisible() && (!exeHost.IsVisible() || g_IsRealGta6Live)) {
            RenderToast(app, disp.x, disp.y, dt);
        }

        ImGui::Render();
        const ImVec4& clrBg = GetActiveTheme().bgVoidTop;
        const float clearColor[4] = { clrBg.x, clrBg.y, clrBg.z, 1.0f };
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clearColor);

        // Composite Real GTA 6 GPU-processed video (30->60 Frame Gen + ReShade FX + Fake FPS Limiter) directly into ViceBox X!
        if (g_IsRealGta6Live && gpuCompositor.IsCapturing() && gpuCompositor.GetOutputTexture()) {
            const int topOff = ActiveViewportTopOffset();
            const int bbW = std::max(1, static_cast<int>(disp.x));
            const int bbH = std::max(1, static_cast<int>(disp.y));
            gpuCompositor.RenderToViewport(g_mainRenderTargetView, 0, topOff, bbW, std::max(1, bbH - topOff), bbW, bbH, overlayCfg);
            if (mediaRecorder.IsRecording()) {
                mediaRecorder.SubmitVideoFrame(g_pd3dDeviceContext, gpuCompositor.GetOutputTexture());
            }
            // Restore full-window viewport + render target cleanly for ImGui overlays on top!
            g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        }

        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        // Frame Gen targets above 60 FPS present uncapped (tearing, windowed). Otherwise vsync.
        const bool uncapped = g_AllowTearing && g_IsRealGta6Live &&
                              FrameGenNeedsUncappedPresent(overlayCfg.frameGenEnabled, overlayCfg.frameGenTargetFps);
        if (uncapped) g_pSwapChain->Present(0, DXGI_PRESENT_ALLOW_TEARING);
        else          g_pSwapChain->Present(1, 0);
    }

    mediaRecorder.Shutdown();
    kbmEngine.Shutdown();
    gpuCompositor.Shutdown();
    g_KbmEngine = nullptr;
    g_OverlayCfg = nullptr;
    g_OverlayUi = nullptr;
    ps5StatsOverlay.Destroy();
    ps5Wizard.JoinBackgroundTask();
    realGta6.Shutdown();
    exeHost.Shutdown();
    g_ExeHost = nullptr;
    viewportHost.Shutdown();
    g_ViewportHost = nullptr;
    httpServer.Stop();
    devCtrl.Shutdown();
    hwMonitor.Shutdown();
    sfx.Shutdown();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDeviceD3D();
    DestroyWindow(g_hWnd);
    UnregisterClassW(wc.lpszClassName, hInstance);
    if (SUCCEEDED(comHr)) CoUninitialize();
    return 0;
}
