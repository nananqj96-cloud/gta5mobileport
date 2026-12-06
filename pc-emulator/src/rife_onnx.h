#pragma once
// RIFE frame interpolation through ONNX Runtime (DirectML EP when available, CPU otherwise).
// The worker thread owns the ORT session; the render thread only submits frame pairs and
// picks up finished frames, so a slow model never stalls the stream or the UI.

#include <windows.h>

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "rife_convert.h"
#include "../third_party/onnxruntime/include/onnxruntime_c_api.h"

namespace vicebox {

// Model input/working size. RIFE needs H and W to be multiples of 64.
constexpr int kRifeW = 448;
constexpr int kRifeH = 256;

class RifeSession {
public:
    RifeSession() = default;
    ~RifeSession() { Shutdown(); }
    RifeSession(const RifeSession&) = delete;
    RifeSession& operator=(const RifeSession&) = delete;

    // runtimeDir contains onnxruntime.dll (+ DirectML.dll). Must be called on the worker thread.
    bool Init(const std::wstring& runtimeDir, const std::wstring& modelPath, std::string& err) {
        Shutdown();
        const std::wstring dllPath = runtimeDir + L"\\onnxruntime.dll";
        dll_ = LoadLibraryExW(dllPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!dll_) {
            const DWORD code = GetLastError();
            err = "onnxruntime.dll could not be loaded (Windows error " + std::to_string(code) + ")";
            if (code == ERROR_MOD_NOT_FOUND || code == ERROR_DLL_NOT_FOUND || code == 126) {
                err += "; install the Microsoft Visual C++ 2015-2022 x64 Redistributable";
            }
            return false;
        }

        auto getBase = reinterpret_cast<const OrtApiBase* (ORT_API_CALL*)(void)>(
            GetProcAddress(dll_, "OrtGetApiBase"));
        if (!getBase) { err = "OrtGetApiBase missing"; return false; }
        const OrtApiBase* base = getBase();
        api_ = base ? base->GetApi(ORT_API_VERSION) : nullptr;
        if (!api_) { err = "ONNX Runtime API version mismatch"; return false; }

        if (!Ok(api_->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "aetherix-rife", &env_), err)) return false;
        if (!Ok(api_->CreateSessionOptions(&opts_), err)) return false;
        api_->SetIntraOpNumThreads(opts_, 2);
        api_->SetSessionGraphOptimizationLevel(opts_, ORT_ENABLE_ALL);

        // DirectML execution provider (GPU). If it is missing we keep going on the CPU provider.
        using AppendDmlFn = OrtStatus* (ORT_API_CALL*)(OrtSessionOptions*, int);
        auto appendDml = reinterpret_cast<AppendDmlFn>(
            GetProcAddress(dll_, "OrtSessionOptionsAppendExecutionProvider_DML"));
        usingDml_ = false;
        if (appendDml) {
            OrtStatus* st = appendDml(opts_, 0);
            if (st) api_->ReleaseStatus(st);
            else usingDml_ = true;
        }

        if (usingDml_) {
            // DirectML requirements from the ONNX Runtime docs: no memory pattern, sequential execution.
            api_->DisableMemPattern(opts_);
            api_->SetSessionExecutionMode(opts_, ORT_SEQUENTIAL);
        }

