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
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "ps5_vault.h"
#include "ps5_protocol.h"
#include "dev_overlay.h"
#include "exe_embed_host.h"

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

inline std::string DefaultRealGta6LaunchScript() {
    return
        "# Editable PS5 GTA 6 Auto-Launch Script\n"
        "# Commands: WAIT <ms>, KEY <PS|CROSS|CIRCLE|SQUARE|TRIANGLE|LEFT|RIGHT|UP|DOWN|OPTIONS>,\n"
        "#           VERIFY_GTA6_TILE <max_tries>, WAIT_SPLASH <timeout_ms>, REVEAL\n"
        "WAIT 1500\n"
        "KEY PS\n"
        "WAIT 1600\n"
        "VERIFY_GTA6_TILE 5\n"
        "KEY CROSS\n"
        "WAIT_SPLASH 9000\n"
        "REVEAL\n";
}

struct RealGta6Settings {
    bool res1080p          = true;   // true=1080p, false=720p
    int  fps               = 60;     // 60 or 30
    int  bitrateMbps       = 20;     // 5..50 Mbps (default 20)
    bool useHevc           = false;  // false=H.264 (default), true=HEVC/H.265
    bool supersample720p   = false;  // Render 1080p stream onto 720p display with Lanczos downscale
    bool showStreamStats   = true;   // Show live latency, bitrate, fps, packet loss HUD
    bool sleepOnDisconnect = false;  // Turn Remote Play off / put PS5 to Rest Mode on disconnect
    int  verifyMaxTries    = 5;      // Max D-pad steps when verifying GTA 6 tile
    std::string launchScript;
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
    WaitingForStream,
    VerifyingGta6Tile,
    WaitingForSplash,
    Revealing,
    Streaming,
    VerifyFailed,
    Error
};

