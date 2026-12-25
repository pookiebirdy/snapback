// clip_engine.cpp — C++20, Windows 10/11 x64. Split-lock control API and fully async zero-stall clip save.
#include "clip_engine.hpp"
#include "game_libraries.hpp"
#include "mf_mux.hpp"
#include "mf_trim.hpp"

#include <objbase.h>
#include <algorithm>
#include <chrono>
#include <cmath>

namespace snapback {

void ClipEngine::start(const AppSettings& cfg) {
    stop();
    gamelib::ensureScanned();
    { std::lock_guard<std::mutex> lk(cfgMtx_); cfg_ = cfg; }
    cfgGen_.fetch_add(1, std::memory_order_relaxed);
    stop_.store(false);
    worker_ = std::thread(&ClipEngine::workerMain, this);
}

void ClipEngine::stop() {
    stop_.store(true);
    if (worker_.joinable()) worker_.join();
    while (activeSaves_.load() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    ramRing_.clear();
    diskRing_.clear();
    capturingActive_.store(false, std::memory_order_relaxed);
}

void ClipEngine::updateConfig(const AppSettings& cfg) {
    std::lock_guard<std::mutex> lk(cfgMtx_);
    cfg_ = cfg;
    cfgGen_.fetch_add(1, std::memory_order_relaxed);
}

void ClipEngine::refreshWindowsNow() { gamelib::refreshAsync(); forceWinRefresh_.store(true); }

void ClipEngine::selectOnlyWindow(uint64_t hwndValue) {
    std::lock_guard<std::mutex> lk(cfgMtx_);
    selectedHwnds_.clear();
    if (hwndValue != 0) selectedHwnds_.push_back(hwndValue);
    cfgGen_.fetch_add(1, std::memory_order_relaxed);
    forceWinRefresh_.store(true);
}

void ClipEngine::toggleWindowSelection(uint64_t hwndValue) {
    std::lock_guard<std::mutex> lk(cfgMtx_);
    auto it = std::find(selectedHwnds_.begin(), selectedHwnds_.end(), hwndValue);
    if (it != selectedHwnds_.end()) selectedHwnds_.erase(it);
    else selectedHwnds_.push_back(hwndValue);
    cfgGen_.fetch_add(1, std::memory_order_relaxed);
    forceWinRefresh_.store(true);
}

void ClipEngine::toggleExePinned(const std::wstring& exeName, AppSettings& cfg) {
    std::lock_guard<std::mutex> lk(cfgMtx_);
    auto it = std::find(cfg.clip.pinnedExes.begin(), cfg.clip.pinnedExes.end(), exeName);
    if (it != cfg.clip.pinnedExes.end()) cfg.clip.pinnedExes.erase(it);
    else cfg.clip.pinnedExes.push_back(exeName);
    cfg_ = cfg;
    cfgGen_.fetch_add(1, std::memory_order_relaxed);
    forceWinRefresh_.store(true);
}

void ClipEngine::clearSelections() {
    std::lock_guard<std::mutex> lk(cfgMtx_);
    selectedHwnds_.clear();
    cfgGen_.fetch_add(1, std::memory_order_relaxed);
    forceWinRefresh_.store(true);
}

std::vector<WindowEntry> ClipEngine::windowsSnapshot() const {
    std::lock_guard<std::mutex> lk(windowsMtx_);
    return windows_;
}

EngineTelemetry ClipEngine::telemetrySnapshot() const {
    std::lock_guard<std::mutex> lk(telemetryMtx_);
    return telemetry_;
}

bool ClipEngine::consumeSavedClip(std::wstring& outPath, std::wstring& outErr) {
    std::lock_guard<std::mutex> lk(noticeMtx_);
    if (!hasSavedNotice_) return false;
    outPath = savedPath_;
    outErr = saveError_;
    hasSavedNotice_ = false;
    return true;
}

bool ClipEngine::triggerClip() {
    AppSettings c; EngineTelemetry tel;
    { std::lock_guard<std::mutex> lk(cfgMtx_); c = cfg_; }
    { std::lock_guard<std::mutex> lk(telemetryMtx_); tel = telemetry_; }
    if (!tel.armed || (!tel.capturing && !tel.pausedOccluded && tel.bufferedSec < 0.6)) {
        std::lock_guard<std::mutex> lk(noticeMtx_);
        savedPath_.clear();
        saveError_ = L"Select a game window or enable Auto-detect first";
        hasSavedNotice_ = true;
        return false;
    }
    if (c.audio.clipChime) trim::playSnapChime();
    activeSaves_.fetch_add(1);
    std::thread([this, clipCfg = c.clip, exeName = tel.armedExe]() mutable {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const auto t0 = std::chrono::steady_clock::now();
        ClipSnapshot snap;
        const bool snapOk = clipCfg.useDiskRing ? diskRing_.snapshotLastSeconds(clipCfg.durationSec, snap)
                                                : ramRing_.snapshotLastSeconds(clipCfg.durationSec, snap);
        const double spanSec = (snapOk && snap.video.size() >= 2)
            ? static_cast<double>(snap.video.back().pts100ns + std::max<int64_t>(snap.video.back().dur100ns, 10000LL) - snap.video.front().pts100ns) / 10000000.0
            : 0.0;
        std::wstring outPath, err;
        bool ok = false;
        if (!snapOk || spanSec < 0.6) {
            err = L"Replay buffer warming up — retry in 1s";
        } else {
            const int actualSec = std::max(1, static_cast<int>(std::round(spanSec)));
            outPath = mux::buildClipFilePath(clipCfg, exeName, actualSec);
            ok = mux::saveSnapshotToMp4(snap, outPath);
            if (ok) {
                if (!snap.momentPeaks.empty()) mux::saveMomentSidecar(outPath, snap.momentPeaks);
                mux::enforceStorageCap(clipCfg.outputFolder, clipCfg.maxStorageGb);
            } else {
                err = L"Failed to mux MP4 clip";
            }
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (ok) {
            std::lock_guard<std::mutex> sl(telemetryMtx_);
            telemetry_.clipsSaved++;
            telemetry_.lastClipSaveMs = ms;
        }
        {
            std::lock_guard<std::mutex> nl(noticeMtx_);
            savedPath_ = ok ? outPath : L"";
            saveError_ = ok ? L"" : err;
            hasSavedNotice_ = true;
        }
        CoUninitialize();
        activeSaves_.fetch_sub(1);
    }).detach();
    return true;
}

} // namespace snapback
