#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <intrin.h>
#include <mmsystem.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <dxgi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <strmif.h>
#include <codecapi.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <propsys.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "real_gta6_config.h"

namespace vicebox {

struct AudioMicInfo {
    std::string id;           // UTF-8 IMMDevice endpoint ID
    std::string friendlyName; // UTF-8 display name (e.g. "Headset Microphone (Wireless Controller)")
    bool        isDualSense = false;
};

struct RecorderStatus {
    bool        recording        = false;
    double      durationSec      = 0.0;
    uint64_t    framesEncoded    = 0;
    uint64_t    framesDropped    = 0;
    double      encodedFps       = 0.0;
    double      fileSizeMb       = 0.0;
    float       gameAudioPeak    = 0.0f; // 0..1 live VU meter
    float       micAudioPeak     = 0.0f; // 0..1 live VU meter
    bool        dualSenseMicUsed = false;
    std::string encoderLabel;
    std::string activeMicName;
    std::string outputPath;
    std::string lastSavedPath;
    std::string lastError;
};

/**
 * Zero-Drift, Zero-Leak Hardware H.264 + AAC MP4 Recorder (Aetherix v6.0.6)
 *
 * Path A (Primary — NVIDIA NVENC / AMD AMF / Intel QSV):
 *   - Shares D3D11 device via IMFDXGIDeviceManager (MF_SINK_WRITER_D3D_MANAGER)
 *   - Converts BGRA -> NV12 directly on the GPU via ID3D11VideoProcessor (~0.15ms, ZERO CPU readback)
 *   - Uses a fixed 8-slot ring of pre-allocated DXGI NV12 textures + IMFTrackedSample recycling
 *   - Strictly bounds Media Foundation's internal queue via tracked pool + GetStatistics() backpressure
 *     + SendStreamTick() so FPS & memory stay 100% flat whether recording 10 seconds or 4 hours!
 *
 * Path B (Automatic Fallback — WARP / legacy GPUs without DXVA VideoProcessor / HW MFT):
 *   - 3-slot asynchronous D3D11 staging ring with D3D11_MAP_FLAG_DO_NOT_WAIT (zero GPU pipeline stall)
 *   - Fixed 8-slot pre-allocated reusable IMFTrackedSample pool (zero VirtualAlloc page-fault storms)
 *   - Fast integer BT.709 BGRA -> NV12 conversion directly into the pooled MF buffer (2.67x less bandwidth,
 *     bypassing Media Foundation's slow CPU CColorConvertDMO)
 */
class ViceBoxMediaRecorder {
public:
    ViceBoxMediaRecorder() : sampleRecycleCb_(this) {}
    ~ViceBoxMediaRecorder() { Shutdown(); }

    void Init() {
        if (!mfStarted_) {
            if (SUCCEEDED(MFStartup(MF_VERSION))) {
                mfStarted_ = true;
            }
        }
        RefreshMicrophones();
    }

    void Shutdown() {
        StopRecording();
        if (mfStarted_) {
            MFShutdown();
            mfStarted_ = false;
        }
    }

