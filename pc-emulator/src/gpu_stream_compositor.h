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
#include <dxgi.h>
#include <d3dcompiler.h>
#include <inspectable.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.graphics.directx.h>
#include <windows.graphics.capture.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "real_gta6_config.h"
#include "frame_gen_pacing.h"
#include "fg_model_store.h"
#include "rife_onnx.h"
#include "stretch_layout.h"

namespace vicebox {

struct CompositorTelemetry {
    bool   capturing        = false;
    bool   usingWgc         = false;
    int    sourceWidth      = 0;
    int    sourceHeight     = 0;
    double sourceFps        = 0.0; // Real unique PS5 game frames per second (e.g. 30.0)
    double outputFps        = 0.0; // Presented output FPS (e.g. 60.0 with Frame Gen or Fake FPS cap)
    double gpuPipelineMs    = 0.0;
    bool   showingGenFrame  = false;
    uint64_t generatedFrames = 0;
    uint64_t realFrames      = 0;
    float  lastFrameDiff    = 0.0f;
    bool   sceneCutTriggered = false;
    std::string backendLabel = "Standby";
};

class GpuStreamCompositor {
public:
    GpuStreamCompositor() = default;
    ~GpuStreamCompositor() { Shutdown(); }

    bool Init(ID3D11Device* device, ID3D11DeviceContext* ctx) {
        if (!device || !ctx) return false;
        device_ = device;
        ctx_ = ctx;
        device_->AddRef();
        ctx_->AddRef();

        if (!CompileShaders()) {
            return false;
        }
        if (!CreateStaticStates()) {
            return false;
        }
        LoadWgcRuntime();
        return true;
    }

    void Shutdown() {
        StopCapture();
        rife_.reset();  // join the neural worker before the GPU resources go away
        ReleaseFrameResources();
        ReleaseStaticResources();
        if (ctx_) { ctx_->Release(); ctx_ = nullptr; }
        if (device_) { device_->Release(); device_ = nullptr; }
        if (hCombase_) { FreeLibrary(hCombase_); hCombase_ = nullptr; }
    }

    bool StartCapture(HWND targetHwnd) {
        StopCapture();
        if (!device_ || !targetHwnd || !IsWindow(targetHwnd)) return false;
        targetHwnd_ = targetHwnd;

        // Reset pacing & counters
        hasPrevUnique_ = false;
        hasCurrUnique_ = false;
        hasDisplayedFrame_ = false;
        uniqueFrameCount_ = 0;
        generatedFrameCount_ = 0;
        outputFrameCount_ = 0;
        lastUniqueMs_ = 0.0;
        avgUniquePeriodMs_ = 33.333;
        lastFakePaceMs_ = 0.0;
        lastFgPresentMs_ = 0.0;
        lastOutputFpsTickMs_ = NowMs();
        outputFramesInWindow_ = 0;
        uniqueFramesInWindow_ = 0;
        pendingMidFrame_ = false;
        lastSceneCut_ = false;
        prevLuma16x9Valid_ = false;
        wgcRetryCount_ = 0;
        lastWgcRetryMs_ = NowMs();
        lastPwPollMs_ = 0.0;
        lastWgcDiag_.clear();

        // Attempt zero-copy GPU Windows.Graphics.Capture first!
        if (TryStartWgc(targetHwnd)) {
            telemetry_.capturing = true;
            telemetry_.usingWgc = true;
            telemetry_.backendLabel = "WGC GPU Direct (Zero-Copy)";
            return true;
        }

        // Fallback: safe non-blocking PrintWindow(PW_RENDERFULLCONTENT) while retrying WGC automatically!
        // NOTE: targetHwnd_ MUST remain set (TryStartWgc uses ReleaseWgcObjects(), NOT StopCapture()!)
        telemetry_.capturing = true;
        telemetry_.usingWgc = false;
        telemetry_.backendLabel = "DWM PrintWindow Fallback (Retrying WGC)";
        return true;
    }

    std::string GetLastWgcDiagnostic() const { return lastWgcDiag_; }

    void StopCapture() {
        ReleaseWgcObjects();
        if (pwBitmap_) { DeleteObject(pwBitmap_); pwBitmap_ = nullptr; }
        if (pwDc_) { DeleteDC(pwDc_); pwDc_ = nullptr; }
        pwBits_ = nullptr;
        pwW_ = pwH_ = 0;

        targetHwnd_ = nullptr;
        hasDisplayedFrame_ = false;
        telemetry_ = CompositorTelemetry{};
    }

    bool IsCapturing() const {
        return telemetry_.capturing && targetHwnd_ != nullptr && IsWindow(targetHwnd_);
    }

    bool HasValidFrame() const {
        return hasDisplayedFrame_ && outputTex_ != nullptr && texW_ > 0 && texH_ > 0;
    }

    CompositorTelemetry GetTelemetry() const { return telemetry_; }

    ID3D11Texture2D* GetOutputTexture() const { return outputTex_; }
    int GetOutputWidth() const { return texW_; }
    int GetOutputHeight() const { return texH_; }

    /**
     * Called once per Aetherix render frame (60Hz VSync) while Real GTA 6 is live.
     * Pulls the latest GPU frame from chiaki.exe, detects unique 30 FPS game frames,
     * runs GTX-1050-friendly HLSL Optical Flow when Frame Gen is ON, applies ReShade FX,
     * and respects the Fake FPS Limiter cleanly without stalling chiaki.exe's network!
     */
    void UpdateFrame(const RealGta6OverlayConfig& cfg) {
        if (!IsCapturing()) return;

        const double t0 = NowMs();
        UpdateNeuralEngine(cfg, t0);

        // Auto-upgrade to WGC zero-copy if initial TryStartWgc ran before Qt6 finished creating its surface!
        if (!telemetry_.usingWgc && wgcRetryCount_ < 15 && (t0 - lastWgcRetryMs_) >= 500.0) {
            lastWgcRetryMs_ = t0;
            ++wgcRetryCount_;
            if (TryStartWgc(targetHwnd_)) {
                telemetry_.usingWgc = true;
                telemetry_.backendLabel = "WGC GPU Direct (Zero-Copy)";
            }
        }

        // 1) Acquire latest GPU surface from chiaki.exe (WGC zero-copy or non-blocking PrintWindow fallback)
        bool gotRawFrame = false;
        if (telemetry_.usingWgc) {
            gotRawFrame = PollWgcFrame();
        } else {
            gotRawFrame = PollPrintWindowFrame();
        }

        // 2) Fake FPS Limiter check (clean presentation pacing — NEVER suspends chiaki.exe!)
        bool allowPresentAdvance = true;
        if (cfg.fakeFpsEnabled) {
            double intervalMs = 1000.0 / static_cast<double>(std::clamp(cfg.fakeFpsTarget, 1, 60));
            if (hasDisplayedFrame_ && (t0 - lastFakePaceMs_) < (intervalMs - 1.5)) {
                allowPresentAdvance = false;
            } else {
                lastFakePaceMs_ = t0;
            }
        }

        // 3) Duplicate-frame detection (crucial for 30 FPS PS5 games on a 60Hz chiaki-ng stream!)
        bool isNewUniqueFrame = false;
        if (gotRawFrame && incomingTex_ && texW_ > 0 && texH_ > 0) {
            float mad = ComputeIncomingFrameDiff();
            telemetry_.lastFrameDiff = mad;
            double sinceLastUnique = (lastUniqueMs_ > 0.0) ? (t0 - lastUniqueMs_) : 999.0;

            // A genuine new game frame differs in luma MAD OR arrives after a static pause timeout
            if (!hasCurrUnique_ || mad > 0.0022f || sinceLastUnique > 62.0) {
                isNewUniqueFrame = true;
                lastSceneCut_ = (hasCurrUnique_ && mad > cfg.frameGenSceneCut);
                telemetry_.sceneCutTriggered = lastSceneCut_;

                if (hasCurrUnique_) {
                    ctx_->CopyResource(prevUniqueTex_, currUniqueTex_);
                    hasPrevUnique_ = true;
                }
                ctx_->CopyResource(currUniqueTex_, incomingTex_);
                hasCurrUnique_ = true;

                // Neural engine: read back the new real frame and pair it with the previous one.
                if (NeuralRunning(cfg)) FeedNeuralPair(lastSceneCut_);

                if (lastUniqueMs_ > 0.0 && sinceLastUnique >= 8.0 && sinceLastUnique <= 150.0) {
                    avgUniquePeriodMs_ = avgUniquePeriodMs_ * 0.80 + sinceLastUnique * 0.20;
                }
                lastUniqueMs_ = t0;
                ++uniqueFrameCount_;
                ++uniqueFramesInWindow_;
                telemetry_.realFrames = uniqueFrameCount_;

                // Run ultra-lightweight Optical Flow ONCE per unique 30 FPS game frame!
                if (cfg.frameGenEnabled && hasPrevUnique_ && !lastSceneCut_) {
                    RunOpticalFlowPasses(cfg);
                    // Only interpolate when source game is running below ~48 FPS (e.g. 30 FPS GTA 6!)
                    pendingMidFrame_ = (avgUniquePeriodMs_ >= 21.0);
                } else {
                    pendingMidFrame_ = false;
                }
            }
        }

        // 4) Decide interpolation phase `interpT`:
        //    Timeline for a 30 FPS PS5 game on 60Hz display:
        //      - Tick when new unique frame F(k) arrives: present generated midpoint F(k-1 -> k) @ t=0.5!
        //      - Next 60Hz tick (~16.7ms later, duplicate frame): present crisp real frame F(k) @ t=1.0!
        //    Result: F0 -> F0.5(gen) -> F1(real) -> F1.5(gen) -> F2(real) = butter-smooth 60 FPS!
        if (hasCurrUnique_ && allowPresentAdvance) {
            float interpT = 1.0f;
            bool isGen = false;
            bool presentDue = true;
            const bool fgActive = cfg.frameGenEnabled && hasPrevUnique_ && !lastSceneCut_ && !cfg.fakeFpsEnabled;
            if (fgActive) {
                // Target-FPS pacer: present one frame each 1/target seconds. The phase between
                // the previous and newest real frame drives the blend, so 60..320 FPS all use the
                // same optical-flow pass (generated frames are interpolated, not repeated).
                const int target = ClampFrameGenTarget(cfg.frameGenTargetFps);
                if (hasDisplayedFrame_ && !FrameGenPresentDue(t0, lastFgPresentMs_, target)) {
                    presentDue = false;
                } else {
                    lastFgPresentMs_ = t0;
                    interpT = FrameGenPhase(t0, lastUniqueMs_, avgUniquePeriodMs_);
                    isGen = interpT < 0.999f;
                    if (isGen) {
                        ++generatedFrameCount_;
                        telemetry_.generatedFrames = generatedFrameCount_;
                    }
                }
            }
            if (presentDue) {
                telemetry_.showingGenFrame = isGen;

                // Neural midframe when the RIFE engine has one ready for this pair; otherwise the
                // Default optical-flow composite (also used for real frames at interpT = 1).
                bool usedNeural = false;
                if (isGen && NeuralRunning(cfg)) {
                    rife_->Request(interpT);
                    usedNeural = PresentNeuralResult(cfg);
                }
                if (!usedNeural) RunCompositeAndReshadePass(cfg, interpT);
                hasDisplayedFrame_ = true;
                ++outputFrameCount_;
                ++outputFramesInWindow_;
            }
        }

        // 5) Update live FPS telemetry every 500ms
        const double tEnd = NowMs();
        telemetry_.gpuPipelineMs = telemetry_.gpuPipelineMs * 0.85 + (tEnd - t0) * 0.15;
        if ((tEnd - lastOutputFpsTickMs_) >= 500.0) {
            double sec = (tEnd - lastOutputFpsTickMs_) / 1000.0;
            telemetry_.sourceFps = static_cast<double>(uniqueFramesInWindow_) / sec;
            telemetry_.outputFps = static_cast<double>(outputFramesInWindow_) / sec;
            uniqueFramesInWindow_ = 0;
            outputFramesInWindow_ = 0;
            lastOutputFpsTickMs_ = tEnd;
        }
    }

