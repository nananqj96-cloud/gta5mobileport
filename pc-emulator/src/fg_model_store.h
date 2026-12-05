#pragma once
// Frame Gen model catalog + verified downloader.
// Models are fetched over HTTPS (WinHTTP), hashed with SHA-256 (BCrypt) and only then
// moved into %LOCALAPPDATA%\Aetherix\fg_models. Nothing is executed from the download here.

#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cwchar>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace vicebox {

struct FgModelInfo {
    const char*    id;
    const char*    name;      // Shown in the Frame Gen model selector
    const char*    detail;    // License / size / notes
    const wchar_t* host;      // HTTPS host
    const wchar_t* path;      // URL path (redirects are followed)
    const wchar_t* fileName;  // Local file name
    uint64_t       sizeBytes;
    const char*    sha256;    // Lowercase hex, published by the model source
};

// Index 0 of the selector is always "Default (built-in optical flow)"; these are entries 1..N.
inline const FgModelInfo kFgModels[] = {
    { "rife425lite",
      "RIFE 4.25 lite (neural, online)",
      "MIT licence, Practical-RIFE v4.25 lite, ONNX export, 22.7 MB",
      L"github.com",
      L"/bookyo/vidproc-model-assets/releases/download/rife-v425lite-v1/rife_v425lite.onnx",
      L"rife_v425lite.onnx",
      22677513ULL,
      "702802d0862ab78f2d72133c6bc3768e7e89b81756f7cd51d1055a2fe3d06577" },
};
inline constexpr int kFgModelCount = static_cast<int>(sizeof(kFgModels) / sizeof(kFgModels[0]));

class FgModelDownloader {
public:
    static FgModelDownloader& Get() {
        static FgModelDownloader inst;
        return inst;
    }

    // %LOCALAPPDATA%\Aetherix\fg_models (no filesystem writes; safe to call every frame)
    static std::wstring ModelDirPath() {
        wchar_t local[MAX_PATH] = {};
        if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH) || !local[0]) return L"";
        return std::wstring(local) + L"\\Aetherix\\fg_models";
    }

    // Creates the folder chain; called only before a download.
    static std::wstring EnsureModelDir() {
        wchar_t local[MAX_PATH] = {};
        if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH) || !local[0]) return L"";
        CreateDirectoryW((std::wstring(local) + L"\\Aetherix").c_str(), nullptr);
        std::wstring dir = ModelDirPath();
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir;
    }

    static std::wstring ModelPath(const FgModelInfo& m) {
        std::wstring dir = ModelDirPath();
        if (dir.empty()) return L"";
        return dir + L"\\" + m.fileName;
    }

    // True when a file of the expected size is present. The SHA-256 was checked when it was downloaded.
    static bool IsReady(const FgModelInfo& m) {
        std::wstring p = ModelPath(m);
        if (p.empty()) return false;
        WIN32_FILE_ATTRIBUTE_DATA d{};
        if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d)) return false;
        const uint64_t size = (static_cast<uint64_t>(d.nFileSizeHigh) << 32) | d.nFileSizeLow;
        return size == m.sizeBytes;
    }

    bool IsBusy() const { return st_->busy.load(); }
    double Progress() const {
        const uint64_t total = st_->total.load();
        return total ? static_cast<double>(st_->got.load()) / static_cast<double>(total) : 0.0;
    }
    std::string Status() const {
        std::lock_guard<std::mutex> lk(st_->mu);
        return st_->status;
    }

    void StartDownload(const FgModelInfo& m) {
        if (IsBusy()) return;
        if (thread_.joinable()) thread_.join();
        st_->busy.store(true);
        st_->got.store(0);
        st_->total.store(m.sizeBytes);
        SetStatus("Downloading " + std::string(m.name) + "...");
        auto st = st_;
        FgModelInfo info = m;
        thread_ = std::thread([st, info]() { RunDownload(st, info); });
    }

    ~FgModelDownloader() {
        // Never block app exit on a slow network: detach and let the shared state outlive us.
        if (thread_.joinable()) thread_.detach();
    }

