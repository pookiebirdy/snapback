// clip_engine.cpp — C++20, Windows 10/11 x64. Control API, whitelist gating, instant async snapshot save.
#include "clip_engine.hpp"
#include "mf_mux.hpp"
#include "mf_trim.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace snapback {

void ClipEngine::start(const AppSettings& cfg) {
    stop();
    { std::lock_guard<std::mutex> lk(cfgMtx_); cfg_ = cfg; }
    stop_.store(false);
    worker_ = std::thread(&ClipEngine::workerMain, this);
}

void ClipEngine::stop() {
    stop_.store(true);
    if (worker_.joinable()) worker_.join();
    while (activeSaves_.load() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    ramRing_.clear();
    diskRing_.clear();
}

void ClipEngine::updateConfig(const AppSettings& cfg) {
    std::lock_guard<std::mutex> lk(cfgMtx_);
    cfg_ = cfg;
}

void ClipEngine::refreshWindowsNow() { forceWinRefresh_.store(true); }

void ClipEngine::selectOnlyWindow(uint64_t hwndValue) {
    std::lock_guard<std::mutex> lk(cfgMtx_);
    selectedHwnds_.clear();
    if (hwndValue != 0) selectedHwnds_.push_back(hwndValue);
    forceWinRefresh_.store(true);
}

void ClipEngine::toggleWindowSelection(uint64_t hwndValue) {
    std::lock_guard<std::mutex> lk(cfgMtx_);
    auto it = std::find(selectedHwnds_.begin(), selectedHwnds_.end(), hwndValue);
    if (it != selectedHwnds_.end()) selectedHwnds_.erase(it);
    else selectedHwnds_.push_back(hwndValue);
    forceWinRefresh_.store(true);
}

void ClipEngine::toggleExePinned(const std::wstring& exeName, AppSettings& cfg) {
    std::lock_guard<std::mutex> lk(cfgMtx_);
    auto it = std::find(cfg.clip.pinnedExes.begin(), cfg.clip.pinnedExes.end(), exeName);
    if (it != cfg.clip.pinnedExes.end()) cfg.clip.pinnedExes.erase(it);
    else cfg.clip.pinnedExes.push_back(exeName);
    cfg_ = cfg;
    forceWinRefresh_.store(true);
}

void ClipEngine::clearSelections() {
    std::lock_guard<std::mutex> lk(cfgMtx_);
    selectedHwnds_.clear();
    forceWinRefresh_.store(true);
}

std::vector<WindowEntry> ClipEngine::windowsSnapshot() const {
    std::lock_guard<std::mutex> lk(stateMtx_);
    return windows_;
}

EngineTelemetry ClipEngine::telemetrySnapshot() const {
    std::lock_guard<std::mutex> lk(stateMtx_);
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
    { std::lock_guard<std::mutex> lk(stateMtx_); tel = telemetry_; }
    if (!tel.armed || (!tel.capturing && !tel.pausedOccluded && tel.bufferedSec < 0.6)) {
        std::lock_guard<std::mutex> lk(noticeMtx_);
        savedPath_.clear();
        saveError_ = L"Select and open a game window first";
        hasSavedNotice_ = true;
        return false;
    }
    const auto t0 = std::chrono::steady_clock::now();
    ClipSnapshot snap;
    const bool ok = c.clip.useDiskRing ? diskRing_.snapshotLastSeconds(c.clip.durationSec, snap)
                                       : ramRing_.snapshotLastSeconds(c.clip.durationSec, snap);
    const double spanSec = (ok && snap.video.size() >= 2)
        ? static_cast<double>(snap.video.back().pts100ns + std::max<int64_t>(snap.video.back().dur100ns, 10000LL) - snap.video.front().pts100ns) / 10000000.0
        : 0.0;
    if (!ok || spanSec < 0.6) {
        std::lock_guard<std::mutex> lk(noticeMtx_);
        savedPath_.clear();
        saveError_ = L"Replay buffer warming up — retry in 1s";
        hasSavedNotice_ = true;
        return false;
    }
    const double snapMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    { std::lock_guard<std::mutex> lk(stateMtx_); telemetry_.lastClipSaveMs = snapMs; }
    saveSnapshotAsync(std::move(snap), c.clip, tel.armedExe, c.audio.clipChime);
    return true;
}

void ClipEngine::saveSnapshotAsync(ClipSnapshot snap, ClipConfig clipCfg, std::wstring exeName, bool playChime) {
    if (playChime) trim::playSnapChime();
    activeSaves_.fetch_add(1);
    std::thread([this, snap = std::move(snap), clipCfg = std::move(clipCfg), exeName = std::move(exeName)]() mutable {
        const auto t0 = std::chrono::steady_clock::now();
        const int64_t total100 = snap.video.back().pts100ns + std::max<int64_t>(snap.video.back().dur100ns, 10000LL) - snap.video.front().pts100ns;
        const int actualSec = std::max(1, static_cast<int>(std::round(static_cast<double>(total100) / 10000000.0)));
        const std::wstring outPath = mux::buildClipFilePath(clipCfg, exeName, actualSec);
        const bool ok = mux::saveSnapshotToMp4(snap, outPath);
        if (ok) {
            if (!snap.momentPeaks.empty()) mux::saveMomentSidecar(outPath, snap.momentPeaks);
            mux::enforceStorageCap(clipCfg.outputFolder, clipCfg.maxStorageGb);
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        {
            std::lock_guard<std::mutex> sl(stateMtx_);
            if (ok) { telemetry_.clipsSaved++; telemetry_.lastClipSaveMs = ms; }
        }
        {
            std::lock_guard<std::mutex> nl(noticeMtx_);
            savedPath_ = ok ? outPath : L"";
            saveError_ = ok ? L"" : L"Failed to mux MP4 clip";
            hasSavedNotice_ = true;
        }
        activeSaves_.fetch_sub(1);
    }).detach();
}

} // namespace snapback