    /**
     * Draws the final processed PS5 frame (with Frame Gen + ReShade FX + user-selected Aspect Ratio
     * & Horizontal/Vertical Screen Stretch) cleanly inside Aetherix's viewport on the D3D11 backbuffer.
     */
    void RenderToViewport(ID3D11RenderTargetView* backbufferRtv,
                          int vpX, int vpY, int vpW, int vpH,
                          int fullW, int fullH,
                          const RealGta6OverlayConfig& cfg) {
        if (!backbufferRtv || !outputSrv_ || texW_ <= 0 || texH_ <= 0 || vpW <= 0 || vpH <= 0) {
            return;
        }

        // Shared with the recording bake (RunCompositeAndReshadePass): one set of numbers, so the
        // window and the MP4 always agree. Fill mode covers the whole viewport at any window size.
        const StretchLayout lay = ComputeStretchLayout(texW_, texH_, vpW, vpH, cfg.aspectStretchMode,
                                                       cfg.aspectStretchX, cfg.aspectStretchY,
                                                       cfg.aspectApplyToRecording);
        const float drawX = static_cast<float>(vpX) + lay.rectX;
        const float drawY = static_cast<float>(vpY) + lay.rectY;
        const float drawW = lay.rectW;
        const float drawH = lay.rectH;

        CompositeConstants blitCb{};
        blitCb.uvScaleX = lay.blitX;
        blitCb.uvScaleY = lay.blitY;
        ctx_->UpdateSubresource(cbComposite_, 0, nullptr, &blitCb, 0, 0);

        // Save/restore minimal D3D11 pipeline state so ImGui renders cleanly right after!
        D3D11_VIEWPORT vp{};
        vp.TopLeftX = drawX;
        vp.TopLeftY = drawY;
        vp.Width = drawW;
        vp.Height = drawH;
        vp.MinDepth = 0.0f;
        vp.MaxDepth = 1.0f;

        ctx_->OMSetRenderTargets(1, &backbufferRtv, nullptr);
        ctx_->RSSetViewports(1, &vp);
        ctx_->RSSetState(rsSolid_);
        float blendFactor[4] = { 0, 0, 0, 0 };
        ctx_->OMSetBlendState(bsOpaque_, blendFactor, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(nullptr, 0);
        ctx_->IASetInputLayout(nullptr);
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->VSSetShader(vsFullscreen_, nullptr, 0);
        ctx_->PSSetShader(psBlit_, nullptr, 0);
        ctx_->PSSetConstantBuffers(1, 1, &cbComposite_);
        ctx_->PSSetSamplers(0, 1, &smpLinear_);
        ctx_->PSSetShaderResources(0, 1, &outputSrv_);
        ctx_->Draw(3, 0);

        ID3D11ShaderResourceView* nullSrv[1] = { nullptr };
        ctx_->PSSetShaderResources(0, 1, nullSrv);

        // Restore full viewport for ImGui
        D3D11_VIEWPORT fullVp{};
        fullVp.TopLeftX = 0.0f;
        fullVp.TopLeftY = 0.0f;
        fullVp.Width = static_cast<float>(fullW);
        fullVp.Height = static_cast<float>(fullH);
        fullVp.MinDepth = 0.0f;
        fullVp.MaxDepth = 1.0f;
        ctx_->RSSetViewports(1, &fullVp);
    }

private:
    static double NowMs() {
        static LARGE_INTEGER freq = []() {
            LARGE_INTEGER f{};
            QueryPerformanceFrequency(&f);
            return f;
        }();
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        return static_cast<double>(now.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
    }

    // Dynamic WinRT / WGC loaders (zero compile-time C++/WinRT or non-system DLL deps!)
    using PfnRoGetActivationFactory = HRESULT(WINAPI*)(HSTRING, REFIID, void**);
    using PfnWindowsCreateStringReference = HRESULT(WINAPI*)(PCWSTR, UINT32, HSTRING_HEADER*, HSTRING*);
    using PfnCreateDirect3D11DeviceFromDXGIDevice = HRESULT(WINAPI*)(IDXGIDevice*, IInspectable**);

    void LoadWgcRuntime() {
        hCombase_ = LoadLibraryW(L"combase.dll");
        if (hCombase_) {
            pRoGetActivationFactory_ = reinterpret_cast<PfnRoGetActivationFactory>(
                GetProcAddress(hCombase_, "RoGetActivationFactory"));
            pWindowsCreateStringRef_ = reinterpret_cast<PfnWindowsCreateStringReference>(
                GetProcAddress(hCombase_, "WindowsCreateStringReference"));
        }
        HMODULE hD3d = GetModuleHandleW(L"d3d11.dll");
        if (hD3d) {
            pCreateDirect3D11Device_ = reinterpret_cast<PfnCreateDirect3D11DeviceFromDXGIDevice>(
                GetProcAddress(hD3d, "CreateDirect3D11DeviceFromDXGIDevice"));
        }
    }

    void ReleaseWgcObjects() {
        if (wgcSession_) {
            wgcSession_->Release();
            wgcSession_ = nullptr;
        }
        if (wgcFramePool_) {
            wgcFramePool_->Release();
            wgcFramePool_ = nullptr;
        }
        if (wgcItem_) {
            wgcItem_->Release();
            wgcItem_ = nullptr;
        }
        if (wgcDevice_) {
            wgcDevice_->Release();
            wgcDevice_ = nullptr;
        }
    }

    void SetWgcDiag(const char* step, HRESULT hr) {
        char buf[128]{};
        std::snprintf(buf, sizeof(buf), "%s (hr=0x%08lX)", step, static_cast<unsigned long>(hr));
        lastWgcDiag_ = buf;
    }

    bool TryStartWgc(HWND hwnd) {
        ReleaseWgcObjects();
        if (!pRoGetActivationFactory_ || !pWindowsCreateStringRef_ || !pCreateDirect3D11Device_) {
            lastWgcDiag_ = "WGC runtime exports unavailable";
            return false;
        }

        // 1) Wrap our ID3D11Device as WinRT IDirect3DDevice
        IDXGIDevice* dxgiDev = nullptr;
        HRESULT hr = device_->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDev));
        if (FAILED(hr) || !dxgiDev) {
            SetWgcDiag("QI(IDXGIDevice)", hr);
            return false;
        }
        IInspectable* inspDev = nullptr;
        hr = pCreateDirect3D11Device_(dxgiDev, &inspDev);
        dxgiDev->Release();
        if (FAILED(hr) || !inspDev) {
            SetWgcDiag("CreateDirect3D11DeviceFromDXGIDevice", hr);
            return false;
        }

        hr = inspDev->QueryInterface(__uuidof(ABI::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice),
                                     reinterpret_cast<void**>(&wgcDevice_));
        inspDev->Release();
        if (FAILED(hr) || !wgcDevice_) {
            SetWgcDiag("QI(IDirect3DDevice)", hr);
            return false;
        }

        // 2) Create GraphicsCaptureItem for chiaki.exe's top-level HWND
        const wchar_t* itemClass = L"Windows.Graphics.Capture.GraphicsCaptureItem";
        HSTRING_HEADER itemHdr{};
        HSTRING itemHs = nullptr;
        hr = pWindowsCreateStringRef_(itemClass, static_cast<UINT32>(wcslen(itemClass)), &itemHdr, &itemHs);
        if (FAILED(hr)) {
            SetWgcDiag("WindowsCreateStringRef(Item)", hr);
            ReleaseWgcObjects();
            return false;
        }
        IGraphicsCaptureItemInterop* interop = nullptr;
        hr = pRoGetActivationFactory_(itemHs, __uuidof(IGraphicsCaptureItemInterop), reinterpret_cast<void**>(&interop));
        if (FAILED(hr) || !interop) {
            SetWgcDiag("RoGetActivationFactory(ItemInterop)", hr);
            ReleaseWgcObjects();
            return false;
        }
        hr = interop->CreateForWindow(hwnd,
                                      __uuidof(ABI::Windows::Graphics::Capture::IGraphicsCaptureItem),
                                      reinterpret_cast<void**>(&wgcItem_));
        interop->Release();
        if (FAILED(hr) || !wgcItem_) {
            SetWgcDiag("CreateForWindow", hr);
            ReleaseWgcObjects();
            return false;
        }

        ABI::Windows::Graphics::SizeInt32 sz{};
        hr = wgcItem_->get_Size(&sz);
        if (FAILED(hr) || sz.Width <= 0 || sz.Height <= 0) {
            SetWgcDiag("wgcItem->get_Size(0x0)", hr);
            ReleaseWgcObjects();
            return false;
        }
        wgcPoolSize_ = sz;

        // 3) Create Free-Threaded Direct3D11CaptureFramePool (no DispatcherQueue needed!)
        const wchar_t* poolClass = L"Windows.Graphics.Capture.Direct3D11CaptureFramePool";
        HSTRING_HEADER poolHdr{};
        HSTRING poolHs = nullptr;
        hr = pWindowsCreateStringRef_(poolClass, static_cast<UINT32>(wcslen(poolClass)), &poolHdr, &poolHs);
        if (FAILED(hr)) {
            SetWgcDiag("WindowsCreateStringRef(Pool)", hr);
            ReleaseWgcObjects();
            return false;
        }
        ABI::Windows::Graphics::Capture::IDirect3D11CaptureFramePoolStatics2* poolStatics2 = nullptr;
        hr = pRoGetActivationFactory_(poolHs,
                                      __uuidof(ABI::Windows::Graphics::Capture::IDirect3D11CaptureFramePoolStatics2),
                                      reinterpret_cast<void**>(&poolStatics2));
        if (FAILED(hr) || !poolStatics2) {
            SetWgcDiag("RoGetActivationFactory(PoolStatics2)", hr);
            ReleaseWgcObjects();
            return false;
        }
        hr = poolStatics2->CreateFreeThreaded(
            wgcDevice_,
            ABI::Windows::Graphics::DirectX::DirectXPixelFormat_B8G8R8A8UIntNormalized,
            2,
            wgcPoolSize_,
            &wgcFramePool_);
        poolStatics2->Release();
        if (FAILED(hr) || !wgcFramePool_) {
            SetWgcDiag("CreateFreeThreaded", hr);
            ReleaseWgcObjects();
            return false;
        }

        hr = wgcFramePool_->CreateCaptureSession(wgcItem_, &wgcSession_);
        if (FAILED(hr) || !wgcSession_) {
            SetWgcDiag("CreateCaptureSession", hr);
            ReleaseWgcObjects();
            return false;
        }

        // Disable OS cursor & Windows 11 yellow capture border when supported (graceful on Win10!)
        {
            ABI::Windows::Graphics::Capture::IGraphicsCaptureSession2* sess2 = nullptr;
            if (SUCCEEDED(wgcSession_->QueryInterface(
                    __uuidof(ABI::Windows::Graphics::Capture::IGraphicsCaptureSession2),
                    reinterpret_cast<void**>(&sess2))) && sess2) {
                sess2->put_IsCursorCaptureEnabled(FALSE);
                sess2->Release();
            }
            // IID_IGraphicsCaptureSession3 = {F2CDD966-22AE-5EA1-9596-392891CEF4C6}
            static const GUID kIidSess3 = {
                0xF2CDD966, 0x22AE, 0x5EA1, { 0x95, 0x96, 0x39, 0x28, 0x91, 0xCE, 0xF4, 0xC6 }
            };
            IInspectable* sess3Raw = nullptr;
            if (SUCCEEDED(wgcSession_->QueryInterface(kIidSess3, reinterpret_cast<void**>(&sess3Raw))) && sess3Raw) {
                // vtable slot 7 after IInspectable (6): put_IsBorderRequired(boolean)
                struct Sess3Vtbl {
                    HRESULT(STDMETHODCALLTYPE* QI)(void*, REFIID, void**);
                    ULONG(STDMETHODCALLTYPE* AddRef)(void*);
                    ULONG(STDMETHODCALLTYPE* Release)(void*);
                    HRESULT(STDMETHODCALLTYPE* GetIids)(void*, ULONG*, IID**);
                    HRESULT(STDMETHODCALLTYPE* GetRuntimeClassName)(void*, HSTRING*);
                    HRESULT(STDMETHODCALLTYPE* GetTrustLevel)(void*, TrustLevel*);
                    HRESULT(STDMETHODCALLTYPE* get_IsBorderRequired)(void*, boolean*);
                    HRESULT(STDMETHODCALLTYPE* put_IsBorderRequired)(void*, boolean);
                };
                auto* vtbl = *reinterpret_cast<Sess3Vtbl**>(sess3Raw);
                if (vtbl && vtbl->put_IsBorderRequired) {
                    vtbl->put_IsBorderRequired(sess3Raw, FALSE);
                }
                sess3Raw->Release();
            }
        }

        hr = wgcSession_->StartCapture();
        if (FAILED(hr)) {
            SetWgcDiag("StartCapture", hr);
            ReleaseWgcObjects();
            return false;
        }
        lastWgcDiag_ = "OK";
        return true;
    }

