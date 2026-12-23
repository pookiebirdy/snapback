// clip_engine.hpp — C++20, Windows 10/11 x64. Background capture/encode coordinator supporting RAM or Disk ring.
#pragma once

#include "app_state.hpp"
#include "clip_ring.hpp"
#include "disk_ring.hpp"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace snapback {

class ClipEngine {
public:
    void start(const AppSettings& cfg);
    void stop();
    void updateConfig(const AppSettings& cfg);
    void selectOnlyWindow(uint64_t hwndValue);
    void toggleWindowSelection(uint64_t hwndValue);
    void toggleExePinned(const std::wstring& exeName, AppSettings& cfg);
    void clearSelections();
    void refreshWindowsNow();

    bool triggerClip();
    std::vector<WindowEntry> windowsSnapshot() const;
    EngineTelemetry telemetrySnapshot() const;
    bool consumeSavedClip(std::wstring& outPath, std::wstring& outErr);

private:
    void workerMain();
    void saveSnapshotAsync(ClipSnapshot snap, ClipConfig clipCfg, std::wstring exeName, bool playChime);

    AppSettings cfg_{};
    mutable std::mutex cfgMtx_;
    std::vector<uint64_t> selectedHwnds_;
    std::vector<WindowEntry> windows_;
    EngineTelemetry telemetry_{};
    mutable std::mutex stateMtx_;

    std::wstring savedPath_, saveError_;
    bool hasSavedNotice_ = false;
    mutable std::mutex noticeMtx_;

    ClipRing ramRing_;
    DiskRing diskRing_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> forceWinRefresh_{true};
    std::atomic<int> activeSaves_{0};
    std::thread worker_;
};

} // namespace snapback
