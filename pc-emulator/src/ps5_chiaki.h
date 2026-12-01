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
#include <winhttp.h>
#include <bcrypt.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "chiaki_diagnostics.h"
#include "ps5_vault.h"
#include "ps5_protocol.h"
#include "dev_overlay.h"
#include "exe_embed_host.h"
#include "real_gta6_config.h"

namespace vicebox {

// Official unmodified chiaki-ng v1.10.1 Windows x64 portable release (pinned SHA-256)
static constexpr const char* kChiakiReleaseVersion = "1.10.1";
static constexpr const char* kChiakiReleaseZipUrl  =
    "https://github.com/chiaki-ng/chiaki-ng/releases/download/v1.10.1/chiaki-ng-win_x64-MSYS2-portable-1.10.1.zip";
static constexpr const char* kChiakiReleaseSha256  =
    "6ca3f5e6780608104d79345ab7755cfa77fefc33a41ae10651a874c43f54ea57";
static constexpr uint64_t    kChiakiReleaseBytes   = 118676648ULL;
static constexpr const char* kChiakiWikiAccountUrl =
    "https://streetpea.github.io/chiaki-ng/setup/configuration/#obtaining-your-psn-account-id";

struct RealGta6Settings {
    bool res1080p          = true;   // true=1080p, false=720p
    int  fps               = 60;     // 60 or 30
    int  bitrateMbps       = 20;     // 5..50 Mbps (default 20)
    bool useHevc           = false;  // false=H.264 (default), true=HEVC/H.265
    bool supersample720p   = false;  // Render 1080p stream onto 720p viewport with Lanczos downscale
    bool showStreamStats   = true;   // Show live latency, bitrate, fps, running app HUD
    bool sleepOnDisconnect = false;  // Put PS5 to Rest Mode on disconnect
};

struct Ps5StreamStats {
    bool   active           = false;
    bool   connected        = false;
    double latencyMs        = 0.0;
    double bitrateMbps      = 0.0;
    double fps              = 0.0;
    double packetLossPct    = 0.0;
    int    framesLost       = 0;
    std::string codecLabel  = "H.264";
    std::string resLabel    = "1080p60";
    std::string runningApp;
    bool   supersample      = false;
};

enum class RealGta6Phase {
    Idle = 0,
    DownloadingChiaki,
    WakingPs5,
    LaunchingChiaki,
    ConnectingStream,
    Streaming,
    Error
};

struct RealGta6StatusSnapshot {
    RealGta6Phase phase = RealGta6Phase::Idle;
    std::string phaseKey = "idle";
    std::string message;
    std::string error;
    float progress       = 0.0f; // 0..1
    Ps5StreamStats stats;
};

class RealGta6Controller {
public:
    RealGta6Controller() = default;
    ~RealGta6Controller() { Shutdown(); }

    void Init(DevTargetController* devCtrl, EmbeddedExeHost* exeHost,
              std::function<void(const std::string&)> onLog) {
        devCtrl_ = devCtrl;
        exeHost_ = exeHost;
        onLog_   = std::move(onLog);
        ReloadVault();
    }

    bool ReloadVault() {
        std::lock_guard<std::mutex> lk(mu_);
        std::string err;
        bool ok = Ps5CredentialVault::Load(creds_, err);
        return ok && creds_.IsComplete();
    }

    Ps5Credentials GetCredsCopy() const {
        std::lock_guard<std::mutex> lk(mu_);
        return creds_;
    }

    void SetCredsInMemory(const Ps5Credentials& c) {
        std::lock_guard<std::mutex> lk(mu_);
        creds_ = c;
    }

    bool HasRegisteredPs5() const {
        std::lock_guard<std::mutex> lk(mu_);
        return creds_.IsComplete();
    }

    void ForgetPs5() {
        Disconnect(false);
        std::lock_guard<std::mutex> lk(mu_);
        Ps5CredentialVault::ForgetAll(creds_);
        if (onLog_) onLog_("[REALGTA6] Wiped DPAPI PS5 vault and cleared temporary chiaki-ng credentials.");
    }

    static std::wstring GetChiakiInstallBaseW() {
        wchar_t localApp[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH) && localApp[0]) {
            std::wstring base = std::wstring(localApp) + L"\\Aetherix";
            CreateDirectoryW(base.c_str(), nullptr);
            base += L"\\chiaki-ng";
            CreateDirectoryW(base.c_str(), nullptr);
            return base;
        }
        return L".\\chiaki-ng";
    }

