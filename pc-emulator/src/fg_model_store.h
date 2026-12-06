#pragma once
// Frame Gen model catalog + verified downloader.
// Models are fetched over HTTPS (WinHTTP), hashed with SHA-256 (BCrypt) and only then
// moved into %LOCALAPPDATA%\Aetherix\fg_models. Nothing is executed from the download here.

#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <condition_variable>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace vicebox {

// One-line status of the neural engine, written by the compositor and shown in the Frame Gen tab.
inline std::mutex& FgNeuralStatusMutex() { static std::mutex m; return m; }
inline std::string& FgNeuralStatusText() { static std::string s = "Neural model: off (Default optical flow)"; return s; }
inline void FgNeuralStatusSet(const std::string& text) {
    std::lock_guard<std::mutex> lk(FgNeuralStatusMutex());
    FgNeuralStatusText() = text;
}
inline std::string FgNeuralStatusGet() {
    std::lock_guard<std::mutex> lk(FgNeuralStatusMutex());
    return FgNeuralStatusText();
}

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

// ONNX Runtime 1.20.1 (DirectML build) redistributable DLLs, taken from the PyPI wheel below.
// The wheel is downloaded over HTTPS, SHA-256 checked, and only its three DLLs are extracted.
struct FgRuntimeFile {
    const char*    name;
    uint64_t       sizeBytes;
};
inline constexpr const wchar_t* kOrtWheelHost = L"files.pythonhosted.org";
inline constexpr const wchar_t* kOrtWheelPath =
    L"/packages/df/5f/16337318bd99d2d837cbb2e91e8a12b0915cb80d7c1ae8f80ca2f5d47a09/onnxruntime_directml-1.20.1-cp311-cp311-win_amd64.whl";