    static std::wstring GetRecordingsDirW(const RealGta6OverlayConfig& cfg) {
        if (!cfg.recOutputFolder.empty()) return Utf8ToWide(cfg.recOutputFolder);
        wchar_t docs[MAX_PATH]{};
        if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, docs))) return L"";
        std::wstring dir = std::wstring(docs) + L"\\Aetherix Recordings";
        CreateDirectoryW(dir.c_str(), nullptr); // checked by the caller
        return dir;
    }

    static std::string GetRecordingsDirDisplay(const RealGta6OverlayConfig& cfg) {
        return WideToUtf8(GetRecordingsDirW(cfg));
    }

    static bool ChooseRecordingsFolder(RealGta6OverlayConfig& cfg) {
        IFileOpenDialog* dialog = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
        if (FAILED(hr) || !dialog) return false;
        DWORD options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        dialog->SetTitle(L"Choose recordings folder");
        hr = dialog->Show(GetActiveWindow());
        IShellItem* item = nullptr;
        LPWSTR path = nullptr;
        bool selected = SUCCEEDED(hr) && SUCCEEDED(dialog->GetResult(&item)) && item &&
                        SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path;
        if (selected) cfg.recOutputFolder = WideToUtf8(path);
        if (path) CoTaskMemFree(path);
        if (item) item->Release();
        dialog->Release();
        return selected;
    }

    static void OpenRecordingsFolder(const RealGta6OverlayConfig& cfg) {
        std::wstring dir = GetRecordingsDirW(cfg);
        if (!dir.empty()) ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    void RefreshMicrophones() {
        std::vector<AudioMicInfo> found;
        IMMDeviceEnumerator* enumerator = nullptr;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                       __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator))) && enumerator) {
            IMMDeviceCollection* col = nullptr;
            if (SUCCEEDED(enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &col)) && col) {
                UINT count = 0;
                col->GetCount(&count);
                for (UINT i = 0; i < count; ++i) {
                    IMMDevice* dev = nullptr;
                    if (FAILED(col->Item(i, &dev)) || !dev) continue;
                    AudioMicInfo info;
                    LPWSTR wid = nullptr;
                    if (SUCCEEDED(dev->GetId(&wid)) && wid) {
                        info.id = WideToUtf8(wid);
                        CoTaskMemFree(wid);
                    }
                    IPropertyStore* store = nullptr;
                    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &store)) && store) {
                        static const PROPERTYKEY kPkeyFriendly = {
                            { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14
                        };
                        PROPVARIANT pv{};
                        PropVariantInit(&pv);
                        if (SUCCEEDED(store->GetValue(kPkeyFriendly, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
                            info.friendlyName = WideToUtf8(pv.pwszVal);
                        }
                        PropVariantClear(&pv);
                        store->Release();
                    }
                    if (info.friendlyName.empty()) info.friendlyName = "Microphone #" + std::to_string(i + 1);
                    std::string low = ToLower(info.friendlyName);
                    info.isDualSense = (low.find("wireless controller") != std::string::npos ||
                                        low.find("dualsense") != std::string::npos ||
                                        low.find("ps5") != std::string::npos ||
                                        low.find("sony") != std::string::npos);
                    found.push_back(std::move(info));
                    dev->Release();
                }
                col->Release();
            }
            enumerator->Release();
        }

        std::stable_sort(found.begin(), found.end(), [](const AudioMicInfo& a, const AudioMicInfo& b) {
            return a.isDualSense && !b.isDualSense;
        });

        std::lock_guard<std::mutex> lk(micMu_);
        mics_ = std::move(found);
    }

    std::vector<AudioMicInfo> GetMicrophones() const {
        std::lock_guard<std::mutex> lk(micMu_);
        return mics_;
    }

    bool IsRecording() const { return recording_.load(std::memory_order_acquire); }

    RecorderStatus GetStatus() const {
        std::lock_guard<std::mutex> lk(statusMu_);
        RecorderStatus st = status_;
        st.recording = recording_.load(std::memory_order_acquire);
        st.gameAudioPeak = gamePeak_.load(std::memory_order_relaxed);
        st.micAudioPeak  = micPeak_.load(std::memory_order_relaxed);
        return st;
    }

    bool StartRecording(ID3D11Device* device, int width, int height, const RealGta6OverlayConfig& cfg) {
        if (recording_.load(std::memory_order_acquire)) return true;
        if (!device || width < 64 || height < 64) {
            SetError("No active video frame to record yet — wait for PS5 stream to appear.");
            return false;
        }
        if (!mfStarted_) Init();
        if (!mfStarted_) {
            SetError("Windows Media Foundation failed to initialize.");
            return false;
        }

        // H.264 NV12 requires even width and height
        recW_ = (width & ~1);
        recH_ = (height & ~1);
        recFps_ = (cfg.recFps == 30) ? 30 : 60;
        recBitrateBps_ = std::clamp(cfg.recBitrateMbps, 6, 40) * 1000000;
        frameDurationHns_ = MFllMulDiv(1, 10000000LL, recFps_, 0);
        cfgSnapshot_ = cfg;

        // Use the configured folder; never silently redirect the user's recordings.
        const std::wstring dir = GetRecordingsDirW(cfg);
        const DWORD attrs = dir.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(dir.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
            SetError("Recording folder is unavailable. Choose an existing folder in Recorder settings.");
            return false;
        }
        ULARGE_INTEGER available{};
        if (GetDiskFreeSpaceExW(dir.c_str(), &available, nullptr, nullptr) && available.QuadPart < 16ULL * 1024 * 1024) {
            SetError("Not enough disk space in the recordings folder (0x80070070). Free space or choose another drive.");
            return false;
        }
        SYSTEMTIME st{};
        GetLocalTime(&st);
        bool reserved = false;
        for (int attempt = 0; attempt < 100; ++attempt) {
            wchar_t fname[160]{};
            std::swprintf(fname, 160, L"\\Aetherix_GTA6_%04u%02u%02u_%02u%02u%02u_%03u_%02d.mp4",
                          st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, attempt);
            outPathW_ = dir + fname;
            HANDLE file = CreateFileW(outPathW_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE) { CloseHandle(file); reserved = true; break; }
            DWORD err = GetLastError();
            if (err != ERROR_FILE_EXISTS && err != ERROR_ALREADY_EXISTS) {
                SetError(err == ERROR_DISK_FULL || err == ERROR_HANDLE_DISK_FULL
                    ? "Not enough disk space in the recordings folder (0x80070070). Free space or choose another drive."
                    : "Cannot create a recording in the selected folder. Check permissions or choose another folder (Windows error " + std::to_string(err) + ").");
                return false;
            }
        }
        if (!reserved) { SetError("Could not create a unique recording filename. Try again."); return false; }

        // Ensure D3D11 device multithread protection is active
        ID3D11DeviceContext* immCtx = nullptr;
        device->GetImmediateContext(&immCtx);
        if (immCtx) {
            if (SUCCEEDED(immCtx->QueryInterface(IID_PPV_ARGS(&d3dMultithread_))) && d3dMultithread_) {
                d3dMultithread_->SetMultithreadProtected(TRUE);
            }
            immCtx->Release();
        }
        device_ = device;
        device_->AddRef();

        useGpuZeroCopy_ = false;
        useCpuNv12_ = false;
        encoderLabel_.clear();

        lastInitDetail_.clear();
        lastInitHr_ = S_OK;
        // Try Path A first: Zero-Copy GPU D3D11 NV12 + Hardware H.264 (NVENC / AMF / QSV)!
        bool started = false;
        if (HasHardwareH264EncoderOnAdapter(device_) && InitGpuNv12Pipeline(device_)) {
            if (CreateAndStartSinkWriter(true, true, cfg)) {
                useGpuZeroCopy_ = true;
                encoderLabel_ = "GPU D3D11 NV12 HW H.264";
                started = true;
            } else {
                ReleaseSinkWriterOnly();
                DeleteFileW(outPathW_.c_str());
                ReleaseGpuNv12Pipeline();
            }
        }

        // Path B fallback: Zero-stall 3-slot DO_NOT_WAIT staging ring + pre-allocated pooled NV12 (or RGB32)
        if (!started) {
            if (InitCpuStagingAndPool(device_, true) && CreateAndStartSinkWriter(false, true, cfg)) {
                useCpuNv12_ = true;
                encoderLabel_ = "Pooled Async NV12 H.264";
                started = true;
            } else {
                ReleaseSinkWriterOnly();
                DeleteFileW(outPathW_.c_str());
                ReleaseCpuStagingAndPool();
                if (InitCpuStagingAndPool(device_, false) && CreateAndStartSinkWriter(false, false, cfg)) {
                    useCpuNv12_ = false;
                    encoderLabel_ = "Pooled Async RGB32 H.264";
                    started = true;
                } else {
                    ReleaseSinkWriterOnly();
                    DeleteFileW(outPathW_.c_str());
                    ReleaseCpuStagingAndPool();
                    // Some machines reject the hardware transform or AAC setup. Retry
                    // with Windows' software H.264 encoder and video only.
                    RealGta6OverlayConfig videoOnly = cfg;
                    videoOnly.recGameAudio = false;
                    videoOnly.recMicAudio = false;
                    bool poolReady = InitCpuStagingAndPool(device_, true);
                    bool softwareStarted = poolReady && CreateAndStartSinkWriter(false, true, cfg, false);
                    if (!softwareStarted && poolReady) {
                        ReleaseSinkWriterOnly();
                        DeleteFileW(outPathW_.c_str());
                        softwareStarted = CreateAndStartSinkWriter(false, true, videoOnly, false);
                    }
                    if (softwareStarted) {
                        useCpuNv12_ = true;
                        encoderLabel_ = hasAudioStream_ ? "Software H.264 + AAC" : "Software H.264 (video only)";
                        started = true;
                    } else {
                        ReleaseAllRecordingResources();
                        DeleteFileW(outPathW_.c_str());
                        if (lastInitHr_ == HRESULT_FROM_WIN32(ERROR_DISK_FULL) || lastInitHr_ == HRESULT_FROM_WIN32(ERROR_HANDLE_DISK_FULL))
                            SetError("Not enough disk space in the recordings folder (0x80070070). Free space or choose another drive.");
                        else SetError("Recorder initialization failed: " + (lastInitDetail_.empty() ? std::string("video staging or encoder unavailable") : lastInitDetail_) +
                                 ". Check Media Feature Pack and the selected folder's write permissions.");
                        return false;
                    }
                }
            }
        }

        // Initialize clocks, pacing, & bounded queue telemetry
        qpcFreq_ = GetQpcFreq();
        firstVideoQpc_.store(0, std::memory_order_relaxed);
        videoStarted_.store(false, std::memory_order_release);
        nextVideoDueHns_ = 0;
        lastQueuedVideoTsHns_ = -1;
        pendingVideoDiscontinuity_ = false;
        stagingWriteIdx_ = 0;
        stagingPrimedCount_ = 0;
        framesEncoded_.store(0, std::memory_order_relaxed);
        framesDropped_.store(0, std::memory_order_relaxed);
        mfInFlightSamples_.store(0, std::memory_order_relaxed);
        stopThreads_.store(false, std::memory_order_release);
        freeSlotMask_.store(kAllSlotsMask, std::memory_order_release);

        {
            std::lock_guard<std::mutex> lk(frameQMu_);
            videoQueue_.clear();
        }

        {
            std::lock_guard<std::mutex> lk(statusMu_);
            status_ = RecorderStatus{};
            status_.recording = true;
            status_.encoderLabel = encoderLabel_;
            status_.outputPath = WideToUtf8(outPathW_);
        }

        recording_.store(true, std::memory_order_release);

        videoThread_ = std::thread([this]() { VideoWriterLoop(); });
        if (hasAudioStream_) {
            audioThread_ = std::thread([this]() { AudioMixerLoop(); });
        }
        return true;
    }

    void StopRecording() {
        if (!recording_.exchange(false, std::memory_order_acq_rel)) return;
        stopThreads_.store(true, std::memory_order_release);
        frameCv_.notify_all();

        if (videoThread_.joinable()) videoThread_.join();
        if (audioThread_.joinable()) audioThread_.join();

        HRESULT finalHr = S_OK;
        {
            std::lock_guard<std::mutex> lk(writerMu_);
            if (sinkWriter_) {
                finalHr = sinkWriter_->Finalize();
                sinkWriter_->Release();
                sinkWriter_ = nullptr;
            }
        }

        // Wait for any final asynchronous IMFTrackedSample recycle callbacks from MF workqueue threads
        {
            std::unique_lock<std::mutex> lk(recycleMu_);
            recycleCv_.wait_for(lk, std::chrono::milliseconds(1500), [&]() {
                return (freeSlotMask_.load(std::memory_order_acquire) & kAllSlotsMask) == kAllSlotsMask;
            });
        }

        ReleaseAllRecordingResources();

        double finalMb = 0.0;
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (!outPathW_.empty() && GetFileAttributesExW(outPathW_.c_str(), GetFileExInfoStandard, &fad)) {
            uint64_t bytes = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
            finalMb = static_cast<double>(bytes) / (1024.0 * 1024.0);
        }

        std::lock_guard<std::mutex> lk(statusMu_);
        status_.recording = false;
        if (FAILED(finalHr)) {
            status_.lastError = (finalHr == HRESULT_FROM_WIN32(ERROR_DISK_FULL) || finalHr == HRESULT_FROM_WIN32(ERROR_HANDLE_DISK_FULL))
                ? "Disk full while finalizing the recording. The MP4 may be incomplete."
                : "Could not finalize the MP4; the recording may be incomplete.";
        }
        status_.lastSavedPath = status_.lastError.empty() ? WideToUtf8(outPathW_) : std::string();
        status_.fileSizeMb = finalMb;
        gamePeak_.store(0.0f, std::memory_order_relaxed);
        micPeak_.store(0.0f, std::memory_order_relaxed);
    }

    void UpdateLiveAudioControls(const RealGta6OverlayConfig& cfg) {
        std::lock_guard<std::mutex> lk(cfgMu_);
        cfgSnapshot_ = cfg;
    }

    /**
     * Called from the main D3D11 render loop after GpuStreamCompositor produces outputTex_.
     * Constant O(1) cost per frame (<0.15ms on GPU Path A), zero per-frame allocations,
     * zero GPU pipeline stalls, and mathematically bounded in-flight depth so recording FPS
     * never degrades even over multi-hour recordings!
     */
    void SubmitVideoFrame(ID3D11DeviceContext* ctx, ID3D11Texture2D* srcTex) {
        if (!recording_.load(std::memory_order_acquire) || !ctx || !srcTex) return;

        const int64_t nowQpc = NowQpcVal();
        int64_t startQpc = firstVideoQpc_.load(std::memory_order_relaxed);
        LONGLONG elapsedHns = 0;

        if (startQpc == 0) {
            firstVideoQpc_.store(nowQpc, std::memory_order_relaxed);
            startQpc = nowQpc;
            nextVideoDueHns_ = 0;
            elapsedHns = 0;
        } else {
            elapsedHns = QpcDeltaToHns(nowQpc - startQpc);
            // Allow 1.5ms lead tolerance so 60Hz VSync jitter never causes double-interval skips
            if (elapsedHns + 15000LL < nextVideoDueHns_) {
                return;
            }
        }

        // Advance frame-grid deadline strictly by exact frameDurationHns_ (zero cumulative drift!)
        if (elapsedHns > nextVideoDueHns_ + frameDurationHns_ * 4LL) {
            nextVideoDueHns_ = elapsedHns + frameDurationHns_;
        } else {
            nextVideoDueHns_ += frameDurationHns_;
        }

        // Enforce strictly monotonic 100ns timestamp
        LONGLONG tsHns = elapsedHns;
        if (lastQueuedVideoTsHns_ >= 0 && tsHns <= lastQueuedVideoTsHns_) {
            tsHns = lastQueuedVideoTsHns_ + 10000LL; // +1ms minimum step
        }

        // Explicit backpressure: keep Media Foundation's internal queue strictly bounded (<= 6 frames)!
        // If encoder is momentarily saturated, emit a SendStreamTick so the MP4 muxer never stalls/bloats.
        const uint32_t inFlight = mfInFlightSamples_.load(std::memory_order_relaxed);
        int slotIdx = -1;
        if (inFlight < 6u) {
            slotIdx = TryAcquireFreeSlot();
        }

        if (slotIdx < 0) {
            framesDropped_.fetch_add(1, std::memory_order_relaxed);
            pendingVideoDiscontinuity_ = true;
            lastQueuedVideoTsHns_ = tsHns;
            EnqueueVideoWork(VideoWorkItem{ -1, tsHns, 0, true, false });
            return;
        }

        bool produced = false;
        if (useGpuZeroCopy_) {
            produced = ConvertOnGpuToNv12Slot(ctx, srcTex, slotIdx);
        } else {
            produced = ReadbackAsyncToCpuSlot(ctx, srcTex, slotIdx);
        }

        if (!produced) {
            // Normal during first 2 frames of Path B staging-ring priming (or transient DO_NOT_WAIT busy)
            ReleaseSlotMaskBit(slotIdx);
            return;
        }

        if (!videoStarted_.load(std::memory_order_relaxed)) {
            // Re-anchor t=0 to the first frame that actually enters the encoder so A/V start in lockstep
            firstVideoQpc_.store(nowQpc, std::memory_order_relaxed);
            tsHns = 0;
            nextVideoDueHns_ = frameDurationHns_;
            videoStarted_.store(true, std::memory_order_release);
        }

        lastQueuedVideoTsHns_ = tsHns;
        const bool disc = pendingVideoDiscontinuity_;
        pendingVideoDiscontinuity_ = false;
        EnqueueVideoWork(VideoWorkItem{ slotIdx, tsHns, frameDurationHns_, false, disc });
    }

