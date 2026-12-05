#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

namespace vicebox {

// Every remappable PlayStation DualSense / PS5 control action
enum class PadAction : int {
    LStickUp = 0,
    LStickDown,
    LStickLeft,
    LStickRight,
    Cross,       // X  (Sprint / Confirm)
    Circle,      // O  (Reload / Melee / Back)
    Square,      // [] (Jump / Handbrake / Dive)
    Triangle,    // /\ (Enter / Exit Vehicle)
    L1,          // Weapon Wheel / Drive-By
    R1,          // Cover / Handbrake
    L2,          // Aim / Brake-Reverse
    R2,          // Shoot / Accelerate
    L3,          // Stealth / Crouch / Horn
    R3,          // Look Behind / Special
    DpadUp,      // Phone
    DpadDown,    // Character Wheel / Expand Radar
    DpadLeft,    // Previous Weapon / Radio
    DpadRight,   // Interact / Headlights
    Touchpad,    // Map / Camera View
    Options,     // Pause Menu
    Share,       // Create / Capture
    PsButton,    // PS Home
    Count
};

static constexpr int kPadActionCount = static_cast<int>(PadAction::Count);

struct PadActionMeta {
    PadAction action;
    const char* keyName;      // INI key suffix
    const char* psLabel;      // Short DualSense button label
    const char* gta6Role;     // GTA VI default role description
    const char* chiakiRegKey; // chiaki-ng HKCU keymap/* name
    UINT        chiakiVk;     // Collision-free internal VK sent to chiaki.exe (never S/Z/M/O/Q/F11)
    const char* chiakiQtName; // QKeySequence string written to chiaki.exe keymap
};

inline const PadActionMeta& GetPadActionMeta(PadAction a) {
    static const PadActionMeta kTable[kPadActionCount] = {
        { PadAction::LStickUp,    "ls_up",     "L-Stick Up",    "Move Forward / Lean Fwd",   "left_stick_up",     'W',         "W" },
        { PadAction::LStickDown,  "ls_down",   "L-Stick Down",  "Move Back / Lean Back",     "left_stick_down",   'X',         "X" },
        { PadAction::LStickLeft,  "ls_left",   "L-Stick Left",  "Strafe / Steer Left",       "left_stick_left",   'A',         "A" },
        { PadAction::LStickRight, "ls_right",  "L-Stick Right", "Strafe / Steer Right",      "left_stick_right",  'D',         "D" },
        { PadAction::Cross,       "cross",     "Cross (X)",     "Sprint / Swim / Confirm",   "cross",             'K',         "K" },
        { PadAction::Circle,      "circle",    "Circle (O)",    "Reload / Melee / Back",     "moon",              'L',         "L" },
        { PadAction::Square,      "square",    "Square ([])",   "Jump / Climb / Handbrake",  "box",               'J',         "J" },
        { PadAction::Triangle,    "triangle",  "Triangle (/\\)","Enter / Exit Vehicle",      "pyramid",           'I',         "I" },
        { PadAction::L1,          "l1",        "L1 Bumper",     "Weapon Wheel / Radio",      "l1",                '1',         "1" },
        { PadAction::R1,          "r1",        "R1 Bumper",     "Take Cover / Handbrake",    "r1",                '2',         "2" },
        { PadAction::L2,          "l2",        "L2 Trigger",    "Aim / Brake & Reverse",     "l2",                '3',         "3" },
        { PadAction::R2,          "r2",        "R2 Trigger",    "Fire / Accelerate",         "r2",                '4',         "4" },
        { PadAction::L3,          "l3",        "L3 Click",      "Crouch / Stealth / Horn",   "l3",                '5',         "5" },
        { PadAction::R3,          "r3",        "R3 Click",      "Look Behind / Special",     "r3",                '6',         "6" },
        { PadAction::DpadUp,      "dpad_up",   "D-Pad Up",      "Open Smartphone",           "d-pad_up",          VK_UP,       "Up" },
        { PadAction::DpadDown,    "dpad_down", "D-Pad Down",    "Character Wheel / Radar",   "d-pad_down",        VK_DOWN,     "Down" },
        { PadAction::DpadLeft,    "dpad_left", "D-Pad Left",    "Prev Weapon / Throw",       "d-pad_left",        VK_LEFT,     "Left" },
        { PadAction::DpadRight,   "dpad_right","D-Pad Right",   "Interact / Headlights",     "d-pad_right",       VK_RIGHT,    "Right" },
        { PadAction::Touchpad,    "touchpad",  "Touchpad",      "Change Camera / Quick Map", "touchpad",          'T',         "T" },
        { PadAction::Options,     "options",   "Options",       "Pause Menu / Full Map",     "options",           'P',         "P" },
        { PadAction::Share,       "share",     "Create / Share","Clip / Screenshot",         "share",             'H',         "H" },
        { PadAction::PsButton,    "ps",        "PS Button",     "System Menu",               "ps",                'B',         "B" },
    };
    int idx = std::clamp(static_cast<int>(a), 0, kPadActionCount - 1);
    return kTable[idx];
}

// Collision-free internal Chiaki keys for Right Stick PWM bridge (never S/Z/M/O/Q/F11)
static constexpr UINT kChiakiRsUpVk    = VK_PRIOR;   // PgUp
static constexpr UINT kChiakiRsDownVk  = VK_NEXT;    // PgDown
static constexpr UINT kChiakiRsLeftVk  = 'N';        // N
static constexpr UINT kChiakiRsRightVk = 'V';        // V

inline std::string VkToDisplayName(uint32_t vk) {
    if (vk == 0) return "UNBOUND";
    switch (vk) {
        case VK_LBUTTON:  return "Mouse Left";
        case VK_RBUTTON:  return "Mouse Right";
        case VK_MBUTTON:  return "Mouse Mid";
        case VK_XBUTTON1: return "Mouse 4";
        case VK_XBUTTON2: return "Mouse 5";
        case VK_SPACE:    return "Space";
        case VK_LSHIFT:   return "L-Shift";
        case VK_RSHIFT:   return "R-Shift";
        case VK_SHIFT:    return "Shift";
        case VK_LCONTROL: return "L-Ctrl";
        case VK_RCONTROL: return "R-Ctrl";
        case VK_CONTROL:  return "Ctrl";
        case VK_LMENU:    return "L-Alt";
        case VK_RMENU:    return "R-Alt";
        case VK_TAB:      return "Tab";
        case VK_RETURN:   return "Enter";
        case VK_ESCAPE:   return "Esc";
        case VK_BACK:     return "Backspace";
        case VK_CAPITAL:  return "CapsLock";
        case VK_UP:       return "Up";
        case VK_DOWN:     return "Down";
        case VK_LEFT:     return "Left";
        case VK_RIGHT:    return "Right";
        case VK_HOME:     return "Home";
        case VK_END:      return "End";
        case VK_INSERT:   return "Ins";
        case VK_DELETE:   return "Del";
        case VK_PRIOR:    return "PgUp";
        case VK_NEXT:     return "PgDn";
        case VK_OEM_3:    return "` ~";
        case VK_OEM_MINUS:return "-";
        case VK_OEM_PLUS: return "=";
        case VK_OEM_4:    return "[";
        case VK_OEM_6:    return "]";
        default: break;
    }
    if (vk >= 'A' && vk <= 'Z') {
        return std::string(1, static_cast<char>(vk));
    }
    if (vk >= '0' && vk <= '9') {
        return std::string(1, static_cast<char>(vk));
    }
    if (vk >= VK_F1 && vk <= VK_F12) {
        return "F" + std::to_string(vk - VK_F1 + 1);
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        return "Num" + std::to_string(vk - VK_NUMPAD0);
    }
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "VK_0x%02X", static_cast<unsigned>(vk));
    return std::string(buf);
}