inline constexpr uint64_t kOrtWheelSize = 22762384ULL;
inline constexpr const char* kOrtWheelSha256 = "c7861057ad4caa64186c910efb3b54c1f575cd0e64732509c9bd927d2d20187b";
inline const FgRuntimeFile kOrtRuntimeFiles[] = {
    { "onnxruntime.dll",                  18272840ULL },
    { "DirectML.dll",                     18527280ULL },
    { "onnxruntime_providers_shared.dll",    21560ULL },
};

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

    // Folder with onnxruntime.dll and friends
    static std::wstring RuntimeDirPath() {
        std::wstring d = ModelDirPath();
        return d.empty() ? d : d + L"\\runtime";
    }

    // Creates the folder chain; called only before a download.
    static std::wstring EnsureModelDir() {
        wchar_t local[MAX_PATH] = {};
        if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH) || !local[0]) return L"";
        CreateDirectoryW((std::wstring(local) + L"\\Aetherix").c_str(), nullptr);
        std::wstring dir = ModelDirPath();
        CreateDirectoryW(dir.c_str(), nullptr);
        CreateDirectoryW((dir + L"\\runtime").c_str(), nullptr);
        return dir;
    }

    static std::wstring ModelPath(const FgModelInfo& m) {
        std::wstring dir = ModelDirPath();
        if (dir.empty()) return L"";
        return dir + L"\\" + m.fileName;
    }

    static bool FileSizeIs(const std::wstring& p, uint64_t size) {
        WIN32_FILE_ATTRIBUTE_DATA d{};
        if (p.empty() || !GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d)) return false;
        const uint64_t got = (static_cast<uint64_t>(d.nFileSizeHigh) << 32) | d.nFileSizeLow;
        return got == size;
    }

    // True when a file of the expected size is present. The SHA-256 was checked when it was downloaded.
    static bool IsReady(const FgModelInfo& m) {
        return FileSizeIs(ModelPath(m), m.sizeBytes);
    }

    // True when all ONNX Runtime DLLs are in place.
    static bool RuntimeReady() {
        std::wstring dir = RuntimeDirPath();
        if (dir.empty()) return false;
        for (const auto& f : kOrtRuntimeFiles) {
            std::wstring name(f.name, f.name + strlen(f.name));
            if (!FileSizeIs(dir + L"\\" + name, f.sizeBytes)) return false;
        }
        return true;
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

    // Downloads the model (and the ONNX Runtime DLLs if missing). Runs on a background thread.
    void StartDownload(const FgModelInfo& m) {
        if (IsBusy()) return;
        if (thread_.joinable()) thread_.join();
        st_->busy.store(true);
        st_->got.store(0);
        st_->total.store(m.sizeBytes + (RuntimeReady() ? 0 : kOrtWheelSize));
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

    static std::string Hex(const unsigned char* d, size_t n) {
        static const char* hx = "0123456789abcdef";
        std::string out;
        for (size_t i = 0; i < n; ++i) { out.push_back(hx[d[i] >> 4]); out.push_back(hx[d[i] & 15]); }
        return out;
    }

    // HTTPS GET to dest (via dest.part). Verifies size and SHA-256 before the final rename.
    static bool FetchVerified(const std::shared_ptr<State>& st, const wchar_t* host, const wchar_t* path,
                              uint64_t expectSize, const char* expectSha, const std::wstring& dest,
                              std::string& err, uint64_t progressBase) {
        std::wstring part = dest + L".part";
        bool ok = false;
        HINTERNET session = WinHttpOpen(L"Aetherix-FrameGenModel/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session) { err = "Network init failed"; return false; }
        DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));
        HINTERNET conn = WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
        HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", path, nullptr, WINHTTP_NO_REFERER,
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
                    st->got.store(progressBase + got);
                    if (got > expectSize + (1ULL << 20)) { readOk = false; err = "Download larger than expected"; break; }
                }
                CloseHandle(file);
                file = INVALID_HANDLE_VALUE;
                unsigned char digest[32] = {};
                if (readOk && BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0) {
                    if (got != expectSize) {
                        err = "Size mismatch (got " + std::to_string(got) + " bytes)";
                    } else if (Hex(digest, sizeof(digest)) != expectSha) {
                        err = "SHA-256 mismatch - file rejected";
                    } else {
                        ok = MoveFileExW(part.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
                        if (!ok) err = "Could not save the file";
                    }
                } else if (err.empty()) {
                    err = "Download interrupted";
                }
            } else if (err.empty()) {
                err = "Server did not return the file (HTTP error)";
            }
            if (hash) BCryptDestroyHash(hash);
            if (alg) BCryptCloseAlgorithmProvider(alg, 0);
        } else if (err.empty()) {
            err = "Could not reach the server";
        }
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        if (req) WinHttpCloseHandle(req);
        if (conn) WinHttpCloseHandle(conn);
        WinHttpCloseHandle(session);
        if (!ok) DeleteFileW(part.c_str());
        return ok;
    }

    // Runs a command line hidden and waits for it (max 60 s). Returns true on exit code 0.
    static bool RunHidden(const std::wstring& cmd) {
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        std::vector<wchar_t> cl(cmd.begin(), cmd.end());
        cl.push_back(0);
        if (!CreateProcessW(nullptr, cl.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
            return false;
        WaitForSingleObject(pi.hProcess, 60000);
        DWORD code = 1;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return code == 0;
    }

    // Extracts onnxruntime/capi/{three DLLs} from the verified wheel (a zip) using the built-in tar.exe.
    static bool ExtractRuntime(const std::wstring& wheel, const std::wstring& runtimeDir, std::string& err) {
        wchar_t sysDir[MAX_PATH] = {};
        GetSystemDirectoryW(sysDir, MAX_PATH);
        const std::wstring tmp = runtimeDir + L"\\_extract";
        RunHidden(L"cmd /c if exist \"" + tmp + L"\" rmdir /s /q \"" + tmp + L"\"");
        CreateDirectoryW(tmp.c_str(), nullptr);
        const std::wstring cmd = L"\"" + std::wstring(sysDir) + L"\\tar.exe\" -xf \"" + wheel + L"\" -C \"" + tmp + L"\"";
        if (!RunHidden(cmd)) { err = "Could not extract the ONNX Runtime files (tar.exe)"; return false; }
        for (const auto& f : kOrtRuntimeFiles) {
            std::wstring name(f.name, f.name + strlen(f.name));
            std::wstring src = tmp + L"\\onnxruntime\\capi\\" + name;
            std::wstring dst = runtimeDir + L"\\" + name;
            if (!CopyFileW(src.c_str(), dst.c_str(), FALSE) || !FileSizeIs(dst, f.sizeBytes)) {
                err = "Missing " + std::string(f.name) + " in the ONNX Runtime package";
                return false;
            }
        }
        return true;
    }

    static void RunDownload(std::shared_ptr<State> st, FgModelInfo m) {
        std::string err;
        bool ok = false;
        std::wstring dir = EnsureModelDir();
        do {
            if (dir.empty()) { err = "LOCALAPPDATA is not available"; break; }
            const std::wstring dest = ModelPath(m);
            if (!FetchVerified(st, m.host, m.path, m.sizeBytes, m.sha256, dest, err, 0)) break;

            if (!RuntimeReady()) {
                SetStatusOn(st, "Downloading ONNX Runtime (DirectML)...");
                const std::wstring wheel = dir + L"\\runtime\\onnxruntime_directml.zip";
                if (!FetchVerified(st, kOrtWheelHost, kOrtWheelPath, kOrtWheelSize, kOrtWheelSha256,
                                   wheel, err, m.sizeBytes)) break;
                if (!ExtractRuntime(wheel, dir + L"\\runtime", err)) break;
                DeleteFileW(wheel.c_str());
                RunHidden(L"cmd /c rmdir /s /q \"" + dir + L"\\runtime\\_extract\"");
            }
            ok = RuntimeReady();
            if (!ok) err = "ONNX Runtime files are incomplete";
        } while (false);

        SetStatusOn(st, ok ? std::string(m.name) + " downloaded and verified (SHA-256 OK)"
                           : "Download failed: " + err);
        st->busy.store(false);
    }

    std::shared_ptr<State> st_;
    std::thread thread_;
};

} // namespace vicebox