        if (!Ok(api_->CreateSession(env_, modelPath.c_str(), opts_, &session_), err)) return false;
        if (!Ok(api_->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem_), err)) return false;
        return true;
    }

    bool UsingDml() const { return usingDml_; }

    // img0/img1: CHW float (3*kRifeH*kRifeW). Output frame at timestep t (0..1), same layout.
    bool Run(const std::vector<float>& img0, const std::vector<float>& img1, float t,
             std::vector<float>& out, std::string& err) {
        if (!session_) { err = "session not ready"; return false; }
        const int64_t shape4[4] = { 1, 3, kRifeH, kRifeW };
        const int64_t tShape[4] = { 1, 1, 1, 1 };
        float tv = t;
        OrtValue* in[3] = { nullptr, nullptr, nullptr };
        OrtValue* outV[1] = { nullptr };
        const char* inNames[3] = { "img0", "img1", "timestep" };
        const char* outNames[1] = { "frame" };
        bool ok = false;
        do {
            if (!Ok(api_->CreateTensorWithDataAsOrtValue(mem_, const_cast<float*>(img0.data()),
                    img0.size() * sizeof(float), shape4, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in[0]), err)) break;
            if (!Ok(api_->CreateTensorWithDataAsOrtValue(mem_, const_cast<float*>(img1.data()),
                    img1.size() * sizeof(float), shape4, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in[1]), err)) break;
            if (!Ok(api_->CreateTensorWithDataAsOrtValue(mem_, &tv, sizeof(float), tShape, 4,
                    ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in[2]), err)) break;
            if (!Ok(api_->Run(session_, nullptr, inNames, in, 3, outNames, 1, outV), err)) break;
            float* data = nullptr;
            if (!Ok(api_->GetTensorMutableData(outV[0], reinterpret_cast<void**>(&data)), err)) break;
            out.assign(data, data + static_cast<size_t>(3) * kRifeH * kRifeW);
            ok = true;
        } while (false);
        for (OrtValue* v : in) if (v) api_->ReleaseValue(v);
        if (outV[0]) api_->ReleaseValue(outV[0]);
        return ok;
    }

    void Shutdown() {
        if (api_) {
            if (session_) api_->ReleaseSession(session_);
            if (mem_) api_->ReleaseMemoryInfo(mem_);
            if (opts_) api_->ReleaseSessionOptions(opts_);
            if (env_) api_->ReleaseEnv(env_);
        }
        session_ = nullptr; mem_ = nullptr; opts_ = nullptr; env_ = nullptr; api_ = nullptr;
        if (dll_) { FreeLibrary(dll_); dll_ = nullptr; }
        usingDml_ = false;
    }

private:
    bool Ok(OrtStatus* st, std::string& err) {
        if (!st) return true;
        err = api_ ? api_->GetErrorMessage(st) : "ORT error";
        if (api_) api_->ReleaseStatus(st);
        return false;
    }

    HMODULE dll_ = nullptr;
    const OrtApi* api_ = nullptr;
    OrtEnv* env_ = nullptr;
    OrtSessionOptions* opts_ = nullptr;
    OrtSession* session_ = nullptr;
    OrtMemoryInfo* mem_ = nullptr;
    bool usingDml_ = false;
};

// Background worker. The render thread hands over the latest real frame pair (BGRA) and asks
// for a frame at a timestep; the worker converts, runs the model and returns the result.
// Only the newest pair and the newest request are kept, so a slow GPU never blocks presentation.
class RifeWorker {
public:
    ~RifeWorker() { Stop(); }

    void Start(const std::wstring& runtimeDir, const std::wstring& modelPath) {
        Stop();
        {
            std::lock_guard<std::mutex> lk(mu_);
            stop_ = false;
            ready_ = false;
            hasPair_ = false;
            hasRequest_ = false;
            hasResult_ = false;
            status_ = "Loading neural model...";
        }
        thread_ = std::thread([this, runtimeDir, modelPath]() { Loop(runtimeDir, modelPath); });
    }