struct RealGta6OverlayConfig {
    // -------------------------------------------------------------------------
    // 0. SaaS UI Theme Selection (0=Nebula Obsidian, 1=Vercel Carbon, 2=Vice Horizon,
    //    3=Emerald Matrix, 4=Solar Eclipse) — instant live switching!
    // -------------------------------------------------------------------------
    int uiTheme = 0;

    // -------------------------------------------------------------------------
    // 1. PC Port Showcase Mode (DISABLED by default as requested!)
    //    When ON, hides PS5 / Remote Play / Chiaki references and presents the
    //    session as a native Grand Theft Auto VI PC Port (RAGE 9 DX12).
    // -------------------------------------------------------------------------
    bool pcPortShowcaseMode = false;

    // -------------------------------------------------------------------------
    // 1B. Real GTA 6 In-Window Containment Mode (ALWAYS INSIDE Aetherix!)
    //     0 = Stealth WGC GPU Compositor (Zero separate window + FrameGen + ReShade + Dev HUD)
    //     1 = Direct Win32 Child Embed (True SetParent WS_CHILD inside Aetherix)
    // -------------------------------------------------------------------------
    int realGta6EmbedMode = 0;

    // -------------------------------------------------------------------------
    // 2. Customizable Rockstar GTA 6 / RAGE 9 Developer Overlay Studio [F10]
    //    Jet-Black RAGE 9 Live Console Logging stays ON by default unless
    //    explicitly closed via customization!
    // -------------------------------------------------------------------------
    bool  inWindowDevOverlay    = false;
    int   devOverlayStyle       = 0;     // Legacy fallback index (kept for .ini compat)
    int   devPreset             = 0;     // 0=Full DevKit, 1=Americas_1, 2=Console Only, 3=RAG Profiler, 4=Minimal FPS, 5=Custom
    bool  devShowConsoleLog     = true;  // DEFAULT ON: Preserved jet-black RAGE 9 live scrolling console!
    bool  devShowBuildStamp     = true;  // Rockstar game_win64_bankrelease.exe + CL# + Americas_1 + Blocked Popups
    bool  devShowPerfStrip      = true;  // Real FPS, frametime sparkline, GPU/VRAM/CPU/RAM, FrameGen/ReShade
    bool  devShowAiDebug        = true;  // Authentic Rockstar GTA 6 "AI DEBUG" subsystem inspector
    bool  devShowWorldEvents    = true;  // Authentic Rockstar World Event Rule Evaluator (Passing / NotPassing)
    bool  devShowCoordsWanted   = true;  // Leonida XYZ coords, district & Wanted/Law Enforcement recognition debug
    bool  devShowRagePools      = false; // RAGE 9 memory pools (CPed, CVehicle, RPF9, TTPF, scrThread, AWC)
    bool  devShowRagInput       = false; // Rockstar RAG bank overrides (-rag) + live DualSense stick/trigger telemetry
    bool  devPreviewOnDashboard = false; // Live preview directly over the Aetherix dashboard while customizing
    int   devConsoleDock        = 0;     // 0=Bottom-Left, 1=Top-Left, 2=Bottom-Right, 3=Top-Right, 4=Bottom-Full
    int   devConsoleLines       = 12;    // 4..24 visible lines in the jet-black console
    int   devConsoleFilter      = 0;     // 0=ALL, 1=RAGE/DX12, 2=AI/BTREE, 3=STREAM/WORLD, 4=WARN/ASSERT
    bool  devConsolePaused      = false;
    int   devAccentPalette      = 0;     // 0=Rockstar Cyan, 1=RAGE Green, 2=BankRelease Amber, 3=Leonida Pink, 4=SaaS Theme
    int   devBuildFlavor        = 0;     // 0=game_win64_bankrelease.exe, 1=game_win64_debug.exe, 2=game_win64_beta.exe, 3=GTA6_Win64_DX12.exe
    float devHudScale           = 1.00f; // 0.80 .. 1.35
    float devOverlayOpacity     = 0.92f;
    float devConsoleSpeed       = 24.0f; // Lines per second of live RAGE 9 engine console output (4..60)
    bool  devConsoleBg          = true;  // Pure jet-black console backdrop behind live RAGE 9 logs