private:
    struct State {
        std::atomic<bool>     busy{false};
        std::atomic<uint64_t> got{0};
        std::atomic<uint64_t> total{0};
        mutable std::mutex    mu;
        std::string           status = "Not downloaded";
    };

    FgModelDownloader() : st_(std::make_shared<State>()) {}

    void SetStatus(const std::string& s) {
        std::lock_guard<std::mutex> lk(st_->mu);
        st_->status = s;
    }

    static void SetStatusOn(const std::shared_ptr<State>& st, const std::string& s) {
        std::lock_guard<std::mutex> lk(st->mu);
        st->status = s;
    }

    static void RunDownload(std::shared_ptr<State> st, FgModelInfo m) {
        std::wstring dest;
        if (!EnsureModelDir().empty()) dest = ModelPath(m);
        std::string err;
        bool ok = false;
        do {
            if (dest.empty()) { err = "LOCALAPPDATA is not available"; break; }
            std::wstring part = dest + L".part";

            HINTERNET session = WinHttpOpen(L"Aetherix-FrameGenModel/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
            if (!session) { err = "Network init failed"; break; }
            DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
            WinHttpSetOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));
            HINTERNET conn = WinHttpConnect(session, m.host, INTERNET_DEFAULT_HTTPS_PORT, 0);
            HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", m.path, nullptr, WINHTTP_NO_REFERER,
                                                      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                 : nullptr;
            HANDLE file = INVALID_HANDLE_VALUE;
            BCRYPT_ALG_HANDLE alg = nullptr;
            BCRYPT_HASH_HANDLE hash = nullptr;
            if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(req, nullptr)) {
                DWORD status = 0, sl = sizeof(status);
                WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &sl, WINHTTP_NO_HEADER_INDEX);
                if (status == 200) {
                    file = CreateFileW(part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                       FILE_ATTRIBUTE_NORMAL, nullptr);
                }
                if (file != INVALID_HANDLE_VALUE &&
                    BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
                    BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
                    std::vector<unsigned char> buf(65536);
                    DWORD avail = 0;
                    bool readOk = true;
                    uint64_t got = 0;
                    while (WinHttpQueryDataAvailable(req, &avail) && avail > 0) {
                        DWORD want = std::min<DWORD>(avail, static_cast<DWORD>(buf.size()));
                        DWORD rd = 0;
                        if (!WinHttpReadData(req, buf.data(), want, &rd)) { readOk = false; break; }
                        if (rd == 0) break;
                        DWORD wr = 0;
                        if (!WriteFile(file, buf.data(), rd, &wr, nullptr) || wr != rd) { readOk = false; break; }
                        BCryptHashData(hash, buf.data(), rd, 0);
                        got += rd;
                        st->got.store(got);
                        if (got > m.sizeBytes + (1ULL << 20)) { readOk = false; err = "Download larger than expected"; break; }
                    }
                    CloseHandle(file);
                    file = INVALID_HANDLE_VALUE;
                    unsigned char digest[32] = {};
                    if (readOk && BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0) {
                        static const char* hx = "0123456789abcdef";
                        std::string hex;
                        for (unsigned char b : digest) { hex.push_back(hx[b >> 4]); hex.push_back(hx[b & 15]); }
                        if (got != m.sizeBytes) {
                            err = "Size mismatch (got " + std::to_string(got) + " bytes)";
                        } else if (hex != m.sha256) {
                            err = "SHA-256 mismatch - file rejected";
                        } else {
                            ok = MoveFileExW(part.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
                            if (!ok) err = "Could not save the model file";
                        }
                    } else if (err.empty()) {
                        err = "Download interrupted";
                    }
                } else if (err.empty()) {
                    err = "Server did not return the model (HTTP error)";
                }
                if (hash) BCryptDestroyHash(hash);
                if (alg) BCryptCloseAlgorithmProvider(alg, 0);
            } else if (err.empty()) {
                err = "Could not reach the model server";
            }
            if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
            if (req) WinHttpCloseHandle(req);
            if (conn) WinHttpCloseHandle(conn);
            WinHttpCloseHandle(session);
            if (!ok) DeleteFileW(part.c_str());
        } while (false);

        SetStatusOn(st, ok ? std::string(m.name) + " downloaded and verified (SHA-256 OK)"
                           : "Download failed: " + err);
        st->busy.store(false);
    }

    std::shared_ptr<State> st_;
    std::thread thread_;
};

} // namespace vicebox