    bool PollWgcFrame() {
        if (!wgcFramePool_) return false;

        // Drain queued frames so we always process the absolute freshest zero-latency GPU frame!
        ABI::Windows::Graphics::Capture::IDirect3D11CaptureFrame* latest = nullptr;
        while (true) {
            ABI::Windows::Graphics::Capture::IDirect3D11CaptureFrame* next = nullptr;
            if (FAILED(wgcFramePool_->TryGetNextFrame(&next)) || !next) break;
            if (latest) latest->Release();
            latest = next;
        }
        if (!latest) return false;

        ABI::Windows::Graphics::SizeInt32 contentSz{};
        latest->get_ContentSize(&contentSz);
        bool sizeChanged = (contentSz.Width > 0 && contentSz.Height > 0 &&
                           (contentSz.Width != wgcPoolSize_.Width || contentSz.Height != wgcPoolSize_.Height));

        ABI::Windows::Graphics::DirectX::Direct3D11::IDirect3DSurface* surf = nullptr;
        bool ok = false;
        if (SUCCEEDED(latest->get_Surface(&surf)) && surf) {
            Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess* access = nullptr;
            if (SUCCEEDED(surf->QueryInterface(
                    __uuidof(Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess),
                    reinterpret_cast<void**>(&access))) && access) {
                ID3D11Texture2D* srcTex = nullptr;
                if (SUCCEEDED(access->GetInterface(__uuidof(ID3D11Texture2D),
                                                   reinterpret_cast<void**>(&srcTex))) && srcTex) {
                    D3D11_TEXTURE2D_DESC sd{};
                    srcTex->GetDesc(&sd);
                    int w = std::min(static_cast<int>(sd.Width), contentSz.Width > 0 ? contentSz.Width : static_cast<int>(sd.Width));
                    int h = std::min(static_cast<int>(sd.Height), contentSz.Height > 0 ? contentSz.Height : static_cast<int>(sd.Height));
                    if (w >= 64 && h >= 64 && EnsureFrameResources(w, h)) {
                        D3D11_BOX box{ 0, 0, 0, static_cast<UINT>(w), static_cast<UINT>(h), 1 };
                        ctx_->CopySubresourceRegion(incomingTex_, 0, 0, 0, 0, srcTex, 0, &box);
                        ok = true;
                    }
                    srcTex->Release();
                }
                access->Release();
            }
            surf->Release();
        }
        latest->Release();

        if (sizeChanged && wgcFramePool_ && wgcDevice_) {
            wgcPoolSize_ = contentSz;
            wgcFramePool_->Recreate(
                wgcDevice_,
                ABI::Windows::Graphics::DirectX::DirectXPixelFormat_B8G8R8A8UIntNormalized,
                2,
                wgcPoolSize_);
        }
        return ok;
    }