    // -------------------------------------------------------------------------
    // 3. Fake FPS Limiter (works cleanly on Real GTA 6 too without dropping packets!)
    // -------------------------------------------------------------------------
    bool fakeFpsEnabled = false;
    int  fakeFpsTarget  = 30; // 1 .. 60 FPS

    // -------------------------------------------------------------------------
    // 4. Ultra-Lightweight Open-Source 30 -> 60 FPS GPU Optical-Flow Frame Gen
    //    Designed to run comfortably at <1.2ms on a GTX 1050!
    // -------------------------------------------------------------------------
    bool  frameGenEnabled      = false;
    int   frameGenQuality      = 0;     // 0=Ultra-Light (GTX 1050), 1=Balanced, 2=High Precision
    float frameGenStrength     = 1.0f;  // 0.0 .. 1.0 motion compensation blend
    bool  frameGenHudProtect   = true;  // Keep static HUD/minimap sharp with zero ghosting
    float frameGenSceneCut     = 0.20f; // Scene-cut detector threshold
    bool  frameGenSplitCompare = false; // Optional split-screen compare (Left: 30 FPS / Right: 60 FG)
    float frameGenSplitPos     = 0.50f;
    int   frameGenModel        = 0;     // 0 = Default built-in optical flow, 1+ = downloaded model (see fg_model_store.h)
    int   frameGenTargetFps    = 60;    // Output target 60 .. 320 FPS (paced generated frames)

    // -------------------------------------------------------------------------
    // 5. ReShade-Style Real-Time GPU HLSL Post-Processing (All Toggles + Sliders!)
    // -------------------------------------------------------------------------
    bool  reshadeEnabled       = false;
    bool  fxCasEnabled         = true;
    float fxCasStrength        = 0.65f; // 0.0 .. 1.5 (AMD FidelityFX CAS)
    bool  fxVibranceEnabled    = true;
    float fxVibrance           = 0.35f; // -1.0 .. +1.5 (SweetFX/ReShade Digital Vibrance)
    bool  fxSaturationEnabled  = false;
    float fxSaturation         = 1.18f; // 0.0 .. 2.0 (Rec.709 Saturation)
    bool  fxColorToneEnabled   = false;
    float fxContrast           = 1.06f; // 0.5 .. 1.6
    float fxBrightness         = 0.00f; // -0.35 .. +0.35
    float fxGamma              = 1.00f; // 0.65 .. 1.50
    float fxTemperature        = 0.00f; // -0.50 (Cool Miami Night) .. +0.50 (Warm Vice Sunset)
    bool  fxAcesEnabled        = false;
    float fxAcesStrength       = 0.45f; // 0.0 .. 1.0 (ACES Filmic + Vice Neon Highlight Pop)
    bool  fxVignetteEnabled    = false;
    float fxVignette           = 0.25f; // 0.0 .. 1.0

    // -------------------------------------------------------------------------
    // 6. Keyboard + Mouse -> DualSense Controller (Smooth Two-Stage 500Hz Analog Look v2!)
    // -------------------------------------------------------------------------
    int   mouseEngineVer      = 2;     // v2 = Smooth Two-Stage One-Euro + Soft-Knee Progressive Curve
    bool  kbmEnabled          = true;  // Ready out-of-the-box: click game to look around smoothly!
    bool  kbmAutoCaptureMouse = true;
    int   kbmBackend          = 0;     // 0=Auto (ViGEmBus 360° Analog if installed, else Built-In Bridge), 1=Built-In, 2=ViGEmBus DS4
    float mouseMasterSens     = 1.00f; // 0.10 .. 6.00 (Calibrated smooth natural sensitivity; live [ / ] hotkeys!)
    float mouseSensX          = 1.00f; // 0.25 .. 3.00 (Horizontal fine-tune ratio)
    float mouseSensY          = 0.85f; // 0.25 .. 3.00 (Vertical fine-tune ratio)
    float mouseCurve          = 1.12f; // 0.50 .. 2.00 (1.00=Linear, 1.12=Silky Precision near center, <1.0=Snappier)
    float mouseAdsMult        = 0.55f; // 0.20 .. 1.20 (Precision slowdown while holding Aim / RMB / L2)
    float mouseDeadzone       = 0.14f; // 0.00 .. 0.35 (Soft-knee ramped anti-deadzone — zero harsh snap!)
    float mouseSmoothing      = 0.30f; // 0.00 .. 1.00 (Two-stage One-Euro velocity + output slew smoothing)
    bool  mouseInvertY        = false;
    std::array<uint32_t, kPadActionCount> bindings{};

    // -------------------------------------------------------------------------
    // 7. Built-In High-FPS Recorder + DualSense Microphone
    // -------------------------------------------------------------------------
    bool        recGameAudio      = true;
    bool        recMicAudio       = true;
    std::string recOutputFolder;       // Empty = Documents/Aetherix Recordings; UTF-8
    std::string recMicDeviceId;        // Empty = Auto-select DualSense Wireless Controller Mic
    float       recMicGain        = 1.35f; // 0.0 .. 2.5
    float       recGameVolume     = 1.00f; // 0.0 .. 1.5
    bool        recMicNoiseGate   = true;
    int         recFps            = 60;    // 30 or 60
    int         recBitrateMbps    = 18;    // 6 .. 40
    bool        recIncludeOverlay = false;

