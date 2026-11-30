#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <propsys.h>
#include <shlobj.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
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
    std::string activeMicName;
    std::string outputPath;
    std::string lastSavedPath;
    std::string lastError;
};

class ViceBoxMediaRecorder {
public:
    ViceBoxMediaRecorder() = default;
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

    static std::wstring GetRecordingsDirW() {
        wchar_t docs[MAX_PATH]{};
        if (!SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, docs))) {
            GetTempPathW(MAX_PATH, docs);
        }
        std::wstring dir = std::wstring(docs) + L"\\ViceBox X Recordings";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir;
    }

    static void OpenRecordingsFolder() {
        std::wstring dir = GetRecordingsDirW();
        ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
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
                        // PKEY_Device_FriendlyName defined inline to avoid external propkey link issues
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

        // Put detected DualSense mics at the top of the list for instant visibility!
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

    bool IsRecording() const { return recording_.load(); }

    RecorderStatus GetStatus() const {
        std::lock_guard<std::mutex> lk(statusMu_);
        RecorderStatus st = status_;
        st.recording = recording_.load();
        st.gameAudioPeak = gamePeak_.load(std::memory_order_relaxed);
        st.micAudioPeak  = micPeak_.load(std::memory_order_relaxed);
        return st;
    }

    bool StartRecording(ID3D11Device* device, int width, int height, const RealGta6OverlayConfig& cfg) {
        if (recording_.load()) return true;
        if (!device || width < 64 || height < 64) {
            SetError("No active video frame to record yet — wait for PS5 stream to appear.");
            return false;
        }
        if (!mfStarted_) Init();
        if (!mfStarted_) {
            SetError("Windows Media Foundation failed to initialize.");
            return false;
        }

        // H.264 requires even width and height
        recW_ = (width & ~1);
        recH_ = (height & ~1);
        recFps_ = (cfg.recFps == 30) ? 30 : 60;
        recBitrateBps_ = std::clamp(cfg.recBitrateMbps, 6, 40) * 1000000;
        cfgSnapshot_ = cfg;

        // Build timestamped filename in Documents\ViceBox X Recordings
        SYSTEMTIME st{};
        GetLocalTime(&st);
        wchar_t fname[128]{};
        std::swprintf(fname, 128, L"\\ViceBox_GTA6_%04u%02u%02u_%02u%02u%02u.mp4",
                      st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        outPathW_ = GetRecordingsDirW() + fname;

        // Create GPU staging texture for fast non-stalling readback
        ReleaseStaging();
        D3D11_TEXTURE2D_DESC sd{};
        sd.Width = static_cast<UINT>(recW_);
        sd.Height = static_cast<UINT>(recH_);
        sd.MipLevels = 1;
        sd.ArraySize = 1;
        sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&sd, nullptr, &stagingTex_)) || !stagingTex_) {
            SetError("Failed to allocate GPU capture staging texture.");
            return false;
        }

        // Configure Media Foundation IMFSinkWriter (Hardware H.264 NVENC/QSV/AMF + 48kHz Stereo AAC!)
        IMFAttributes* attrs = nullptr;
        MFCreateAttributes(&attrs, 3);
        if (attrs) {
            attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
            attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
            attrs->SetUINT32(MF_LOW_LATENCY, TRUE);
        }

        HRESULT hr = MFCreateSinkWriterFromURL(outPathW_.c_str(), nullptr, attrs, &sinkWriter_);
        if (attrs) attrs->Release();
        if (FAILED(hr) || !sinkWriter_) {
            ReleaseStaging();
            SetError("Windows Media Foundation could not create MP4 file.");
            return false;
        }

        // Video Output Stream: H.264
        IMFMediaType* vidOut = nullptr;
        MFCreateMediaType(&vidOut);
        vidOut->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        vidOut->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        vidOut->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(recBitrateBps_));
        vidOut->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(vidOut, MF_MT_FRAME_SIZE, static_cast<UINT32>(recW_), static_cast<UINT32>(recH_));
        MFSetAttributeRatio(vidOut, MF_MT_FRAME_RATE, static_cast<UINT32>(recFps_), 1);
        MFSetAttributeRatio(vidOut, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        hr = sinkWriter_->AddStream(vidOut, &videoStreamIdx_);
        vidOut->Release();
        if (FAILED(hr)) {
            CleanupWriter();
            SetError("Failed to configure H.264 video stream.");
            return false;
        }

        // Video Input Stream: BGRA8 (MFVideoFormat_RGB32, positive stride = top-down!)
        IMFMediaType* vidIn = nullptr;
        MFCreateMediaType(&vidIn);
        vidIn->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        vidIn->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        vidIn->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        vidIn->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(recW_ * 4));
        MFSetAttributeSize(vidIn, MF_MT_FRAME_SIZE, static_cast<UINT32>(recW_), static_cast<UINT32>(recH_));
        MFSetAttributeRatio(vidIn, MF_MT_FRAME_RATE, static_cast<UINT32>(recFps_), 1);
        MFSetAttributeRatio(vidIn, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        hr = sinkWriter_->SetInputMediaType(videoStreamIdx_, vidIn, nullptr);
        vidIn->Release();
        if (FAILED(hr)) {
            CleanupWriter();
            SetError("Failed to configure RGB32 video input encoder.");
            return false;
        }

        // Audio Stream: 48 kHz Stereo AAC (192 kbps) fed by 48 kHz Stereo 16-bit PCM mixer (Game + DualSense Mic!)
        hasAudioStream_ = false;
        if (cfg.recGameAudio || cfg.recMicAudio) {
            IMFMediaType* audOut = nullptr;
            MFCreateMediaType(&audOut);
            audOut->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            audOut->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
            audOut->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            audOut->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
            audOut->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
            audOut->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000); // 192 kbps stereo AAC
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
        if (FAILED(hr)) {
            CleanupWriter();
            SetError("Media Foundation BeginWriting failed (check encoder availability).");
            return false;
        }

        // Initialize timestamps & status
        startQpc_ = NowQpc();
        lastVideoSubmitMs_ = 0.0;
        framesEncoded_.store(0);
        framesDropped_.store(0);
        stopThreads_.store(false);
        recording_.store(true);

        {
            std::lock_guard<std::mutex> lk(statusMu_);
            status_ = RecorderStatus{};
            status_.recording = true;
            status_.outputPath = WideToUtf8(outPathW_);
        }

        // Launch background H.264 video writer & WASAPI DualSense Mic + Game Audio mixer threads!
        videoThread_ = std::thread([this]() { VideoWriterLoop(); });
        if (hasAudioStream_) {
            audioThread_ = std::thread([this]() { AudioMixerLoop(); });
        }
        return true;
    }

    void StopRecording() {
        if (!recording_.exchange(false)) return;
        stopThreads_.store(true);
        frameCv_.notify_all();

        if (videoThread_.joinable()) videoThread_.join();
        if (audioThread_.joinable()) audioThread_.join();

        {
            std::lock_guard<std::mutex> lk(writerMu_);
            if (sinkWriter_) {
                sinkWriter_->Finalize();
                sinkWriter_->Release();
                sinkWriter_ = nullptr;
            }
        }
        ReleaseStaging();

        {
            std::lock_guard<std::mutex> lk(frameQMu_);
            frameQueue_.clear();
        }

        double finalMb = 0.0;
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (!outPathW_.empty() && GetFileAttributesExW(outPathW_.c_str(), GetFileExInfoStandard, &fad)) {
            uint64_t bytes = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
            finalMb = static_cast<double>(bytes) / (1024.0 * 1024.0);
        }

        std::lock_guard<std::mutex> lk(statusMu_);
        status_.recording = false;
        status_.lastSavedPath = WideToUtf8(outPathW_);
        status_.fileSizeMb = finalMb;
        gamePeak_.store(0.0f);
        micPeak_.store(0.0f);
    }

    void UpdateLiveAudioControls(const RealGta6OverlayConfig& cfg) {
        std::lock_guard<std::mutex> lk(cfgMu_);
        cfgSnapshot_ = cfg;
    }

    /**
     * Called from the main D3D11 render loop after GpuStreamCompositor produces outputTex_.
     * Paced to recFps_ (60 or 30 FPS) with non-blocking bounded queue so gameplay NEVER stutters!
     */
    void SubmitVideoFrame(ID3D11DeviceContext* ctx, ID3D11Texture2D* srcTex) {
        if (!recording_.load() || !ctx || !srcTex || !stagingTex_) return;

        const double elapsedMs = QpcElapsedMs(startQpc_);
        const double frameIntervalMs = 1000.0 / static_cast<double>(recFps_);
        if (lastVideoSubmitMs_ > 0.0 && (elapsedMs - lastVideoSubmitMs_) < (frameIntervalMs - 1.8)) {
            return;
        }

        // Check queue capacity BEFORE doing GPU staging readback so we never stall on slow disks
        {
            std::lock_guard<std::mutex> lk(frameQMu_);
            if (frameQueue_.size() >= 3) {
                framesDropped_.fetch_add(1, std::memory_order_relaxed);
                return;
            }
        }

        D3D11_TEXTURE2D_DESC sd{};
        srcTex->GetDesc(&sd);
        if (static_cast<int>(sd.Width) < recW_ || static_cast<int>(sd.Height) < recH_) {
            return;
        }

        D3D11_BOX box{ 0, 0, 0, static_cast<UINT>(recW_), static_cast<UINT>(recH_), 1 };
        ctx->CopySubresourceRegion(stagingTex_, 0, 0, 0, 0, srcTex, 0, &box);

        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(ctx->Map(stagingTex_, 0, D3D11_MAP_READ, 0, &map))) return;

        QueuedVideoFrame qf;
        qf.timestampHns = static_cast<LONGLONG>(elapsedMs * 10000.0); // 100-nanosecond Media Foundation units
        qf.durationHns  = static_cast<LONGLONG>(10000000.0 / static_cast<double>(recFps_));
        const size_t rowBytes = static_cast<size_t>(recW_) * 4;
        qf.bgra.resize(rowBytes * static_cast<size_t>(recH_));
        const uint8_t* srcPtr = static_cast<const uint8_t*>(map.pData);
        for (int y = 0; y < recH_; ++y) {
            std::memcpy(qf.bgra.data() + static_cast<size_t>(y) * rowBytes,
                        srcPtr + static_cast<size_t>(y) * map.RowPitch,
                        rowBytes);
        }
        ctx->Unmap(stagingTex_, 0);
        lastVideoSubmitMs_ = elapsedMs;

        {
            std::lock_guard<std::mutex> lk(frameQMu_);
            frameQueue_.push_back(std::move(qf));
        }
        frameCv_.notify_one();

        // Update live recording duration / FPS readout
        std::lock_guard<std::mutex> lk(statusMu_);
        status_.durationSec = elapsedMs / 1000.0;
        status_.framesEncoded = framesEncoded_.load(std::memory_order_relaxed);
        status_.framesDropped = framesDropped_.load(std::memory_order_relaxed);
        if (status_.durationSec > 0.2) {
            status_.encodedFps = static_cast<double>(status_.framesEncoded) / status_.durationSec;
        }
        // Estimate live size cleanly without stat() on every frame
        status_.fileSizeMb = (static_cast<double>(recBitrateBps_) / 8.0) * status_.durationSec / (1024.0 * 1024.0);
    }

