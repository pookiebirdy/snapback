// clip_worker.cpp — C++20, Windows 10/11 x64. High-res paced DXGI/WGC + HW async codec + lock-free ring worker.
#include "clip_engine.hpp"
#include "audio_loopback.hpp"
#include "gpu_nv12.hpp"
#include "mf_encode.hpp"
#include "wgc_capture.hpp"
#include "window_enum.hpp"

#include <d3d11.h>
#include <d3d10.h>
#include <mfapi.h>
#include <psapi.h>
#include <winrt/base.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>

namespace snapback {
namespace {

void computeSize(uint32_t sw, uint32_t sh, int preset, uint32_t& ow, uint32_t& oh) {
    const uint32_t maxH = (preset == 2) ? 720u : (preset == 1 ? 1080u : sh);
    if (sh > maxH && maxH >= 360u) { oh = maxH & ~1u; ow = static_cast<uint32_t>(static_cast<double>(sw) * oh / std::max(1u, sh)) & ~1u; }
    else { ow = sw & ~1u; oh = sh & ~1u; }
    ow = std::max(64u, ow); oh = std::max(64u, oh);
}
double readProcessWsMb() { PROCESS_MEMORY_COUNTERS p{}; return GetProcessMemoryInfo(GetCurrentProcess(), &p, sizeof(p)) ? p.WorkingSetSize / 1048576.0 : 0.0; }

void waitHighRes(HANDLE timer, int64_t wait100ns) {
    if (wait100ns <= 2000LL) return;
    if (timer) {
        LARGE_INTEGER due{}; due.QuadPart = -wait100ns;
        if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) { WaitForSingleObject(timer, 100); return; }
    }
    std::this_thread::sleep_for(std::chrono::microseconds(wait100ns / 10));
}

} // namespace