struct RealGta6StatusSnapshot {
    RealGta6Phase phase = RealGta6Phase::Idle;
    std::string phaseKey = "idle";
    std::string title    = "Grand Theft Auto VI";
    std::string message;
    std::string error;
    float progress       = 0.0f; // 0..1
    bool canRevealAnyway = false;
    bool revealRequested = false;
    bool introDone       = false;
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
        DeleteFileW(GetTileTemplatePathW().c_str());
        if (onLog_) onLog_("[REALGTA6] Wiped DPAPI PS5 vault and cleared temporary chiaki-ng credentials.");
    }

    static std::wstring GetChiakiInstallBaseW() {
        wchar_t localApp[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", localApp, MAX_PATH) && localApp[0]) {
            std::wstring base = std::wstring(localApp) + L"\\ViceBoxX";
            CreateDirectoryW(base.c_str(), nullptr);
            base += L"\\chiaki-ng";
            CreateDirectoryW(base.c_str(), nullptr);
            return base;
        }
        return L".\\chiaki-ng";
    }

    static std::wstring GetTileTemplatePathW() {
        return Ps5CredentialVault::GetVaultDirW() + L"\\gta6_tile_ref.rgb";
    }

    static bool HasTileTemplate() {
        DWORD attr = GetFileAttributesW(GetTileTemplatePathW().c_str());
        return (attr != INVALID_FILE_ATTRIBUTES) && !(attr & FILE_ATTRIBUTE_DIRECTORY);
    }

    /**
     * Locates an existing official chiaki-ng executable either bundled beside ViceBox X
     * or auto-downloaded + SHA-256 verified under %LOCALAPPDATA%\ViceBoxX\chiaki-ng\v1.10.1.
     */
    static std::wstring FindChiakiExePathW() {
        auto exists = [](const std::wstring& p) {
            DWORD a = GetFileAttributesW(p.c_str());
            return (a != INVALID_FILE_ATTRIBUTES) && !(a & FILE_ATTRIBUTE_DIRECTORY);
        };

        // 1. Check alongside ViceBox-GTA6-Emulator.exe (in case user bundled portable folder)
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

        // 2. Check verified auto-download location under %LOCALAPPDATA%
        std::wstring verDir = GetChiakiInstallBaseW() + L"\\v1.10.1";
        const std::wstring appCandidates[] = {
            verDir + L"\\chiaki-ng-Win\\chiaki.exe",
            verDir + L"\\chiaki.exe"
        };
        for (const auto& c : appCandidates) {
            if (exists(c)) return c;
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
     * Downloads official chiaki-ng v1.10.1 Windows x64 portable zip from GitHub Releases,
     * verifies its SHA-256 against the pinned digest, and extracts it unmodified.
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
            L"ViceBoxX-ChiakiInstaller/3.1",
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
                    outError = "Could not create temp zip file in %LOCALAPPDATA%\\ViceBoxX\\chiaki-ng.";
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

        // Strict pinned SHA-256 verification!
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

        // Windows 10/11 includes bsdtar (tar.exe) which extracts zip archives fast & natively; fallback to PowerShell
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
            outError = "Failed extracting chiaki-ng v1.10.1 portable archive to %LOCALAPPDATA%\\ViceBoxX\\chiaki-ng.";
            return false;
        }

        if (onProgress) onProgress(1.0f, "Official chiaki-ng v1.10.1 verified (SHA-256 OK) and installed!");
        return true;
    }

    /**
     * Writes an ephemeral, isolated QSettings profile ("vicebox_gta6") for official chiaki.exe
     * matching chiaki-ng v1.10.1's exact Windows Registry schema, hardware decode & Lanczos downscaler.
     */
    static bool WriteEphemeralChiakiProfile(const Ps5Credentials& creds, const RealGta6Settings& cfg) {
        auto regSetStr = [](HKEY hk, const wchar_t* name, const std::wstring& val) {
            RegSetValueExW(hk, name, 0, REG_SZ,
                           reinterpret_cast<const BYTE*>(val.c_str()),
                           static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
        };
        auto regSetDword = [](HKEY hk, const wchar_t* name, DWORD val) {
            RegSetValueExW(hk, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
        };
        auto regSetBin = [](HKEY hk, const wchar_t* name, const uint8_t* data, size_t len) {
            RegSetValueExW(hk, name, 0, REG_BINARY, data, static_cast<DWORD>(len));
        };

        // Clean any stale keys first
        Ps5CredentialVault::ScrubEphemeralChiakiRegistry(true);

        HKEY hkRoot = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Chiaki\\Chiaki-vicebox_gta6",
                            0, nullptr, 0, KEY_WRITE, nullptr, &hkRoot, nullptr) != ERROR_SUCCESS) {
            return false;
        }
        // CRITICAL: version = 2 prevents MigrateSettingsTo2 from resetting PS5 target to PS4!
        regSetDword(hkRoot, L"version", 2);
        RegCloseKey(hkRoot);

        // Registered PS5 host entry
        HKEY hkHosts = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Chiaki\\Chiaki-vicebox_gta6\\registered_hosts",
                            0, nullptr, 0, KEY_WRITE, nullptr, &hkHosts, nullptr) == ERROR_SUCCESS) {
            regSetStr(hkHosts, L"size", L"1");
            RegCloseKey(hkHosts);
        }

        HKEY hkHost1 = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Chiaki\\Chiaki-vicebox_gta6\\registered_hosts\\1",
                            0, nullptr, 0, KEY_WRITE, nullptr, &hkHost1, nullptr) == ERROR_SUCCESS) {
            regSetDword(hkHost1, L"target", 1000100); // CHIAKI_TARGET_PS5_1
            regSetStr(hkHost1, L"server_nickname", Utf8ToWideLocal(creds.serverNickname));
            regSetBin(hkHost1, L"server_mac", creds.serverMac.data(), creds.serverMac.size());
            regSetBin(hkHost1, L"rp_regist_key", creds.rpRegistKey.data(), creds.rpRegistKey.size());
            regSetBin(hkHost1, L"rp_key", creds.rpKey.data(), creds.rpKey.size());
            regSetDword(hkHost1, L"rp_key_type", creds.rpKeyType);
            regSetStr(hkHost1, L"console_pin", L"0");
            RegCloseKey(hkHost1);
        }

        // Video, codec, bitrate, GTX 1050 hardware decoding, window mode, disconnect action
        HKEY hkSet = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Chiaki\\Chiaki-vicebox_gta6\\settings",
                            0, nullptr, 0, KEY_WRITE, nullptr, &hkSet, nullptr) == ERROR_SUCCESS) {
            // Supersampled mode always requests 1080p stream from PS5 for high-quality downscale to 720p!
            const bool want1080p = cfg.res1080p || cfg.supersample720p;
            regSetStr(hkSet, L"resolution_local_ps5", want1080p ? L"1080p" : L"720p");
            regSetDword(hkSet, L"fps_local_ps5", static_cast<DWORD>(cfg.fps == 30 ? 30 : 60));
            DWORD kbps = static_cast<DWORD>(std::clamp(cfg.bitrateMbps, 5, 50) * 1000);
            regSetDword(hkSet, L"bitrate_local_ps5", kbps);
            regSetStr(hkSet, L"codec_local_ps5", cfg.useHevc ? L"h265" : L"h264");
            regSetStr(hkSet, L"hw_decoder", L"auto"); // Auto-selects D3D11VA/NVDEC on GTX 1050!
            regSetStr(hkSet, L"window_type", L"Adjust Manually"); // Resizable window for EmbeddedExeHost!
            regSetStr(hkSet, L"disconnect_action", cfg.sleepOnDisconnect ? L"sleep" : L"nothing");
            RegCloseKey(hkSet);
        }

        // libplacebo high-quality Lanczos downscaler for supersampled 1080p -> 720p mode
        HKEY hkPl = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Chiaki\\pl_render_params\\placebo_settings",
                            0, nullptr, 0, KEY_WRITE, nullptr, &hkPl, nullptr) == ERROR_SUCCESS) {
            regSetStr(hkPl, L"version", L"0");
            regSetStr(hkPl, L"downscaler", cfg.supersample720p ? L"lanczos" : L"hermite");
            regSetStr(hkPl, L"upscaler", L"ewa_lanczos");
            RegCloseKey(hkPl);
        }
        return true;
    }

    /**
     * Starts the full background "real gta 6" launch sequence (called while the GTA VI
     * intro .mp4 begins playing in /gta6/boot?mode=realgta6):
     *   1. Ensure official chiaki-ng v1.10.1 is installed & SHA-256 verified
     *   2. Probe PS5 on LAN; wake from Rest Mode if standby
     *   3. Write ephemeral profile & launch unmodified chiaki.exe inside DevTargetController
     *   4. Request main UI thread to attach EmbeddedExeHost in HIDDEN mode behind /gta6/boot
     *   5. Scrub temporary registry credentials immediately after startup
     *   6. Execute editable GTA 6 launch script with visual frame verification + splash detection
     *   7. Signal smooth fade-out & reveal transition!
     */
    bool StartLaunch(const RealGta6Settings& settings, const std::string& returnConsole, std::string& outError) {
        outError.clear();
        Ps5Credentials creds = GetCredsCopy();
        if (!creds.IsComplete()) {
            outError = "PS5 is not linked yet. Complete the 7-Step Setup Wizard in Developer Settings first.";
            return false;
        }
        if (!devCtrl_ || !exeHost_) {
            outError = "Internal emulator controller not initialized.";
            return false;
        }

        StopWorkerOnly();

        {
            std::lock_guard<std::mutex> lk(mu_);
            activeSettings_ = settings;
            if (activeSettings_.launchScript.empty()) {
                activeSettings_.launchScript = DefaultRealGta6LaunchScript();
            }
            returnConsole_ = returnConsole;
            status_ = RealGta6StatusSnapshot{};
            status_.phase = RealGta6Phase::WakingPs5;
            status_.phaseKey = "waking";
            status_.title = "Grand Theft Auto VI";
            status_.message = "Connecting to " + creds.serverNickname + " (" + creds.ps5Ip + ") on your local network...";
            status_.progress = 0.08f;
            status_.stats.codecLabel = settings.useHevc ? "HEVC (H.265)" : "H.264";
            status_.stats.resLabel = std::string((settings.res1080p || settings.supersample720p) ? "1080p" : "720p") +
                                     std::to_string(settings.fps == 30 ? 30 : 60) +
                                     (settings.supersample720p ? " -> 720p SS" : "");
            status_.stats.supersample = settings.supersample720p;
            status_.stats.fps = static_cast<double>(settings.fps == 30 ? 30 : 60);
            status_.stats.bitrateMbps = static_cast<double>(settings.bitrateMbps);
        }

        cancelWorker_.store(false);
        pendingHiddenAttach_.store(false);
        pendingReveal_.store(false);
        introFinishedFlag_.store(false);
        revealAnywayFlag_.store(false);
        chiakiConnectedFlag_.store(false);

        workerThread_ = std::thread([this, creds, settings]() mutable {
            RunLaunchPipeline(creds, settings);
            creds.SecureWipe();
        });
        return true;
    }

    void NotifyIntroEnded() {
        introFinishedFlag_.store(true);
        std::lock_guard<std::mutex> lk(mu_);
        status_.introDone = true;
    }

    void RequestRevealAnyway() {
        revealAnywayFlag_.store(true);
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (status_.phase == RealGta6Phase::VerifyFailed ||
                status_.phase == RealGta6Phase::WaitingForSplash ||
                status_.phase == RealGta6Phase::VerifyingGta6Tile) {
                status_.phase = RealGta6Phase::Revealing;
                status_.phaseKey = "revealing";
                status_.message = "Revealing PS5 Remote Play stream...";
                status_.revealRequested = true;
                status_.progress = 0.96f;
            }
        }
        pendingReveal_.store(true);
    }

    bool ConsumePendingHiddenAttach() {
        return pendingHiddenAttach_.exchange(false);
    }

    bool ConsumePendingReveal() {
        return pendingReveal_.exchange(false);
    }

    void MarkStreamRevealed() {
        std::lock_guard<std::mutex> lk(mu_);
        status_.phase = RealGta6Phase::Streaming;
        status_.phaseKey = "streaming";
        status_.message = "Streaming PS5 live into ViceBox X.";
        status_.progress = 1.0f;
        status_.stats.active = true;
        status_.stats.connected = true;
    }

    void MarkStreamEnded() {
        cancelWorker_.store(true);
        Ps5CredentialVault::ScrubEphemeralChiakiRegistry(false);
        std::lock_guard<std::mutex> lk(mu_);
        status_.phase = RealGta6Phase::Idle;
        status_.phaseKey = "idle";
        status_.stats.active = false;
        status_.stats.connected = false;
    }

    bool IsSessionActive() const {
        std::lock_guard<std::mutex> lk(mu_);
        return status_.phase != RealGta6Phase::Idle && status_.phase != RealGta6Phase::Error;
    }

    bool IsStreamingVisible() const {
        std::lock_guard<std::mutex> lk(mu_);
        return status_.phase == RealGta6Phase::Streaming;
    }

    std::string GetReturnConsole() const {
        std::lock_guard<std::mutex> lk(mu_);
        return returnConsole_.empty() ? "ps5" : returnConsole_;
    }

    RealGta6StatusSnapshot GetStatus() const {
        std::lock_guard<std::mutex> lk(mu_);
        return status_;
    }

    /**
     * Cleanly disconnects chiaki-ng (sending WM_CLOSE first so chiaki-ng executes its
     * configured disconnect_action — putting PS5 into Rest Mode / ending Remote Play if checked),
     * scrubs temporary registry credentials, and resets state to Idle.
     */
    void Disconnect(bool respectSleepSetting = true) {
        cancelWorker_.store(true);

        // If user wants Remote Play off / Rest Mode on disconnect, ensure chiaki-ng sees disconnect_action=sleep
        if (respectSleepSetting) {
            bool wantSleep = false;
            {
                std::lock_guard<std::mutex> lk(mu_);
                wantSleep = activeSettings_.sleepOnDisconnect;
            }
            if (wantSleep && exeHost_ && exeHost_->IsEmbedded()) {
                HWND h = exeHost_->GetTargetHwnd();
                if (h && IsWindow(h)) {
                    // Graceful close lets unmodified chiaki-ng send sleep/disconnect cleanly to PS5!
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

    /**
     * Captures the currently focused PS5 home tile from the active stream and stores
     * it as an exact reference template for future GTA 6 tile template matching!
     */
    bool CaptureGta6TileTemplate(std::string& outMsg) {
        if (!exeHost_ || !exeHost_->IsEmbedded()) {
            outMsg = "Start the PS5 stream first (with GTA 6 highlighted on your PS5 home screen) before capturing a tile reference.";
            return false;
        }
        std::vector<uint8_t> rgb;
        int w = 0, h = 0;
        if (!exeHost_->CaptureTargetFrameRgb(rgb, w, h, 320, 180)) {
            outMsg = "Could not capture a frame from the stream window.";
            return false;
        }
        // Extract focused PS5 home-screen tile ROI (x: 16..104, y: 20..80 -> 88x60)
        static constexpr int kRoiX = 16, kRoiY = 20, kRoiW = 88, kRoiH = 60;
        std::vector<uint8_t> roi(static_cast<size_t>(kRoiW) * kRoiH * 3);
        for (int y = 0; y < kRoiH; ++y) {
            std::memcpy(roi.data() + static_cast<size_t>(y) * kRoiW * 3,
                        rgb.data() + (static_cast<size_t>(kRoiY + y) * w + kRoiX) * 3,
                        static_cast<size_t>(kRoiW) * 3);
        }
        std::filesystem::path tplPath(GetTileTemplatePathW());
        std::ofstream f(tplPath, std::ios::binary | std::ios::trunc);
        if (!f.is_open()) {
            outMsg = "Could not save tile template under %APPDATA%\\ViceBoxX.";
            return false;
        }
        f.write(reinterpret_cast<const char*>(roi.data()), static_cast<std::streamsize>(roi.size()));
        outMsg = "Saved exact GTA 6 tile reference template! Future launches will template-match it automatically.";
        if (onLog_) onLog_("[REALGTA6] Saved GTA 6 tile reference template for exact visual matching.");
        return true;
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
                  const std::string& err = "", bool canReveal = false) {
        std::lock_guard<std::mutex> lk(mu_);
        status_.phase = ph;
        status_.phaseKey = key;
        status_.message = msg;
        status_.progress = prog;
        if (!err.empty()) status_.error = err;
        status_.canRevealAnyway = canReveal;
    }

    bool SleepCancelable(int ms) const {
        int waited = 0;
        while (waited < ms) {
            if (cancelWorker_.load() || revealAnywayFlag_.load()) return false;
            int step = std::min(50, ms - waited);
            Sleep(static_cast<DWORD>(step));
            waited += step;
        }
        return !cancelWorker_.load();
    }

    static WORD MapControllerKeyToVk(const std::string& token) {
        std::string t = ps5_proto::ToLowerAsciiStr(ps5_proto::TrimAscii(token));
        // Verified chiaki-ng v1.10.1 default keyboard bindings (gui/src/settings.cpp)
        if (t == "ps" || t == "home" || t == "guide") return VK_ESCAPE;
        if (t == "cross" || t == "x" || t == "enter" || t == "confirm") return VK_RETURN;
        if (t == "circle" || t == "o" || t == "back") return VK_BACK;
        if (t == "square") return VK_OEM_5;     // Backslash
        if (t == "triangle") return 'C';
        if (t == "left" || t == "dpad_left") return VK_LEFT;
        if (t == "right" || t == "dpad_right") return VK_RIGHT;
        if (t == "up" || t == "dpad_up") return VK_UP;
        if (t == "down" || t == "dpad_down") return VK_DOWN;
        if (t == "options" || t == "start") return 'O';
        if (t == "share" || t == "create") return 'F';
        if (t == "touchpad") return 'T';
        return 0;
    }

    static void SendVirtualKeyToStream(HWND hwnd, WORD vk, int holdMs = 95) {
        if (!hwnd || !IsWindow(hwnd) || vk == 0) return;
        UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
        bool ext = (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN);
        LPARAM lDown = 1 | (static_cast<LPARAM>(scan) << 16) | (ext ? (1LL << 24) : 0);
        LPARAM lUp   = 1 | (static_cast<LPARAM>(scan) << 16) | (ext ? (1LL << 24) : 0) | (1LL << 30) | (1LL << 31);
        PostMessageW(hwnd, WM_KEYDOWN, vk, lDown);
        Sleep(static_cast<DWORD>(std::clamp(holdMs, 35, 350)));
        PostMessageW(hwnd, WM_KEYUP, vk, lUp);
    }

    static bool FrameIsNonBlank(const std::vector<uint8_t>& rgb, int w, int h, double& outMeanLuma) {
        if (rgb.size() < static_cast<size_t>(w) * h * 3 || w <= 0 || h <= 0) return false;
        double sum = 0.0, sumSq = 0.0;
        const size_t n = static_cast<size_t>(w) * h;
        for (size_t i = 0; i < n; i += 2) {
            double y = 0.299 * rgb[i * 3] + 0.587 * rgb[i * 3 + 1] + 0.114 * rgb[i * 3 + 2];
            sum += y;
            sumSq += y * y;
        }
        double cnt = static_cast<double>(n / 2);
        double mean = sum / std::max(1.0, cnt);
        double var = (sumSq / std::max(1.0, cnt)) - (mean * mean);
        outMeanLuma = mean;
        return (mean > 12.0 && var > 95.0);
    }

    static double ComputeFrameMad(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
        if (a.size() != b.size() || a.empty()) return 0.0;
        uint64_t diff = 0;
        const size_t step = 6; // fast 2-pixel stride
        size_t samples = 0;
        for (size_t i = 0; i + 2 < a.size(); i += step) {
            diff += static_cast<uint64_t>(std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])));
            diff += static_cast<uint64_t>(std::abs(static_cast<int>(a[i + 1]) - static_cast<int>(b[i + 1])));
            diff += static_cast<uint64_t>(std::abs(static_cast<int>(a[i + 2]) - static_cast<int>(b[i + 2])));
            samples += 3;
        }
        return samples ? (static_cast<double>(diff) / static_cast<double>(samples)) : 0.0;
    }

    static bool IsGta6AppName(const std::string& name) {
        std::string low = ps5_proto::ToLowerAsciiStr(name);
        return (low.find("grand theft auto vi") != std::string::npos) ||
               (low.find("gta vi") != std::string::npos) ||
               (low.find("gta 6") != std::string::npos) ||
               (low.find("gta6") != std::string::npos);
    }

    /**
     * Checks whether the current captured PS5 home frame shows the GTA VI tile:
     *   1. Exact Normalized Cross-Correlation template match if user captured %APPDATA%\ViceBoxX\gta6_tile_ref.rgb
     *   2. Otherwise checks GTA VI Leonida/Vice City color + brightness + saturation signature over
     *      the PS5 focused-tile ROI and full-screen hero backdrop (rejecting blank/dark/PS5 Settings screens).
     */
    static bool VerifyGta6TileFrame(const std::vector<uint8_t>& rgb, int w, int h,
                                    double& outScore, std::string& outMethod) {
        outScore = 0.0;
        outMethod = "color-signature";
        if (rgb.size() < static_cast<size_t>(w) * h * 3 || w != 320 || h != 180) return false;

        // Method 1: Exact template match if user captured a GTA 6 tile reference
        static constexpr int kRoiX = 16, kRoiY = 20, kRoiW = 88, kRoiH = 60;
        static constexpr size_t kTplBytes = static_cast<size_t>(kRoiW) * kRoiH * 3;
        std::filesystem::path tplPath(GetTileTemplatePathW());
        std::ifstream tf(tplPath, std::ios::binary);
        if (tf.is_open()) {
            std::vector<uint8_t> tpl(kTplBytes);
            tf.read(reinterpret_cast<char*>(tpl.data()), static_cast<std::streamsize>(kTplBytes));
            if (static_cast<size_t>(tf.gcount()) == kTplBytes) {
                outMethod = "template-ncc";
                double sumA = 0, sumB = 0;
                const size_t nPix = static_cast<size_t>(kRoiW) * kRoiH;
                std::vector<double> aL(nPix), bL(nPix);
                double colorDiff = 0.0;
                for (int y = 0; y < kRoiH; ++y) {
                    for (int x = 0; x < kRoiW; ++x) {
                        size_t idxR = (static_cast<size_t>(kRoiY + y) * w + (kRoiX + x)) * 3;
                        size_t idxT = (static_cast<size_t>(y) * kRoiW + x) * 3;
                        double ya = 0.299 * rgb[idxR] + 0.587 * rgb[idxR + 1] + 0.114 * rgb[idxR + 2];
                        double yb = 0.299 * tpl[idxT] + 0.587 * tpl[idxT + 1] + 0.114 * tpl[idxT + 2];
                        aL[static_cast<size_t>(y) * kRoiW + x] = ya;
                        bL[static_cast<size_t>(y) * kRoiW + x] = yb;
                        sumA += ya; sumB += yb;
                        colorDiff += (std::abs(static_cast<int>(rgb[idxR]) - static_cast<int>(tpl[idxT])) +
                                      std::abs(static_cast<int>(rgb[idxR + 1]) - static_cast<int>(tpl[idxT + 1])) +
                                      std::abs(static_cast<int>(rgb[idxR + 2]) - static_cast<int>(tpl[idxT + 2]))) / 3.0;
                    }
                }
                double meanA = sumA / nPix, meanB = sumB / nPix;
                double num = 0, denA = 0, denB = 0;
                for (size_t i = 0; i < nPix; ++i) {
                    double da = aL[i] - meanA, db = bL[i] - meanB;
                    num += da * db;
                    denA += da * da;
                    denB += db * db;
                }
                double ncc = (denA > 1e-4 && denB > 1e-4) ? (num / std::sqrt(denA * denB)) : 0.0;
                double colorSim = std::max(0.0, 1.0 - (colorDiff / nPix) / 96.0);
                outScore = 0.65 * std::max(0.0, ncc) + 0.35 * colorSim;
                return outScore >= 0.70;
            }
        }

        // Method 2: Built-in GTA VI Leonida / Vice City color, saturation & brightness signature
        // Checks the PS5 hero backdrop + focused tile area for warm magenta/pink/coral/violet/sunset-amber
        // artwork richness while rejecting monochrome/solid PS5 Store/Settings/Media/blank screens.
        int warmVicePixels = 0;
        int vividPixels = 0;
        int sampleCount = 0;
        double lumaSum = 0.0;

        for (int y = 14; y < 146; y += 2) {
            for (int x = 14; x < 306; x += 2) {
                size_t idx = (static_cast<size_t>(y) * w + x) * 3;
                int r = rgb[idx + 0], g = rgb[idx + 1], b = rgb[idx + 2];
                int mx = std::max({ r, g, b });
                int mn = std::min({ r, g, b });
                int sat = mx - mn;
                double luma = 0.299 * r + 0.587 * g + 0.114 * b;
                lumaSum += luma;
                ++sampleCount;

                if (sat >= 42 && mx >= 70) {
                    ++vividPixels;
                    // Vice City / GTA VI sunset magenta, pink, purple-violet, warm coral, golden palm glow
                    bool isMagentaPink = (r >= 120 && b >= 85 && r > g + 22);
                    bool isSunsetCoral = (r >= 145 && g >= 65 && r > b + 35 && r > g + 15);
                    bool isVioletGlow  = (b >= 110 && r >= 85 && b > g + 22 && r > g + 12);
                    if (isMagentaPink || isSunsetCoral || isVioletGlow) {
                        ++warmVicePixels;
                    }
                }
            }
        }

        if (sampleCount <= 0) return false;
        double meanLuma = lumaSum / sampleCount;
        double vividFrac = static_cast<double>(vividPixels) / sampleCount;
        double viceFrac  = static_cast<double>(warmVicePixels) / sampleCount;

        // Combined confidence score (0..1)
        outScore = std::min(1.0, viceFrac * 4.2 + vividFrac * 0.45);
        return (meanLuma >= 22.0 && meanLuma <= 235.0 && vividFrac >= 0.14 && viceFrac >= 0.085);
    }

    void ParseChiakiLogLine(const std::string& line) {
        std::string low = ps5_proto::ToLowerAsciiStr(line);
        if (low.find("stream session started") != std::string::npos ||
            low.find("ctrl connected") != std::string::npos ||
            low.find("takion connected") != std::string::npos ||
            low.find("video decoder") != std::string::npos) {
            chiakiConnectedFlag_.store(true);
            std::lock_guard<std::mutex> lk(mu_);
            status_.stats.connected = true;
        }
        // Parse reported packet loss / frames lost if present in chiaki-ng log
        size_t plPos = low.find("packet loss");
        if (plPos != std::string::npos) {
            const char* p = line.c_str() + plPos;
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
            const char* p = line.c_str() + flPos;
            while (*p && !std::isdigit(static_cast<unsigned char>(*p))) ++p;
            if (*p) {
                int fl = std::atoi(p);
                std::lock_guard<std::mutex> lk(mu_);
                status_.stats.framesLost = std::max(status_.stats.framesLost, fl);
            }
        }
        // Never log credentials or keys — only sanitized high-level milestones
        if (onLog_ && (low.find("error") != std::string::npos || low.find("quit") != std::string::npos ||
                       low.find("decoder") != std::string::npos || low.find("connected") != std::string::npos)) {
            if (low.find("regist") == std::string::npos && low.find("morning") == std::string::npos &&
                low.find("account") == std::string::npos) {
                onLog_("[CHIAKI] " + line.substr(0, 140));
            }
        }
    }

    void RunLaunchPipeline(const Ps5Credentials& creds, const RealGta6Settings& cfg) {
        // STEP 1: Ensure official unmodified chiaki-ng v1.10.1 is present & SHA-256 verified
        std::wstring chiakiExeW;
        std::string err;
        if (FindChiakiExePathW().empty()) {
            SetPhase(RealGta6Phase::DownloadingChiaki, "downloading",
                     "Downloading official chiaki-ng v1.10.1 (SHA-256 verified)...", 0.05f);
            bool ok = EnsureChiakiInstalled(
                [&](float f, const std::string& m) {
                    SetPhase(RealGta6Phase::DownloadingChiaki, "downloading", m, 0.05f + f * 0.25f);
                },
                chiakiExeW, err, &cancelWorker_);
            if (!ok) {
                SetPhase(RealGta6Phase::Error, "error", "Could not download chiaki-ng.", 0.0f, err);
                return;
            }
        } else {
            chiakiExeW = FindChiakiExePathW();
        }
        if (cancelWorker_.load()) return;

        // STEP 2: Probe PS5 on LAN; wake from Rest Mode automatically if standby
        SetPhase(RealGta6Phase::WakingPs5, "waking",
                 "Checking " + creds.serverNickname + " (" + creds.ps5Ip + ") on home network...", 0.34f);

        Ps5DiscoveredHost probe{};
        std::string probeErr;
        if (!ps5_proto::ProbePs5Host(creds.ps5Ip, probe, probeErr, 1800)) {
            // Try sending wakeup anyway in case PS5 didn't answer first probe while waking
            std::string wakeErr;
            ps5_proto::WakePs5Host(creds.ps5Ip, creds.rpRegistKey, wakeErr);
            SleepCancelable(2000);
            if (!ps5_proto::ProbePs5Host(creds.ps5Ip, probe, probeErr, 2000)) {
                SetPhase(RealGta6Phase::Error, "error", "PS5 not reachable on local network.", 0.0f, probeErr);
                return;
            }
        }

        if (probe.state == Ps5PowerState::Standby) {
            SetPhase(RealGta6Phase::WakingPs5, "waking",
                     "PS5 is in Rest Mode — sending wake packet and waiting for boot...", 0.38f);
            if (onLog_) onLog_("[REALGTA6] PS5 in Rest Mode — sending official UDP 9302 wakeup packet...");
            std::string wakeErr;
            if (!ps5_proto::WakePs5Host(creds.ps5Ip, creds.rpRegistKey, wakeErr)) {
                SetPhase(RealGta6Phase::Error, "error", "Could not wake PS5 from Rest Mode.", 0.0f, wakeErr);
                return;
            }
            bool awake = false;
            for (int attempt = 0; attempt < 18 && !cancelWorker_.load(); ++attempt) {
                SleepCancelable(1400);
                Ps5DiscoveredHost p2{};
                std::string pe;
                if (ps5_proto::ProbePs5Host(creds.ps5Ip, p2, pe, 1000) && p2.state == Ps5PowerState::Ready) {
                    probe = p2;
                    awake = true;
                    break;
                }
                SetPhase(RealGta6Phase::WakingPs5, "waking",
                         "Waiting for PS5 to wake from Rest Mode (" + std::to_string((attempt + 1) * 2) + "s)...",
                         0.38f + std::min(0.14f, attempt * 0.008f));
            }
            if (!awake) {
                SetPhase(RealGta6Phase::Error, "error", "PS5 did not finish waking from Rest Mode.", 0.0f,
                         "Your PS5 stayed in Rest Mode. Check Settings > System > Power Saving > Features Available in Rest Mode > 'Enable Turning On PS5 from Network' is ON.");
                return;
            }
        }
        if (cancelWorker_.load()) return;

        {
            std::lock_guard<std::mutex> lk(mu_);
            status_.stats.latencyMs = probe.rttMs;
            status_.stats.runningApp = probe.runningAppName;
        }

        // STEP 3: Write ephemeral isolated chiaki-ng profile & launch unmodified chiaki.exe
        SetPhase(RealGta6Phase::LaunchingChiaki, "launching",
                 "Starting official chiaki-ng v1.10.1 stream (" +
                 std::string((cfg.res1080p || cfg.supersample720p) ? "1080p" : "720p") +
                 std::to_string(cfg.fps == 30 ? 30 : 60) + " @ " + std::to_string(cfg.bitrateMbps) + " Mbps)...", 0.54f);

        if (!WriteEphemeralChiakiProfile(creds, cfg)) {
            SetPhase(RealGta6Phase::Error, "error", "Could not configure chiaki-ng profile.", 0.0f,
                     "Windows Registry write to HKCU\\Software\\Chiaki failed.");
            return;
        }

        std::string chiakiExeUtf8 = WideToUtf8Local(chiakiExeW);
        // Official chiaki-ng v1.10.1 CLI: options MUST precede positional "stream <nickname> <host>"!
        std::string cliArgs = "--profile vicebox_gta6 --exit-app-on-stream-exit stream \"" +
                              creds.serverNickname + "\" " + creds.ps5Ip;

        std::string launchErr;
        if (!devCtrl_->LaunchExeWithArgs(
                chiakiExeUtf8, cliArgs, launchErr, /*forEmbed=*/true,
                [this](const std::string& line) { ParseChiakiLogLine(line); })) {
            Ps5CredentialVault::ScrubEphemeralChiakiRegistry(false);
            SetPhase(RealGta6Phase::Error, "error", "Failed to start chiaki-ng.", 0.0f, launchErr);
            return;
        }

        if (onLog_) onLog_("[REALGTA6] Spawned unmodified official chiaki.exe v1.10.1 (isolated profile, hidden behind launch screen).");

        // Tell main Win32 UI thread to dock chiaki.exe hidden behind /gta6/boot!
        pendingHiddenAttach_.store(true);

        // STEP 4: Wait until EmbeddedExeHost docks chiaki.exe (hidden) & stream produces a live non-blank frame
        SetPhase(RealGta6Phase::WaitingForStream, "connecting",
                 "Connecting Remote Play stream silently behind launch screen...", 0.62f);

        ULONGLONG waitStart = GetTickCount64();
        bool dockedAndLive = false;
        bool scrubbedCreds = false;
        while (!cancelWorker_.load() && !revealAnywayFlag_.load() && (GetTickCount64() - waitStart) < 22000ULL) {
            if (!devCtrl_->IsTargetAlive()) {
                Ps5CredentialVault::ScrubEphemeralChiakiRegistry(false);
                SetPhase(RealGta6Phase::Error, "error", "chiaki-ng closed before connecting to your PS5.", 0.0f,
                         "PS5 rejected the Remote Play session or Remote Play is currently busy on another device. "
                         "Verify Enable Remote Play is ON, no other Remote Play app is connected, and try Test Connection in Developer Settings.");
                return;
            }
            if (exeHost_->IsEmbedded()) {
                if (!scrubbedCreds && (GetTickCount64() - waitStart) > 2500ULL) {
                    Ps5CredentialVault::ScrubEphemeralChiakiRegistry(false);
                    scrubbedCreds = true;
                }
                std::vector<uint8_t> fRgb;
                int fw = 0, fh = 0;
                double meanY = 0.0;
                if (exeHost_->CaptureTargetFrameRgb(fRgb, fw, fh) && FrameIsNonBlank(fRgb, fw, fh, meanY)) {
                    dockedAndLive = true;
                    break;
                }
            }
            SleepCancelable(250);
        }

        // Always scrub temporary registry credentials once chiaki.exe has started
        if (!scrubbedCreds) {
            Ps5CredentialVault::ScrubEphemeralChiakiRegistry(false);
        }

        if (cancelWorker_.load()) return;

        if (!dockedAndLive && !revealAnywayFlag_.load()) {
            // If window is embedded but frames stayed blank (e.g. Vulkan capture restriction), allow reveal!
            if (exeHost_->IsEmbedded()) {
                if (onLog_) onLog_("[REALGTA6] Stream docked (frame capture limited by GPU driver) — proceeding carefully.");
            } else {
                SetPhase(RealGta6Phase::Error, "error", "Timed out waiting for chiaki-ng stream window.", 0.0f,
                         "chiaki-ng did not open a stream window within 22s. Check Windows Firewall, verify your PS5 is unlocked (no login passcode screen), and run Test Connection.");
                return;
            }
        }

        // STEP 5: Run Editable GTA 6 Auto-Launch Script (PS -> Home -> Verify GTA 6 -> Cross -> Wait Splash -> Reveal!)
        bool alreadyRunningGta6 = IsGta6AppName(probe.runningAppName);
        if (alreadyRunningGta6 && !revealAnywayFlag_.load()) {
            if (onLog_) onLog_("[REALGTA6] PS5 reports Grand Theft Auto VI is ALREADY running — revealing stream right after intro!");
            SetPhase(RealGta6Phase::Revealing, "revealing",
                     "Grand Theft Auto VI is already live on your PS5 — unlocking stream!", 0.96f);
        } else if (!revealAnywayFlag_.load()) {
            if (!ExecuteLaunchScript(creds, cfg)) {
                if (cancelWorker_.load()) return;
                // Wait in VerifyFailed state in case user clicks "Reveal Stream Anyway"
                while (!cancelWorker_.load() && !revealAnywayFlag_.load() && devCtrl_->IsTargetAlive()) {
                    Sleep(120);
                }
                if (cancelWorker_.load() || !devCtrl_->IsTargetAlive()) return;
            }
        }

        if (cancelWorker_.load()) return;

        // Wait briefly if intro MP4 hasn't finished yet (max 2.5s polish wait unless already done)
        ULONGLONG revWait = GetTickCount64();
        while (!introFinishedFlag_.load() && !revealAnywayFlag_.load() && !cancelWorker_.load() &&
               (GetTickCount64() - revWait) < 12000ULL) {
            SetPhase(RealGta6Phase::Revealing, "revealing",
                     "GTA VI ready on PS5 — waiting for intro transition...", 0.96f);
            Sleep(100);
        }
        if (cancelWorker_.load()) return;

        // STEP 6: Trigger smooth fade-out & reveal transition!
        {
            std::lock_guard<std::mutex> lk(mu_);
            status_.phase = RealGta6Phase::Revealing;
            status_.phaseKey = "revealing";
            status_.message = "Revealing Grand Theft Auto VI live stream!";
            status_.revealRequested = true;
            status_.progress = 0.98f;
        }
        SleepCancelable(420); // Let /gta6/boot complete its smooth CSS fade-out!
        if (cancelWorker_.load()) return;

        pendingReveal_.store(true);
        if (onLog_) onLog_("[REALGTA6] Revealed PS5 Remote Play stream — keyboard & controller passthrough active.");

        // STEP 7: Live Stream Telemetry Monitor Loop (runs softly at 1 Hz until stream ends!)
        RunStreamStatsLoop(creds, cfg);
    }

    bool ExecuteLaunchScript(const Ps5Credentials& creds, const RealGta6Settings& cfg) {
        HWND hwnd = exeHost_->GetTargetHwnd();
        std::string script = cfg.launchScript.empty() ? DefaultRealGta6LaunchScript() : cfg.launchScript;
        std::istringstream iss(script);
        std::string rawLine;
        std::vector<uint8_t> preCrossFrame;
        int preW = 0, preH = 0;

        while (std::getline(iss, rawLine)) {
            if (cancelWorker_.load() || revealAnywayFlag_.load()) return true;
            std::string line = ps5_proto::TrimAscii(rawLine);
            if (line.empty() || line[0] == '#') continue;

            std::istringstream ls(line);
            std::string cmd;
            ls >> cmd;
            std::string cmdUp = cmd;
            for (char& c : cmdUp) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));

            if (cmdUp == "WAIT") {
                int ms = 1000;
                ls >> ms;
                ms = std::clamp(ms, 50, 30000);
                if (!SleepCancelable(ms)) return !cancelWorker_.load();
            } else if (cmdUp == "KEY") {
                std::string keyTok;
                ls >> keyTok;
                WORD vk = MapControllerKeyToVk(keyTok);
                if (vk == VK_RETURN) {
                    // Snapshot home-screen frame right before pressing Cross for splash transition check!
                    exeHost_->CaptureTargetFrameRgb(preCrossFrame, preW, preH);
                }
                if (vk != 0) {
                    hwnd = exeHost_->GetTargetHwnd();
                    SendVirtualKeyToStream(hwnd, vk);
                    if (onLog_) onLog_("[REALGTA6] Script sent PS5 controller input: " + keyTok);
                }
            } else if (cmdUp == "VERIFY_GTA6_TILE") {
                int maxTries = cfg.verifyMaxTries;
                if (ls >> maxTries) maxTries = std::clamp(maxTries, 1, 15);
                else maxTries = std::clamp(cfg.verifyMaxTries, 1, 15);

                SetPhase(RealGta6Phase::VerifyingGta6Tile, "verifying",
                         "Verifying Grand Theft Auto VI tile on PS5 home screen...", 0.74f, "", true);

                bool matched = false;
                for (int attempt = 0; attempt < maxTries; ++attempt) {
                    if (cancelWorker_.load() || revealAnywayFlag_.load()) return true;

                    // Quick UDP 9302 check in case GTA 6 is already running
                    Ps5DiscoveredHost cur{};
                    std::string pe;
                    if (ps5_proto::ProbePs5Host(creds.ps5Ip, cur, pe, 500) && IsGta6AppName(cur.runningAppName)) {
                        if (onLog_) onLog_("[REALGTA6] PS5 confirmed GTA 6 is running (" + cur.runningAppName + ").");
                        matched = true;
                        break;
                    }

                    std::vector<uint8_t> rgb;
                    int w = 0, h = 0;
                    double score = 0.0;
                    std::string method;
                    if (exeHost_->CaptureTargetFrameRgb(rgb, w, h)) {
                        double meanY = 0.0;
                        if (FrameIsNonBlank(rgb, w, h, meanY) && VerifyGta6TileFrame(rgb, w, h, score, method)) {
                            if (onLog_) {
                                char b[160];
                                std::snprintf(b, sizeof(b),
                                              "[REALGTA6] Verified GTA 6 tile on attempt %d/%d via %s (score %.2f).",
                                              attempt + 1, maxTries, method.c_str(), score);
                                onLog_(b);
                            }
                            matched = true;
                            break;
                        }
                    }

                    // Not matched yet -> navigate right across PS5 home row and retry
                    if (attempt + 1 < maxTries) {
                        SetPhase(RealGta6Phase::VerifyingGta6Tile, "verifying",
                                 "Tile " + std::to_string(attempt + 1) + "/" + std::to_string(maxTries) +
                                 " did not match GTA VI — stepping D-pad right...",
                                 0.74f + 0.03f * static_cast<float>(attempt + 1), "", true);
                        hwnd = exeHost_->GetTargetHwnd();
                        SendVirtualKeyToStream(hwnd, VK_RIGHT);
                        if (!SleepCancelable(700)) return !cancelWorker_.load();
                    }
                }

                if (!matched && !revealAnywayFlag_.load()) {
                    std::string failMsg =
                        "Could not confirm the Grand Theft Auto VI tile on your PS5 home screen after " +
                        std::to_string(maxTries) + " tries (stopped safely before pressing Cross). "
                        "Make sure Grand Theft Auto VI is placed as the FIRST tile on your PS5 home screen (play it last), "
                        "or use 'Capture GTA 6 Reference Tile' / edit the launch script in Developer Settings. "
                        "You can also click 'Reveal Stream Anyway' below to control your PS5 manually.";
                    if (onLog_) onLog_("[REALGTA6] VERIFY FAILED: " + failMsg);
                    SetPhase(RealGta6Phase::VerifyFailed, "verify_failed",
                             "Could not confirm GTA 6 tile automatically.", 0.78f, failMsg, true);
                    return false;
                }
            } else if (cmdUp == "WAIT_SPLASH") {
                int timeoutMs = 9000;
                if (ls >> timeoutMs) timeoutMs = std::clamp(timeoutMs, 1500, 30000);
                SetPhase(RealGta6Phase::WaitingForSplash, "waiting_splash",
                         "Sent Cross (X) on GTA VI — waiting for game loading splash...", 0.88f, "", true);

                // Query baseline running app before waiting
                Ps5DiscoveredHost baseProbe{};
                std::string bpe;
                ps5_proto::ProbePs5Host(creds.ps5Ip, baseProbe, bpe, 500);
                std::string initialTitleId = baseProbe.runningAppTitleId;

                ULONGLONG spStart = GetTickCount64();
                int consecutiveDiff = 0;
                bool splashDetected = false;

                while (!cancelWorker_.load() && !revealAnywayFlag_.load() &&
                       (GetTickCount64() - spStart) < static_cast<ULONGLONG>(timeoutMs)) {
                    SleepCancelable(220);
                    if (cancelWorker_.load() || revealAnywayFlag_.load()) break;

                    // Check 1: Visual full-frame transition from PS5 home screen to GTA 6 splash
                    if (!preCrossFrame.empty()) {
                        std::vector<uint8_t> curRgb;
                        int cw = 0, ch = 0;
                        if (exeHost_->CaptureTargetFrameRgb(curRgb, cw, ch) && curRgb.size() == preCrossFrame.size()) {
                            double mad = ComputeFrameMad(preCrossFrame, curRgb);
                            if (mad >= 22.0) {
                                ++consecutiveDiff;
                                if (consecutiveDiff >= 2) {
                                    splashDetected = true;
                                    if (onLog_) {
                                        char b[128];
                                        std::snprintf(b, sizeof(b),
                                                      "[REALGTA6] Detected game splash transition (frame delta MAD=%.1f) — unlocking stream!", mad);
                                        onLog_(b);
                                    }
                                    break;
                                }
                            } else {
                                consecutiveDiff = 0;
                            }
                        }
                    }

                    // Check 2: PS5 UDP 9302 reports a newly launched title ID or GTA 6 app name
                    if (((GetTickCount64() - spStart) % 1000ULL) < 250ULL) {
                        Ps5DiscoveredHost curP{};
                        std::string pe;
                        if (ps5_proto::ProbePs5Host(creds.ps5Ip, curP, pe, 400)) {
                            if ((!curP.runningAppTitleId.empty() && curP.runningAppTitleId != initialTitleId) ||
                                IsGta6AppName(curP.runningAppName)) {
                                splashDetected = true;
                                if (onLog_) onLog_("[REALGTA6] PS5 confirmed game launch (" + curP.runningAppName + ") — unlocking stream!");
                                break;
                            }
                        }
                    }
                }

                if (!splashDetected && onLog_) {
                    onLog_("[REALGTA6] Splash wait window elapsed — proceeding to reveal stream.");
                }
            } else if (cmdUp == "REVEAL") {
                return true;
            }
        }
        return true;
    }

    void RunStreamStatsLoop(const Ps5Credentials& creds, const RealGta6Settings& cfg) {
        uint64_t prevBytes = devCtrl_->QueryTargetReadBytes();
        ULONGLONG prevTick = GetTickCount64();
        int probeSent = 0;
        int probeLost = 0;

        while (!cancelWorker_.load() && devCtrl_->IsTargetAlive()) {
            for (int i = 0; i < 20 && !cancelWorker_.load(); ++i) {
                Sleep(50);
            }
            if (cancelWorker_.load() || !devCtrl_->IsTargetAlive()) break;

            ULONGLONG now = GetTickCount64();
            double dtSec = std::max(0.2, static_cast<double>(now - prevTick) / 1000.0);
            prevTick = now;

            uint64_t curBytes = devCtrl_->QueryTargetReadBytes();
            double measuredMbps = (curBytes > prevBytes)
                ? (static_cast<double>(curBytes - prevBytes) * 8.0 / (dtSec * 1000000.0))
                : 0.0;
            prevBytes = curBytes;

            // Lightweight UDP 9302 RTT ping to PS5 on LAN
            Ps5DiscoveredHost p{};
            std::string pe;
            ++probeSent;
            bool ok = ps5_proto::ProbePs5Host(creds.ps5Ip, p, pe, 450);
            if (!ok) ++probeLost;
            double lossPct = (probeSent > 0) ? (static_cast<double>(probeLost) * 100.0 / probeSent) : 0.0;

            std::lock_guard<std::mutex> lk(mu_);
            if (ok) {
                status_.stats.latencyMs = p.rttMs;
                if (!p.runningAppName.empty()) status_.stats.runningApp = p.runningAppName;
            }
            if (measuredMbps > 0.2 && measuredMbps < 120.0) {
                status_.stats.bitrateMbps = measuredMbps;
            } else {
                status_.stats.bitrateMbps = static_cast<double>(cfg.bitrateMbps);
            }
            status_.stats.fps = static_cast<double>(cfg.fps == 30 ? 30 : 60);
            if (status_.stats.packetLossPct < lossPct) {
                status_.stats.packetLossPct = lossPct;
            }
            if (probeSent >= 100) {
                probeSent = 10;
                probeLost = std::min(probeLost, 10);
            }
        }
    }

    DevTargetController* devCtrl_ = nullptr;
    EmbeddedExeHost*     exeHost_ = nullptr;
    std::function<void(const std::string&)> onLog_;

    mutable std::mutex mu_;
    Ps5Credentials creds_;
    RealGta6Settings activeSettings_;
    std::string returnConsole_ = "ps5";
    RealGta6StatusSnapshot status_;

    std::atomic<bool> cancelWorker_{false};
    std::atomic<bool> pendingHiddenAttach_{false};
    std::atomic<bool> pendingReveal_{false};
    std::atomic<bool> introFinishedFlag_{false};
    std::atomic<bool> revealAnywayFlag_{false};
    std::atomic<bool> chiakiConnectedFlag_{false};

    std::thread workerThread_;
};

} // namespace vicebox

#endif // _WIN32
