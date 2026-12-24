// clip_worker.cpp — C++20, Windows 10/11 x64. Lazy-GPU DXGI/WGC + WASAPI -> NV12 + HW codec + Disk/RAM ring.
#include "clip_engine.hpp"
#include "audio_loopback.hpp"
#include "gpu_nv12.hpp"
#include "mf_encode.hpp"
#include "wgc_capture.hpp"
#include "window_enum.hpp"

#include <d3d11.h>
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
} // namespace

void ClipEngine::workerMain() {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    MFStartup(MF_VERSION);
    Microsoft::WRL::ComPtr<ID3D11Device> dev; Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
    GpuNv12Converter nv12; WgcCapturer wgc; AudioCapturer aud; MfVideoEncoder vEnc; MfAudioEncoder aEnc, mEnc;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> lastTex;
    uint64_t activeHwnd = 0; uint32_t activeAudPid = 0, srcW = 0, srcH = 0, encW = 0, encH = 0;
    int activeFps = 0, activeBps = 0, activeDur = 0, activeCodec = -1, activeQual = -1;
    bool activeDisk = true, activeAudOn = false, activeProcOnly = false, activeMic = false, activeSep = false, activeHideBorder = true, hasFrame = false;
    std::wstring activeMicId; ULONGLONG lastPoll = 0, lastMemPoll = 0;
    int64_t activePts = 0, lastEncPts = -100000000LL, audPts = 0, micPts = 0; double wsMb = readProcessWsMb();
    auto lastTick = std::chrono::steady_clock::now();
    std::vector<uint8_t> nv12Buf; std::vector<int16_t> pcmBuf, micBuf; std::vector<EncodedPacket> pkts;

    while (!stop_.load()) {
        AppSettings cfg; std::vector<uint64_t> selHwnds;
        { std::lock_guard<std::mutex> lk(cfgMtx_); cfg = cfg_; selHwnds = selectedHwnds_; }
        const ULONGLONG nowMs = GetTickCount64();
        if (nowMs - lastMemPoll >= 1000ULL) { lastMemPoll = nowMs; wsMb = readProcessWsMb(); }

        WindowEntry target{}; bool hasTarget = false;
        if (forceWinRefresh_.exchange(false) || nowMs - lastPoll >= 500ULL) {
            lastPoll = nowMs; auto wins = winenum::enumerateWindows(cfg.clip.pinnedExes, selHwnds);
            hasTarget = winenum::pickTargetWindow(wins, cfg.clip.onlySelectedWindows, cfg.clip.onlyWhenFocused, target, cfg.clip.autoDetectGame);
            std::lock_guard<std::mutex> sl(stateMtx_); windows_ = std::move(wins);
        } else { std::lock_guard<std::mutex> sl(stateMtx_); hasTarget = winenum::pickTargetWindow(windows_, cfg.clip.onlySelectedWindows, cfg.clip.onlyWhenFocused, target, cfg.clip.autoDetectGame); }
        if (!hasTarget) {
            if (activeHwnd != 0 || dev) {
                wgc.stop(); aud.stop(); vEnc.shutdown(); aEnc.shutdown(); mEnc.shutdown(); nv12.shutdown();
                ramRing_.clear(); diskRing_.clear(); lastTex.Reset(); ctx.Reset(); dev.Reset(); activeHwnd = 0; activeAudPid = 0; encW = encH = 0; activeDur = 0; activeCodec = -1; hasFrame = false;
                std::vector<uint8_t>().swap(nv12Buf); std::vector<int16_t>().swap(pcmBuf); std::vector<int16_t>().swap(micBuf); std::vector<EncodedPacket>().swap(pkts);
            }
            {
                std::lock_guard<std::mutex> sl(stateMtx_);
                telemetry_.capturing = telemetry_.armed = telemetry_.pausedOccluded = false; telemetry_.armedHwnd = 0; telemetry_.armedPid = 0; telemetry_.diskRingActive = cfg.clip.useDiskRing; telemetry_.processWsMb = wsMb;
                telemetry_.armedTitle = cfg.clip.onlySelectedWindows ? L"No selected game window" : L"Waiting for window"; telemetry_.statusLine = L"Idle · 0 buffered"; telemetry_.bufferedSec = 0.0; telemetry_.ringMegabytes = 0.0;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100)); continue;
        }
        if (!dev) { const D3D_FEATURE_LEVEL lv[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1}; D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, lv, 2, D3D11_SDK_VERSION, &dev, nullptr, &ctx); nv12.init(dev.Get(), ctx.Get()); }
        if (activeHwnd != target.hwndValue || activeHideBorder != cfg.clip.hideCaptureBorder || !wgc.isAlive()) {
            wgc.stop(); lastTex.Reset(); ramRing_.clear(); diskRing_.clear(); hasFrame = false; activeHideBorder = cfg.clip.hideCaptureBorder;
            if (wgc.start(dev.Get(), reinterpret_cast<HWND>(target.hwndValue), cfg.clip.captureCursor, cfg.clip.hideCaptureBorder)) {
                activeHwnd = target.hwndValue; srcW = static_cast<uint32_t>(target.width); srcH = static_cast<uint32_t>(target.height);
                activePts = audPts = micPts = 0; lastEncPts = -100000000LL; encW = encH = 0; lastTick = std::chrono::steady_clock::now();
            }
        }
        const int fps = (cfg.clip.fps == 30) ? 30 : 60, bps = cfg.clip.bitrateMbps * 1000000;
        const int dur = std::clamp(cfg.clip.durationSec, 5, 1200);
        uint32_t tw = 0, th = 0; Microsoft::WRL::ComPtr<ID3D11Texture2D> fresh;
        const bool gotFresh = wgc.pollLatestFrame(fresh, tw, th);
        const auto nowTick = std::chrono::steady_clock::now();
        if (wgc.isOccluded()) {
            lastTick = nowTick;
            if (activeAudOn || activeMic) aud.drainPcm(pcmBuf, micBuf, activeSep, 0.f, 0.f);
            {
                std::lock_guard<std::mutex> sl(stateMtx_);
                telemetry_.armed = true; telemetry_.capturing = false; telemetry_.pausedOccluded = true; telemetry_.diskRingActive = activeDisk;
                telemetry_.armedHwnd = target.hwndValue; telemetry_.armedPid = target.pid; telemetry_.armedTitle = target.title; telemetry_.armedExe = target.exeName; telemetry_.armedDisplay = target.displayName; telemetry_.processWsMb = wsMb;
                telemetry_.bufferedSec = activeDisk ? diskRing_.bufferedSeconds() : ramRing_.bufferedSeconds();
                telemetry_.ringMegabytes = (activeDisk ? diskRing_.ramBytes() : ramRing_.totalBytes()) / 1048576.0;
                telemetry_.statusLine = L"Paused · window covered";
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(33)); continue;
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
            vEnc.init(encW, encH, static_cast<uint32_t>(fps), static_cast<uint32_t>(bps), activeCodec, activeQual);
            ramRing_.clear(); diskRing_.clear(); activePts = audPts = micPts = 0; lastEncPts = -100000000LL;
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
                if (activeSep && activeAudOn && aud.hasMic()) mEnc.init(48000, 2, 24000); else mEnc.shutdown();
            } else { aud.stop(); aEnc.shutdown(); mEnc.shutdown(); }
        }
        const int64_t step100 = 10000000LL / fps; bool nearlyStatic = false;
        const bool needHeartbeat = (lastEncPts < 0) || ((activePts - lastEncPts) >= 2500000LL);
        if (hasFrame && lastTex && (gotFresh || needHeartbeat) && nv12.convert(lastTex.Get(), encW, encH, nv12Buf, nearlyStatic)) {
            const bool skipIdle = cfg.clip.adaptiveIdleSkip && nearlyStatic && !needHeartbeat;
            if (!skipIdle) {
                int64_t encPts = activePts;
                if (lastEncPts >= 0 && encPts <= lastEncPts) encPts = lastEncPts + 10000LL;
                const int64_t encDur = (lastEncPts >= 0) ? std::clamp<int64_t>(encPts - lastEncPts, step100, 5000000LL) : step100;
                pkts.clear();
                if (vEnc.encodeNv12(nv12Buf.data(), nv12Buf.size(), encPts, encDur, pkts)) {
                    for (auto& p : pkts) activeDisk ? diskRing_.pushVideo(std::move(p)) : ramRing_.pushVideo(std::move(p));
                    lastEncPts = encPts;
                }
            }
        }
        if ((activeAudOn || activeMic) && hasFrame && lastEncPts >= 0) {
            aud.drainPcm(pcmBuf, micBuf, activeSep, cfg.audio.gameVolume, cfg.audio.micVolume);
            if (!pcmBuf.empty()) { if (std::abs(audPts - activePts) > 2000000LL) audPts = activePts; pkts.clear(); if (aEnc.encodePcm(pcmBuf.data(), pcmBuf.size() / 2, audPts, pkts)) for (auto& p : pkts) activeDisk ? diskRing_.pushAudio(std::move(p)) : ramRing_.pushAudio(std::move(p)); audPts += static_cast<int64_t>(pcmBuf.size() / 2) * 10000000LL / 48000; }
            if (activeSep && !micBuf.empty()) { if (std::abs(micPts - activePts) > 2000000LL) micPts = activePts; pkts.clear(); if (mEnc.encodePcm(micBuf.data(), micBuf.size() / 2, micPts, pkts)) for (auto& p : pkts) activeDisk ? diskRing_.pushMicAudio(std::move(p)) : ramRing_.pushMicAudio(std::move(p)); micPts += static_cast<int64_t>(micBuf.size() / 2) * 10000000LL / 48000; }
        } else if (activeAudOn || activeMic) { aud.drainPcm(pcmBuf, micBuf, activeSep, 0.f, 0.f); }
        if (activeDisk) diskRing_.setHeaders(vEnc.videoHeader(), aEnc.asc()); else ramRing_.setHeaders(vEnc.videoHeader(), aEnc.asc());
        {
            std::lock_guard<std::mutex> sl(stateMtx_);
            telemetry_.armed = true; telemetry_.capturing = hasFrame; telemetry_.pausedOccluded = false; telemetry_.diskRingActive = activeDisk;
            telemetry_.armedHwnd = target.hwndValue; telemetry_.armedPid = target.pid; telemetry_.codecLabel = vEnc.codecLabel();
            telemetry_.armedTitle = target.title; telemetry_.armedExe = target.exeName; telemetry_.armedDisplay = target.displayName.empty() ? target.exeName : target.displayName; telemetry_.processWsMb = wsMb;
            telemetry_.usingProcessAudio = aud.usingProcessLoopback(); telemetry_.encodeW = encW; telemetry_.encodeH = encH;
            telemetry_.bufferedSec = activeDisk ? diskRing_.bufferedSeconds() : ramRing_.bufferedSeconds();
            telemetry_.ringMegabytes = (activeDisk ? diskRing_.ramBytes() : ramRing_.totalBytes()) / 1048576.0;
            telemetry_.statusLine = L"Armed · " + telemetry_.armedDisplay + L" · " + vEnc.codecLabel();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1000 / fps));
    }
    wgc.stop(); aud.stop(); vEnc.shutdown(); aEnc.shutdown(); mEnc.shutdown(); nv12.shutdown(); MFShutdown(); winrt::uninit_apartment();
}
} // namespace snapback