    void Stop() {
        {
            std::lock_guard<std::mutex> lk(mu_);
            stop_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

    // Newest real frame pair. prev/curr are BGRA of size srcW x srcH.
    // Returns the version number of this pair; results carry the version they were made from.
    uint64_t SetPair(std::vector<uint8_t>&& prevBgra, std::vector<uint8_t>&& currBgra, int srcW, int srcH) {
        std::lock_guard<std::mutex> lk(mu_);
        pairPrev_ = std::move(prevBgra);
        pairCurr_ = std::move(currBgra);
        pairW_ = srcW;
        pairH_ = srcH;
        ++pairVersion_;
        hasPair_ = true;
        cv_.notify_one();
        return pairVersion_;
    }

    // Asks for the interpolated frame at timestep t (0..1). Newest request wins.
    void Request(float t) {
        std::lock_guard<std::mutex> lk(mu_);
        requestT_ = t;
        hasRequest_ = true;
        cv_.notify_one();
    }

    // Returns true once when a finished frame is available (BGRA, w x h, produced for timestep t).
    bool TakeResult(std::vector<uint8_t>& bgra, int& w, int& h, float& t, uint64_t& version) {
        std::lock_guard<std::mutex> lk(mu_);
        if (!hasResult_) return false;
        bgra.swap(resultBgra_);
        w = resultW_;
        h = resultH_;
        t = resultT_;
        version = resultVersion_;
        hasResult_ = false;
        return true;
    }

    std::string Status() {
        std::lock_guard<std::mutex> lk(mu_);
        return status_;
    }

    bool Ready() {
        std::lock_guard<std::mutex> lk(mu_);
        return ready_;
    }

    bool UsingDml() {
        std::lock_guard<std::mutex> lk(mu_);
        return usingDml_;
    }

    // Count of model frames produced (for telemetry).
    uint64_t Produced() {
        std::lock_guard<std::mutex> lk(mu_);
        return produced_;
    }

private:
    void SetStatus(const std::string& s) {
        std::lock_guard<std::mutex> lk(mu_);
        status_ = s;
    }

    void Loop(std::wstring runtimeDir, std::wstring modelPath) {
        RifeSession session;
        std::string err;
        if (!session.Init(runtimeDir, modelPath, err)) {
            SetStatus("Neural model failed to load: " + err);
            return;
        }
        {
            std::lock_guard<std::mutex> lk(mu_);
            ready_ = true;
            usingDml_ = session.UsingDml();
            status_ = usingDml_ ? "Neural RIFE running on GPU (DirectML)" : "Neural RIFE running on CPU (DirectML unavailable)";
        }

        std::vector<float> chwPrev, chwCurr, out;
        std::vector<uint8_t> bgra;
        uint64_t convertedVersion = 0;
        for (;;) {
            std::vector<uint8_t> prevIn, currIn;
            int w = 0, h = 0;
            float t = 0.5f;
            {
                std::unique_lock<std::mutex> lk(mu_);
                cv_.wait(lk, [this] { return stop_ || (hasPair_ && hasRequest_); });
                if (stop_) break;
                hasRequest_ = false;
                t = requestT_;
                w = pairW_;
                h = pairH_;
                if (pairVersion_ != convertedVersion) {
                    // Copy the pair out so the render thread can keep producing new ones.
                    prevIn = pairPrev_;
                    currIn = pairCurr_;
                    convertedVersion = pairVersion_;
                }
            }
            if (!prevIn.empty()) {
                BgraToRgbChw(prevIn.data(), w, h, kRifeW, kRifeH, chwPrev);
                BgraToRgbChw(currIn.data(), w, h, kRifeW, kRifeH, chwCurr);
            }
            if (chwPrev.empty() || chwCurr.empty() || w <= 0 || h <= 0) continue;

            if (!session.Run(chwPrev, chwCurr, t, out, err)) {
                SetStatus("Neural run failed: " + err);
                continue;
            }
            bgra.resize(static_cast<size_t>(w) * h * 4);
            RgbChwToBgra(out.data(), kRifeW, kRifeH, w, h, bgra.data());

            std::lock_guard<std::mutex> lk(mu_);
            resultBgra_.swap(bgra);
            resultW_ = w;
            resultH_ = h;
            resultT_ = t;
            resultVersion_ = convertedVersion;
            hasResult_ = true;
            ++produced_;
            status_ = usingDml_ ? "Neural RIFE running on GPU (DirectML)" : "Neural RIFE running on CPU (DirectML unavailable)";
        }
        session.Shutdown();
    }

    std::thread thread_;
    std::mutex mu_;
    std::condition_variable cv_;
    bool stop_ = false;
    bool ready_ = false;
    bool usingDml_ = false;
    std::string status_ = "Model not started";

    std::vector<uint8_t> pairPrev_, pairCurr_;
    int pairW_ = 0, pairH_ = 0;
    uint64_t pairVersion_ = 0;
    bool hasPair_ = false;

    float requestT_ = 0.5f;
    bool hasRequest_ = false;

    bool hasResult_ = false;
    std::vector<uint8_t> resultBgra_;
    int resultW_ = 0, resultH_ = 0;
    float resultT_ = 0.5f;
    uint64_t resultVersion_ = 0;
    uint64_t produced_ = 0;
};

} // namespace vicebox