    bool PollPrintWindowFrame() {
        if (!targetHwnd_ || !IsWindow(targetHwnd_)) return false;

        // Throttle PrintWindow fallback to max 30Hz & verify target thread is responsive
        // so synchronous WM_PRINT can NEVER stall or freeze Aetherix's UI thread!
        const double now = NowMs();
        if ((now - lastPwPollMs_) < 32.0) return false;
        lastPwPollMs_ = now;

        DWORD_PTR pingRes = 0;
        if (!SendMessageTimeoutW(targetHwnd_, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 35, &pingRes)) {
            return false;
        }

        RECT rc{};
        if (!GetClientRect(targetHwnd_, &rc)) return false;
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        if (w < 64 || h < 64) return false;

        if (!pwDc_ || pwW_ != w || pwH_ != h) {
            if (pwBitmap_) { DeleteObject(pwBitmap_); pwBitmap_ = nullptr; }
            if (!pwDc_) {
                HDC scr = GetDC(nullptr);
                pwDc_ = CreateCompatibleDC(scr);
                ReleaseDC(nullptr, scr);
            }
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = w;
            bmi.bmiHeader.biHeight = -h; // Top-down BGRA
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            pwBitmap_ = CreateDIBSection(pwDc_, &bmi, DIB_RGB_COLORS, &pwBits_, nullptr, 0);
            if (!pwBitmap_ || !pwBits_) return false;
            SelectObject(pwDc_, pwBitmap_);
            pwW_ = w;
            pwH_ = h;
        }

        // PW_RENDERFULLCONTENT = 0x00000002 (captures OpenGL / DWM surface!)
        if (!PrintWindow(targetHwnd_, pwDc_, 0x00000002)) {
            return false;
        }
        // Reject pure-black GDI blank captures (e.g. hardware-decoded OpenGL surface not exposed to GDI)
        // until at least one non-black video pixel is seen so WGC retry / borderless safety net stays active!
        if (!hasDisplayedFrame_) {
            const uint32_t* px = static_cast<const uint32_t*>(pwBits_);
            bool anyNonBlack = false;
            for (int sy = 1; sy <= 4 && !anyNonBlack; ++sy) {
                int y = (h * sy) / 5;
                for (int sx = 1; sx <= 4; ++sx) {
                    int x = (w * sx) / 5;
                    if ((px[y * w + x] & 0x00FFFFFFu) != 0u) {
                        anyNonBlack = true;
                        break;
                    }
                }
            }
            if (!anyNonBlack) return false;
        }
        if (!EnsureFrameResources(w, h)) return false;
        ctx_->UpdateSubresource(incomingTex_, 0, nullptr, pwBits_, static_cast<UINT>(w * 4), 0);
        return true;
    }

    bool EnsureFrameResources(int w, int h) {
        if (texW_ == w && texH_ == h && incomingTex_ && currUniqueTex_ && prevUniqueTex_ && outputTex_) {
            telemetry_.sourceWidth  = w;
            telemetry_.sourceHeight = h;
            return true;
        }
        ReleaseFrameResources();

        auto makeTex = [&](int tw, int th, DXGI_FORMAT fmt, UINT bind, D3D11_USAGE usage, UINT cpu,
                           ID3D11Texture2D** outTex, ID3D11ShaderResourceView** outSrv,
                           ID3D11RenderTargetView** outRtv) -> bool {
            D3D11_TEXTURE2D_DESC td{};
            td.Width = static_cast<UINT>(tw);
            td.Height = static_cast<UINT>(th);
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = fmt;
            td.SampleDesc.Count = 1;
            td.Usage = usage;
            td.BindFlags = bind;
            td.CPUAccessFlags = cpu;
            if (FAILED(device_->CreateTexture2D(&td, nullptr, outTex)) || !*outTex) return false;
            if (outSrv && FAILED(device_->CreateShaderResourceView(*outTex, nullptr, outSrv))) return false;
            if (outRtv && FAILED(device_->CreateRenderTargetView(*outTex, nullptr, outRtv))) return false;
            return true;
        };

        // Full-res source & composite textures (BGRA8 — direct match to WGC & MediaFoundation)
        if (!makeTex(w, h, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_BIND_SHADER_RESOURCE,
                     D3D11_USAGE_DEFAULT, 0, &incomingTex_, &incomingSrv_, nullptr)) return false;
        if (!makeTex(w, h, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_BIND_SHADER_RESOURCE,
                     D3D11_USAGE_DEFAULT, 0, &currUniqueTex_, &currUniqueSrv_, nullptr)) return false;
        if (!makeTex(w, h, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_BIND_SHADER_RESOURCE,
                     D3D11_USAGE_DEFAULT, 0, &prevUniqueTex_, &prevUniqueSrv_, nullptr)) return false;
        if (!makeTex(w, h, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET,
                     D3D11_USAGE_DEFAULT, 0, &outputTex_, &outputSrv_, &outputRtv_)) return false;

        // 1/8-res optical flow grid (e.g. 240x135 for 1080p, 160x90 for 720p -> ultra-fast on GTX 1050!)
        flowW_ = std::max(64, w / 8);
        flowH_ = std::max(36, h / 8);
        if (!makeTex(flowW_, flowH_, DXGI_FORMAT_R8_UNORM, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET,
                     D3D11_USAGE_DEFAULT, 0, &lumaPrevTex_, &lumaPrevSrv_, &lumaPrevRtv_)) return false;
        if (!makeTex(flowW_, flowH_, DXGI_FORMAT_R8_UNORM, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET,
                     D3D11_USAGE_DEFAULT, 0, &lumaCurrTex_, &lumaCurrSrv_, &lumaCurrRtv_)) return false;
        if (!makeTex(flowW_, flowH_, DXGI_FORMAT_R16G16_FLOAT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET,
                     D3D11_USAGE_DEFAULT, 0, &flowRawTex_, &flowRawSrv_, &flowRawRtv_)) return false;
        if (!makeTex(flowW_, flowH_, DXGI_FORMAT_R16G16_FLOAT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET,
                     D3D11_USAGE_DEFAULT, 0, &flowSmoothTex_, &flowSmoothSrv_, &flowSmoothRtv_)) return false;

        // Tiny 16x9 luma target + CPU staging buffer (144 bytes!) for duplicate-frame & scene-cut detection
        if (!makeTex(16, 9, DXGI_FORMAT_R8_UNORM, D3D11_BIND_RENDER_TARGET,
                     D3D11_USAGE_DEFAULT, 0, &diffGpuTex_, nullptr, &diffGpuRtv_)) return false;
        if (!makeTex(16, 9, DXGI_FORMAT_R8_UNORM, 0,
                     D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ, &diffStageTex_, nullptr, nullptr)) return false;
        // Neural frame upload texture (BGRA, sampled by the bake pass)
        if (!makeTex(w, h, DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_BIND_SHADER_RESOURCE,
                     D3D11_USAGE_DEFAULT, 0, &neuralTex_, &neuralSrv_, nullptr)) return false;
        // CPU readback of real frames for the neural (RIFE) engine
        if (!makeTex(w, h, DXGI_FORMAT_B8G8R8A8_UNORM, 0,
                     D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ, &readbackTex_, nullptr, nullptr)) return false;
        neuralPrevValid_ = false;

        texW_ = w;
        texH_ = h;
        telemetry_.sourceWidth = w;
        telemetry_.sourceHeight = h;
        hasPrevUnique_ = false;
        hasCurrUnique_ = false;
        prevLuma16x9Valid_ = false;
        return true;
    }

    void ReleaseFrameResources() {
        auto rel = [](auto*& p) { if (p) { p->Release(); p = nullptr; } };
        rel(incomingSrv_); rel(incomingTex_);
        rel(currUniqueSrv_); rel(currUniqueTex_);
        rel(prevUniqueSrv_); rel(prevUniqueTex_);
        rel(outputRtv_); rel(outputSrv_); rel(outputTex_);
        rel(lumaPrevRtv_); rel(lumaPrevSrv_); rel(lumaPrevTex_);
        rel(lumaCurrRtv_); rel(lumaCurrSrv_); rel(lumaCurrTex_);
        rel(flowRawRtv_); rel(flowRawSrv_); rel(flowRawTex_);
        rel(flowSmoothRtv_); rel(flowSmoothSrv_); rel(flowSmoothTex_);
        rel(diffGpuRtv_); rel(diffGpuTex_); rel(diffStageTex_); rel(readbackTex_);
        rel(neuralSrv_); rel(neuralTex_);
        neuralPrevValid_ = false;
        texW_ = texH_ = flowW_ = flowH_ = 0;
    }