void ClipEngine::workerMain() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    MFStartup(MF_VERSION);
    HANDLE hiTimer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    Microsoft::WRL::ComPtr<ID3D11Device> dev; Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
    GpuNv12Converter nv12; WgcCapturer wgc; AudioCapturer aud; MfVideoEncoder vEnc; MfAudioEncoder aEnc, gEnc, mEnc;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> lastTex;
    uint64_t activeHwnd = 0, seenCfgGen = 0; uint32_t activeAudPid = 0, srcW = 0, srcH = 0, encW = 0, encH = 0;
    int activeFps = 0, activeBps = 0, activeDur = 0, activeCodec = -1, activeQual = -1;
    bool activeDisk = true, activeAudOn = false, activeProcOnly = false, activeMic = false, activeSep = false, activeHideBorder = true, hasFrame = false;
    std::wstring activeMicId; ULONGLONG lastPoll = 0, lastMemPoll = 0, retryAfterMs = 0, retryBackoff = 300, lastFreshMs = 0, fgStallSinceMs = 0;
    int64_t activePts = 0, lastEncPts = -100000000LL, audPts = 0, gamePts = 0, micPts = 0; double wsMb = readProcessWsMb();
    size_t lastVHdrSz = 0, lastAHdrSz = 0;
    AppSettings cfg{}; std::vector<uint64_t> selHwnds; std::vector<WindowEntry> localWins;
    auto lastTick = std::chrono::steady_clock::now(), nextFrameDue = lastTick;
    std::vector<uint8_t> nv12Buf; std::vector<int16_t> pcmBuf, gameBuf, micBuf; std::vector<EncodedPacket> pkts;

    while (!stop_.load()) {
        if (const uint64_t g = cfgGen_.load(std::memory_order_relaxed); g != seenCfgGen) {
            std::lock_guard<std::mutex> lk(cfgMtx_); cfg = cfg_; selHwnds = selectedHwnds_; seenCfgGen = g;
        }
        const ULONGLONG nowMs = GetTickCount64();
        const bool uiVis = uiVisible_.load(std::memory_order_relaxed);
        const bool needAutoPoll = !cfg.clip.onlySelectedWindows || cfg.clip.autoDetectGame ||
                                  !selHwnds.empty() || !cfg.clip.pinnedExes.empty();
        if (uiVis && nowMs - lastMemPoll >= 1500ULL) { lastMemPoll = nowMs; wsMb = readProcessWsMb(); }

        if (!uiVis && !needAutoPoll && activeHwnd == 0) {
            if (!localWins.empty()) {
                localWins.clear();
                { std::lock_guard<std::mutex> wl(windowsMtx_); windows_.clear(); }
                windowsGen_.fetch_add(1, std::memory_order_relaxed);
            }
            capturingActive_.store(false, std::memory_order_relaxed);
            waitHighRes(hiTimer, 2500000LL);
            continue;
        }

        const ULONGLONG pollMs = (activeHwnd != 0 && wgc.isAlive()) ? 1500ULL : (uiVis ? 1000ULL : 1500ULL);
        if (forceWinRefresh_.exchange(false) || nowMs - lastPoll >= pollMs) {
            lastPoll = nowMs;
            auto freshWins = winenum::enumerateWindows(cfg.clip.pinnedExes, selHwnds);
            localWins = freshWins;
            { std::lock_guard<std::mutex> wl(windowsMtx_); windows_ = std::move(freshWins); }
            windowsGen_.fetch_add(1, std::memory_order_relaxed);
        }

        WindowEntry target{};
        const bool hasTarget = winenum::pickTargetWindow(localWins, cfg.clip.onlySelectedWindows, cfg.clip.onlyWhenFocused, target, cfg.clip.autoDetectGame);
        if (!hasTarget) {
            if (activeHwnd != 0 || dev) {
                wgc.stop(); aud.stop(); vEnc.shutdown(); aEnc.shutdown(); gEnc.shutdown(); mEnc.shutdown(); nv12.shutdown();
                ramRing_.clear(); diskRing_.clear(); lastTex.Reset(); ctx.Reset(); dev.Reset(); activeHwnd = 0; activeAudPid = 0;
                encW = encH = 0; activeDur = 0; activeCodec = -1; hasFrame = false; lastVHdrSz = lastAHdrSz = 0; retryBackoff = 300;
                std::vector<uint8_t>().swap(nv12Buf); std::vector<int16_t>().swap(pcmBuf); std::vector<int16_t>().swap(gameBuf); std::vector<int16_t>().swap(micBuf); std::vector<EncodedPacket>().swap(pkts);
            }
            capturingActive_.store(false, std::memory_order_relaxed);
            {
                std::lock_guard<std::mutex> sl(telemetryMtx_);
                telemetry_.capturing = telemetry_.armed = telemetry_.pausedOccluded = false; telemetry_.armedHwnd = 0; telemetry_.armedPid = 0;
                telemetry_.diskRingActive = cfg.clip.useDiskRing; telemetry_.processWsMb = wsMb; telemetry_.armedDisplay.clear();
                telemetry_.armedTitle = cfg.clip.onlySelectedWindows ? L"No selected game window" : L"Waiting for window";
                telemetry_.statusLine = L"Idle · 0 buffered"; telemetry_.bufferedSec = 0.0; telemetry_.ringMegabytes = 0.0;
            }
            waitHighRes(hiTimer, 1000000LL); continue;
        }

        HWND tHwnd = reinterpret_cast<HWND>(target.hwndValue);
        if (IsIconic(tHwnd)) { waitHighRes(hiTimer, 1000000LL); continue; }
        if (!dev) {
            const D3D_FEATURE_LEVEL lv[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};
            D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, lv, 2, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
            if (!dev) D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, lv, 2, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
            if (dev) {
                Microsoft::WRL::ComPtr<ID3D10Multithread> mt;
                if (SUCCEEDED(dev.As(&mt)) && mt) mt->SetMultithreadProtected(TRUE);
                nv12.init(dev.Get(), ctx.Get());
            }
        }
        if (activeHwnd != target.hwndValue || activeHideBorder != cfg.clip.hideCaptureBorder || !wgc.isAlive()) {
            if (nowMs < retryAfterMs && activeHwnd == target.hwndValue) { waitHighRes(hiTimer, 600000LL); continue; }
            wgc.stop(); lastTex.Reset(); ramRing_.clear(); diskRing_.clear(); hasFrame = false; lastVHdrSz = lastAHdrSz = 0;
            activeHideBorder = cfg.clip.hideCaptureBorder;
            if (wgc.start(dev.Get(), tHwnd, cfg.clip.captureCursor, cfg.clip.hideCaptureBorder)) {
                activeHwnd = target.hwndValue; srcW = static_cast<uint32_t>(target.width); srcH = static_cast<uint32_t>(target.height);
                activePts = audPts = gamePts = micPts = 0; lastEncPts = -100000000LL; encW = encH = 0; retryBackoff = 300;
                lastFreshMs = nowMs; fgStallSinceMs = 0;
                lastTick = nextFrameDue = std::chrono::steady_clock::now();
            } else {
                activeHwnd = target.hwndValue; retryAfterMs = nowMs + retryBackoff;
                retryBackoff = std::min<ULONGLONG>(2000ULL, retryBackoff * 2ULL);
                waitHighRes(hiTimer, 600000LL); continue;
            }
        }

        const int fps = (cfg.clip.fps == 30) ? 30 : 60, bps = cfg.clip.bitrateMbps * 1000000;
        const int dur = std::clamp(cfg.clip.durationSec, 5, 1200);
        uint32_t tw = 0, th = 0; Microsoft::WRL::ComPtr<ID3D11Texture2D> fresh;
        const bool gotFresh = wgc.pollLatestFrame(fresh, tw, th);
        // Hybrid Exclusive-Fullscreen failover: if WGC yields zero frames for >1.6s while game is foreground, switch to GPU DXGI Desktop Duplication
        if (gotFresh) {
            lastFreshMs = nowMs; fgStallSinceMs = 0;
        } else if (!wgc.usingDxgi() && GetForegroundWindow() == tHwnd) {
            if (fgStallSinceMs == 0) fgStallSinceMs = nowMs;
            else if (nowMs - fgStallSinceMs >= 1600ULL && nowMs - lastFreshMs >= 1600ULL) {
                if (wgc.switchToDxgiFallback(dev.Get(), tHwnd)) { lastFreshMs = nowMs; fgStallSinceMs = 0; }
            }
        } else {
            fgStallSinceMs = 0;
        }
        const auto nowTick = std::chrono::steady_clock::now();
        if (wgc.isOccluded()) {
            lastTick = nextFrameDue = nowTick;
            if (activeAudOn || activeMic) aud.drainPcm(pcmBuf, gameBuf, micBuf, activeSep, 0.f, 0.f);
            const double bSec = activeDisk ? diskRing_.bufferedSeconds() : ramRing_.bufferedSeconds();
            const double rMb = (activeDisk ? diskRing_.ramBytes() : ramRing_.totalBytes()) / 1048576.0;
            {
                std::lock_guard<std::mutex> sl(telemetryMtx_);
                telemetry_.armed = true; telemetry_.capturing = false; telemetry_.pausedOccluded = true; telemetry_.diskRingActive = activeDisk;
                telemetry_.armedHwnd = target.hwndValue; telemetry_.armedPid = target.pid; telemetry_.armedTitle = target.title;
                telemetry_.armedExe = target.exeName; telemetry_.armedDisplay = target.displayName; telemetry_.processWsMb = wsMb;
                telemetry_.bufferedSec = bSec; telemetry_.ringMegabytes = rMb; telemetry_.statusLine = L"Paused · window covered";
            }
            waitHighRes(hiTimer, 400000LL); continue;
        }
        if (gotFresh) { lastTex = fresh; srcW = tw; srcH = th; hasFrame = true; }
        const int64_t dt100 = std::clamp<int64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(nowTick - lastTick).count() / 100, 0LL, 2500000LL);
        lastTick = nowTick;
        if (hasFrame) activePts += dt100;

        uint32_t wantW = 0, wantH = 0; computeSize(std::max(64u, srcW), std::max(64u, srcH), cfg.clip.resPreset, wantW, wantH);
        const bool modeChanged = (activeDisk != cfg.clip.useDiskRing);
        if (wantW != encW || wantH != encH || fps != activeFps || bps != activeBps ||
            activeCodec != cfg.clip.codecPref || activeQual != cfg.clip.qualityPreset || modeChanged) {
            encW = wantW; encH = wantH; activeFps = fps; activeBps = bps; activeDur = dur;
            activeCodec = cfg.clip.codecPref; activeQual = cfg.clip.qualityPreset; activeDisk = cfg.clip.useDiskRing;
            vEnc.init(encW, encH, static_cast<uint32_t>(fps), static_cast<uint32_t>(bps), activeCodec, activeQual, dev.Get());
            ramRing_.clear(); diskRing_.clear(); activePts = audPts = gamePts = micPts = 0; lastEncPts = -100000000LL; lastVHdrSz = lastAHdrSz = 0;
            const size_t ramCap = std::clamp(static_cast<size_t>(dur + 3) * (static_cast<size_t>(bps) / 8ULL + 32768ULL), 12ULL << 20, 192ULL << 20);
            if (activeDisk) diskRing_.configure(dur + 2, 2ULL << 30, vEnc.codec(), encW, encH, static_cast<uint32_t>(fps), static_cast<uint32_t>(bps));
            else ramRing_.configure(dur + 2, ramCap, vEnc.codec(), encW, encH, static_cast<uint32_t>(fps), static_cast<uint32_t>(bps));
        } else if (dur != activeDur) {
            activeDur = dur;
            if (activeDisk) diskRing_.configure(dur + 2, 2ULL << 30, vEnc.codec(), encW, encH, static_cast<uint32_t>(fps), static_cast<uint32_t>(bps));
            else ramRing_.configure(dur + 2, 192ULL << 20, vEnc.codec(), encW, encH, static_cast<uint32_t>(fps), static_cast<uint32_t>(bps));
        }
        if (activeAudPid != target.pid || activeAudOn != cfg.audio.captureGameAudio || activeProcOnly != cfg.audio.processLoopbackOnly ||
            activeMic != cfg.audio.captureMic || activeSep != cfg.audio.separateAudioTracks || activeMicId != cfg.audio.micDeviceId) {
            activeAudPid = target.pid; activeAudOn = cfg.audio.captureGameAudio; activeProcOnly = cfg.audio.processLoopbackOnly;
            activeMic = cfg.audio.captureMic; activeSep = cfg.audio.separateAudioTracks; activeMicId = cfg.audio.micDeviceId;
            if (activeAudOn || activeMic) {
                aud.start(target.pid, activeAudOn, activeProcOnly, activeMic, activeMicId); aEnc.init(48000, 2, 24000);
                if (activeSep && activeAudOn && aud.hasMic()) { gEnc.init(48000, 2, 24000); mEnc.init(48000, 2, 24000); }
                else { gEnc.shutdown(); mEnc.shutdown(); }
            } else { aud.stop(); aEnc.shutdown(); gEnc.shutdown(); mEnc.shutdown(); }
            lastAHdrSz = 0;
        }
        const int64_t step100 = 10000000LL / fps; bool nearlyStatic = false;
        const bool needHeartbeat = (lastEncPts < 0) || ((activePts - lastEncPts) >= 2500000LL);
        if (hasFrame && lastTex && (gotFresh || needHeartbeat)) {
            int64_t encPts = activePts;
            if (lastEncPts >= 0 && encPts <= lastEncPts) encPts = lastEncPts + 10000LL;
            const int64_t encDur = (lastEncPts >= 0) ? std::clamp<int64_t>(encPts - lastEncPts, step100, 5000000LL) : step100;
            bool encoded = false;
            if (vEnc.isZeroCopyGpu()) {
                ID3D11Texture2D* gpuNv12 = nullptr;
                if (nv12.convertToGpuNv12(lastTex.Get(), encW, encH, gpuNv12, nearlyStatic, cfg.clip.adaptiveIdleSkip)) {
                    const bool skipIdle = cfg.clip.adaptiveIdleSkip && nearlyStatic && !needHeartbeat;
                    if (skipIdle) { encoded = true; }
                    else {
                        pkts.clear();
                        if (vEnc.encodeD3D11Nv12(gpuNv12, encPts, encDur, pkts)) {
                            for (auto& p : pkts) activeDisk ? diskRing_.pushVideo(std::move(p)) : ramRing_.pushVideo(std::move(p));
                            lastEncPts = encPts; encoded = true;
                        } else {
                            vEnc.disableZeroCopyGpu();
                        }
                    }
                }
            }
            if (!encoded && nv12.convert(lastTex.Get(), encW, encH, nv12Buf, nearlyStatic)) {
                const bool skipIdle = cfg.clip.adaptiveIdleSkip && nearlyStatic && !needHeartbeat;
                if (!skipIdle) {
                    pkts.clear();
                    if (vEnc.encodeNv12(nv12Buf.data(), nv12Buf.size(), encPts, encDur, pkts)) {
                        for (auto& p : pkts) activeDisk ? diskRing_.pushVideo(std::move(p)) : ramRing_.pushVideo(std::move(p));
                        lastEncPts = encPts;
                    }
                }
            }
        }
        if ((activeAudOn || activeMic) && hasFrame && lastEncPts >= 0) {
            aud.drainPcm(pcmBuf, gameBuf, micBuf, activeSep, cfg.audio.gameVolume, cfg.audio.micVolume);
            if (!pcmBuf.empty()) {
                if (activePts > audPts + 2000000LL) audPts = activePts;
                pkts.clear();
                if (aEnc.encodePcm(pcmBuf.data(), pcmBuf.size() / 2, audPts, pkts))
                    for (auto& p : pkts) activeDisk ? diskRing_.pushAudio(std::move(p)) : ramRing_.pushAudio(std::move(p));
                audPts += static_cast<int64_t>(pcmBuf.size() / 2) * 10000000LL / 48000;
            }
            if (activeSep && !gameBuf.empty()) {
                if (gEnc.asc().empty()) gEnc.init(48000, 2, 24000);
                if (activePts > gamePts + 2000000LL) gamePts = activePts;
                pkts.clear();
                if (gEnc.encodePcm(gameBuf.data(), gameBuf.size() / 2, gamePts, pkts))
                    for (auto& p : pkts) activeDisk ? diskRing_.pushGameAudio(std::move(p)) : ramRing_.pushGameAudio(std::move(p));
                gamePts += static_cast<int64_t>(gameBuf.size() / 2) * 10000000LL / 48000;
            }
            if (activeSep && !micBuf.empty()) {
                if (mEnc.asc().empty()) mEnc.init(48000, 2, 24000);
                if (activePts > micPts + 2000000LL) micPts = activePts;
                pkts.clear();
                if (mEnc.encodePcm(micBuf.data(), micBuf.size() / 2, micPts, pkts))
                    for (auto& p : pkts) activeDisk ? diskRing_.pushMicAudio(std::move(p)) : ramRing_.pushMicAudio(std::move(p));
                micPts += static_cast<int64_t>(micBuf.size() / 2) * 10000000LL / 48000;
            }
        } else if (activeAudOn || activeMic) { aud.drainPcm(pcmBuf, gameBuf, micBuf, activeSep, 0.f, 0.f); }

        if (vEnc.videoHeader().size() != lastVHdrSz || aEnc.asc().size() != lastAHdrSz) {
            lastVHdrSz = vEnc.videoHeader().size(); lastAHdrSz = aEnc.asc().size();
            if (activeDisk) diskRing_.setHeaders(vEnc.videoHeader(), aEnc.asc());
            else ramRing_.setHeaders(vEnc.videoHeader(), aEnc.asc());
        }

        capturingActive_.store(hasFrame, std::memory_order_relaxed);
        const double bSec = activeDisk ? diskRing_.bufferedSeconds() : ramRing_.bufferedSeconds();
        const double rMb = (activeDisk ? diskRing_.ramBytes() : ramRing_.totalBytes()) / 1048576.0;
        {
            std::lock_guard<std::mutex> sl(telemetryMtx_);
            telemetry_.armed = true; telemetry_.capturing = hasFrame; telemetry_.pausedOccluded = false; telemetry_.diskRingActive = activeDisk;
            telemetry_.armedHwnd = target.hwndValue; telemetry_.armedPid = target.pid; telemetry_.codecLabel = vEnc.codecLabel();
            telemetry_.armedTitle = target.title; telemetry_.armedExe = target.exeName;
            telemetry_.armedDisplay = target.displayName.empty() ? target.exeName : target.displayName;
            telemetry_.processWsMb = wsMb; telemetry_.usingProcessAudio = aud.usingProcessLoopback();
            telemetry_.hasMicActive = aud.hasMic(); telemetry_.gameAudioPeak = aud.gamePeak(); telemetry_.micAudioPeak = aud.micPeak();
            telemetry_.encodeW = encW; telemetry_.encodeH = encH; telemetry_.bufferedSec = bSec; telemetry_.ringMegabytes = rMb;
            telemetry_.statusLine = L"Armed · " + telemetry_.armedDisplay + L" · " + vEnc.codecLabel();
        }
        nextFrameDue += std::chrono::nanoseconds(step100 * 100LL);
        const auto afterWork = std::chrono::steady_clock::now();
        if (nextFrameDue < afterWork - std::chrono::milliseconds(50)) nextFrameDue = afterWork;
        const int64_t rem100 = std::chrono::duration_cast<std::chrono::nanoseconds>(nextFrameDue - afterWork).count() / 100;
        if (rem100 > 2000LL) waitHighRes(hiTimer, rem100);
    }
    if (hiTimer) CloseHandle(hiTimer);
    wgc.stop(); aud.stop(); vEnc.shutdown(); aEnc.shutdown(); gEnc.shutdown(); mEnc.shutdown(); nv12.shutdown(); MFShutdown(); winrt::uninit_apartment();
}
} // namespace snapback