private:
    struct QueuedVideoFrame {
        LONGLONG timestampHns = 0;
        LONGLONG durationHns  = 0;
        std::vector<uint8_t> bgra;
    };

    static LARGE_INTEGER NowQpc() {
        LARGE_INTEGER li{};
        QueryPerformanceCounter(&li);
        return li;
    }

    static double QpcElapsedMs(LARGE_INTEGER start) {
        static LARGE_INTEGER freq = []() {
            LARGE_INTEGER f{};
            QueryPerformanceFrequency(&f);
            return f;
        }();
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        return static_cast<double>(now.QuadPart - start.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
    }

    static std::string WideToUtf8(const std::wstring& w) {
        if (w.empty()) return "";
        int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string out(len > 0 ? len - 1 : 0, '\0');
        if (len > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, out.data(), len, nullptr, nullptr);
        return out;
    }

    static std::wstring Utf8ToWide(const std::string& s) {
        if (s.empty()) return L"";
        int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
        std::wstring out(len > 0 ? len - 1 : 0, L'\0');
        if (len > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), len);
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

    void ReleaseStaging() {
        if (stagingTex_) { stagingTex_->Release(); stagingTex_ = nullptr; }
    }

    void CleanupWriter() {
        if (sinkWriter_) { sinkWriter_->Release(); sinkWriter_ = nullptr; }
        ReleaseStaging();
    }

    void VideoWriterLoop() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        while (true) {
            QueuedVideoFrame qf;
            {
                std::unique_lock<std::mutex> lk(frameQMu_);
                frameCv_.wait(lk, [&]() { return stopThreads_.load() || !frameQueue_.empty(); });
                if (frameQueue_.empty()) {
                    if (stopThreads_.load()) break;
                    continue;
                }
                qf = std::move(frameQueue_.front());
                frameQueue_.pop_front();
            }

            IMFMediaBuffer* buf = nullptr;
            if (FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(qf.bgra.size()), &buf)) || !buf) continue;
            BYTE* dst = nullptr;
            if (SUCCEEDED(buf->Lock(&dst, nullptr, nullptr)) && dst) {
                std::memcpy(dst, qf.bgra.data(), qf.bgra.size());
                buf->Unlock();
                buf->SetCurrentLength(static_cast<DWORD>(qf.bgra.size()));
            }
            IMFSample* sample = nullptr;
            if (SUCCEEDED(MFCreateSample(&sample)) && sample) {
                sample->AddBuffer(buf);
                sample->SetSampleTime(qf.timestampHns);
                sample->SetSampleDuration(qf.durationHns);
                {
                    std::lock_guard<std::mutex> lk(writerMu_);
                    if (sinkWriter_) {
                        if (SUCCEEDED(sinkWriter_->WriteSample(videoStreamIdx_, sample))) {
                            framesEncoded_.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                }
                sample->Release();
            }
            buf->Release();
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
            // Automatically converts ANY DualSense USB Mic / headset sample rate to 48kHz Stereo 16-bit PCM!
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

        float DrainIntoFifo() {
            if (!cap) return 0.0f;
            float peak = 0.0f;
            UINT32 pktLen = 0;
            while (SUCCEEDED(cap->GetNextPacketSize(&pktLen)) && pktLen > 0) {
                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                if (FAILED(cap->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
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
                cap->ReleaseBuffer(frames);
                // Prevent runaway drift (> 0.5s buffered)
                if (fifo.size() > 48000) {
                    fifo.erase(fifo.begin(), fifo.begin() + (fifo.size() - 24000));
                }
            }
            return peak;
        }
    };

    void AudioMixerLoop() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);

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

            // 1. System / PS5 Game Audio Loopback
            if (cfg.recGameAudio) {
                IMMDevice* renderDev = nullptr;
                if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &renderDev)) && renderDev) {
                    gameCap.Init48kStereo16(renderDev, true);
                    renderDev->Release();
                }
            }

            // 2. DualSense Wireless Controller Microphone (Auto-detected first, or user's chosen mic!)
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

        // Real-time 20ms (960 frames @ 48kHz stereo) mixed PCM chunk pump into AAC encoder
        constexpr size_t kChunkFrames = 960;
        constexpr size_t kChunkSamples = kChunkFrames * 2;
        std::vector<int16_t> mixed(kChunkSamples);
        uint64_t totalAudioFrames = 0;

        while (!stopThreads_.load()) {
            Sleep(10);
            float gPeak = gameCap.DrainIntoFifo();
            float mPeak = micCap.DrainIntoFifo();
            gamePeak_.store(gPeak, std::memory_order_relaxed);
            micPeak_.store(mPeak, std::memory_order_relaxed);

            RealGta6OverlayConfig cfg;
            {
                std::lock_guard<std::mutex> lk(cfgMu_);
                cfg = cfgSnapshot_;
            }

            // Emit chunks paced strictly to wall-clock elapsed time so audio stays 100% lip-synced with video!
            double elapsedSec = QpcElapsedMs(startQpc_) / 1000.0;
            uint64_t targetFrames = static_cast<uint64_t>(elapsedSec * 48000.0);

            while (totalAudioFrames + kChunkFrames <= targetFrames && !stopThreads_.load()) {
                bool micGateOpen = (!cfg.recMicNoiseGate || mPeak > 0.014f);
                float gVol = cfg.recGameAudio ? cfg.recGameVolume : 0.0f;
                float mVol = (cfg.recMicAudio && micGateOpen) ? cfg.recMicGain : 0.0f;

                const bool hasGame = gameCap.fifo.size() >= kChunkSamples;
                const bool hasMic  = micCap.fifo.size() >= kChunkSamples;

                for (size_t i = 0; i < kChunkSamples; ++i) {
                    float s = 0.0f;
                    if (hasGame) s += (static_cast<float>(gameCap.fifo[i]) / 32768.0f) * gVol;
                    if (hasMic)  s += (static_cast<float>(micCap.fifo[i])  / 32768.0f) * mVol;
                    // Gentle soft-clipping limiter so loud gunshots + DualSense mic never harshly distort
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
                        LONGLONG tsHns = static_cast<LONGLONG>((static_cast<double>(totalAudioFrames) / 48000.0) * 10000000.0);
                        LONGLONG durHns = static_cast<LONGLONG>((static_cast<double>(kChunkFrames) / 48000.0) * 10000000.0);
                        sample->SetSampleTime(tsHns);
                        sample->SetSampleDuration(durHns);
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
            }
        }

        gameCap.Release();
        micCap.Release();
        CoUninitialize();
    }

    bool mfStarted_ = false;
    std::atomic<bool> recording_{ false };
    std::atomic<bool> stopThreads_{ false };

    int recW_ = 0, recH_ = 0, recFps_ = 60, recBitrateBps_ = 18000000;
    std::wstring outPathW_;
    LARGE_INTEGER startQpc_{};
    double lastVideoSubmitMs_ = 0.0;

    ID3D11Texture2D* stagingTex_ = nullptr;
    std::mutex writerMu_;
    IMFSinkWriter* sinkWriter_ = nullptr;
    DWORD videoStreamIdx_ = 0;
    DWORD audioStreamIdx_ = 0;
    bool hasAudioStream_ = false;

    std::mutex frameQMu_;
    std::condition_variable frameCv_;
    std::deque<QueuedVideoFrame> frameQueue_;

    std::mutex cfgMu_;
    RealGta6OverlayConfig cfgSnapshot_;

    mutable std::mutex micMu_;
    std::vector<AudioMicInfo> mics_;

    mutable std::mutex statusMu_;
    RecorderStatus status_;
    std::atomic<uint64_t> framesEncoded_{ 0 };
    std::atomic<uint64_t> framesDropped_{ 0 };
    std::atomic<float> gamePeak_{ 0.0f };
    std::atomic<float> micPeak_{ 0.0f };

    std::thread videoThread_;
    std::thread audioThread_;
};

} // namespace vicebox

#endif // _WIN32