    // -------------------------------------------------------------------------
    // 8. Aspect Ratio & Screen Stretch (Horizontal / Vertical User Choice!)
    // -------------------------------------------------------------------------
    int   aspectPreset           = 0;     // 0=Native 16:9, 1=Fill Window, 2=4:3 Wide (H), 3=5:4 Wide (H),
                                          // 4=16:10 Wide (H), 5=Vertical Stretch (V), 6=21:9 Ultra, 7=9:16 Portrait, 8=Custom
    int   aspectStretchMode      = 1;     // 0=Full Screen Stretch (Zero Black Bars), 1=Fit Aspect Frame (Keep Full HUD / No Crop)
    float aspectStretchX         = 1.00f; // 0.40 .. 2.00 (Horizontal Stretch: >1.0 wider, <1.0 narrower)
    float aspectStretchY         = 1.00f; // 0.40 .. 2.00 (Vertical Stretch: >1.0 taller, <1.0 shorter)
    bool  aspectApplyToRecording = true;  // Apply custom stretch to MP4 recordings too

    RealGta6OverlayConfig() {
        ResetGta6Bindings();
    }

    void ApplyAspectPreset(int preset) {
        aspectPreset = std::clamp(preset, 0, 8);
        if (preset == 0) {        // Native 16:9
            aspectStretchMode = 1;
            aspectStretchX    = 1.00f;
            aspectStretchY    = 1.00f;
        } else if (preset == 1) { // Fill Window (Auto Stretch Edge-to-Edge)
            aspectStretchMode = 0;
            aspectStretchX    = 1.00f;
            aspectStretchY    = 1.00f;
        } else if (preset == 2) { // 4:3 Stretched (Horizontal Wide)
            aspectStretchMode = 0;
            aspectStretchX    = 1.333f;
            aspectStretchY    = 1.00f;
        } else if (preset == 3) { // 5:4 Stretched (Extra-Wide Horizontal)
            aspectStretchMode = 0;
            aspectStretchX    = 1.422f;
            aspectStretchY    = 1.00f;
        } else if (preset == 4) { // 16:10 Stretched (Subtle Horizontal)
            aspectStretchMode = 0;
            aspectStretchX    = 1.111f;
            aspectStretchY    = 1.00f;
        } else if (preset == 5) { // Vertical Stretch (Tall Full Screen)
            aspectStretchMode = 0;
            aspectStretchX    = 1.00f;
            aspectStretchY    = 1.333f;
        } else if (preset == 6) { // 21:9 Cinema / Ultrawide (Keep Full HUD)
            aspectStretchMode = 1;
            aspectStretchX    = 1.3125f;
            aspectStretchY    = 1.00f;
        } else if (preset == 7) { // 9:16 Vertical / Portrait (Keep Full HUD)
            aspectStretchMode = 1;
            aspectStretchX    = 0.5625f;
            aspectStretchY    = 1.778f;
        }
    }

    void ResetGta6Bindings() {
        bindings[static_cast<int>(PadAction::LStickUp)]    = 'W';
        bindings[static_cast<int>(PadAction::LStickDown)]  = 'S';
        bindings[static_cast<int>(PadAction::LStickLeft)]  = 'A';
        bindings[static_cast<int>(PadAction::LStickRight)] = 'D';
        bindings[static_cast<int>(PadAction::Cross)]       = VK_LSHIFT;   // Sprint / Confirm
        bindings[static_cast<int>(PadAction::Square)]      = VK_SPACE;    // Jump / Climb / Handbrake
        bindings[static_cast<int>(PadAction::Triangle)]    = 'E';         // Enter / Exit Vehicle
        bindings[static_cast<int>(PadAction::Circle)]      = 'R';         // Reload / Melee / Back
        bindings[static_cast<int>(PadAction::R2)]          = VK_LBUTTON;  // Shoot / Accelerate
        bindings[static_cast<int>(PadAction::L2)]          = VK_RBUTTON;  // Aim / Brake-Reverse
        bindings[static_cast<int>(PadAction::L1)]          = VK_TAB;      // Weapon Wheel
        bindings[static_cast<int>(PadAction::R1)]          = 'Q';         // Cover / Handbrake
        bindings[static_cast<int>(PadAction::L3)]          = VK_LCONTROL; // Crouch / Stealth / Horn
        bindings[static_cast<int>(PadAction::R3)]          = 'C';         // Look Behind / Special
        bindings[static_cast<int>(PadAction::Touchpad)]    = 'V';         // Camera View / Touchpad
        bindings[static_cast<int>(PadAction::Options)]     = 'P';         // Pause / Full Map (Esc unlocks mouse like Minecraft!)
        bindings[static_cast<int>(PadAction::Share)]       = VK_F12;      // Capture
        bindings[static_cast<int>(PadAction::PsButton)]    = VK_HOME;     // PS Menu
        bindings[static_cast<int>(PadAction::DpadUp)]      = VK_UP;       // Phone
        bindings[static_cast<int>(PadAction::DpadDown)]    = 'Z';         // Character Wheel / Radar
        bindings[static_cast<int>(PadAction::DpadLeft)]    = VK_LEFT;
        bindings[static_cast<int>(PadAction::DpadRight)]   = 'F';         // Interact / Headlights
    }

    void ResetShooterBindings() {
        ResetGta6Bindings();
        bindings[static_cast<int>(PadAction::Cross)]    = VK_SPACE;    // Jump on X (FPS style)
        bindings[static_cast<int>(PadAction::Square)]   = 'R';         // Reload on Square
        bindings[static_cast<int>(PadAction::Circle)]   = 'C';         // Crouch on Circle
        bindings[static_cast<int>(PadAction::L3)]       = VK_LSHIFT;   // Sprint on L3
        bindings[static_cast<int>(PadAction::Triangle)] = '1';         // Switch weapon
        bindings[static_cast<int>(PadAction::R3)]       = 'V';         // Melee
        bindings[static_cast<int>(PadAction::Touchpad)] = 'M';
    }