    void ReleaseStaticResources() {
        auto rel = [](auto*& p) { if (p) { p->Release(); p = nullptr; } };
        rel(vsFullscreen_);
        rel(psBlit_);
        rel(psLuma_);
        rel(psOpticalFlow_);
        rel(psFlowSmooth_);
        rel(psComposite_);
        rel(cbFlow_);
        rel(cbComposite_);
        rel(smpLinear_);
        rel(smpPoint_);
        rel(rsSolid_);
        rel(bsOpaque_);
    }

    float ComputeIncomingFrameDiff() {
        // Render incomingTex_ -> 16x9 luma texture (<0.02 ms on GTX 1050)
        D3D11_VIEWPORT vp{ 0, 0, 16.0f, 9.0f, 0.0f, 1.0f };
        ctx_->OMSetRenderTargets(1, &diffGpuRtv_, nullptr);
        ctx_->RSSetViewports(1, &vp);
        ctx_->RSSetState(rsSolid_);
        float bf[4] = { 0, 0, 0, 0 };
        ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
        ctx_->IASetInputLayout(nullptr);
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->VSSetShader(vsFullscreen_, nullptr, 0);
        ctx_->PSSetShader(psLuma_, nullptr, 0);
        ctx_->PSSetSamplers(0, 1, &smpLinear_);
        ctx_->PSSetShaderResources(0, 1, &incomingSrv_);
        ctx_->Draw(3, 0);
        ID3D11ShaderResourceView* nullSrv[1] = { nullptr };
        ctx_->PSSetShaderResources(0, 1, nullSrv);

        ctx_->CopyResource(diffStageTex_, diffGpuTex_);
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(ctx_->Map(diffStageTex_, 0, D3D11_MAP_READ, 0, &map))) {
            return 1.0f;
        }
        uint8_t cur[144]{};
        for (int y = 0; y < 9; ++y) {
            std::memcpy(cur + y * 16, static_cast<const uint8_t*>(map.pData) + y * map.RowPitch, 16);
        }
        ctx_->Unmap(diffStageTex_, 0);

        if (!prevLuma16x9Valid_) {
            std::memcpy(prevLuma16x9_, cur, 144);
            prevLuma16x9Valid_ = true;
            return 1.0f;
        }

        int sumDiff = 0;
        for (int i = 0; i < 144; ++i) {
            sumDiff += std::abs(static_cast<int>(cur[i]) - static_cast<int>(prevLuma16x9_[i]));
        }
        float mad = static_cast<float>(sumDiff) / (144.0f * 255.0f);
        if (mad > 0.0022f) {
            std::memcpy(prevLuma16x9_, cur, 144);
        }
        return mad;
    }

    struct alignas(16) FlowConstants {
        float invFlowW;
        float invFlowH;
        float searchRadius; // 4.0 (Ultra-Light), 6.0 (Balanced), 8.0 (High Precision)
        float stepSize;     // 2.0 (Ultra-Light), 2.0 (Balanced), 1.0 (High Precision)
    };

    struct alignas(16) CompositeConstants {
        float invTexW;
        float invTexH;
        float interpT;        // 0.5 = generated mid-frame, 1.0 = real frame
        float fgStrength;     // 0.0 .. 1.0

        float fgHudProtect;   // 1.0 or 0.0
        float splitCompare;   // 1.0 or 0.0
        float splitPos;       // 0.05 .. 0.95
        float reshadeMaster;  // 1.0 or 0.0

        float casStrength;    // 0.0 .. 1.5
        float vibrance;       // -1.0 .. 1.5
        float saturation;     // 0.0 .. 2.0
        float contrast;       // 0.5 .. 1.6

        float brightness;     // -0.35 .. +0.35
        float gammaVal;       // 0.65 .. 1.50
        float temperature;    // -0.50 .. +0.50
        float acesStrength;   // 0.0 .. 1.0

        float vignette;       // 0.0 .. 1.0
        float uvScaleX;       // >1.0 horizontal stretch, <1.0 horizontal squeeze
        float uvScaleY;       // >1.0 vertical stretch, <1.0 vertical squeeze
        float pad2;
    };

    // ---- Neural (RIFE, ONNX Runtime) frame interpolation -------------------------------
    // Loads the selected downloaded model on a worker thread. Retries once per second until
    // the model and runtime files exist; the status line shows what is happening.
    void UpdateNeuralEngine(const RealGta6OverlayConfig& cfg, double t0) {
        const int sel = (cfg.frameGenEnabled && cfg.frameGenModel > 0 && cfg.frameGenModel <= kFgModelCount)
                            ? cfg.frameGenModel : 0;
        if (sel != rifeSel_) {
            rife_.reset();
            neuralPrevValid_ = false;
            rifeSel_ = sel;
            lastNeuralTryMs_ = 0.0;
        }
        if (sel == 0) {
            FgNeuralStatusSet("Neural model: off (Default optical flow)");
            return;
        }
        if (rife_) {
            FgNeuralStatusSet(rife_->Status());
            return;
        }
        if ((t0 - lastNeuralTryMs_) < 1000.0 && lastNeuralTryMs_ > 0.0) return;
        lastNeuralTryMs_ = t0;
        const FgModelInfo& m = kFgModels[sel - 1];
        if (!FgModelDownloader::IsReady(m) || !FgModelDownloader::RuntimeReady()) {
            FgNeuralStatusSet("Neural model not downloaded yet - press Download in the Frame Gen tab");
            return;
        }
        rife_ = std::make_unique<vicebox::RifeWorker>();
        rife_->Start(FgModelDownloader::RuntimeDirPath(), FgModelDownloader::ModelPath(m));
        FgNeuralStatusSet("Neural model: loading...");
    }

    bool NeuralRunning(const RealGta6OverlayConfig& cfg) const {
        return rife_ && cfg.frameGenEnabled && !cfg.fakeFpsEnabled && rife_->Ready() && texW_ > 0 && texH_ > 0;
    }