    static std::wstring FindChiakiExePathW() {
        auto exists = [](const std::wstring& p) {
            DWORD a = GetFileAttributesW(p.c_str());
            return (a != INVALID_FILE_ATTRIBUTES) && !(a & FILE_ATTRIBUTE_DIRECTORY);
        };

        wchar_t exeBuf[MAX_PATH]{};
        if (GetModuleFileNameW(nullptr, exeBuf, MAX_PATH) > 0) {
            std::wstring exeDir(exeBuf);
            size_t sl = exeDir.find_last_of(L"\\/");
            if (sl != std::wstring::npos) {
                exeDir = exeDir.substr(0, sl);
                const std::wstring localCandidates[] = {
                    exeDir + L"\\chiaki-ng-Win\\chiaki.exe",
                    exeDir + L"\\chiaki-ng\\chiaki.exe",
                    exeDir + L"\\chiaki-ng\\chiaki-ng-Win\\chiaki.exe"
                };
                for (const auto& c : localCandidates) {
                    if (exists(c)) return c;
                }
            }
        }

        std::wstring verDir = GetChiakiInstallBaseW() + L"\\v1.10.1";
        const std::wstring appCandidates[] = {
            verDir + L"\\chiaki-ng-Win\\chiaki.exe",
            verDir + L"\\chiaki.exe"
        };
        for (const auto& c : appCandidates) {
            if (exists(c)) return c;
        }

        // Backwards-compatible fallback: reuse already-downloaded chiaki-ng from previous installs!
        wchar_t localApp[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH) && localApp[0]) {
            std::wstring legVer = std::wstring(localApp) + L"\\ViceBoxX\\chiaki-ng\\v1.10.1";
            const std::wstring legCandidates[] = {
                legVer + L"\\chiaki-ng-Win\\chiaki.exe",
                legVer + L"\\chiaki.exe"
            };
            for (const auto& c : legCandidates) {
                if (exists(c)) return c;
            }
        }
        return L"";
    }

    static bool ComputeFileSha256Hex(const std::wstring& filePath, std::string& outHex) {
        outHex.clear();
        HANDLE hFile = CreateFileW(filePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                   OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (hFile == INVALID_HANDLE_VALUE) return false;

        BCRYPT_ALG_HANDLE hAlg = nullptr;
        BCRYPT_HASH_HANDLE hHash = nullptr;
        bool ok = false;

        if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) {
            DWORD objLen = 0, cbRes = 0;
            if (BCRYPT_SUCCESS(BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &cbRes, 0)) && objLen > 0) {
                std::vector<BYTE> obj(objLen);
                if (BCRYPT_SUCCESS(BCryptCreateHash(hAlg, &hHash, obj.data(), objLen, nullptr, 0, 0))) {
                    std::vector<BYTE> buf(131072);
                    DWORD rd = 0;
                    bool ioOk = true;
                    while (ReadFile(hFile, buf.data(), static_cast<DWORD>(buf.size()), &rd, nullptr) && rd > 0) {
                        if (!BCRYPT_SUCCESS(BCryptHashData(hHash, buf.data(), rd, 0))) {
                            ioOk = false;
                            break;
                        }
                    }
                    uint8_t digest[32]{};
                    if (ioOk && BCRYPT_SUCCESS(BCryptFinishHash(hHash, digest, 32, 0))) {
                        outHex = ps5_codec::BytesToHex(digest, 32);
                        ok = true;
                    }
                    BCryptDestroyHash(hHash);
                }
            }
            BCryptCloseAlgorithmProvider(hAlg, 0);
        }

        CloseHandle(hFile);
        return ok;
    }

    /**
     * Downloads official unmodified chiaki-ng v1.10.1 Windows x64 portable zip from
     * GitHub Releases, verifies its SHA-256 against the pinned digest, and extracts it.
     */
    static bool EnsureChiakiInstalled(const std::function<void(float, const std::string&)>& onProgress,
                                      std::wstring& outExePath,
                                      std::string& outError,
                                      const std::atomic<bool>* cancelFlag = nullptr) {
        outError.clear();
        outExePath = FindChiakiExePathW();
        if (!outExePath.empty()) {
            if (onProgress) onProgress(1.0f, "Official chiaki-ng v1.10.1 ready.");
            return true;
        }

        std::wstring baseDir = GetChiakiInstallBaseW();
        std::wstring verDir = baseDir + L"\\v1.10.1";
        CreateDirectoryW(verDir.c_str(), nullptr);
        std::wstring zipTmp = baseDir + L"\\chiaki-ng-1.10.1.zip.tmp";

        if (onProgress) onProgress(0.02f, "Downloading official chiaki-ng v1.10.1 from GitHub Releases (~113 MB)...");

        HINTERNET hSess = WinHttpOpen(
            L"ViceBoxX-ChiakiInstaller/3.4",
            WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hSess) {
            outError = "WinHTTP failed to initialize for chiaki-ng download.";
            return false;
        }
        WinHttpSetTimeouts(hSess, 15000, 20000, 30000, 90000);
        DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(hSess, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));

        URL_COMPONENTSW uc{};
        uc.dwStructSize = sizeof(uc);
        wchar_t hostBuf[256]{};
        wchar_t pathBuf[1024]{};
        uc.lpszHostName = hostBuf;
        uc.dwHostNameLength = 256;
        uc.lpszUrlPath = pathBuf;
        uc.dwUrlPathLength = 1024;
        std::wstring wUrl = Utf8ToWideLocal(kChiakiReleaseZipUrl);
        if (!WinHttpCrackUrl(wUrl.c_str(), 0, 0, &uc)) {
            WinHttpCloseHandle(hSess);
            outError = "Failed parsing chiaki-ng release URL.";
            return false;
        }

        HINTERNET hConn = WinHttpConnect(hSess, uc.lpszHostName, uc.nPort, 0);
        if (!hConn) {
            WinHttpCloseHandle(hSess);
            outError = "Could not connect to github.com to download official chiaki-ng. Check your internet connection.";
            return false;
        }

        HINTERNET hReq = WinHttpOpenRequest(
            hConn, L"GET", uc.lpszUrlPath, nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
            (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0);
        if (!hReq) {
            WinHttpCloseHandle(hConn);
            WinHttpCloseHandle(hSess);
            outError = "Failed opening HTTPS request for chiaki-ng release.";
            return false;
        }

        bool dlOk = false;
        if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) &&
            WinHttpReceiveResponse(hReq, nullptr)) {
            DWORD statusCode = 0, scSz = sizeof(statusCode);
            WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &scSz, WINHTTP_NO_HEADER_INDEX);
            if (statusCode == 200) {
                uint64_t totalBytes = kChiakiReleaseBytes;
                wchar_t clBuf[64]{};
                DWORD clSz = sizeof(clBuf);
                if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                                        clBuf, &clSz, WINHTTP_NO_HEADER_INDEX)) {
                    uint64_t parsedCl = _wcstoui64(clBuf, nullptr, 10);
                    if (parsedCl > 1024 * 1024) totalBytes = parsedCl;
                }

                HANDLE hFile = CreateFileW(zipTmp.c_str(), GENERIC_WRITE, 0, nullptr,
                                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (hFile != INVALID_HANDLE_VALUE) {
                    std::vector<BYTE> chunk(131072);
                    uint64_t gotTotal = 0;
                    ULONGLONG lastUiMs = 0;
                    dlOk = true;

                    DWORD avail = 0;
                    while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                        if (cancelFlag && cancelFlag->load()) {
                            dlOk = false;
                            outError = "Download cancelled.";
                            break;
                        }
                        DWORD toRead = std::min<DWORD>(avail, static_cast<DWORD>(chunk.size()));
                        DWORD rd = 0;
                        if (!WinHttpReadData(hReq, chunk.data(), toRead, &rd) || rd == 0) {
                            dlOk = false;
                            break;
                        }
                        DWORD wr = 0;
                        if (!WriteFile(hFile, chunk.data(), rd, &wr, nullptr) || wr != rd) {
                            dlOk = false;
                            outError = "Disk write failed while saving chiaki-ng zip.";
                            break;
                        }
                        gotTotal += rd;
                        ULONGLONG now = GetTickCount64();
                        if (onProgress && (now - lastUiMs >= 150ULL)) {
                            lastUiMs = now;
                            float frac = std::clamp(static_cast<float>(gotTotal) / static_cast<float>(totalBytes), 0.02f, 0.84f);
                            char msg[160];
                            std::snprintf(msg, sizeof(msg),
                                          "Downloading official chiaki-ng v1.10.1 (%.1f / %.1f MB)...",
                                          static_cast<double>(gotTotal) / (1024.0 * 1024.0),
                                          static_cast<double>(totalBytes) / (1024.0 * 1024.0));
                            onProgress(frac, msg);
                        }
                    }
                    CloseHandle(hFile);
                    if (dlOk && gotTotal < 20ULL * 1024 * 1024) {
                        dlOk = false;
                        outError = "Downloaded chiaki-ng archive was incomplete. Check your internet connection and retry.";
                    }
                } else {
                    outError = "Could not create temp zip file in %LOCALAPPDATA%\\Aetherix\\chiaki-ng.";
                }
            } else {
                outError = "GitHub Releases returned HTTP " + std::to_string(statusCode) + " while downloading chiaki-ng.";
            }
        } else {
            outError = "Network error downloading official chiaki-ng v1.10.1 from GitHub.";
        }

        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSess);

        if (!dlOk) {
            DeleteFileW(zipTmp.c_str());
            return false;
        }

        if (onProgress) onProgress(0.87f, "Verifying SHA-256 cryptographic signature of chiaki-ng v1.10.1...");
        std::string actualSha;
        if (!ComputeFileSha256Hex(zipTmp, actualSha) || actualSha != kChiakiReleaseSha256) {
            DeleteFileW(zipTmp.c_str());
            outError = "SECURITY CHECK FAILED: Downloaded chiaki-ng zip SHA-256 did not match pinned official v1.10.1 hash! File deleted.";
            return false;
        }

        if (onProgress) onProgress(0.92f, "SHA-256 verified! Extracting unmodified chiaki-ng v1.10.1...");

        auto runSilentCmd = [](const std::wstring& cmd) -> bool {
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION pi{};
            std::vector<wchar_t> buf(cmd.begin(), cmd.end());
            buf.push_back(L'\0');
            if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE,
                                CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                return false;
            }
            WaitForSingleObject(pi.hProcess, 90000);
            DWORD exitCode = 1;
            GetExitCodeProcess(pi.hProcess, &exitCode);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return exitCode == 0;
        };

        std::wstring tarCmd = L"tar.exe -xf \"" + zipTmp + L"\" -C \"" + verDir + L"\"";
        bool extracted = runSilentCmd(tarCmd);
        if (!extracted || FindChiakiExePathW().empty()) {
            std::wstring psCmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \"Expand-Archive -LiteralPath '" +
                                 zipTmp + L"' -DestinationPath '" + verDir + L"' -Force\"";
            extracted = runSilentCmd(psCmd);
        }

        DeleteFileW(zipTmp.c_str());

        outExePath = FindChiakiExePathW();
        if (!extracted || outExePath.empty()) {
            outError = "Failed extracting chiaki-ng v1.10.1 portable archive to %LOCALAPPDATA%\\Aetherix\\chiaki-ng.";
            return false;
        }

        if (onProgress) onProgress(1.0f, "Official chiaki-ng v1.10.1 verified (SHA-256 OK) and installed!");
        return true;
    }

    /**
     * Writes an isolated ephemeral QSettings profile ("vicebox_gta6") for official chiaki.exe:
     *   - Encodes QByteArray keys (`server_mac`, `rp_regist_key`, `rp_key`) using Qt 6's exact
     *     QWinSettingsPrivate `@ByteArray(...)` UTF-16LE Registry format (REG_BINARY without NUL
     *     when containing 0x00 bytes, REG_SZ with NUL otherwise) so chiaki-ng loads all 6/16/16
     *     credential bytes cleanly instead of all zeros!
     *   - Escapes leading '@' as '@@' for QString values (e.g. `server_nickname`).
     *   - render_backend = "opengl" & vulkan_startup_pending = "false" (prevents Vulkan swapchain
     *     loss / detached fallback relaunch when embedded inside ViceBox X!)
     *   - window_type = "Adjust Manually" & fullscreen_doubleclick = "false" (prevents showFullScreen!)
     *   - geometry / stream_geometry pre-seeded to ViceBox X's exact viewport rect (prevents showMaximized!)
     *   - hw_decoder = "auto" (NVDEC / D3D11VA hardware acceleration)
     */
    static bool WriteEphemeralChiakiProfile(const Ps5Credentials& creds, const RealGta6Settings& cfg,
                                            const RECT& initialViewportRect) {
        auto regSetRawStr = [](HKEY hk, const wchar_t* name, const std::wstring& val) {
            RegSetValueExW(hk, name, 0, REG_SZ,
                           reinterpret_cast<const BYTE*>(val.c_str()),
                           static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
        };
        auto regSetQString = [&](HKEY hk, const wchar_t* name, const std::wstring& val) {
            // Qt QSettingsPrivate::variantToString escapes strings starting with '@' as "@@..."
            std::wstring escaped = (!val.empty() && val[0] == L'@') ? (L"@" + val) : val;
            regSetRawStr(hk, name, escaped);
        };
        auto regSetDword = [](HKEY hk, const wchar_t* name, DWORD val) {
            RegSetValueExW(hk, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
        };
        auto regSetQByteArray = [](HKEY hk, const wchar_t* name, const uint8_t* data, size_t len) {
            // Exact match to Qt 6 QWinSettingsPrivate::set() + QSettingsPrivate::variantToString():
            // "@ByteArray(" + each raw byte 0x00..0xFF widened 1:1 to UTF-16 wchar_t + ")".
            // If any wchar_t is 0x0000 (embedded NUL), Qt stores REG_BINARY of exact wchar byte
            // count (NO trailing NUL); otherwise Qt stores REG_SZ with trailing NUL.
            std::wstring encoded;
            encoded.reserve(12 + len);
            encoded.append(L"@ByteArray(");
            bool hasZero = false;
            for (size_t i = 0; i < len; ++i) {
                if (data[i] == 0) hasZero = true;
                encoded.push_back(static_cast<wchar_t>(data[i]));
            }
            encoded.push_back(L')');
            if (hasZero) {
                RegSetValueExW(hk, name, 0, REG_BINARY,
                               reinterpret_cast<const BYTE*>(encoded.data()),
                               static_cast<DWORD>(encoded.size() * sizeof(wchar_t)));
            } else {
                RegSetValueExW(hk, name, 0, REG_SZ,
                               reinterpret_cast<const BYTE*>(encoded.c_str()),
                               static_cast<DWORD>((encoded.size() + 1) * sizeof(wchar_t)));
            }
        };

        Ps5CredentialVault::ScrubEphemeralChiakiRegistry(true);

        HKEY hkRoot = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Chiaki\\Chiaki-vicebox_gta6",
                            0, nullptr, 0, KEY_WRITE, nullptr, &hkRoot, nullptr) != ERROR_SUCCESS) {
            return false;
        }
        regSetDword(hkRoot, L"version", 2);
        RegCloseKey(hkRoot);

        HKEY hkHosts = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Chiaki\\Chiaki-vicebox_gta6\\registered_hosts",
                            0, nullptr, 0, KEY_WRITE, nullptr, &hkHosts, nullptr) == ERROR_SUCCESS) {
            regSetRawStr(hkHosts, L"size", L"1");
            RegCloseKey(hkHosts);
        }

        HKEY hkHost1 = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Chiaki\\Chiaki-vicebox_gta6\\registered_hosts\\1",
                            0, nullptr, 0, KEY_WRITE, nullptr, &hkHost1, nullptr) == ERROR_SUCCESS) {
            regSetDword(hkHost1, L"target", 1000100); // CHIAKI_TARGET_PS5_1
            regSetQString(hkHost1, L"server_nickname", Utf8ToWideLocal(creds.serverNickname));
            regSetQByteArray(hkHost1, L"server_mac", creds.serverMac.data(), creds.serverMac.size());
            regSetQByteArray(hkHost1, L"rp_regist_key", creds.rpRegistKey.data(), creds.rpRegistKey.size());
            regSetQByteArray(hkHost1, L"rp_key", creds.rpKey.data(), creds.rpKey.size());
            regSetDword(hkHost1, L"rp_key_type", creds.rpKeyType);
            regSetRawStr(hkHost1, L"console_pin", L"0");
            RegCloseKey(hkHost1);
        }

        HKEY hkSet = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Chiaki\\Chiaki-vicebox_gta6\\settings",
                            0, nullptr, 0, KEY_WRITE, nullptr, &hkSet, nullptr) == ERROR_SUCCESS) {
            const bool want1080p = cfg.res1080p || cfg.supersample720p;
            regSetRawStr(hkSet, L"resolution_local_ps5", want1080p ? L"1080p" : L"720p");
            regSetDword(hkSet, L"fps_local_ps5", static_cast<DWORD>(cfg.fps == 30 ? 30 : 60));
            DWORD kbps = static_cast<DWORD>(std::clamp(cfg.bitrateMbps, 5, 50) * 1000);
            regSetDword(hkSet, L"bitrate_local_ps5", kbps);
            regSetRawStr(hkSet, L"codec_local_ps5", cfg.useHevc ? L"h265" : L"h264");
            regSetRawStr(hkSet, L"hw_decoder", L"auto");

            // Force OpenGL + non-fullscreen resizable window pre-sized to ViceBox X viewport!
            regSetRawStr(hkSet, L"render_backend", L"opengl");
            regSetRawStr(hkSet, L"vulkan_startup_pending", L"false");
            regSetRawStr(hkSet, L"window_type", L"Adjust Manually");
            regSetRawStr(hkSet, L"fullscreen_doubleclick", L"false");
            regSetRawStr(hkSet, L"disconnect_action", cfg.sleepOnDisconnect ? L"sleep" : L"nothing");
            regSetRawStr(hkSet, L"keyboard_enabled", L"true");
            // Compositor mode keeps Aetherix foreground while Chiaki is behind it.
            // Chiaki's SDL controller manager otherwise ignores the virtual pad.
            regSetRawStr(hkSet, L"allow_joystick_background_events", L"true");
            regSetRawStr(hkSet, L"mouse_touch_enabled", L"false");

            int gx = static_cast<int>(initialViewportRect.left) + 8;
            int gy = static_cast<int>(initialViewportRect.top) + 8;
            int gw = std::max(640, static_cast<int>(initialViewportRect.right - initialViewportRect.left) - 16);
            int gh = std::max(360, static_cast<int>(initialViewportRect.bottom - initialViewportRect.top) - 16);
            wchar_t geomBuf[128]{};
            std::swprintf(geomBuf, 128, L"@Rect(%d %d %d %d)", gx, gy, gw, gh);
            regSetRawStr(hkSet, L"geometry", geomBuf);
            regSetRawStr(hkSet, L"stream_geometry", geomBuf);
            RegCloseKey(hkSet);
        }

        // Write collision-free internal keymap for ViceBox X's Zero-Driver KBM->Controller Bridge
        // (avoids S/Z/M/O/Q/F11 so Ctrl+Key never triggers chiaki-ng shortcuts!)
        HKEY hkKm = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Chiaki\\Chiaki-vicebox_gta6\\keymap",
                            0, nullptr, 0, KEY_WRITE, nullptr, &hkKm, nullptr) == ERROR_SUCCESS) {
            for (int i = 0; i < kPadActionCount; ++i) {
                const auto& m = GetPadActionMeta(static_cast<PadAction>(i));
                regSetRawStr(hkKm, Utf8ToWideLocal(m.chiakiRegKey).c_str(), Utf8ToWideLocal(m.chiakiQtName));
            }
            regSetRawStr(hkKm, L"right_stick_up",    L"PgUp");
            regSetRawStr(hkKm, L"right_stick_down",  L"PgDown");
            regSetRawStr(hkKm, L"right_stick_left",  L"N");
            regSetRawStr(hkKm, L"right_stick_right", L"V");
            RegCloseKey(hkKm);
        }

        HKEY hkPl = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Chiaki\\pl_render_params\\placebo_settings",
                            0, nullptr, 0, KEY_WRITE, nullptr, &hkPl, nullptr) == ERROR_SUCCESS) {
            regSetRawStr(hkPl, L"version", L"0");
            regSetRawStr(hkPl, L"downscaler", cfg.supersample720p ? L"lanczos" : L"hermite");
            regSetRawStr(hkPl, L"upscaler", L"ewa_lanczos");
            RegCloseKey(hkPl);
        }
        return true;
    }

    /**
     * Direct PS5 Remote Play connect — NO fake intro, NO fake console UI, NO Home-screen
     * script/tile finder! Wakes PS5 if needed, launches unmodified chiaki-ng in OpenGL
     * windowed mode, and immediately embeds your live PS5 screen inside the ViceBox X window.
     */
    bool StartDirectConnect(const RealGta6Settings& settings, const RECT& viewportRect, std::string& outError) {
        outError.clear();
        Ps5Credentials creds = GetCredsCopy();
        if (!creds.IsComplete()) {
            outError = "PS5 is not paired yet. Scan your LAN and enter your PSN Account ID + 8-digit PIN below first.";
            return false;
        }
        if (!devCtrl_ || !exeHost_) {
            outError = "Internal emulator host not initialized.";
            return false;
        }

        StopWorkerOnly();

        {
            std::lock_guard<std::mutex> lk(mu_);
            activeSettings_ = settings;
            lastChiakiError_.clear();
            chiakiTransportFailure_ = false;
            recentChiakiLines_.clear();
            launchFileTime_.dwLowDateTime = 0;
            launchFileTime_.dwHighDateTime = 0;
            launchTickMs_ = 0;
            status_ = RealGta6StatusSnapshot{};
            status_.phase = RealGta6Phase::WakingPs5;
            status_.phaseKey = "waking";
            status_.message = "Checking " + creds.serverNickname + " (" + creds.ps5Ip + ") on your home network...";
            status_.progress = 0.12f;
            status_.stats.codecLabel = settings.useHevc ? "HEVC (H.265)" : "H.264";
            status_.stats.resLabel = std::string((settings.res1080p || settings.supersample720p) ? "1080p" : "720p") +
                                     std::to_string(settings.fps == 30 ? 30 : 60) +
                                     (settings.supersample720p ? " -> 720p SS" : "");
            status_.stats.supersample = settings.supersample720p;
            status_.stats.fps = static_cast<double>(settings.fps == 30 ? 30 : 60);
            status_.stats.bitrateMbps = static_cast<double>(settings.bitrateMbps);
        }

        cancelWorker_.store(false);
        pendingAttach_.store(false);
        chiakiConnectedFlag_.store(false);
        sessionActive_.store(true);

        workerThread_ = std::thread([this, creds, settings, viewportRect]() mutable {
            RunConnectPipeline(creds, settings, viewportRect);
            creds.SecureWipe();
        });
        return true;
    }

    bool ConsumePendingAttach() {
        return pendingAttach_.exchange(false);
    }

    void MarkStreamEnded() {
        sessionActive_.store(false);
        cancelWorker_.store(true);
        Ps5CredentialVault::ScrubEphemeralChiakiRegistry(false);

        // A failed connection can take far longer than eight seconds. Chiaki's
        // pipe can be buffered; its session log is flushed on every line.
        const bool connected = chiakiConnectedFlag_.load();
        const std::string diag = connected ? std::string() : BuildChiakiDiagnosticError(
            "Chiaki closed before the PS5 stream handshake completed. Check the PS5 and network, then retry.");
        if (!connected && onLog_) onLog_("[REALGTA6] Stream did not connect: " + diag);
        std::lock_guard<std::mutex> lk(mu_);
        status_.stats.active = false;
        status_.stats.connected = false;
        if (!connected && status_.phase != RealGta6Phase::Error) {
            status_.phase = RealGta6Phase::Error;
            status_.phaseKey = "error";
            status_.message = "PS5 Remote Play could not establish a stream.";
            status_.error = diag;
            status_.progress = 0.0f;
        } else if (status_.phase != RealGta6Phase::Error) {
            status_.phase = RealGta6Phase::Idle;
            status_.phaseKey = "idle";
            status_.message.clear();
            status_.progress = 0.0f;
        }
    }

    void MarkAttachError(const std::string& err) {
        sessionActive_.store(false);
        cancelWorker_.store(true);
        Ps5CredentialVault::ScrubEphemeralChiakiRegistry(false);
        std::string diagErr = BuildChiakiDiagnosticError(err);
        if (onLog_ && !diagErr.empty()) {
            onLog_("[REALGTA6] Connection error: " + diagErr);
        }
        std::lock_guard<std::mutex> lk(mu_);
        status_.phase = RealGta6Phase::Error;
        status_.phaseKey = "error";
        status_.message = "Could not connect PS5 Remote Play inside Aetherix.";
        status_.error = diagErr;
        status_.progress = 0.0f;
        status_.stats.active = false;
        status_.stats.connected = false;
    }

    void ClearError() {
        std::lock_guard<std::mutex> lk(mu_);
        if (status_.phase == RealGta6Phase::Error) {
            status_ = RealGta6StatusSnapshot{};
        }
    }

    RealGta6StatusSnapshot GetStatus() const {
        std::lock_guard<std::mutex> lk(mu_);
        return status_;
    }

    bool IsConnecting() const {
        std::lock_guard<std::mutex> lk(mu_);
        return status_.phase == RealGta6Phase::DownloadingChiaki ||
               status_.phase == RealGta6Phase::WakingPs5 ||
               status_.phase == RealGta6Phase::LaunchingChiaki ||
               status_.phase == RealGta6Phase::ConnectingStream;
    }

    bool IsStreaming() const {
        std::lock_guard<std::mutex> lk(mu_);
        return status_.phase == RealGta6Phase::Streaming;
    }

    bool IsSessionActive() const {
        return sessionActive_.load();
    }

    /**
     * Must be called on the main Win32 UI thread!
     * Stops the background worker, closes chiaki.exe cleanly (respecting Rest Mode option),
     * and scrubs ephemeral registry entries.
     */
    void Disconnect(bool respectSleepSetting = true) {
        cancelWorker_.store(true);
        pendingAttach_.store(false);
        sessionActive_.store(false);

        if (respectSleepSetting && exeHost_ && exeHost_->IsEmbedded()) {
            bool wantSleep = false;
            {
                std::lock_guard<std::mutex> lk(mu_);
                wantSleep = activeSettings_.sleepOnDisconnect;
            }
            if (wantSleep) {
                HWND h = exeHost_->GetTargetHwnd();
                if (h && IsWindow(h)) {
                    PostMessageW(h, WM_CLOSE, 0, 0);
                    for (int i = 0; i < 40; ++i) {
                        if (!devCtrl_ || !devCtrl_->IsTargetAlive()) break;
                        Sleep(50);
                    }
                }
            }
        }

        if (exeHost_ && exeHost_->IsActive()) {
            exeHost_->Stop();
        }
        StopWorkerOnly();
        Ps5CredentialVault::ScrubEphemeralChiakiRegistry(false);

        std::lock_guard<std::mutex> lk(mu_);
        status_ = RealGta6StatusSnapshot{};
        if (onLog_) onLog_("[REALGTA6] Disconnected PS5 Remote Play session cleanly.");
    }

    void Shutdown() {
        Disconnect(false);
        Ps5CredentialVault::ScrubEphemeralChiakiRegistry(true);
    }