    void ApplyDevOverlayPreset(int preset) {
        devPreset = std::clamp(preset, 0, 5);
        if (preset == 0) { // Rockstar Full DevKit (Default — Console ON!)
            devShowConsoleLog   = true;
            devShowBuildStamp   = true;
            devShowPerfStrip    = true;
            devShowAiDebug      = true;
            devShowWorldEvents  = true;
            devShowCoordsWanted = true;
            devShowRagePools    = false;
            devShowRagInput     = false;
            devConsoleDock      = 0;
            devConsoleLines     = 12;
            devConsoleBg        = true;
            devOverlayOpacity   = 0.92f;
            devBuildFlavor      = 0;
        } else if (preset == 1) { // Americas_1 Authentic 2022 Dev Build
            devShowConsoleLog   = true;
            devShowBuildStamp   = true;
            devShowPerfStrip    = false;
            devShowAiDebug      = false;
            devShowWorldEvents  = true;
            devShowCoordsWanted = true;
            devShowRagePools    = false;
            devShowRagInput     = false;
            devConsoleDock      = 0;
            devConsoleLines     = 10;
            devConsoleBg        = true;
            devOverlayOpacity   = 0.90f;
            devBuildFlavor      = 0;
            devAccentPalette    = 2; // BankRelease Amber
        } else if (preset == 2) { // Classic Jet-Black RAGE 9 Console + Perf
            devShowConsoleLog   = true;
            devShowBuildStamp   = true;
            devShowPerfStrip    = true;
            devShowAiDebug      = false;
            devShowWorldEvents  = false;
            devShowCoordsWanted = false;
            devShowRagePools    = false;
            devShowRagInput     = false;
            devConsoleDock      = 4; // Bottom-Full
            devConsoleLines     = 16;
            devConsoleBg        = true;
            devOverlayOpacity   = 0.95f;
            devAccentPalette    = 1; // RAGE Green
        } else if (preset == 3) { // Rockstar RAG Engine Profiler
            devShowConsoleLog   = true;
            devShowBuildStamp   = true;
            devShowPerfStrip    = true;
            devShowAiDebug      = true;
            devShowWorldEvents  = false;
            devShowCoordsWanted = false;
            devShowRagePools    = true;
            devShowRagInput     = true;
            devConsoleDock      = 0;
            devConsoleLines     = 10;
            devConsoleBg        = true;
            devOverlayOpacity   = 0.92f;
            devAccentPalette    = 0; // Rockstar Cyan
        } else if (preset == 4) { // Minimal FPS Strip (Console Closed)
            devShowConsoleLog   = false;
            devShowBuildStamp   = false;
            devShowPerfStrip    = true;
            devShowAiDebug      = false;
            devShowWorldEvents  = false;
            devShowCoordsWanted = false;
            devShowRagePools    = false;
            devShowRagInput     = false;
            devOverlayOpacity   = 0.84f;
        }
    }

    void ApplyReshadePreset(int preset) {
        if (preset == 0) { // Clean Stock
            reshadeEnabled = false;
            fxCasEnabled = false; fxCasStrength = 0.0f;
            fxVibranceEnabled = false; fxVibrance = 0.0f;
            fxSaturationEnabled = false; fxSaturation = 1.0f;
            fxColorToneEnabled = false; fxContrast = 1.0f; fxBrightness = 0.0f; fxGamma = 1.0f; fxTemperature = 0.0f;
            fxAcesEnabled = false; fxAcesStrength = 0.0f;
            fxVignetteEnabled = false; fxVignette = 0.0f;
        } else if (preset == 1) { // Crisp 4K CAS Sharpen
            reshadeEnabled = true;
            fxCasEnabled = true; fxCasStrength = 0.85f;
            fxVibranceEnabled = true; fxVibrance = 0.22f;
            fxSaturationEnabled = false; fxSaturation = 1.05f;
            fxColorToneEnabled = true; fxContrast = 1.05f; fxBrightness = 0.0f; fxGamma = 0.98f; fxTemperature = 0.0f;
            fxAcesEnabled = false; fxAcesStrength = 0.25f;
            fxVignetteEnabled = false; fxVignette = 0.0f;
        } else if (preset == 2) { // Vice City Neon Sunset
            reshadeEnabled = true;
            fxCasEnabled = true; fxCasStrength = 0.72f;
            fxVibranceEnabled = true; fxVibrance = 0.58f;
            fxSaturationEnabled = true; fxSaturation = 1.18f;
            fxColorToneEnabled = true; fxContrast = 1.10f; fxBrightness = 0.01f; fxGamma = 0.96f; fxTemperature = 0.14f;
            fxAcesEnabled = true; fxAcesStrength = 0.55f;
            fxVignetteEnabled = true; fxVignette = 0.22f;
        } else if (preset == 3) { // Cinematic HDR Pop
            reshadeEnabled = true;
            fxCasEnabled = true; fxCasStrength = 0.60f;
            fxVibranceEnabled = true; fxVibrance = 0.32f;
            fxSaturationEnabled = true; fxSaturation = 1.08f;
            fxColorToneEnabled = true; fxContrast = 1.14f; fxBrightness = -0.02f; fxGamma = 0.94f; fxTemperature = -0.04f;
            fxAcesEnabled = true; fxAcesStrength = 0.65f;
            fxVignetteEnabled = true; fxVignette = 0.34f;
        }
    }