    // Copies the GPU texture to CPU BGRA (texW_ x texH_).
    bool ReadBackTexture(ID3D11Texture2D* src, std::vector<uint8_t>& dst) {
        ctx_->CopyResource(readbackTex_, src);
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(ctx_->Map(readbackTex_, 0, D3D11_MAP_READ, 0, &m))) return false;
        const size_t rowBytes = static_cast<size_t>(texW_) * 4;
        dst.resize(rowBytes * texH_);
        const uint8_t* srcBytes = static_cast<const uint8_t*>(m.pData);
        for (int y = 0; y < texH_; ++y) {
            std::memcpy(dst.data() + rowBytes * y, srcBytes + static_cast<size_t>(m.RowPitch) * y, rowBytes);
        }
        ctx_->Unmap(readbackTex_, 0);
        return true;
    }

    // Called once per new real frame: sends (previous real frame, new real frame) to the engine.
    void FeedNeuralPair(bool sceneCut) {
        std::vector<uint8_t> curr;
        if (!ReadBackTexture(currUniqueTex_, curr)) { neuralPrevValid_ = false; return; }
        if (neuralPrevValid_ && !sceneCut) {
            neuralVersion_ = rife_->SetPair(std::move(neuralPrev_), std::vector<uint8_t>(curr), texW_, texH_);
        }
        neuralPrev_ = std::move(curr);
        neuralPrevValid_ = true;
    }

    // Uploads the newest finished neural frame into outputTex_. Returns false when none is ready
    // for the current pair (the caller then uses the optical-flow composite).
    bool PresentNeuralResult(const RealGta6OverlayConfig& cfg) {
        bake_ = ComputeStretchLayout(texW_, texH_, texW_, texH_, cfg.aspectStretchMode,
                                     cfg.aspectStretchX, cfg.aspectStretchY, cfg.aspectApplyToRecording);
        std::vector<uint8_t> bgra;
        int w = 0, h = 0;
        float t = 0.0f;
        uint64_t version = 0;
        if (!rife_->TakeResult(bgra, w, h, t, version)) return false;
        if (version != neuralVersion_ || w != texW_ || h != texH_) return false;
        // Upload the neural frame, then bake it into outputTex_ with the same stretch as the
        // Default composite, so neural frames never change size or position against real frames.
        ctx_->UpdateSubresource(neuralTex_, 0, nullptr, bgra.data(), static_cast<UINT>(w * 4), 0);
        CompositeConstants cc{};
        cc.uvScaleX = bake_.bakeX;
        cc.uvScaleY = bake_.bakeY;
        ctx_->UpdateSubresource(cbComposite_, 0, nullptr, &cc, 0, 0);
        D3D11_VIEWPORT vp{ 0, 0, static_cast<float>(texW_), static_cast<float>(texH_), 0.0f, 1.0f };
        ctx_->OMSetRenderTargets(1, &outputRtv_, nullptr);
        ctx_->RSSetViewports(1, &vp);
        ctx_->RSSetState(rsSolid_);
        float bf[4] = { 0, 0, 0, 0 };
        ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
        ctx_->IASetInputLayout(nullptr);
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->VSSetShader(vsFullscreen_, nullptr, 0);
        ctx_->PSSetShader(psBlit_, nullptr, 0);
        ctx_->PSSetConstantBuffers(1, 1, &cbComposite_);
        ctx_->PSSetSamplers(0, 1, &smpLinear_);
        ctx_->PSSetShaderResources(0, 1, &neuralSrv_);
        ctx_->Draw(3, 0);
        ID3D11ShaderResourceView* nullSrv[1] = { nullptr };
        ctx_->PSSetShaderResources(0, 1, nullSrv);
        ++neuralFramesShown_;
        return true;
    }

    void RunOpticalFlowPasses(const RealGta6OverlayConfig& cfg) {
        D3D11_VIEWPORT vp{ 0, 0, static_cast<float>(flowW_), static_cast<float>(flowH_), 0.0f, 1.0f };
        ctx_->RSSetViewports(1, &vp);
        ctx_->RSSetState(rsSolid_);
        float bf[4] = { 0, 0, 0, 0 };
        ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
        ctx_->IASetInputLayout(nullptr);
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->VSSetShader(vsFullscreen_, nullptr, 0);
        ctx_->PSSetSamplers(0, 1, &smpLinear_);

        ID3D11ShaderResourceView* nullSrvs[2] = { nullptr, nullptr };

        // Pass 1a: Luma Prev
        ctx_->OMSetRenderTargets(1, &lumaPrevRtv_, nullptr);
        ctx_->PSSetShader(psLuma_, nullptr, 0);
        ctx_->PSSetShaderResources(0, 1, &prevUniqueSrv_);
        ctx_->Draw(3, 0);
        ctx_->PSSetShaderResources(0, 1, nullSrvs);

        // Pass 1b: Luma Curr
        ctx_->OMSetRenderTargets(1, &lumaCurrRtv_, nullptr);
        ctx_->PSSetShader(psLuma_, nullptr, 0);
        ctx_->PSSetShaderResources(0, 1, &currUniqueSrv_);
        ctx_->Draw(3, 0);
        ctx_->PSSetShaderResources(0, 1, nullSrvs);

        // Pass 2: Coarse-to-Fine Block-Matching SAD Optical Flow
        FlowConstants fc{};
        fc.invFlowW = 1.0f / static_cast<float>(flowW_);
        fc.invFlowH = 1.0f / static_cast<float>(flowH_);
        if (cfg.frameGenQuality == 0) {      // Ultra-Light (GTX 1050 ~0.45ms)
            fc.searchRadius = 4.0f;
            fc.stepSize = 2.0f;
        } else if (cfg.frameGenQuality == 1) { // Balanced (~0.85ms)
            fc.searchRadius = 6.0f;
            fc.stepSize = 2.0f;
        } else {                               // High Precision (~1.35ms)
            fc.searchRadius = 6.0f;
            fc.stepSize = 1.0f;
        }
        ctx_->UpdateSubresource(cbFlow_, 0, nullptr, &fc, 0, 0);

        ID3D11ShaderResourceView* flowInputs[2] = { lumaPrevSrv_, lumaCurrSrv_ };
        ctx_->OMSetRenderTargets(1, &flowRawRtv_, nullptr);
        ctx_->PSSetShader(psOpticalFlow_, nullptr, 0);
        ctx_->PSSetConstantBuffers(0, 1, &cbFlow_);
        ctx_->PSSetShaderResources(0, 2, flowInputs);
        ctx_->Draw(3, 0);
        ctx_->PSSetShaderResources(0, 2, nullSrvs);

        // Pass 3: 3x3 Bilateral/Median Flow Smoother (kills outliers, keeps vehicle/character edges!)
        ctx_->OMSetRenderTargets(1, &flowSmoothRtv_, nullptr);
        ctx_->PSSetShader(psFlowSmooth_, nullptr, 0);
        ctx_->PSSetConstantBuffers(0, 1, &cbFlow_);
        ctx_->PSSetShaderResources(0, 1, &flowRawSrv_);
        ctx_->Draw(3, 0);
        ctx_->PSSetShaderResources(0, 1, nullSrvs);
    }

    void RunCompositeAndReshadePass(const RealGta6OverlayConfig& cfg, float interpT) {
        CompositeConstants cc{};
        cc.invTexW       = 1.0f / static_cast<float>(texW_);
        cc.invTexH       = 1.0f / static_cast<float>(texH_);
        cc.interpT       = interpT;
        cc.fgStrength    = cfg.frameGenEnabled ? cfg.frameGenStrength : 0.0f;
        cc.fgHudProtect  = cfg.frameGenHudProtect ? 1.0f : 0.0f;
        cc.splitCompare  = (cfg.frameGenSplitCompare && (cfg.frameGenEnabled || cfg.reshadeEnabled)) ? 1.0f : 0.0f;
        cc.splitPos      = cfg.frameGenSplitPos;
        cc.reshadeMaster = cfg.reshadeEnabled ? 1.0f : 0.0f;
        cc.casStrength   = (cfg.reshadeEnabled && cfg.fxCasEnabled) ? cfg.fxCasStrength : 0.0f;
        cc.vibrance      = (cfg.reshadeEnabled && cfg.fxVibranceEnabled) ? cfg.fxVibrance : 0.0f;
        cc.saturation    = (cfg.reshadeEnabled && cfg.fxSaturationEnabled) ? cfg.fxSaturation : 1.0f;
        cc.contrast      = (cfg.reshadeEnabled && cfg.fxColorToneEnabled) ? cfg.fxContrast : 1.0f;
        cc.brightness    = (cfg.reshadeEnabled && cfg.fxColorToneEnabled) ? cfg.fxBrightness : 0.0f;
        cc.gammaVal      = (cfg.reshadeEnabled && cfg.fxColorToneEnabled) ? cfg.fxGamma : 1.0f;
        cc.temperature   = (cfg.reshadeEnabled && cfg.fxColorToneEnabled) ? cfg.fxTemperature : 0.0f;
        cc.acesStrength  = (cfg.reshadeEnabled && cfg.fxAcesEnabled) ? cfg.fxAcesStrength : 0.0f;
        cc.vignette      = (cfg.reshadeEnabled && cfg.fxVignetteEnabled) ? cfg.fxVignette : 0.0f;

        // Recording bake (see stretch_layout.h): the MP4 texture gets the same stretch as the window.
        const StretchLayout bake = ComputeStretchLayout(texW_, texH_, texW_, texH_, cfg.aspectStretchMode,
                                                        cfg.aspectStretchX, cfg.aspectStretchY,
                                                        cfg.aspectApplyToRecording);
        cc.uvScaleX = bake.bakeX;
        cc.uvScaleY = bake.bakeY;

        ctx_->UpdateSubresource(cbComposite_, 0, nullptr, &cc, 0, 0);

        D3D11_VIEWPORT vp{ 0, 0, static_cast<float>(texW_), static_cast<float>(texH_), 0.0f, 1.0f };
        ctx_->OMSetRenderTargets(1, &outputRtv_, nullptr);
        ctx_->RSSetViewports(1, &vp);
        ctx_->RSSetState(rsSolid_);
        float bf[4] = { 0, 0, 0, 0 };
        ctx_->OMSetBlendState(bsOpaque_, bf, 0xFFFFFFFF);
        ctx_->IASetInputLayout(nullptr);
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->VSSetShader(vsFullscreen_, nullptr, 0);
        ctx_->PSSetShader(psComposite_, nullptr, 0);
        ctx_->PSSetConstantBuffers(1, 1, &cbComposite_);
        ctx_->PSSetSamplers(0, 1, &smpLinear_);

        ID3D11ShaderResourceView* srvs[3] = {
            hasPrevUnique_ ? prevUniqueSrv_ : currUniqueSrv_,
            currUniqueSrv_,
            flowSmoothSrv_
        };
        ctx_->PSSetShaderResources(0, 3, srvs);
        ctx_->Draw(3, 0);

        ID3D11ShaderResourceView* nullSrvs[3] = { nullptr, nullptr, nullptr };
        ctx_->PSSetShaderResources(0, 3, nullSrvs);
    }

    bool CompileShaders() {
        static const char* kShaderSrc = R"HLSL(
struct VSOut {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};

VSOut VSMain(uint id : SV_VertexID) {
    VSOut o;
    o.uv  = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

SamplerState gSmp : register(s0);
Texture2D    gTex0 : register(t0);
Texture2D    gTex1 : register(t1);
Texture2D    gFlow : register(t2);

cbuffer FlowCB : register(b0) {
    float invFlowW;
    float invFlowH;
    float searchRadius;
    float stepSize;
};

cbuffer CompositeCB : register(b1) {
    float invTexW;
    float invTexH;
    float interpT;
    float fgStrength;

    float fgHudProtect;
    float splitCompare;
    float splitPos;
    float reshadeMaster;

    float casStrength;
    float vibrance;
    float saturation;
    float contrast;

    float brightness;
    float gammaVal;
    float temperature;
    float acesStrength;

    float vignette;
    float uvScaleX;
    float uvScaleY;
    float pad2;
};

float4 PSBlit(VSOut i) : SV_Target {
    float sx = max(uvScaleX, 0.1);
    float sy = max(uvScaleY, 0.1);
    float2 suv = (i.uv - 0.5) / float2(sx, sy) + 0.5;
    if (suv.x < 0.0 || suv.x > 1.0 || suv.y < 0.0 || suv.y > 1.0) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    return float4(gTex0.Sample(gSmp, suv).rgb, 1.0);
}

float PSLuma(VSOut i) : SV_Target {
    float3 c = gTex0.Sample(gSmp, i.uv).rgb;
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

// Lightweight 3x3-patch Block-Matching SAD Optical Flow + 1px refinement (GTX 1050 <0.8ms)
float BlockSad(float2 uvPrev, float2 uvCurr, float2 px) {
    float sad = 0.0;
    [unroll] for (int dy = -1; dy <= 1; ++dy) {
        [unroll] for (int dx = -1; dx <= 1; ++dx) {
            float2 off = float2(dx, dy) * px;
            float a = gTex0.SampleLevel(gSmp, uvPrev + off, 0).r;
            float b = gTex1.SampleLevel(gSmp, uvCurr + off, 0).r;
            sad += abs(a - b);
        }
    }
    return sad;
}

float2 PSOpticalFlow(VSOut i) : SV_Target {
    float2 px = float2(invFlowW, invFlowH);
    // Zero-motion preference keeps static HUD, radar, and subtitles locked at (0,0)
    float bestCost = BlockSad(i.uv, i.uv, px) * 0.94;
    float2 bestMv = float2(0.0, 0.0);

    int rad = (int)searchRadius;
    int stp = max(1, (int)stepSize);

    // Coarse search
    for (int y = -rad; y <= rad; y += stp) {
        for (int x = -rad; x <= rad; x += stp) {
            if (x == 0 && y == 0) continue;
            float2 d = float2((float)x, (float)y) * px;
            float cost = BlockSad(i.uv - d * 0.5, i.uv + d * 0.5, px);
            // Slight regularization against noisy long jumps
            cost += (abs((float)x) + abs((float)y)) * 0.0025;
            if (cost < bestCost) {
                bestCost = cost;
                bestMv = d;
            }
        }
    }

    // Fine 1-texel refinement around coarse best when stepSize > 1
    if (stp > 1) {
        float2 coarse = bestMv;
        [unroll] for (int ry = -1; ry <= 1; ++ry) {
            [unroll] for (int rx = -1; rx <= 1; ++rx) {
                if (rx == 0 && ry == 0) continue;
                float2 d = coarse + float2((float)rx, (float)ry) * px;
                float cost = BlockSad(i.uv - d * 0.5, i.uv + d * 0.5, px);
                if (cost < bestCost) {
                    bestCost = cost;
                    bestMv = d;
                }
            }
        }
    }

    return bestMv;
}

// 3x3 edge-preserving bilateral flow smoother
float2 PSFlowSmooth(VSOut i) : SV_Target {
    float2 px = float2(invFlowW, invFlowH);
    float2 center = gTex0.SampleLevel(gSmp, i.uv, 0).rg;
    float2 acc = center * 2.0;
    float  wSum = 2.0;

    [unroll] for (int dy = -1; dy <= 1; ++dy) {
        [unroll] for (int dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dy == 0) continue;
            float2 mv = gTex0.SampleLevel(gSmp, i.uv + float2(dx, dy) * px, 0).rg;
            float dist = length(mv - center) * 60.0;
            float w = exp(-dist * dist);
            acc += mv * w;
            wSum += w;
        }
    }
    return acc / max(wSum, 0.0001);
}

float3 SampleInterpColor(float2 uv, float t, float strength, float hudProt) {
    float3 currRaw = gTex1.SampleLevel(gSmp, uv, 0).rgb;
    if (t >= 0.99 || strength <= 0.001) {
        return currRaw;
    }

    float3 prevRaw = gTex0.SampleLevel(gSmp, uv, 0).rgb;
    float2 mv = gFlow.SampleLevel(gSmp, uv, 0).rg * strength;

    // Static HUD / Minimap / Subtitle protection: zero out motion where pixels didn't change
    if (hudProt > 0.5) {
        float staticDiff = dot(abs(currRaw - prevRaw), float3(0.333, 0.333, 0.333));
        float moveMask = smoothstep(0.018, 0.065, staticDiff);
        mv *= moveMask;
    }

    float2 uvPrev = clamp(uv - mv * t, float2(0.0, 0.0), float2(1.0, 1.0));
    float2 uvCurr = clamp(uv + mv * (1.0 - t), float2(0.0, 0.0), float2(1.0, 1.0));

    float3 warpedPrev = gTex0.SampleLevel(gSmp, uvPrev, 0).rgb;
    float3 warpedCurr = gTex1.SampleLevel(gSmp, uvCurr, 0).rgb;

    // Photometric consistency / disocclusion weight: prevents ghosting around fast moving edges
    float err = dot(abs(warpedPrev - warpedCurr), float3(0.299, 0.587, 0.114));
    float conf = exp(-err * 14.0);
    float3 blended = lerp(warpedPrev, warpedCurr, t);
    return lerp(currRaw, blended, conf);
}

// AMD FidelityFX-style Contrast Adaptive Sharpening (5-tap MIT algorithm)
float3 ApplyCAS(float2 uv, float3 e, float sharp, float t, float fgStr, float hudProt) {
    if (sharp <= 0.001) return e;
    float2 px = float2(invTexW, invTexH);
    float3 b = SampleInterpColor(uv + float2(0.0, -px.y), t, fgStr, hudProt);
    float3 d = SampleInterpColor(uv + float2(-px.x, 0.0), t, fgStr, hudProt);
    float3 f = SampleInterpColor(uv + float2(px.x, 0.0), t, fgStr, hudProt);
    float3 h = SampleInterpColor(uv + float2(0.0, px.y), t, fgStr, hudProt);

    float3 mnRGB = min(min(min(d, e), min(f, b)), h);
    float3 mxRGB = max(max(max(d, e), max(f, b)), h);
    float3 rcpMx = rcp(max(mxRGB, float3(0.0001, 0.0001, 0.0001)));
    float3 amp   = saturate(min(mnRGB, 1.0 - mxRGB) * rcpMx);
    amp = sqrt(amp);

    float peak = -1.0 / lerp(8.0, 5.0, saturate(sharp));
    float3 w = amp * peak;
    float3 rcpW = rcp(1.0 + 4.0 * w);
    float3 outC = saturate((b * w + d * w + f * w + h * w + e) * rcpW);
    return lerp(e, outC, saturate(sharp));
}

float3 ACESFilm(float3 x) {
    float a = 2.51;
    float b = 0.03;
    float c = 2.43;
    float d = 0.59;
    float e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

float4 PSComposite(VSOut i) : SV_Target {
    // Split-screen before/after mode (Left = Raw 30 FPS Stock, Right = 60 FPS FG + ReShade FX)
    bool leftRawSide = (splitCompare > 0.5 && i.uv.x < splitPos);
    if (splitCompare > 0.5 && abs(i.uv.x - splitPos) < invTexW * 1.6) {
        return float4(0.0, 0.92, 1.0, 1.0); // Crisp Vice Cyan divider line
    }

    float sx = max(uvScaleX, 0.1);
    float sy = max(uvScaleY, 0.1);
    float2 suv = (i.uv - 0.5) / float2(sx, sy) + 0.5;
    if (suv.x < 0.0 || suv.x > 1.0 || suv.y < 0.0 || suv.y > 1.0) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }

    float useT   = leftRawSide ? 1.0 : interpT;
    float useFg  = leftRawSide ? 0.0 : fgStrength;
    float3 col   = SampleInterpColor(suv, useT, useFg, fgHudProtect);

    if (!leftRawSide && reshadeMaster > 0.5) {
        // 1. AMD FidelityFX CAS Contrast Adaptive Sharpening
        if (casStrength > 0.001) {
            col = ApplyCAS(suv, col, casStrength, useT, useFg, fgHudProtect);
        }

        // 2. Brightness, Contrast & Gamma
        col = saturate((col - 0.5) * contrast + 0.5 + brightness);
        if (abs(gammaVal - 1.0) > 0.005) {
            col = pow(max(col, float3(0.0001, 0.0001, 0.0001)), gammaVal);
        }

        // 3. Color Temperature (Warm Vice Sunset <-> Cool Miami Night)
        if (abs(temperature) > 0.005) {
            col.r = saturate(col.r * (1.0 + temperature * 0.24));
            col.g = saturate(col.g * (1.0 + temperature * 0.04));
            col.b = saturate(col.b * (1.0 - temperature * 0.22));
        }

        // 4. SweetFX / ReShade Digital Vibrance (boosts muted colors without clipping neons!)
        if (abs(vibrance) > 0.005) {
            float luma = dot(col, float3(0.2126, 0.7152, 0.0722));
            float maxC = max(col.r, max(col.g, col.b));
            float minC = min(col.r, min(col.g, col.b));
            float sat  = maxC - minC;
            float amt  = vibrance * (1.0 - sat);
            col = saturate(lerp(float3(luma, luma, luma), col, 1.0 + amt));
        }

        // 5. Rec.709 Color Saturation
        if (abs(saturation - 1.0) > 0.005) {
            float luma = dot(col, float3(0.2126, 0.7152, 0.0722));
            col = saturate(lerp(float3(luma, luma, luma), col, saturation));
        }

        // 6. ACES Filmic Tonemap + Vice Neon Highlight Pop
        if (acesStrength > 0.005) {
            float3 filmed = ACESFilm(col * 1.18);
            col = lerp(col, filmed, acesStrength);
        }

        // 7. Cinematic Vignette
        if (vignette > 0.005) {
            float2 d = (i.uv - 0.5) * float2(1.45, 1.15);
            float v = 1.0 - saturate(dot(d, d) * vignette * 1.25);
            col *= v;
        }
    }

    return float4(saturate(col), 1.0);
}
)HLSL";

        auto compile = [&](const char* entry, const char* target, ID3DBlob** blob) -> bool {
            ID3DBlob* errBlob = nullptr;
            HRESULT hr = D3DCompile(kShaderSrc, std::strlen(kShaderSrc), "vicebox_fg_reshade.hlsl",
                                    nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                                    blob, &errBlob);
            if (errBlob) errBlob->Release();
            return SUCCEEDED(hr) && *blob != nullptr;
        };

        ID3DBlob* b = nullptr;
        if (!compile("VSMain", "vs_5_0", &b)) return false;
        HRESULT hr = device_->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &vsFullscreen_);
        b->Release();
        if (FAILED(hr)) return false;

        auto makePs = [&](const char* entry, ID3D11PixelShader** outPs) -> bool {
            ID3DBlob* pb = nullptr;
            if (!compile(entry, "ps_5_0", &pb)) return false;
            HRESULT h = device_->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, outPs);
            pb->Release();
            return SUCCEEDED(h);
        };

        if (!makePs("PSBlit", &psBlit_)) return false;
        if (!makePs("PSLuma", &psLuma_)) return false;
        if (!makePs("PSOpticalFlow", &psOpticalFlow_)) return false;
        if (!makePs("PSFlowSmooth", &psFlowSmooth_)) return false;
        if (!makePs("PSComposite", &psComposite_)) return false;
        return true;
    }

    bool CreateStaticStates() {
        D3D11_BUFFER_DESC bd{};
        bd.Usage = D3D11_USAGE_DEFAULT;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.ByteWidth = sizeof(FlowConstants);
        if (FAILED(device_->CreateBuffer(&bd, nullptr, &cbFlow_))) return false;
        bd.ByteWidth = sizeof(CompositeConstants);
        if (FAILED(device_->CreateBuffer(&bd, nullptr, &cbComposite_))) return false;

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device_->CreateSamplerState(&sd, &smpLinear_))) return false;
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        if (FAILED(device_->CreateSamplerState(&sd, &smpPoint_))) return false;

        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        if (FAILED(device_->CreateRasterizerState(&rd, &rsSolid_))) return false;

        D3D11_BLEND_DESC bld{};
        bld.RenderTarget[0].BlendEnable = FALSE;
        bld.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(device_->CreateBlendState(&bld, &bsOpaque_))) return false;
        return true;
    }

    ID3D11Device*        device_ = nullptr;
    ID3D11DeviceContext* ctx_    = nullptr;
    HWND                 targetHwnd_ = nullptr;

    // WGC runtime + objects
    HMODULE hCombase_ = nullptr;
    PfnRoGetActivationFactory pRoGetActivationFactory_ = nullptr;
    PfnWindowsCreateStringReference pWindowsCreateStringRef_ = nullptr;
    PfnCreateDirect3D11DeviceFromDXGIDevice pCreateDirect3D11Device_ = nullptr;

    ABI::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice* wgcDevice_ = nullptr;
    ABI::Windows::Graphics::Capture::IGraphicsCaptureItem*          wgcItem_ = nullptr;
    ABI::Windows::Graphics::Capture::IDirect3D11CaptureFramePool*   wgcFramePool_ = nullptr;
    ABI::Windows::Graphics::Capture::IGraphicsCaptureSession*       wgcSession_ = nullptr;
    ABI::Windows::Graphics::SizeInt32                               wgcPoolSize_{};

    // Fallback PrintWindow DIB
    HDC     pwDc_     = nullptr;
    HBITMAP pwBitmap_ = nullptr;
    void*   pwBits_   = nullptr;
    int     pwW_ = 0, pwH_ = 0;

    // D3D11 shaders & states
    ID3D11VertexShader* vsFullscreen_  = nullptr;
    ID3D11PixelShader*  psBlit_        = nullptr;
    ID3D11PixelShader*  psLuma_        = nullptr;
    ID3D11PixelShader*  psOpticalFlow_ = nullptr;
    ID3D11PixelShader*  psFlowSmooth_  = nullptr;
    ID3D11PixelShader*  psComposite_   = nullptr;
    ID3D11Buffer*       cbFlow_        = nullptr;
    ID3D11Buffer*       cbComposite_   = nullptr;
    ID3D11SamplerState* smpLinear_     = nullptr;
    ID3D11SamplerState* smpPoint_      = nullptr;
    ID3D11RasterizerState* rsSolid_    = nullptr;
    ID3D11BlendState*   bsOpaque_      = nullptr;

    // Per-resolution textures
    int texW_ = 0, texH_ = 0, flowW_ = 0, flowH_ = 0;
    ID3D11Texture2D*          incomingTex_   = nullptr;
    ID3D11ShaderResourceView* incomingSrv_   = nullptr;
    ID3D11Texture2D*          currUniqueTex_ = nullptr;
    ID3D11ShaderResourceView* currUniqueSrv_ = nullptr;
    ID3D11Texture2D*          prevUniqueTex_ = nullptr;
    ID3D11ShaderResourceView* prevUniqueSrv_ = nullptr;
    ID3D11Texture2D*          outputTex_     = nullptr;
    ID3D11ShaderResourceView* outputSrv_     = nullptr;
    ID3D11RenderTargetView*   outputRtv_     = nullptr;

    ID3D11Texture2D*          lumaPrevTex_   = nullptr;
    ID3D11ShaderResourceView* lumaPrevSrv_   = nullptr;
    ID3D11RenderTargetView*   lumaPrevRtv_   = nullptr;
    ID3D11Texture2D*          lumaCurrTex_   = nullptr;
    ID3D11ShaderResourceView* lumaCurrSrv_   = nullptr;
    ID3D11RenderTargetView*   lumaCurrRtv_   = nullptr;
    ID3D11Texture2D*          flowRawTex_    = nullptr;
    ID3D11ShaderResourceView* flowRawSrv_    = nullptr;
    ID3D11RenderTargetView*   flowRawRtv_    = nullptr;
    ID3D11Texture2D*          flowSmoothTex_ = nullptr;
    ID3D11ShaderResourceView* flowSmoothSrv_ = nullptr;
    ID3D11RenderTargetView*   flowSmoothRtv_ = nullptr;

    ID3D11Texture2D*        diffGpuTex_   = nullptr;
    ID3D11RenderTargetView* diffGpuRtv_   = nullptr;
    ID3D11Texture2D*        diffStageTex_ = nullptr;
    uint8_t prevLuma16x9_[144]{};
    bool    prevLuma16x9Valid_ = false;

    // Pacing state
    bool     hasPrevUnique_       = false;
    bool     hasCurrUnique_       = false;
    bool     hasDisplayedFrame_   = false;
    bool     pendingMidFrame_     = false;
    bool     lastSceneCut_        = false;
    double   lastUniqueMs_        = 0.0;
    double   avgUniquePeriodMs_   = 33.333;
    double   lastFakePaceMs_      = 0.0;
    double   lastFgPresentMs_     = 0.0;   // Last presented frame-gen output (target FPS pacer)
    double   lastOutputFpsTickMs_ = 0.0;
    int      outputFramesInWindow_ = 0;
    int      uniqueFramesInWindow_ = 0;
    uint64_t uniqueFrameCount_     = 0;
    uint64_t generatedFrameCount_  = 0;
    uint64_t outputFrameCount_     = 0;
    int      wgcRetryCount_        = 0;
    double   lastWgcRetryMs_       = 0.0;
    double   lastPwPollMs_         = 0.0;
    std::string lastWgcDiag_;

    CompositorTelemetry telemetry_;

    // Neural RIFE engine state (render-thread side)
    std::unique_ptr<vicebox::RifeWorker> rife_;
    int                       rifeSel_        = 0;
    double                    lastNeuralTryMs_ = 0.0;
    ID3D11Texture2D*          readbackTex_    = nullptr;
    ID3D11Texture2D*          neuralTex_      = nullptr;
    ID3D11ShaderResourceView* neuralSrv_      = nullptr;
    StretchLayout             bake_{};
    std::vector<uint8_t>      neuralPrev_;
    bool                      neuralPrevValid_ = false;
    uint64_t                  neuralVersion_  = 0;
    uint64_t                  neuralFramesShown_ = 0;
};

} // namespace vicebox

#endif // _WIN32