private:
    static std::wstring Utf8ToWideLocal(const std::string& s) {
        if (s.empty()) return {};
        int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
        if (n <= 0) return {};
        std::wstring ws(static_cast<size_t>(n), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &ws[0], n);
        return ws;
    }

    static std::string WideToUtf8Local(const std::wstring& w) {
        if (w.empty()) return {};
        int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        if (n <= 0) return {};
        std::string s(static_cast<size_t>(n), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
        return s;
    }

    void StopWorkerOnly() {
        cancelWorker_.store(true);
        if (workerThread_.joinable()) {
            workerThread_.join();
        }
    }

    void SetPhase(RealGta6Phase ph, const char* key, const std::string& msg, float prog,
                  const std::string& err = "") {
        std::lock_guard<std::mutex> lk(mu_);
        status_.phase = ph;
        status_.phaseKey = key;
        status_.message = msg;
        status_.progress = prog;
        if (!err.empty()) status_.error = err;
    }

    bool SleepCancelable(int ms) const {
        int waited = 0;
        while (waited < ms) {
            if (cancelWorker_.load()) return false;
            int step = std::min(50, ms - waited);
            Sleep(static_cast<DWORD>(step));
            waited += step;
        }
        return !cancelWorker_.load();
    }

    static bool IsBenignChiakiNotice(const std::string& low) {
        return low.find("steam deck") != std::string::npos ||
               low.find("haptics offline") != std::string::npos ||
               low.find("native gyro") != std::string::npos ||
               low.find("hidapi") != std::string::npos ||
               low.find("could not open controller") != std::string::npos;
    }

    static bool IsSafeDiagnosticLine(const std::string& low) {
        return !IsBenignChiakiNotice(low) &&
               low.find("rp-registkey") == std::string::npos &&
               low.find("rp_regist_key") == std::string::npos &&
               low.find("morning") == std::string::npos &&
               low.find("rp_key") == std::string::npos &&
               low.find("account_id") == std::string::npos;
    }

    static std::string TrimLine(const std::string& s) {
        size_t a = 0;
        while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
        size_t b = s.size();
        while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
        return s.substr(a, b - a);
    }

    static std::wstring FindLatestChiakiSessionLog(FILETIME minFileTime) {
        // chiaki-ng writes sanitized session logs to %APPDATA%\Chiaki\Chiaki\log\chiaki_session_*.log
        // (and on some Qt configs %LOCALAPPDATA%\Chiaki\Chiaki\log\). Scan both for the newest log
        // created at or after chiaki.exe launch and extract the most specific [E] error line.
        const int folders[2] = { CSIDL_APPDATA, CSIDL_LOCAL_APPDATA };
        std::wstring newestPath;
        ULONGLONG newestTime = 0;
        ULONGLONG minTime = (static_cast<ULONGLONG>(minFileTime.dwHighDateTime) << 32) |
                            static_cast<ULONGLONG>(minFileTime.dwLowDateTime);
        // Allow 3s filesystem timestamp granularity tolerance
        ULONGLONG cutoff = (minTime > 30000000ULL) ? (minTime - 30000000ULL) : 0ULL;

        for (int csidl : folders) {
            wchar_t baseDir[MAX_PATH]{};
            if (!SUCCEEDED(SHGetFolderPathW(nullptr, csidl, nullptr, SHGFP_TYPE_CURRENT, baseDir))) continue;
            std::wstring logDir = std::wstring(baseDir) + L"\\Chiaki\\Chiaki\\log";
            std::wstring pattern = logDir + L"\\chiaki_session_*.log";
            WIN32_FIND_DATAW fd{};
            HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
            if (hFind == INVALID_HANDLE_VALUE) continue;
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                ULONGLONG ft = (static_cast<ULONGLONG>(fd.ftLastWriteTime.dwHighDateTime) << 32) |
                               static_cast<ULONGLONG>(fd.ftLastWriteTime.dwLowDateTime);
                if (ft >= cutoff && ft >= newestTime) {
                    newestTime = ft;
                    newestPath = logDir + L"\\" + fd.cFileName;
                }
            } while (FindNextFileW(hFind, &fd));
            FindClose(hFind);
        }

        return newestPath;
    }

    static std::string ReadLatestChiakiSessionLogError(FILETIME minFileTime) {
        std::wstring newestPath = FindLatestChiakiSessionLog(minFileTime);
        if (newestPath.empty()) return "";

        // MSVC std::ifstream accepts wide wchar_t* paths natively (works for non-ASCII Windows usernames)
        std::ifstream ifs(newestPath.c_str(), std::ios::in);
        if (!ifs.is_open()) return "";

        std::string bestErr;
        std::string line;
        while (std::getline(ifs, line)) {
            std::string trimmed = TrimLine(line);
            if (trimmed.empty()) continue;
            std::string low = ps5_proto::ToLowerAsciiStr(trimmed);
            if (!IsSafeDiagnosticLine(low)) continue;
            if (ChiakiTransportFailure(trimmed)) return ChiakiTransportHelp();
            if (trimmed.find("] [E] ") != std::string::npos ||
                low.find("failed") != std::string::npos ||
                low.find("rejected") != std::string::npos ||
                low.find("application reason") != std::string::npos ||
                low.find("quit reason") != std::string::npos ||
                low.find("error") != std::string::npos) {
                // Strip leading timestamp "[2026-... ] [E] " for compact UI display
                size_t tagPos = trimmed.find("] [E] ");
                if (tagPos != std::string::npos) {
                    bestErr = TrimLine(trimmed.substr(tagPos + 6));
                } else {
                    size_t closeBr = trimmed.rfind("] ");
                    bestErr = (closeBr != std::string::npos && closeBr + 2 < trimmed.size())
                              ? TrimLine(trimmed.substr(closeBr + 2))
                              : trimmed;
                }
            }
        }
        if (bestErr.size() > 220) bestErr = bestErr.substr(0, 217) + "...";
        return bestErr;
    }

    std::string BuildChiakiDiagnosticError(const std::string& fallbackMsg) const {
        std::string capturedErr;
        bool transportFailure = false;
        std::string lastLine;
        FILETIME ft{};
        {
            std::lock_guard<std::mutex> lk(mu_);
            capturedErr = lastChiakiError_;
            transportFailure = chiakiTransportFailure_;
            if (!recentChiakiLines_.empty()) lastLine = recentChiakiLines_.back();
            ft = launchFileTime_;
        }

        if (transportFailure) return ChiakiTransportHelp();
        std::string logFileErr = ReadLatestChiakiSessionLogError(ft);
        if (logFileErr == ChiakiTransportHelp()) return logFileErr;
        std::string specific = !logFileErr.empty() ? logFileErr : capturedErr;

        DWORD exitCode = 0;
        bool hasExit = (devCtrl_ && devCtrl_->QueryTargetExitCode(exitCode) && exitCode != STILL_ACTIVE);

        if (!specific.empty()) {
            std::string low = ps5_proto::ToLowerAsciiStr(specific);
            std::string hint;
            if (low.find("in use") != std::string::npos || low.find("already") != std::string::npos ||
                low.find("0x80108b09") != std::string::npos) {
                hint = " Another Remote Play client is already connected to your PS5 — close it and retry.";
            } else if (low.find("0x80108b02") != std::string::npos || low.find("invalid") != std::string::npos ||
                       low.find("regist") != std::string::npos || low.find("auth") != std::string::npos ||
                       low.find("403") != std::string::npos || low.find("401") != std::string::npos) {
                hint = " Try clicking 'Unpair / Change PS5' and pairing again with a fresh 8-digit PIN on your PS5.";
            } else if (low.find("timeout") != std::string::npos || low.find("unreachable") != std::string::npos ||
                       low.find("refused") != std::string::npos) {
                hint = " Verify Enable Remote Play is ON in PS5 Settings and Windows Firewall allows chiaki.exe.";
            }
            return "chiaki-ng: " + specific + hint;
        }
        if (hasExit && exitCode != 0) {
            char hexBuf[32]{};
            std::snprintf(hexBuf, sizeof(hexBuf), "0x%08lX", static_cast<unsigned long>(exitCode));
            return fallbackMsg + " (chiaki.exe exited with code " + std::string(hexBuf) + ")";
        }
        return fallbackMsg;
    }

    void ParseChiakiLogLine(const std::string& line) {
        std::string trimmed = TrimLine(line);
        if (trimmed.empty()) return;
        std::string low = ps5_proto::ToLowerAsciiStr(trimmed);

        if (ChiakiTransportFailure(trimmed)) {
            std::lock_guard<std::mutex> lk(mu_);
            chiakiTransportFailure_ = true;
        }
        if (IsSafeDiagnosticLine(low)) {
            std::lock_guard<std::mutex> lk(mu_);
            if (recentChiakiLines_.size() >= 24) {
                recentChiakiLines_.erase(recentChiakiLines_.begin());
            }
            recentChiakiLines_.push_back(trimmed.substr(0, 200));
            if (trimmed.find("[E]") != std::string::npos ||
                low.find("error") != std::string::npos ||
                low.find("failed") != std::string::npos ||
                low.find("rejected") != std::string::npos ||
                low.find("quit reason") != std::string::npos ||
                low.find("application reason") != std::string::npos ||
                low.find("not found") != std::string::npos) {
                lastChiakiError_ = trimmed.substr(0, 200);
            }
        }

        if (ChiakiStreamHandshakeComplete(trimmed)) chiakiConnectedFlag_.store(true);
        size_t plPos = low.find("packet loss");
        if (plPos != std::string::npos) {
            const char* p = trimmed.c_str() + plPos;
            while (*p && !std::isdigit(static_cast<unsigned char>(*p))) ++p;
            if (*p) {
                double val = std::strtod(p, nullptr);
                if (val >= 0.0 && val <= 100.0) {
                    std::lock_guard<std::mutex> lk(mu_);
                    status_.stats.packetLossPct = val;
                }
            }
        }
        size_t flPos = low.find("frames lost");
        if (flPos != std::string::npos) {
            const char* p = trimmed.c_str() + flPos;
            while (*p && !std::isdigit(static_cast<unsigned char>(*p))) ++p;
            if (*p) {
                int fl = std::atoi(p);
                std::lock_guard<std::mutex> lk(mu_);
                status_.stats.framesLost = std::max(status_.stats.framesLost, fl);
            }
        }
        if (onLog_ && IsSafeDiagnosticLine(low) &&
            (trimmed.find("[E]") != std::string::npos || trimmed.find("[W]") != std::string::npos ||
             low.find("error") != std::string::npos || low.find("failed") != std::string::npos ||
             low.find("quit") != std::string::npos || low.find("decoder") != std::string::npos ||
             low.find("connected") != std::string::npos || low.find("reason") != std::string::npos)) {
            onLog_("[CHIAKI] " + trimmed.substr(0, 180));
        }
    }

    void RunConnectPipeline(const Ps5Credentials& creds, const RealGta6Settings& cfg, const RECT& viewportRect) {
        // STEP 1: Ensure official unmodified chiaki-ng v1.10.1 is downloaded & SHA-256 verified
        std::wstring chiakiExeW;
        std::string err;
        if (FindChiakiExePathW().empty()) {
            SetPhase(RealGta6Phase::DownloadingChiaki, "downloading",
                     "Downloading official chiaki-ng v1.10.1 (SHA-256 verified)...", 0.05f);
            bool ok = EnsureChiakiInstalled(
                [&](float f, const std::string& m) {
                    SetPhase(RealGta6Phase::DownloadingChiaki, "downloading", m, 0.05f + f * 0.30f);
                },
                chiakiExeW, err, &cancelWorker_);
            if (!ok) {
                sessionActive_.store(false);
                SetPhase(RealGta6Phase::Error, "error", "Could not download official chiaki-ng.", 0.0f, err);
                return;
            }
        } else {
            chiakiExeW = FindChiakiExePathW();
        }
        if (cancelWorker_.load()) return;

        // STEP 2: Probe PS5 on LAN with Wi-Fi-friendly timeout; wake from Rest Mode if standby
        SetPhase(RealGta6Phase::WakingPs5, "waking",
                 "Reaching " + creds.serverNickname + " (" + creds.ps5Ip + ") on your home network...", 0.38f);

        Ps5DiscoveredHost probe{};
        std::string probeErr;
        if (!ps5_proto::ProbePs5Host(creds.ps5Ip, probe, probeErr, 3500)) {
            // Second LAN probe before attempting wake (handles high-jitter Wi-Fi cleanly)
            if (!ps5_proto::ProbePs5Host(creds.ps5Ip, probe, probeErr, 3500)) {
                std::string wakeErr;
                ps5_proto::WakePs5Host(creds.ps5Ip, creds.rpRegistKey, wakeErr);
                SleepCancelable(2000);
                if (!ps5_proto::ProbePs5Host(creds.ps5Ip, probe, probeErr, 3500)) {
                    sessionActive_.store(false);
                    SetPhase(RealGta6Phase::Error, "error", "PS5 not reachable on local network.", 0.0f, probeErr);
                    return;
                }
            }
        }

        if (probe.state == Ps5PowerState::Standby) {
            SetPhase(RealGta6Phase::WakingPs5, "waking",
                     "PS5 is in Rest Mode — sending wake packet and waiting for boot...", 0.44f);
            if (onLog_) onLog_("[REALGTA6] PS5 in Rest Mode — sending official UDP 9302 wakeup packet...");
            std::string wakeErr;
            if (!ps5_proto::WakePs5Host(creds.ps5Ip, creds.rpRegistKey, wakeErr)) {
                sessionActive_.store(false);
                SetPhase(RealGta6Phase::Error, "error", "Could not wake PS5 from Rest Mode.", 0.0f, wakeErr);
                return;
            }
            bool awake = false;
            for (int attempt = 0; attempt < 20 && !cancelWorker_.load(); ++attempt) {
                SleepCancelable(1400);
                Ps5DiscoveredHost p2{};
                std::string pe;
                if (ps5_proto::ProbePs5Host(creds.ps5Ip, p2, pe, 1600) && p2.state == Ps5PowerState::Ready) {
                    probe = p2;
                    awake = true;
                    break;
                }
                SetPhase(RealGta6Phase::WakingPs5, "waking",
                         "Waiting for PS5 to wake from Rest Mode (" + std::to_string((attempt + 1) * 2) + "s)...",
                         0.44f + std::min(0.18f, attempt * 0.01f));
            }
            if (!awake) {
                sessionActive_.store(false);
                SetPhase(RealGta6Phase::Error, "error", "PS5 did not finish waking from Rest Mode.", 0.0f,
                         "Enable Settings > System > Power Saving > Features Available in Rest Mode > 'Enable Turning On PS5 from Network' on your PS5.");
                return;
            }
        }
        if (cancelWorker_.load()) return;

        {
            std::lock_guard<std::mutex> lk(mu_);
            status_.stats.latencyMs = probe.rttMs;
            status_.stats.runningApp = probe.runningAppName;
        }

        // STEP 3: Write isolated Qt 6 @ByteArray-encoded OpenGL windowed profile & launch chiaki.exe
        SetPhase(RealGta6Phase::LaunchingChiaki, "launching",
                 "Launching official chiaki-ng v1.10.1 (" +
                 std::string((cfg.res1080p || cfg.supersample720p) ? "1080p" : "720p") +
                 std::to_string(cfg.fps == 30 ? 30 : 60) + " @ " + std::to_string(cfg.bitrateMbps) + " Mbps, OpenGL In-Window)...", 0.68f);

        if (!WriteEphemeralChiakiProfile(creds, cfg, viewportRect)) {
            sessionActive_.store(false);
            SetPhase(RealGta6Phase::Error, "error", "Could not configure chiaki-ng profile.", 0.0f,
                     "Windows Registry write to HKCU\\Software\\Chiaki failed.");
            return;
        }

        {
            FILETIME nowFt{};
            GetSystemTimeAsFileTime(&nowFt);
            std::lock_guard<std::mutex> lk(mu_);
            launchFileTime_ = nowFt;
            launchTickMs_ = GetTickCount64();
        }

        std::string chiakiExeUtf8 = WideToUtf8Local(chiakiExeW);
        // Official chiaki-ng v1.10.1 CLI: --opengl avoids Vulkan swapchain crash/relaunch when embedded!
        std::string cliArgs = "--profile vicebox_gta6 --opengl --exit-app-on-stream-exit stream \"" +
                              creds.serverNickname + "\" " + creds.ps5Ip;

        std::string launchErr;
        // suppressDevTools = true so Dev Overlay / Fake FPS Limiter NEVER touch or suspend chiaki.exe!
        // Pass &viewportRect so Windows pre-positions chiaki.exe right inside Aetherix's viewport bounds!
        if (!devCtrl_->LaunchExeWithArgs(
                chiakiExeUtf8, cliArgs, launchErr, /*forEmbed=*/true,
                [this](const std::string& line) { ParseChiakiLogLine(line); },
                /*suppressDevTools=*/true,
                &viewportRect)) {
            Ps5CredentialVault::ScrubEphemeralChiakiRegistry(false);
            sessionActive_.store(false);
            SetPhase(RealGta6Phase::Error, "error", "Failed to start chiaki-ng.", 0.0f, launchErr);
            return;
        }

        if (onLog_) onLog_("[REALGTA6] Spawned official chiaki.exe v1.10.1 (--opengl, aligned inside Aetherix viewport).");

        // Tell main Win32 UI thread to dock chiaki.exe strictly INSIDE the Aetherix window!
        pendingAttach_.store(true);

        // STEP 4: Wait until EmbeddedExeHost docks chiaki.exe into Aetherix, then scrub registry!
        // IMPORTANT: Do NOT scrub HKCU\Software\Chiaki\Chiaki-vicebox_gta6\registered_hosts on a blind
        // short timer — cold-start / Defender-scanned chiaki.exe may take >3s before reading QSettings!
        SetPhase(RealGta6Phase::ConnectingStream, "connecting",
                 "Authenticating & locking live PS5 screen strictly inside Aetherix window...", 0.84f);

        ULONGLONG waitStart = GetTickCount64();
        while (!cancelWorker_.load() && (GetTickCount64() - waitStart) < 25000ULL) {
            if (!devCtrl_->IsTargetAlive()) {
                // Give pipeThread_ & chiaki-ng session log file 300ms to flush the exact error reason
                Sleep(300);
                Ps5CredentialVault::ScrubEphemeralChiakiRegistry(false);
                sessionActive_.store(false);
                std::string diagErr = BuildChiakiDiagnosticError(
                    "PS5 rejected the Remote Play session or another Remote Play client is already connected. "
                    "Verify Enable Remote Play is ON in PS5 Settings and try connecting again.");
                if (onLog_) onLog_("[REALGTA6] chiaki-ng exited early: " + diagErr);
                SetPhase(RealGta6Phase::Error, "error", "chiaki-ng closed before connecting to your PS5.", 0.0f, diagErr);
                return;
            }
            if (exeHost_->IsEmbedded()) {
                break;
            }
            SleepCancelable(150);
        }

        if (cancelWorker_.load()) {
            Ps5CredentialVault::ScrubEphemeralChiakiRegistry(false);
            return;
        }

        if (!exeHost_->IsEmbedded()) {
            Ps5CredentialVault::ScrubEphemeralChiakiRegistry(false);
            sessionActive_.store(false);
            std::string diagErr = BuildChiakiDiagnosticError(
                "chiaki-ng did not open a stream window within 25s. Check Windows Firewall and verify your PS5 is unlocked.");
            SetPhase(RealGta6Phase::Error, "error", "Timed out embedding PS5 Remote Play window.", 0.0f, diagErr);
            return;
        }

        // Stream window is docked and chiaki-ng has already loaded registered_hosts into memory;
        // wait 1s grace then scrub the ephemeral registry keys while keeping the live session running.
        SleepCancelable(1000);
        Ps5CredentialVault::ScrubEphemeralChiakiRegistry(false);
        if (cancelWorker_.load()) return;

        if (onLog_) onLog_("[REALGTA6] Chiaki window captured; waiting for PS5 stream handshake (not connected yet).");

        RunLiveStatsLoop(creds, cfg);
    }

    void RunLiveStatsLoop(const Ps5Credentials& creds, const RealGta6Settings& cfg) {
        uint64_t prevReadBytes = devCtrl_ ? devCtrl_->QueryTargetReadBytes() : 0ULL;
        ULONGLONG prevTimeMs = GetTickCount64();
        ULONGLONG lastPingMs = 0;

        while (!cancelWorker_.load() && devCtrl_ && devCtrl_->IsTargetAlive()) {
            SleepCancelable(1000);
            if (cancelWorker_.load() || !devCtrl_->IsTargetAlive()) break;

            ULONGLONG nowMs = GetTickCount64();
            // chiaki-ng flushes its session file per line, while stdout may be
            // buffered until exit. Do not interpret the Qt window as a connection.
            FILETIME launchFt{};
            { std::lock_guard<std::mutex> lk(mu_); launchFt = launchFileTime_; }
            std::wstring path = FindLatestChiakiSessionLog(launchFt);
            if (!path.empty() && !chiakiConnectedFlag_.load()) {
                std::ifstream log(path.c_str());
                std::string line;
                while (std::getline(log, line)) {
                    if (ChiakiStreamHandshakeComplete(line)) { chiakiConnectedFlag_.store(true); break; }
                }
            }
            bool reportConnected = false;
            {
                std::lock_guard<std::mutex> lk(mu_);
                if (chiakiConnectedFlag_.load() && status_.phase == RealGta6Phase::ConnectingStream) {
                    status_.phase = RealGta6Phase::Streaming;
                    status_.phaseKey = "streaming";
                    status_.message = "PS5 stream handshake completed.";
                    status_.progress = 1.0f;
                    status_.stats.connected = true;
                    reportConnected = true;
                }
            }
            if (reportConnected && onLog_) onLog_("[REALGTA6] PS5 stream handshake completed.");
            double dtSec = std::max(0.25, static_cast<double>(nowMs - prevTimeMs) / 1000.0);
            uint64_t curReadBytes = devCtrl_->QueryTargetReadBytes();
            double mbps = 0.0;
            if (curReadBytes >= prevReadBytes) {
                mbps = (static_cast<double>(curReadBytes - prevReadBytes) * 8.0) / (dtSec * 1000000.0);
            }
            prevReadBytes = curReadBytes;
            prevTimeMs = nowMs;

            double rttMs = -1.0;
            std::string appName;
            if (nowMs - lastPingMs >= 2500ULL) {
                lastPingMs = nowMs;
                Ps5DiscoveredHost p{};
                std::string pe;
                if (ps5_proto::ProbePs5Host(creds.ps5Ip, p, pe, 1200)) {
                    rttMs = p.rttMs;
                    appName = p.runningAppName;
                }
            }

            std::lock_guard<std::mutex> lk(mu_);
            status_.stats.active = chiakiConnectedFlag_.load();
            status_.stats.connected = chiakiConnectedFlag_.load();
            if (mbps > 0.1 && mbps < 150.0) {
                status_.stats.bitrateMbps = mbps;
            } else if (status_.stats.bitrateMbps <= 0.1) {
                status_.stats.bitrateMbps = static_cast<double>(cfg.bitrateMbps);
            }
            if (rttMs >= 0.0) status_.stats.latencyMs = rttMs;
            if (!appName.empty()) status_.stats.runningApp = appName;
        }
    }

    DevTargetController* devCtrl_ = nullptr;
    EmbeddedExeHost*     exeHost_ = nullptr;
    std::function<void(const std::string&)> onLog_;

    mutable std::mutex mu_;
    Ps5Credentials creds_;
    RealGta6Settings activeSettings_;
    RealGta6StatusSnapshot status_;
    std::string lastChiakiError_;
    bool chiakiTransportFailure_ = false;
    std::vector<std::string> recentChiakiLines_;
    FILETIME launchFileTime_{};
    ULONGLONG launchTickMs_ = 0;

    std::atomic<bool> cancelWorker_{false};
    std::atomic<bool> pendingAttach_{false};
    std::atomic<bool> chiakiConnectedFlag_{false};
    std::atomic<bool> sessionActive_{false};
    std::thread workerThread_;
};

} // namespace vicebox

#endif // _WIN32