    static std::string GetIniPath() {
        wchar_t exePath[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring wp(exePath);
        size_t pos = wp.find_last_of(L"\\/");
        std::wstring dir = (pos != std::wstring::npos) ? wp.substr(0, pos + 1) : L"";
        std::wstring full = dir + L"real_gta6_overlay.ini";
        int len = WideCharToMultiByte(CP_UTF8, 0, full.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string out(len > 0 ? len - 1 : 0, '\0');
        if (len > 1) WideCharToMultiByte(CP_UTF8, 0, full.c_str(), -1, out.data(), len, nullptr, nullptr);
        return out;
    }

    static std::wstring GetIniPathW() {
        wchar_t exePath[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring wp(exePath);
        size_t pos = wp.find_last_of(L"\\/");
        std::wstring dir = (pos != std::wstring::npos) ? wp.substr(0, pos + 1) : L"";
        return dir + L"real_gta6_overlay.ini";
    }

    void Save() const {
        std::ofstream f(GetIniPathW().c_str(), std::ios::out | std::ios::trunc);
        if (!f.is_open()) return;
        f << "[RealGTA6Overlay]\n";
        f << "ui_theme=" << uiTheme << "\n";
        f << "pc_port_showcase=" << (pcPortShowcaseMode ? 1 : 0) << "\n";
        f << "real_gta6_embed_mode=" << realGta6EmbedMode << "\n";
        f << "dev_overlay=" << (inWindowDevOverlay ? 1 : 0) << "\n";
        f << "dev_overlay_style=" << devOverlayStyle << "\n";
        f << "dev_preset=" << devPreset << "\n";
        f << "dev_show_console=" << (devShowConsoleLog ? 1 : 0) << "\n";
        f << "dev_show_build_stamp=" << (devShowBuildStamp ? 1 : 0) << "\n";
        f << "dev_show_perf=" << (devShowPerfStrip ? 1 : 0) << "\n";
        f << "dev_show_ai_debug=" << (devShowAiDebug ? 1 : 0) << "\n";
        f << "dev_show_world_events=" << (devShowWorldEvents ? 1 : 0) << "\n";
        f << "dev_show_coords_wanted=" << (devShowCoordsWanted ? 1 : 0) << "\n";
        f << "dev_show_rage_pools=" << (devShowRagePools ? 1 : 0) << "\n";
        f << "dev_show_rag_input=" << (devShowRagInput ? 1 : 0) << "\n";
        f << "dev_preview_dash=" << (devPreviewOnDashboard ? 1 : 0) << "\n";
        f << "dev_console_dock=" << devConsoleDock << "\n";
        f << "dev_console_lines=" << devConsoleLines << "\n";
        f << "dev_console_filter=" << devConsoleFilter << "\n";
        f << "dev_console_paused=" << (devConsolePaused ? 1 : 0) << "\n";
        f << "dev_accent_palette=" << devAccentPalette << "\n";
        f << "dev_build_flavor=" << devBuildFlavor << "\n";
        f << "dev_hud_scale=" << devHudScale << "\n";
        f << "dev_overlay_opacity=" << devOverlayOpacity << "\n";
        f << "dev_console_speed=" << devConsoleSpeed << "\n";
        f << "dev_console_bg=" << (devConsoleBg ? 1 : 0) << "\n";
        f << "fake_fps_enabled=" << (fakeFpsEnabled ? 1 : 0) << "\n";
        f << "fake_fps_target=" << fakeFpsTarget << "\n";
        f << "fg_enabled=" << (frameGenEnabled ? 1 : 0) << "\n";
        f << "fg_quality=" << frameGenQuality << "\n";
        f << "fg_strength=" << frameGenStrength << "\n";
        f << "fg_hud_protect=" << (frameGenHudProtect ? 1 : 0) << "\n";
        f << "fg_scene_cut=" << frameGenSceneCut << "\n";
        f << "fg_split=" << (frameGenSplitCompare ? 1 : 0) << "\n";
        f << "fg_split_pos=" << frameGenSplitPos << "\n";
        f << "fg_target_fps=" << frameGenTargetFps << "\n";
        f << "fg_model=" << frameGenModel << "\n";
        f << "rs_enabled=" << (reshadeEnabled ? 1 : 0) << "\n";
        f << "rs_cas_on=" << (fxCasEnabled ? 1 : 0) << "\n";
        f << "rs_cas=" << fxCasStrength << "\n";
        f << "rs_vib_on=" << (fxVibranceEnabled ? 1 : 0) << "\n";
        f << "rs_vib=" << fxVibrance << "\n";
        f << "rs_sat_on=" << (fxSaturationEnabled ? 1 : 0) << "\n";
        f << "rs_sat=" << fxSaturation << "\n";
        f << "rs_tone_on=" << (fxColorToneEnabled ? 1 : 0) << "\n";
        f << "rs_contrast=" << fxContrast << "\n";
        f << "rs_brightness=" << fxBrightness << "\n";
        f << "rs_gamma=" << fxGamma << "\n";
        f << "rs_temp=" << fxTemperature << "\n";
        f << "rs_aces_on=" << (fxAcesEnabled ? 1 : 0) << "\n";
        f << "rs_aces=" << fxAcesStrength << "\n";
        f << "rs_vig_on=" << (fxVignetteEnabled ? 1 : 0) << "\n";
        f << "rs_vig=" << fxVignette << "\n";
        f << "kbm_engine_ver=" << mouseEngineVer << "\n";
        f << "kbm_enabled=" << (kbmEnabled ? 1 : 0) << "\n";
        f << "kbm_auto_capture=" << (kbmAutoCaptureMouse ? 1 : 0) << "\n";
        f << "kbm_backend=" << kbmBackend << "\n";
        f << "kbm_master_sens=" << mouseMasterSens << "\n";
        f << "kbm_sens_x=" << mouseSensX << "\n";
        f << "kbm_sens_y=" << mouseSensY << "\n";
        f << "kbm_curve=" << mouseCurve << "\n";
        f << "kbm_ads_mult=" << mouseAdsMult << "\n";
        f << "kbm_deadzone=" << mouseDeadzone << "\n";
        f << "kbm_smooth=" << mouseSmoothing << "\n";
        f << "kbm_invert_y=" << (mouseInvertY ? 1 : 0) << "\n";
        for (int i = 0; i < kPadActionCount; ++i) {
            const auto& m = GetPadActionMeta(static_cast<PadAction>(i));
            f << "bind_" << m.keyName << "=" << bindings[i] << "\n";
        }
        f << "rec_game_audio=" << (recGameAudio ? 1 : 0) << "\n";
        f << "rec_mic_audio=" << (recMicAudio ? 1 : 0) << "\n";
        f << "rec_output_folder=" << recOutputFolder << "\n";
        f << "rec_mic_id=" << recMicDeviceId << "\n";
        f << "rec_mic_gain=" << recMicGain << "\n";
        f << "rec_game_vol=" << recGameVolume << "\n";
        f << "rec_mic_gate=" << (recMicNoiseGate ? 1 : 0) << "\n";
        f << "rec_fps=" << recFps << "\n";
        f << "rec_bitrate=" << recBitrateMbps << "\n";
        f << "rec_overlay=" << (recIncludeOverlay ? 1 : 0) << "\n";
        f << "aspect_preset=" << aspectPreset << "\n";
        f << "aspect_stretch_mode=" << aspectStretchMode << "\n";
        f << "aspect_stretch_x=" << aspectStretchX << "\n";
        f << "aspect_stretch_y=" << aspectStretchY << "\n";
        f << "aspect_apply_rec=" << (aspectApplyToRecording ? 1 : 0) << "\n";
    }

    void Load() {
        std::ifstream f(GetIniPathW().c_str());
        if (!f.is_open()) return;
        int loadedMouseVer = 1;
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '[' || line[0] == '#') continue;
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = line.substr(0, eq);
            std::string v = line.substr(eq + 1);
            while (!v.empty() && (v.back() == '\r' || v.back() == '\n')) v.pop_back();
            auto toBool = [&]() { return (v == "1" || v == "true"); };
            auto toInt  = [&](int def) { try { return std::stoi(v); } catch (...) { return def; } };
            auto toFlt  = [&](float def) { try { return std::stof(v); } catch (...) { return def; } };

            if (k == "ui_theme") uiTheme = std::clamp(toInt(0), 0, 4);
            else if (k == "pc_port_showcase") pcPortShowcaseMode = toBool();
            else if (k == "real_gta6_embed_mode") realGta6EmbedMode = std::clamp(toInt(0), 0, 1);
            else if (k == "dev_overlay") inWindowDevOverlay = toBool();
            else if (k == "dev_overlay_style") devOverlayStyle = std::clamp(toInt(0), 0, 2);
            else if (k == "dev_preset") devPreset = std::clamp(toInt(0), 0, 5);
            else if (k == "dev_show_console") devShowConsoleLog = toBool();
            else if (k == "dev_show_build_stamp") devShowBuildStamp = toBool();
            else if (k == "dev_show_perf") devShowPerfStrip = toBool();
            else if (k == "dev_show_ai_debug") devShowAiDebug = toBool();
            else if (k == "dev_show_world_events") devShowWorldEvents = toBool();
            else if (k == "dev_show_coords_wanted") devShowCoordsWanted = toBool();
            else if (k == "dev_show_rage_pools") devShowRagePools = toBool();
            else if (k == "dev_show_rag_input") devShowRagInput = toBool();
            else if (k == "dev_preview_dash") devPreviewOnDashboard = toBool();
            else if (k == "dev_console_dock") devConsoleDock = std::clamp(toInt(0), 0, 4);
            else if (k == "dev_console_lines") devConsoleLines = std::clamp(toInt(12), 4, 24);
            else if (k == "dev_console_filter") devConsoleFilter = std::clamp(toInt(0), 0, 4);
            else if (k == "dev_console_paused") devConsolePaused = toBool();
            else if (k == "dev_accent_palette") devAccentPalette = std::clamp(toInt(0), 0, 4);
            else if (k == "dev_build_flavor") devBuildFlavor = std::clamp(toInt(0), 0, 3);
            else if (k == "dev_hud_scale") devHudScale = std::clamp(toFlt(1.0f), 0.80f, 1.35f);
            else if (k == "dev_overlay_opacity") devOverlayOpacity = std::clamp(toFlt(0.92f), 0.35f, 1.0f);
            else if (k == "dev_console_speed") devConsoleSpeed = std::clamp(toFlt(24.0f), 4.0f, 60.0f);
            else if (k == "dev_console_bg") devConsoleBg = toBool();
            else if (k == "fake_fps_enabled") fakeFpsEnabled = toBool();
            else if (k == "fake_fps_target") fakeFpsTarget = std::clamp(toInt(30), 1, 60);
            else if (k == "fg_enabled") frameGenEnabled = toBool();
            else if (k == "fg_quality") frameGenQuality = std::clamp(toInt(0), 0, 2);
            else if (k == "fg_strength") frameGenStrength = std::clamp(toFlt(1.0f), 0.0f, 1.0f);
            else if (k == "fg_hud_protect") frameGenHudProtect = toBool();
            else if (k == "fg_scene_cut") frameGenSceneCut = std::clamp(toFlt(0.20f), 0.05f, 0.60f);
            else if (k == "fg_split") frameGenSplitCompare = toBool();
            else if (k == "fg_split_pos") frameGenSplitPos = std::clamp(toFlt(0.5f), 0.05f, 0.95f);
            else if (k == "fg_model") frameGenModel = std::clamp(toInt(0), 0, 8);
            else if (k == "fg_target_fps") frameGenTargetFps = std::clamp(toInt(60), 60, 320);
            else if (k == "rs_enabled") reshadeEnabled = toBool();
            else if (k == "rs_cas_on") fxCasEnabled = toBool();
            else if (k == "rs_cas") fxCasStrength = std::clamp(toFlt(0.65f), 0.0f, 1.5f);
            else if (k == "rs_vib_on") fxVibranceEnabled = toBool();
            else if (k == "rs_vib") fxVibrance = std::clamp(toFlt(0.35f), -1.0f, 1.5f);
            else if (k == "rs_sat_on") fxSaturationEnabled = toBool();
            else if (k == "rs_sat") fxSaturation = std::clamp(toFlt(1.18f), 0.0f, 2.0f);
            else if (k == "rs_tone_on") fxColorToneEnabled = toBool();
            else if (k == "rs_contrast") fxContrast = std::clamp(toFlt(1.06f), 0.5f, 1.6f);
            else if (k == "rs_brightness") fxBrightness = std::clamp(toFlt(0.0f), -0.35f, 0.35f);
            else if (k == "rs_gamma") fxGamma = std::clamp(toFlt(1.0f), 0.65f, 1.50f);
            else if (k == "rs_temp") fxTemperature = std::clamp(toFlt(0.0f), -0.50f, 0.50f);
            else if (k == "rs_aces_on") fxAcesEnabled = toBool();
            else if (k == "rs_aces") fxAcesStrength = std::clamp(toFlt(0.45f), 0.0f, 1.0f);
            else if (k == "rs_vig_on") fxVignetteEnabled = toBool();
            else if (k == "rs_vig") fxVignette = std::clamp(toFlt(0.25f), 0.0f, 1.0f);
            else if (k == "kbm_engine_ver") loadedMouseVer = toInt(1);
            else if (k == "kbm_enabled") kbmEnabled = toBool();
            else if (k == "kbm_auto_capture") kbmAutoCaptureMouse = toBool();
            else if (k == "kbm_backend") kbmBackend = std::clamp(toInt(0), 0, 2);
            else if (k == "kbm_master_sens") mouseMasterSens = std::clamp(toFlt(1.00f), 0.10f, 6.00f);
            else if (k == "kbm_sens_x") mouseSensX = std::clamp(toFlt(1.00f), 0.25f, 3.00f);
            else if (k == "kbm_sens_y") mouseSensY = std::clamp(toFlt(0.85f), 0.25f, 3.00f);
            else if (k == "kbm_curve") mouseCurve = std::clamp(toFlt(1.12f), 0.50f, 2.00f);
            else if (k == "kbm_ads_mult") mouseAdsMult = std::clamp(toFlt(0.55f), 0.20f, 1.20f);
            else if (k == "kbm_deadzone") mouseDeadzone = std::clamp(toFlt(0.14f), 0.00f, 0.35f);
            else if (k == "kbm_smooth") mouseSmoothing = std::clamp(toFlt(0.30f), 0.00f, 1.00f);
            else if (k == "kbm_invert_y") mouseInvertY = toBool();
            else if (k == "rec_game_audio") recGameAudio = toBool();
            else if (k == "rec_mic_audio") recMicAudio = toBool();
            else if (k == "rec_output_folder") recOutputFolder = v;
            else if (k == "rec_mic_id") recMicDeviceId = v;
            else if (k == "rec_mic_gain") recMicGain = std::clamp(toFlt(1.35f), 0.0f, 2.5f);
            else if (k == "rec_game_vol") recGameVolume = std::clamp(toFlt(1.0f), 0.0f, 1.5f);
            else if (k == "rec_mic_gate") recMicNoiseGate = toBool();
            else if (k == "rec_fps") recFps = (toInt(60) == 30) ? 30 : 60;
            else if (k == "rec_bitrate") recBitrateMbps = std::clamp(toInt(18), 6, 40);
            else if (k == "rec_overlay") recIncludeOverlay = toBool();
            else if (k == "aspect_preset") aspectPreset = std::clamp(toInt(0), 0, 8);
            else if (k == "aspect_stretch_mode") aspectStretchMode = std::clamp(toInt(0), 0, 1);
            else if (k == "aspect_stretch_x") aspectStretchX = std::clamp(toFlt(1.00f), 0.40f, 2.00f);
            else if (k == "aspect_stretch_y") aspectStretchY = std::clamp(toFlt(1.00f), 0.40f, 2.00f);
            else if (k == "aspect_apply_rec") aspectApplyToRecording = toBool();
            else if (k.rfind("bind_", 0) == 0) {
                std::string suffix = k.substr(5);
                for (int i = 0; i < kPadActionCount; ++i) {
                    const auto& m = GetPadActionMeta(static_cast<PadAction>(i));
                    if (suffix == m.keyName) {
                        bindings[i] = static_cast<uint32_t>(std::max(0, toInt(static_cast<int>(bindings[i]))));
                        break;
                    }
                }
            }
        }
        // Automatically migrate legacy snappy v1 mouse tuning (1.80 / 0.70 / 0.20 / 0.06) to smooth v2!
        if (loadedMouseVer < 2) {
            mouseEngineVer  = 2;
            mouseMasterSens = 1.00f;
            mouseSensX      = 1.00f;
            mouseSensY      = 0.85f;
            mouseCurve      = 1.12f;
            mouseAdsMult    = 0.55f;
            mouseDeadzone   = 0.14f;
            mouseSmoothing  = 0.30f;
            Save();
        } else {
            mouseEngineVer = loadedMouseVer;
        }
    }
};

} // namespace vicebox

#endif // _WIN32