private:
    static constexpr int      kPoolSize     = 8;
    static constexpr uint32_t kAllSlotsMask = (1u << kPoolSize) - 1u;
    static constexpr int      kStagingCount = 3;

    struct VideoWorkItem {
        int      slotIdx         = -1;    // 0..kPoolSize-1, or -1 for SendStreamTick only
        LONGLONG timestampHns    = 0;
        LONGLONG durationHns     = 0;
        bool     isTickOnly      = false;
        bool     isDiscontinuity = false;
    };

    // Lightweight COM callback invoked by MF workqueue when an IMFTrackedSample finishes encoding
    class SampleRecycleCallback final : public IMFAsyncCallback {
    public:
        explicit SampleRecycleCallback(ViceBoxMediaRecorder* owner) : owner_(owner) {}

        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
            if (!ppv) return E_POINTER;
            if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMFAsyncCallback)) {
                *ppv = static_cast<IMFAsyncCallback*>(this);
                return S_OK;
            }
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
        ULONG STDMETHODCALLTYPE Release() override { return 1; }

        HRESULT STDMETHODCALLTYPE GetParameters(DWORD* pdwFlags, DWORD* pdwQueue) override {
            if (pdwFlags) *pdwFlags = 0;
            if (pdwQueue) *pdwQueue = MFASYNC_CALLBACK_QUEUE_MULTITHREADED;
            return S_OK;
        }

        HRESULT STDMETHODCALLTYPE Invoke(IMFAsyncResult* pResult) override {
            if (!pResult || !owner_) return S_OK;
            IUnknown* unk = nullptr;
            if (SUCCEEDED(pResult->GetObject(&unk)) && unk) {
                IMFSample* sample = nullptr;
                if (SUCCEEDED(unk->QueryInterface(IID_PPV_ARGS(&sample))) && sample) {
                    // QueryInterface revived refcount 0 -> 1 so the pooled IMFSample stays alive for reuse!
                    owner_->OnTrackedSampleRecycled(sample);
                }
                unk->Release();
            }
            return S_OK;
        }

    private:
        ViceBoxMediaRecorder* owner_ = nullptr;
    };

    void OnTrackedSampleRecycled(IMFSample* sample) {
        for (int i = 0; i < kPoolSize; ++i) {
            if (poolSamples_[i] == sample) {
                ReleaseSlotMaskBit(i);
                return;
            }
        }
        // Unknown sample — release our extra ref safely
        if (sample) sample->Release();
    }

    int TryAcquireFreeSlot() {
        uint32_t mask = freeSlotMask_.load(std::memory_order_acquire);
        while (mask != 0u) {
            unsigned long idx = 0;
            if (!_BitScanForward(&idx, mask)) break;
            uint32_t bit = (1u << idx);
            if (freeSlotMask_.compare_exchange_weak(mask, mask & ~bit,
                                                    std::memory_order_acq_rel,
                                                    std::memory_order_acquire)) {
                return static_cast<int>(idx);
            }
        }
        return -1;
    }

    void ReleaseSlotMaskBit(int idx) {
        if (idx < 0 || idx >= kPoolSize) return;
        uint32_t prev = freeSlotMask_.fetch_or(1u << idx, std::memory_order_release);
        if (((prev | (1u << idx)) & kAllSlotsMask) == kAllSlotsMask) {
            recycleCv_.notify_all();
        }
    }

    void EnqueueVideoWork(const VideoWorkItem& item) {
        {
            std::lock_guard<std::mutex> lk(frameQMu_);
            videoQueue_.push_back(item);
        }
        frameCv_.notify_one();
    }

    static int64_t GetQpcFreq() {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return (f.QuadPart > 0) ? f.QuadPart : 10000000LL;
    }

    static int64_t NowQpcVal() {
        LARGE_INTEGER li{};
        QueryPerformanceCounter(&li);
        return li.QuadPart;
    }

    LONGLONG QpcDeltaToHns(int64_t deltaTicks) const {
        if (deltaTicks <= 0) return 0;
        return MFllMulDiv(deltaTicks, 10000000LL, qpcFreq_, 0);
    }

    static std::string WideToUtf8(const std::wstring& w) {
        if (w.empty()) return "";
        int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (len <= 1) return {};
        std::string out(static_cast<size_t>(len), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, out.data(), len, nullptr, nullptr);
        out.pop_back();
        return out;
    }

    static std::wstring Utf8ToWide(const std::string& s) {
        if (s.empty()) return L"";
        int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
        if (len <= 1) return {};
        std::wstring out(static_cast<size_t>(len), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), len);
        out.pop_back();
        return out;
    }

    static std::string ToLower(std::string s) {
        for (char& c : s) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        return s;
    }

    void SetError(const std::string& err) {
        std::lock_guard<std::mutex> lk(statusMu_);
        status_.lastError = err;
    }

    // Verify a real hardware H.264 NV12 MFT exists on our exact DXGI GPU adapter (prevents silent broken SW fallback)
    static bool HasHardwareH264EncoderOnAdapter(ID3D11Device* device) {
        if (!device) return false;
        IDXGIDevice* dxgiDev = nullptr;
        if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgiDev))) || !dxgiDev) return false;
        IDXGIAdapter* adapter = nullptr;
        HRESULT hr = dxgiDev->GetAdapter(&adapter);
        dxgiDev->Release();
        if (FAILED(hr) || !adapter) return false;
        DXGI_ADAPTER_DESC desc{};
        hr = adapter->GetDesc(&desc);
        adapter->Release();
        if (FAILED(hr)) return false;

        IMFAttributes* enumAttrs = nullptr;
        if (FAILED(MFCreateAttributes(&enumAttrs, 1)) || !enumAttrs) return false;
        enumAttrs->SetBlob(MFT_ENUM_ADAPTER_LUID,
                           reinterpret_cast<const UINT8*>(&desc.AdapterLuid),
                           sizeof(desc.AdapterLuid));

        MFT_REGISTER_TYPE_INFO inType  = { MFMediaType_Video, MFVideoFormat_NV12 };
        MFT_REGISTER_TYPE_INFO outType = { MFMediaType_Video, MFVideoFormat_H264 };
        UINT32 flags = MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER;

        IMFActivate** activates = nullptr;
        UINT32 count = 0;
        bool found = false;
        if (SUCCEEDED(MFTEnum2(MFT_CATEGORY_VIDEO_ENCODER, flags, &inType, &outType,
                               enumAttrs, &activates, &count)) && count > 0) {
            found = true;
        }
        if (activates) {
            for (UINT32 i = 0; i < count; ++i) {
                if (activates[i]) activates[i]->Release();
            }
            CoTaskMemFree(activates);
        }
        enumAttrs->Release();
        return found;
    }

    bool InitGpuNv12Pipeline(ID3D11Device* device) {
        ReleaseGpuNv12Pipeline();
        if (!device) return false;

        if (FAILED(MFCreateDXGIDeviceManager(&dxgiResetToken_, &dxgiManager_)) || !dxgiManager_) {
            ReleaseGpuNv12Pipeline();
            return false;
        }
        if (FAILED(dxgiManager_->ResetDevice(device, dxgiResetToken_))) {
            ReleaseGpuNv12Pipeline();
            return false;
        }

        if (FAILED(device->QueryInterface(IID_PPV_ARGS(&videoDevice_))) || !videoDevice_) {
            ReleaseGpuNv12Pipeline();
            return false;
        }

        ID3D11DeviceContext* ctx = nullptr;
        device->GetImmediateContext(&ctx);
        if (!ctx) {
            ReleaseGpuNv12Pipeline();
            return false;
        }
        HRESULT hr = ctx->QueryInterface(IID_PPV_ARGS(&videoCtx_));
        ctx->Release();
        if (FAILED(hr) || !videoCtx_) {
            ReleaseGpuNv12Pipeline();
            return false;
        }

        if (!EnsureVideoProcessorForInputSize(recW_, recH_)) {
            ReleaseGpuNv12Pipeline();
            return false;
        }

        // Verify NV12 output is supported by this GPU's VideoProcessor
        UINT fmtSupport = 0;
        if (FAILED(videoProcEnum_->CheckVideoProcessorFormat(DXGI_FORMAT_NV12, &fmtSupport)) ||
            (fmtSupport & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT) == 0) {
            ReleaseGpuNv12Pipeline();
            return false;
        }

        // Pre-allocate kPoolSize (8) reusable NV12 GPU textures + OutputViews + Tracked IMFSamples
        D3D11_TEXTURE2D_DESC td{};
        td.Width = static_cast<UINT>(recW_);
        td.Height = static_cast<UINT>(recH_);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_NV12;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET;

        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovd{};
        ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        ovd.Texture2D.MipSlice = 0;

        for (int i = 0; i < kPoolSize; ++i) {
            if (FAILED(device->CreateTexture2D(&td, nullptr, &nv12PoolTex_[i])) || !nv12PoolTex_[i]) {
                ReleaseGpuNv12Pipeline();
                return false;
            }
            if (FAILED(videoDevice_->CreateVideoProcessorOutputView(nv12PoolTex_[i], videoProcEnum_, &ovd, &nv12OutViews_[i])) ||
                !nv12OutViews_[i]) {
                ReleaseGpuNv12Pipeline();
                return false;
            }
            IMFTrackedSample* tracked = nullptr;
            if (FAILED(MFCreateTrackedSample(&tracked)) || !tracked) {
                ReleaseGpuNv12Pipeline();
                return false;
            }
            IMFSample* sample = nullptr;
            hr = tracked->QueryInterface(IID_PPV_ARGS(&sample));
            tracked->Release();
            if (FAILED(hr) || !sample) {
                ReleaseGpuNv12Pipeline();
                return false;
            }
            IMFMediaBuffer* buf = nullptr;
            if (FAILED(MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), nv12PoolTex_[i], 0, FALSE, &buf)) || !buf) {
                sample->Release();
                ReleaseGpuNv12Pipeline();
                return false;
            }
            // Crucial: MFCreateDXGISurfaceBuffer initializes current length to 0!
            DWORD contigLen = 0;
            IMF2DBuffer* buf2d = nullptr;
            if (SUCCEEDED(buf->QueryInterface(IID_PPV_ARGS(&buf2d))) && buf2d) {
                buf2d->GetContiguousLength(&contigLen);
                buf2d->Release();
            }
            if (contigLen == 0) {
                buf->GetMaxLength(&contigLen);
            }
            if (contigLen == 0) {
                contigLen = static_cast<DWORD>(recW_ * recH_ * 3 / 2);
            }
            buf->SetCurrentLength(contigLen);
            sample->AddBuffer(buf);
            buf->Release();
            poolSamples_[i] = sample;
        }
        return true;
    }

    bool EnsureVideoProcessorForInputSize(int srcW, int srcH) {
        if (videoProcEnum_ && videoProc_ && vpSrcW_ == srcW && vpSrcH_ == srcH) return true;

        if (cachedInputView_) { cachedInputView_->Release(); cachedInputView_ = nullptr; }
        if (cachedInputTex_)  { cachedInputTex_->Release();  cachedInputTex_  = nullptr; }
        if (videoProc_)       { videoProc_->Release();       videoProc_       = nullptr; }
        if (videoProcEnum_)   { videoProcEnum_->Release();   videoProcEnum_   = nullptr; }

        if (!videoDevice_ || !videoCtx_) return false;

        D3D11_VIDEO_PROCESSOR_CONTENT_DESC cd{};
        cd.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        cd.InputFrameRate.Numerator = static_cast<UINT>(recFps_);
        cd.InputFrameRate.Denominator = 1;
        cd.InputWidth = static_cast<UINT>(srcW);
        cd.InputHeight = static_cast<UINT>(srcH);
        cd.OutputFrameRate.Numerator = static_cast<UINT>(recFps_);
        cd.OutputFrameRate.Denominator = 1;
        cd.OutputWidth = static_cast<UINT>(recW_);
        cd.OutputHeight = static_cast<UINT>(recH_);
        cd.Usage = D3D11_VIDEO_USAGE_OPTIMAL_SPEED;

        if (FAILED(videoDevice_->CreateVideoProcessorEnumerator(&cd, &videoProcEnum_)) || !videoProcEnum_) {
            return false;
        }
        if (FAILED(videoDevice_->CreateVideoProcessor(videoProcEnum_, 0, &videoProc_)) || !videoProc_) {
            videoProcEnum_->Release();
            videoProcEnum_ = nullptr;
            return false;
        }

        // Configure crisp BT.709 RGB->NV12 color conversion + exact scaling with zero unwanted auto filters
        RECT srcRc{ 0, 0, srcW, srcH };
        RECT dstRc{ 0, 0, recW_, recH_ };
        videoCtx_->VideoProcessorSetStreamFrameFormat(videoProc_, 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
        videoCtx_->VideoProcessorSetStreamAutoProcessingMode(videoProc_, 0, FALSE);
        videoCtx_->VideoProcessorSetStreamSourceRect(videoProc_, 0, TRUE, &srcRc);
        videoCtx_->VideoProcessorSetStreamDestRect(videoProc_, 0, TRUE, &dstRc);
        videoCtx_->VideoProcessorSetOutputTargetRect(videoProc_, TRUE, &dstRc);

        D3D11_VIDEO_PROCESSOR_COLOR_SPACE inCs{};
        inCs.Usage = 0;         // Playback
        inCs.RGB_Range = 0;     // Full range 0..255 sRGB
        inCs.YCbCr_Matrix = 0;
        inCs.Nominal_Range = 2; // D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255
        videoCtx_->VideoProcessorSetStreamColorSpace(videoProc_, 0, &inCs);

        D3D11_VIDEO_PROCESSOR_COLOR_SPACE outCs{};
        outCs.Usage = 0;
        outCs.RGB_Range = 0;
        outCs.YCbCr_Matrix = 1; // BT.709 HD
        outCs.Nominal_Range = 1; // Studio 16..235 (matches MFNominalRange_16_235)
        videoCtx_->VideoProcessorSetOutputColorSpace(videoProc_, &outCs);

        vpSrcW_ = srcW;
        vpSrcH_ = srcH;

        // If NV12 output textures are already allocated (mid-recording resize), rebind OutputViews to new enumerator
        if (nv12PoolTex_[0]) {
            D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovd{};
            ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
            ovd.Texture2D.MipSlice = 0;
            for (int i = 0; i < kPoolSize; ++i) {
                if (nv12OutViews_[i]) { nv12OutViews_[i]->Release(); nv12OutViews_[i] = nullptr; }
                if (nv12PoolTex_[i]) {
                    if (FAILED(videoDevice_->CreateVideoProcessorOutputView(nv12PoolTex_[i], videoProcEnum_, &ovd, &nv12OutViews_[i])) ||
                        !nv12OutViews_[i]) {
                        return false;
                    }
                }
            }
        }
        return true;
    }

    bool ConvertOnGpuToNv12Slot(ID3D11DeviceContext* ctx, ID3D11Texture2D* srcTex, int slotIdx) {
        if (!videoDevice_ || !videoCtx_ || !nv12OutViews_[slotIdx]) return false;

        D3D11_TEXTURE2D_DESC sd{};
        srcTex->GetDesc(&sd);
        if (sd.Width < 32 || sd.Height < 32) return false;

        if (d3dMultithread_) d3dMultithread_->Enter();

        bool ok = false;
        if (EnsureVideoProcessorForInputSize(static_cast<int>(sd.Width), static_cast<int>(sd.Height))) {
            if (cachedInputTex_ != srcTex || !cachedInputView_) {
                if (cachedInputView_) { cachedInputView_->Release(); cachedInputView_ = nullptr; }
                if (cachedInputTex_)  { cachedInputTex_->Release();  cachedInputTex_  = nullptr; }

                D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivd{};
                ivd.FourCC = 0;
                ivd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
                ivd.Texture2D.MipSlice = 0;
                ivd.Texture2D.ArraySlice = 0;
                if (SUCCEEDED(videoDevice_->CreateVideoProcessorInputView(srcTex, videoProcEnum_, &ivd, &cachedInputView_)) &&
                    cachedInputView_) {
                    cachedInputTex_ = srcTex;
                    cachedInputTex_->AddRef();
                }
            }

            if (cachedInputView_) {
                D3D11_VIDEO_PROCESSOR_STREAM stream{};
                stream.Enable = TRUE;
                stream.pInputSurface = cachedInputView_;
                if (SUCCEEDED(videoCtx_->VideoProcessorBlt(videoProc_, nv12OutViews_[slotIdx], 0, 1, &stream))) {
                    // Non-blocking flush so the hardware H.264 MFT immediately sees the blit in GPU order
                    ctx->Flush();
                    ok = true;
                }
            }
        }

        if (d3dMultithread_) d3dMultithread_->Leave();
        return ok;
    }

    bool InitCpuStagingAndPool(ID3D11Device* device, bool nv12Format) {
        ReleaseCpuStagingAndPool();
        if (!device) return false;

        D3D11_TEXTURE2D_DESC sd{};
        sd.Width = static_cast<UINT>(recW_);
        sd.Height = static_cast<UINT>(recH_);
        sd.MipLevels = 1;
        sd.ArraySize = 1;
        sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

        for (int i = 0; i < kStagingCount; ++i) {
            if (FAILED(device->CreateTexture2D(&sd, nullptr, &stagingRing_[i])) || !stagingRing_[i]) {
                ReleaseCpuStagingAndPool();
                return false;
            }
        }

        const DWORD bufBytes = nv12Format
            ? static_cast<DWORD>(recW_ * recH_ * 3 / 2)
            : static_cast<DWORD>(recW_ * recH_ * 4);

        for (int i = 0; i < kPoolSize; ++i) {
            IMFTrackedSample* tracked = nullptr;
            if (FAILED(MFCreateTrackedSample(&tracked)) || !tracked) {
                ReleaseCpuStagingAndPool();
                return false;
            }
            IMFSample* sample = nullptr;
            HRESULT hr = tracked->QueryInterface(IID_PPV_ARGS(&sample));
            tracked->Release();
            if (FAILED(hr) || !sample) {
                ReleaseCpuStagingAndPool();
                return false;
            }
            IMFMediaBuffer* buf = nullptr;
            if (FAILED(MFCreateMemoryBuffer(bufBytes, &buf)) || !buf) {
                sample->Release();
                ReleaseCpuStagingAndPool();
                return false;
            }
            buf->SetCurrentLength(bufBytes);
            sample->AddBuffer(buf);
            buf->Release();
            poolSamples_[i] = sample;
        }
        return true;
    }

    static inline uint8_t ClampU8(int v, int lo, int hi) {
        return static_cast<uint8_t>(v < lo ? lo : (v > hi ? hi : v));
    }

    // Fast integer BT.709 BGRA -> NV12 conversion (MSVC /O2 auto-vectorizes cleanly, zero allocs!)
    static void ConvertBgraToNv12(const uint8_t* src, int srcPitch, uint8_t* dstNv12, int w, int h) {
        uint8_t* dstY  = dstNv12;
        uint8_t* dstUV = dstNv12 + static_cast<size_t>(w) * static_cast<size_t>(h);

        for (int y = 0; y < h; y += 2) {
            const uint8_t* r0 = src + static_cast<size_t>(y) * static_cast<size_t>(srcPitch);
            const uint8_t* r1 = src + static_cast<size_t>(y + 1) * static_cast<size_t>(srcPitch);
            uint8_t* y0 = dstY + static_cast<size_t>(y) * static_cast<size_t>(w);
            uint8_t* y1 = dstY + static_cast<size_t>(y + 1) * static_cast<size_t>(w);
            uint8_t* uv = dstUV + static_cast<size_t>(y / 2) * static_cast<size_t>(w);

            for (int x = 0; x < w; x += 2) {
                const uint8_t* p00 = r0 + x * 4;
                const uint8_t* p01 = p00 + 4;
                const uint8_t* p10 = r1 + x * 4;
                const uint8_t* p11 = p10 + 4;

                const int b00 = p00[0], g00 = p00[1], cr00 = p00[2];
                const int b01 = p01[0], g01 = p01[1], cr01 = p01[2];
                const int b10 = p10[0], g10 = p10[1], cr10 = p10[2];
                const int b11 = p11[0], g11 = p11[1], cr11 = p11[2];

                y0[x]     = ClampU8(((47 * cr00 + 157 * g00 + 16 * b00 + 128) >> 8) + 16, 16, 235);
                y0[x + 1] = ClampU8(((47 * cr01 + 157 * g01 + 16 * b01 + 128) >> 8) + 16, 16, 235);
                y1[x]     = ClampU8(((47 * cr10 + 157 * g10 + 16 * b10 + 128) >> 8) + 16, 16, 235);
                y1[x + 1] = ClampU8(((47 * cr11 + 157 * g11 + 16 * b11 + 128) >> 8) + 16, 16, 235);

                const int rAvg = (cr00 + cr01 + cr10 + cr11 + 2) >> 2;
                const int gAvg = (g00  + g01  + g10  + g11  + 2) >> 2;
                const int bAvg = (b00  + b01  + b10  + b11  + 2) >> 2;

                uv[x]     = ClampU8(((-26 * rAvg - 87 * gAvg + 112 * bAvg + 128) >> 8) + 128, 16, 240);
                uv[x + 1] = ClampU8(((112 * rAvg - 102 * gAvg - 10 * bAvg + 128) >> 8) + 128, 16, 240);
            }
        }
    }

    // Zero-stall 3-slot asynchronous staging ring using D3D11_MAP_FLAG_DO_NOT_WAIT
    bool ReadbackAsyncToCpuSlot(ID3D11DeviceContext* ctx, ID3D11Texture2D* srcTex, int slotIdx) {
        if (!stagingRing_[0] || !poolSamples_[slotIdx]) return false;

        D3D11_TEXTURE2D_DESC sd{};
        srcTex->GetDesc(&sd);
        const UINT copyW = std::min(sd.Width, static_cast<UINT>(recW_));
        const UINT copyH = std::min(sd.Height, static_cast<UINT>(recH_));
        if (copyW < 64 || copyH < 64) return false;

        // Enqueue GPU copy into current ring slot (non-blocking)
        const int writeSlot = stagingWriteIdx_;
        D3D11_BOX box{ 0, 0, 0, copyW, copyH, 1 };
        ctx->CopySubresourceRegion(stagingRing_[writeSlot], 0, 0, 0, 0, srcTex, 0, &box);
        stagingWriteIdx_ = (stagingWriteIdx_ + 1) % kStagingCount;

        if (stagingPrimedCount_ < kStagingCount - 1) {
            ++stagingPrimedCount_;
            return false; // Wait 2 frames so the oldest staging texture is already finished on the GPU
        }

        // Map the oldest staging texture (copied 2 frames ago) WITHOUT stalling the GPU pipeline!
        const int readSlot = stagingWriteIdx_;
        D3D11_MAPPED_SUBRESOURCE map{};
        HRESULT hr = ctx->Map(stagingRing_[readSlot], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map);
        if (FAILED(hr)) {
            return false; // GPU still busy with that slot — never stall render thread!
        }

        IMFMediaBuffer* buf = nullptr;
        bool ok = false;
        if (SUCCEEDED(poolSamples_[slotIdx]->GetBufferByIndex(0, &buf)) && buf) {
            BYTE* dst = nullptr;
            DWORD maxLen = 0;
            if (SUCCEEDED(buf->Lock(&dst, &maxLen, nullptr)) && dst) {
                if (useCpuNv12_) {
                    const DWORD need = static_cast<DWORD>(recW_ * recH_ * 3 / 2);
                    if (maxLen >= need) {
                        ConvertBgraToNv12(static_cast<const uint8_t*>(map.pData),
                                          static_cast<int>(map.RowPitch),
                                          dst, recW_, recH_);
                        ok = true;
                    }
                } else {
                    const size_t rowBytes = static_cast<size_t>(recW_) * 4;
                    if (maxLen >= rowBytes * static_cast<size_t>(recH_)) {
                        const uint8_t* srcPtr = static_cast<const uint8_t*>(map.pData);
                        for (int y = 0; y < recH_; ++y) {
                            std::memcpy(dst + static_cast<size_t>(y) * rowBytes,
                                        srcPtr + static_cast<size_t>(y) * map.RowPitch,
                                        rowBytes);
                        }
                        ok = true;
                    }
                }
                buf->Unlock();
            }
            buf->Release();
        }
        ctx->Unmap(stagingRing_[readSlot], 0);
        return ok;
    }

    bool CreateAndStartSinkWriter(bool useDxgiManager, bool nv12Input, const RealGta6OverlayConfig& cfg, bool enableHardware = true) {
        ReleaseSinkWriterOnly();

        IMFAttributes* attrs = nullptr;
        MFCreateAttributes(&attrs, 4);
        if (attrs) {
            attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, enableHardware ? TRUE : FALSE);
            // Safe with DISABLE_THROTTLING=TRUE because our 8-slot tracked pool + GetStatistics()
            // bounds MF's internal queue to <= 6 frames, while preventing ThrottleStream A/V deadlocks!
            attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
            attrs->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
            if (useDxgiManager && dxgiManager_) {
                attrs->SetUnknown(MF_SINK_WRITER_D3D_MANAGER, dxgiManager_);
            }
        }

        HRESULT hr = MFCreateSinkWriterFromURL(outPathW_.c_str(), nullptr, attrs, &sinkWriter_);
        if (attrs) attrs->Release();
        if (FAILED(hr) || !sinkWriter_) { RecordInitError("Create MP4 sink", hr); return false; }

        // 1. Video Output Stream: H.264 High/Main @ BT.709 Progressive
        IMFMediaType* vidOut = nullptr;
        hr = MFCreateMediaType(&vidOut);
        if (FAILED(hr) || !vidOut) { RecordInitError("Create output type", hr); return false; }
        vidOut->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        vidOut->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        vidOut->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
        vidOut->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(recBitrateBps_));
        vidOut->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        vidOut->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        vidOut->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
        vidOut->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
        vidOut->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        MFSetAttributeSize(vidOut, MF_MT_FRAME_SIZE, static_cast<UINT32>(recW_), static_cast<UINT32>(recH_));
        MFSetAttributeRatio(vidOut, MF_MT_FRAME_RATE, static_cast<UINT32>(recFps_), 1);
        MFSetAttributeRatio(vidOut, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        hr = sinkWriter_->AddStream(vidOut, &videoStreamIdx_);
        vidOut->Release();
        if (FAILED(hr)) { RecordInitError("Add H.264 stream", hr); return false; }

        // 2. Video Input Stream: NV12 (native to NVENC/AMF/QSV & zero CColorConvertDMO!) or RGB32 fallback
        IMFMediaType* vidIn = nullptr;
        hr = MFCreateMediaType(&vidIn);
        if (FAILED(hr) || !vidIn) { RecordInitError("Create input type", hr); return false; }
        vidIn->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        vidIn->SetGUID(MF_MT_SUBTYPE, nv12Input ? MFVideoFormat_NV12 : MFVideoFormat_RGB32);
        vidIn->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        if (nv12Input) {
            vidIn->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
            vidIn->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
            if (!useDxgiManager) {
                // Linear CPU NV12 buffer stride (omit for DXGI GPU surfaces which use hardware pitch!)
                vidIn->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(recW_));
            }
        } else {
            vidIn->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(recW_ * 4));
        }
        MFSetAttributeSize(vidIn, MF_MT_FRAME_SIZE, static_cast<UINT32>(recW_), static_cast<UINT32>(recH_));
        MFSetAttributeRatio(vidIn, MF_MT_FRAME_RATE, static_cast<UINT32>(recFps_), 1);
        MFSetAttributeRatio(vidIn, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        hr = sinkWriter_->SetInputMediaType(videoStreamIdx_, vidIn, nullptr);
        vidIn->Release();
        if (FAILED(hr)) { RecordInitError("Set video input", hr); return false; }

        // 3. Tune Hardware/Software H.264 encoder for flat, high-speed constant-rate real-time encoding
        ICodecAPI* codec = nullptr;
        if (SUCCEEDED(sinkWriter_->GetServiceForStream(videoStreamIdx_, GUID_NULL,
                                                       __uuidof(ICodecAPI), reinterpret_cast<void**>(&codec))) && codec) {
            VARIANT v{};
            v.vt = VT_UI4;
            v.ulVal = eAVEncCommonRateControlMode_UnconstrainedVBR;
            codec->SetValue(&CODECAPI_AVEncCommonRateControlMode, &v);

            v.vt = VT_UI4;
            v.ulVal = static_cast<ULONG>(recBitrateBps_);
            codec->SetValue(&CODECAPI_AVEncCommonMeanBitRate, &v);

            // 2-second keyframe interval -> crisp seeking + steady bitrate budget
            v.vt = VT_UI4;
            v.ulVal = static_cast<ULONG>(recFps_ * 2);
            codec->SetValue(&CODECAPI_AVEncMPVGOPSize, &v);

            // 0 B-frames -> zero reorder buffer growth, lowest GPU encoder pressure
            v.vt = VT_UI4;
            v.ulVal = 0;
            codec->SetValue(&CODECAPI_AVEncMPVDefaultBPictureCount, &v);

            // Disable strict low-latency mode (per Microsoft / wcap guidance for higher throughput)
            v.vt = VT_BOOL;
            v.boolVal = VARIANT_FALSE;
            codec->SetValue(&CODECAPI_AVLowLatencyMode, &v);

            codec->Release();
        }

        // 4. Audio Stream: 48 kHz Stereo AAC (192 kbps) fed by 48 kHz Stereo 16-bit PCM mixer
        hasAudioStream_ = false;
        if (cfg.recGameAudio || cfg.recMicAudio) {
            IMFMediaType* audOut = nullptr;
            MFCreateMediaType(&audOut);
            audOut->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            audOut->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
            audOut->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            audOut->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
            audOut->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
            audOut->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000);
            if (SUCCEEDED(sinkWriter_->AddStream(audOut, &audioStreamIdx_))) {
                IMFMediaType* audIn = nullptr;
                MFCreateMediaType(&audIn);
                audIn->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                audIn->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
                audIn->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
                audIn->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
                audIn->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
                audIn->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
                audIn->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 48000 * 4);
                if (SUCCEEDED(sinkWriter_->SetInputMediaType(audioStreamIdx_, audIn, nullptr))) {
                    hasAudioStream_ = true;
                }
                audIn->Release();
            }
            audOut->Release();
        }

        hr = sinkWriter_->BeginWriting();
        if (FAILED(hr)) RecordInitError("Begin MP4 encoding", hr);
        return SUCCEEDED(hr);
    }

    void RecordInitError(const char* stage, HRESULT hr) {
        char code[24]{};
        std::snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(hr));
        lastInitDetail_ = std::string(stage) + " (" + code + ")";
        lastInitHr_ = hr;
    }

    void ReleaseSinkWriterOnly() {
        if (sinkWriter_) {
            sinkWriter_->Release();
            sinkWriter_ = nullptr;
        }
    }

    void ReleasePoolSamples() {
        const uint32_t returnedMask = freeSlotMask_.load(std::memory_order_acquire);
        for (int i = 0; i < kPoolSize; ++i) {
            if (poolSamples_[i]) {
                if ((returnedMask & (1u << i)) != 0u) {
                    IMFTrackedSample* tracked = nullptr;
                    if (SUCCEEDED(poolSamples_[i]->QueryInterface(IID_PPV_ARGS(&tracked))) && tracked) {
                        tracked->SetAllocator(nullptr, nullptr);
                        tracked->Release();
                    }
                    poolSamples_[i]->Release();
                }
                poolSamples_[i] = nullptr;
            }
        }
    }

    void ReleaseGpuNv12Pipeline() {
        ReleasePoolSamples();
        for (int i = 0; i < kPoolSize; ++i) {
            if (nv12OutViews_[i]) { nv12OutViews_[i]->Release(); nv12OutViews_[i] = nullptr; }
            if (nv12PoolTex_[i])  { nv12PoolTex_[i]->Release();  nv12PoolTex_[i]  = nullptr; }
        }
        if (cachedInputView_) { cachedInputView_->Release(); cachedInputView_ = nullptr; }
        if (cachedInputTex_)  { cachedInputTex_->Release();  cachedInputTex_  = nullptr; }
        if (videoProc_)       { videoProc_->Release();       videoProc_       = nullptr; }
        if (videoProcEnum_)   { videoProcEnum_->Release();   videoProcEnum_   = nullptr; }
        if (videoCtx_)        { videoCtx_->Release();        videoCtx_        = nullptr; }
        if (videoDevice_)     { videoDevice_->Release();     videoDevice_     = nullptr; }
        if (dxgiManager_)     { dxgiManager_->Release();     dxgiManager_     = nullptr; }
        vpSrcW_ = 0;
        vpSrcH_ = 0;
    }

    void ReleaseCpuStagingAndPool() {
        ReleasePoolSamples();
        for (int i = 0; i < kStagingCount; ++i) {
            if (stagingRing_[i]) { stagingRing_[i]->Release(); stagingRing_[i] = nullptr; }
        }
    }

    void ReleaseAllRecordingResources() {
        ReleaseSinkWriterOnly();
        ReleaseGpuNv12Pipeline();
        ReleaseCpuStagingAndPool();
        if (d3dMultithread_) { d3dMultithread_->Release(); d3dMultithread_ = nullptr; }
        if (device_)         { device_->Release();         device_         = nullptr; }
        {
            std::lock_guard<std::mutex> lk(frameQMu_);
            videoQueue_.clear();
        }
    }

    void VideoWriterLoop() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);

        int64_t  lastBackpressureQpc = NowQpcVal();
        int64_t  lastUiStatsQpc = lastBackpressureQpc;
        uint64_t lastWindowEncoded = 0;
        double   rollingFps = static_cast<double>(recFps_);

        auto PollStatsIfDue = [&]() {
            const int64_t nowQpc = NowQpcVal();
            const double bpDtSec = static_cast<double>(nowQpc - lastBackpressureQpc) / static_cast<double>(qpcFreq_);
            if (bpDtSec < 0.15) return;
            lastBackpressureQpc = nowQpc;

            MF_SINK_WRITER_STATISTICS vStats{};
            vStats.cb = sizeof(vStats);
            MF_SINK_WRITER_STATISTICS aStats{};
            aStats.cb = sizeof(aStats);
            bool gotV = false, gotA = false;
            const double uiDtSec = static_cast<double>(nowQpc - lastUiStatsQpc) / static_cast<double>(qpcFreq_);
            const bool updateUi = (uiDtSec >= 0.50);
            {
                std::lock_guard<std::mutex> lk(writerMu_);
                if (sinkWriter_) {
                    gotV = SUCCEEDED(sinkWriter_->GetStatistics(videoStreamIdx_, &vStats));
                    if (updateUi && hasAudioStream_) {
                        gotA = SUCCEEDED(sinkWriter_->GetStatistics(audioStreamIdx_, &aStats));
                    }
                }
            }

            if (gotV) {
                const uint64_t inFlight = (vStats.qwNumSamplesReceived > vStats.qwNumSamplesEncoded)
                    ? (vStats.qwNumSamplesReceived - vStats.qwNumSamplesEncoded) : 0ULL;
                mfInFlightSamples_.store(static_cast<uint32_t>(std::min<uint64_t>(inFlight, 64ULL)),
                                         std::memory_order_relaxed);
            }

            if (updateUi) {
                const uint64_t curEncoded = framesEncoded_.load(std::memory_order_relaxed);
                const uint64_t curDropped = framesDropped_.load(std::memory_order_relaxed);
                const double instFps = static_cast<double>(curEncoded - lastWindowEncoded) / uiDtSec;
                rollingFps = rollingFps * 0.35 + instFps * 0.65;
                lastWindowEncoded = curEncoded;
                lastUiStatsQpc = nowQpc;

                const int64_t sq = firstVideoQpc_.load(std::memory_order_relaxed);
                const double durSec = (sq > 0) ? (static_cast<double>(nowQpc - sq) / static_cast<double>(qpcFreq_)) : 0.0;
                uint64_t writtenBytes = (gotV ? vStats.qwByteCountProcessed : 0ULL) +
                                        (gotA ? aStats.qwByteCountProcessed : 0ULL);
                double mb = static_cast<double>(writtenBytes) / (1024.0 * 1024.0);
                if (mb < 0.05 && durSec > 0.2) {
                    mb = (static_cast<double>(recBitrateBps_) / 8.0) * durSec / (1024.0 * 1024.0);
                }

                std::lock_guard<std::mutex> lk(statusMu_);
                status_.durationSec = durSec;
                status_.framesEncoded = curEncoded;
                status_.framesDropped = curDropped;
                status_.encodedFps = rollingFps;
                status_.fileSizeMb = mb;
            }
        };

        while (true) {
            VideoWorkItem item;
            {
                std::unique_lock<std::mutex> lk(frameQMu_);
                frameCv_.wait(lk, [&]() { return stopThreads_.load(std::memory_order_acquire) || !videoQueue_.empty(); });
                if (videoQueue_.empty()) {
                    if (stopThreads_.load(std::memory_order_acquire)) break;
                    continue;
                }
                item = videoQueue_.front();
                videoQueue_.pop_front();
            }

            if (item.isTickOnly) {
                {
                    std::lock_guard<std::mutex> lk(writerMu_);
                    if (sinkWriter_) {
                        sinkWriter_->SendStreamTick(videoStreamIdx_, item.timestampHns);
                    }
                }
                PollStatsIfDue();
                continue;
            }

            if (item.slotIdx < 0 || item.slotIdx >= kPoolSize || !poolSamples_[item.slotIdx]) {
                continue;
            }

            // If stopping, skip remaining unsubmitted frames without leaking their slot bits
            if (stopThreads_.load(std::memory_order_acquire)) {
                ReleaseSlotMaskBit(item.slotIdx);
                continue;
            }

            IMFSample* sample = poolSamples_[item.slotIdx];
            sample->SetSampleTime(item.timestampHns);
            sample->SetSampleDuration(item.durationHns);
            if (item.isDiscontinuity) {
                sample->SetUINT32(MFSampleExtension_Discontinuity, TRUE);
            } else {
                sample->DeleteItem(MFSampleExtension_Discontinuity);
            }

            // Arm IMFTrackedSample recycling callback BEFORE handing sample ownership to IMFSinkWriter
            IMFTrackedSample* tracked = nullptr;
            bool armed = false;
            if (SUCCEEDED(sample->QueryInterface(IID_PPV_ARGS(&tracked))) && tracked) {
                if (SUCCEEDED(tracked->SetAllocator(&sampleRecycleCb_, nullptr))) {
                    armed = true;
                }
                tracked->Release();
            }

            HRESULT hr = E_FAIL;
            {
                std::lock_guard<std::mutex> lk(writerMu_);
                if (sinkWriter_) {
                    hr = sinkWriter_->WriteSample(videoStreamIdx_, sample);
                }
            }

            if (armed) {
                // Drop our local ownership ref: if WriteSample retained a ref, MF invokes
                // SampleRecycleCallback::Invoke() when the HW encoder finishes; if WriteSample failed,
                // Release() synchronously invokes SampleRecycleCallback::Invoke(), reviving refcount to 1!
                sample->Release();
            } else {
                ReleaseSlotMaskBit(item.slotIdx);
            }

            if (SUCCEEDED(hr)) {
                framesEncoded_.fetch_add(1, std::memory_order_relaxed);
            } else {
                framesDropped_.fetch_add(1, std::memory_order_relaxed);
                if (hr == HRESULT_FROM_WIN32(ERROR_DISK_FULL) || hr == HRESULT_FROM_WIN32(ERROR_HANDLE_DISK_FULL)) {
                    SetError("Disk full while recording. Stop recording and free space or choose another drive; the MP4 may be incomplete.");
                    stopThreads_.store(true, std::memory_order_release);
                    frameCv_.notify_all();
                }
            }

            PollStatsIfDue();
        }

        CoUninitialize();
    }

    struct WasapiCaptureHandle {
        IMMDevice*           dev    = nullptr;
        IAudioClient*        client = nullptr;
        IAudioCaptureClient* cap    = nullptr;
        std::vector<int16_t> fifo;

        void Release() {
            if (client) client->Stop();
            if (cap)    { cap->Release(); cap = nullptr; }
            if (client) { client->Release(); client = nullptr; }
            if (dev)    { dev->Release(); dev = nullptr; }
            fifo.clear();
        }

        bool Init48kStereo16(IMMDevice* device, bool loopback) {
            if (!device) return false;
            dev = device;
            dev->AddRef();
            if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                     reinterpret_cast<void**>(&client))) || !client) {
                Release();
                return false;
            }
            WAVEFORMATEX wf{};
            wf.wFormatTag      = WAVE_FORMAT_PCM;
            wf.nChannels       = 2;
            wf.nSamplesPerSec  = 48000;
            wf.wBitsPerSample  = 16;
            wf.nBlockAlign     = 4;
            wf.nAvgBytesPerSec = 48000 * 4;

            // AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
            DWORD flags = 0x80000000u | 0x08000000u;
            if (loopback) flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;

            if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 400000, 0, &wf, nullptr))) {
                Release();
                return false;
            }
            if (FAILED(client->GetService(__uuidof(IAudioCaptureClient),
                                          reinterpret_cast<void**>(&cap))) || !cap) {
                Release();
                return false;
            }
            if (FAILED(client->Start())) {
                Release();
                return false;
            }
            return true;
        }

        float DrainIntoFifo(bool discardOnly = false) {
            if (!cap) return 0.0f;
            float peak = 0.0f;
            UINT32 pktLen = 0;
            while (SUCCEEDED(cap->GetNextPacketSize(&pktLen)) && pktLen > 0) {
                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                if (FAILED(cap->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
                if (!discardOnly) {
                    const size_t samples = static_cast<size_t>(frames) * 2;
                    const size_t oldSz = fifo.size();
                    fifo.resize(oldSz + samples);
                    if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
                        std::memset(fifo.data() + oldSz, 0, samples * sizeof(int16_t));
                    } else {
                        const int16_t* s16 = reinterpret_cast<const int16_t*>(data);
                        std::memcpy(fifo.data() + oldSz, s16, samples * sizeof(int16_t));
                        for (size_t i = 0; i < samples; i += 4) {
                            float v = std::fabs(static_cast<float>(s16[i])) / 32768.0f;
                            if (v > peak) peak = v;
                        }
                    }
                }
                cap->ReleaseBuffer(frames);
                if (!discardOnly && fifo.size() > 38400) {
                    fifo.erase(fifo.begin(), fifo.begin() + (fifo.size() - 19200));
                }
            }
            return peak;
        }
    };

    void AudioMixerLoop() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        timeBeginPeriod(1);

        WasapiCaptureHandle gameCap;
        WasapiCaptureHandle micCap;
        bool dualSenseActive = false;
        std::string micName = "None";

        IMMDeviceEnumerator* enumerator = nullptr;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                       __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator))) && enumerator) {
            RealGta6OverlayConfig cfg;
            {
                std::lock_guard<std::mutex> lk(cfgMu_);
                cfg = cfgSnapshot_;
            }

            if (cfg.recGameAudio) {
                IMMDevice* renderDev = nullptr;
                if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &renderDev)) && renderDev) {
                    gameCap.Init48kStereo16(renderDev, true);
                    renderDev->Release();
                }
            }

            if (cfg.recMicAudio) {
                std::string targetId = cfg.recMicDeviceId;
                std::vector<AudioMicInfo> mics = GetMicrophones();
                if (targetId.empty()) {
                    for (const auto& m : mics) {
                        if (m.isDualSense) {
                            targetId = m.id;
                            micName = m.friendlyName;
                            dualSenseActive = true;
                            break;
                        }
                    }
                } else {
                    for (const auto& m : mics) {
                        if (m.id == targetId) {
                            micName = m.friendlyName;
                            dualSenseActive = m.isDualSense;
                            break;
                        }
                    }
                }

                IMMDevice* micDev = nullptr;
                if (!targetId.empty()) {
                    std::wstring wid = Utf8ToWide(targetId);
                    enumerator->GetDevice(wid.c_str(), &micDev);
                }
                if (!micDev) {
                    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eCapture, eCommunications, &micDev)) && micDev) {
                        if (micName == "None") micName = "Default System Microphone";
                    }
                }
                if (micDev) {
                    if (!micCap.Init48kStereo16(micDev, false)) {
                        micName = "Mic Unavailable";
                        dualSenseActive = false;
                    }
                    micDev->Release();
                }
            }
            enumerator->Release();
        }

        {
            std::lock_guard<std::mutex> lk(statusMu_);
            status_.dualSenseMicUsed = dualSenseActive;
            status_.activeMicName = micName;
        }

        // Wait cleanly until video frame #0 anchors the master QPC clock (discarding pre-roll audio)
        while (!stopThreads_.load(std::memory_order_acquire) &&
               !videoStarted_.load(std::memory_order_acquire)) {
            gameCap.DrainIntoFifo(true);
            micCap.DrainIntoFifo(true);
            Sleep(4);
        }

        constexpr uint64_t kChunkFrames  = 960; // 20ms @ 48kHz stereo
        constexpr size_t   kChunkSamples = kChunkFrames * 2;
        constexpr LONGLONG kChunkDurHns  = 200000LL; // Exact 20ms in 100ns units
        std::vector<int16_t> mixed(kChunkSamples);
        uint64_t totalAudioFrames = 0;

        while (!stopThreads_.load(std::memory_order_acquire)) {
            Sleep(6);
            float gPeak = gameCap.DrainIntoFifo(false);
            float mPeak = micCap.DrainIntoFifo(false);
            gamePeak_.store(gPeak, std::memory_order_relaxed);
            micPeak_.store(mPeak, std::memory_order_relaxed);

            const int64_t startQpc = firstVideoQpc_.load(std::memory_order_relaxed);
            if (startQpc <= 0) continue;

            RealGta6OverlayConfig cfg;
            {
                std::lock_guard<std::mutex> lk(cfgMu_);
                cfg = cfgSnapshot_;
            }

            // Master QPC-locked audio pacing (exact integer math — zero floating-point drift over hours!)
            const LONGLONG elapsedHns = QpcDeltaToHns(NowQpcVal() - startQpc);
            const uint64_t targetFrames = static_cast<uint64_t>(MFllMulDiv(elapsedHns, 48000LL, 10000000LL, 0));

            bool audioDisc = false;
            // If system slept or stalled >400ms, fast-forward cleanly instead of blasting blocking catch-up bursts
            if (targetFrames > totalAudioFrames + 19200ULL) {
                totalAudioFrames = targetFrames - kChunkFrames;
                audioDisc = true;
            }

            int chunksThisTick = 0;
            while (totalAudioFrames + kChunkFrames <= targetFrames &&
                   chunksThisTick < 4 &&
                   !stopThreads_.load(std::memory_order_acquire)) {
                bool micGateOpen = (!cfg.recMicNoiseGate || mPeak > 0.014f);
                float gVol = cfg.recGameAudio ? cfg.recGameVolume : 0.0f;
                float mVol = (cfg.recMicAudio && micGateOpen) ? cfg.recMicGain : 0.0f;

                const bool hasGame = gameCap.fifo.size() >= kChunkSamples;
                const bool hasMic  = micCap.fifo.size() >= kChunkSamples;

                for (size_t i = 0; i < kChunkSamples; ++i) {
                    float s = 0.0f;
                    if (hasGame) s += (static_cast<float>(gameCap.fifo[i]) / 32768.0f) * gVol;
                    if (hasMic)  s += (static_cast<float>(micCap.fifo[i])  / 32768.0f) * mVol;
                    if (s > 0.92f) s = 0.92f + std::tanh((s - 0.92f) * 3.0f) * 0.08f;
                    else if (s < -0.92f) s = -0.92f + std::tanh((s + 0.92f) * 3.0f) * 0.08f;
                    mixed[i] = static_cast<int16_t>(std::clamp(s * 32767.0f, -32768.0f, 32767.0f));
                }

                if (hasGame) gameCap.fifo.erase(gameCap.fifo.begin(), gameCap.fifo.begin() + kChunkSamples);
                if (hasMic)  micCap.fifo.erase(micCap.fifo.begin(), micCap.fifo.begin() + kChunkSamples);

                IMFMediaBuffer* buf = nullptr;
                const DWORD byteLen = static_cast<DWORD>(kChunkSamples * sizeof(int16_t));
                if (SUCCEEDED(MFCreateMemoryBuffer(byteLen, &buf)) && buf) {
                    BYTE* dst = nullptr;
                    if (SUCCEEDED(buf->Lock(&dst, nullptr, nullptr)) && dst) {
                        std::memcpy(dst, mixed.data(), byteLen);
                        buf->Unlock();
                        buf->SetCurrentLength(byteLen);
                    }
                    IMFSample* sample = nullptr;
                    if (SUCCEEDED(MFCreateSample(&sample)) && sample) {
                        sample->AddBuffer(buf);
                        LONGLONG tsHns = MFllMulDiv(static_cast<LONGLONG>(totalAudioFrames), 10000000LL, 48000LL, 0);
                        sample->SetSampleTime(tsHns);
                        sample->SetSampleDuration(kChunkDurHns);
                        if (audioDisc) {
                            sample->SetUINT32(MFSampleExtension_Discontinuity, TRUE);
                            audioDisc = false;
                        }
                        {
                            std::lock_guard<std::mutex> lk(writerMu_);
                            if (sinkWriter_) {
                                sinkWriter_->WriteSample(audioStreamIdx_, sample);
                            }
                        }
                        sample->Release();
                    }
                    buf->Release();
                }
                totalAudioFrames += kChunkFrames;
                ++chunksThisTick;
            }
        }

        gameCap.Release();
        micCap.Release();
        timeEndPeriod(1);
        CoUninitialize();
    }

    bool mfStarted_ = false;
    std::atomic<bool> recording_{ false };
    std::atomic<bool> stopThreads_{ false };
    std::atomic<bool> videoStarted_{ false };

    int recW_ = 0, recH_ = 0, recFps_ = 60, recBitrateBps_ = 18000000;
    LONGLONG frameDurationHns_ = 166666;
    std::wstring outPathW_;
    std::string encoderLabel_;

    int64_t qpcFreq_ = 10000000LL;
    std::atomic<int64_t> firstVideoQpc_{ 0 };
    LONGLONG nextVideoDueHns_ = 0;
    LONGLONG lastQueuedVideoTsHns_ = -1;
    bool pendingVideoDiscontinuity_ = false;

    // Shared D3D11 + Path A (Zero-Copy GPU NV12) resources
    bool useGpuZeroCopy_ = false;
    bool useCpuNv12_ = false;
    ID3D11Device* device_ = nullptr;
    ID3D11Multithread* d3dMultithread_ = nullptr;
    IMFDXGIDeviceManager* dxgiManager_ = nullptr;
    UINT dxgiResetToken_ = 0;

    ID3D11VideoDevice* videoDevice_ = nullptr;
    ID3D11VideoContext* videoCtx_ = nullptr;
    ID3D11VideoProcessorEnumerator* videoProcEnum_ = nullptr;
    ID3D11VideoProcessor* videoProc_ = nullptr;
    int vpSrcW_ = 0, vpSrcH_ = 0;
    ID3D11Texture2D* cachedInputTex_ = nullptr;
    ID3D11VideoProcessorInputView* cachedInputView_ = nullptr;

    ID3D11Texture2D* nv12PoolTex_[kPoolSize]{};
    ID3D11VideoProcessorOutputView* nv12OutViews_[kPoolSize]{};

    // Path B (Async 3-slot DO_NOT_WAIT staging fallback)
    ID3D11Texture2D* stagingRing_[kStagingCount]{};
    int stagingWriteIdx_ = 0;
    int stagingPrimedCount_ = 0;

    // Shared 8-slot tracked IMFSample pool (used by both Path A & Path B!)
    IMFSample* poolSamples_[kPoolSize]{};
    SampleRecycleCallback sampleRecycleCb_;
    std::atomic<uint32_t> freeSlotMask_{ kAllSlotsMask };
    std::mutex recycleMu_;
    std::condition_variable recycleCv_;

    std::mutex writerMu_;
    HRESULT lastInitHr_ = S_OK;
    std::string lastInitDetail_;
    IMFSinkWriter* sinkWriter_ = nullptr;
    DWORD videoStreamIdx_ = 0;
    DWORD audioStreamIdx_ = 0;
    bool hasAudioStream_ = false;

    std::mutex frameQMu_;
    std::condition_variable frameCv_;
    std::deque<VideoWorkItem> videoQueue_;

    std::mutex cfgMu_;
    RealGta6OverlayConfig cfgSnapshot_;

    mutable std::mutex micMu_;
    std::vector<AudioMicInfo> mics_;

    mutable std::mutex statusMu_;
    RecorderStatus status_;
    std::atomic<uint64_t> framesEncoded_{ 0 };
    std::atomic<uint64_t> framesDropped_{ 0 };
    std::atomic<uint32_t> mfInFlightSamples_{ 0 };
    std::atomic<float> gamePeak_{ 0.0f };
    std::atomic<float> micPeak_{ 0.0f };

    std::thread videoThread_;
    std::thread audioThread_;
};

} // namespace vicebox

#endif // _WIN32
