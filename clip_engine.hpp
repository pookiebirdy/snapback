// clip_engine.hpp — C++20, Windows 10/11 x64. Background capture coordinator with split locks & async clip save.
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
    void setUiVisible(bool vis) {
        uiVisible_.store(vis, std::memory_order_relaxed);
        if (vis) forceWinRefresh_.store(true);
    }

    bool triggerClip();
    uint64_t windowsGeneration() const { return windowsGen_.load(std::memory_order_relaxed); }
    bool isCapturingActive() const { return capturingActive_.load(std::memory_order_relaxed); }
    std::vector<WindowEntry> windowsSnapshot() const;
    EngineTelemetry telemetrySnapshot() const;
    bool consumeSavedClip(std::wstring& outPath, std::wstring& outErr);

private:
    void workerMain();

    AppSettings cfg_{};
    mutable std::mutex cfgMtx_;
    std::vector<uint64_t> selectedHwnds_;
    std::atomic<uint64_t> cfgGen_{1};

    std::vector<WindowEntry> windows_;
    mutable std::mutex windowsMtx_;
    std::atomic<uint64_t> windowsGen_{0};

    EngineTelemetry telemetry_{};
    mutable std::mutex telemetryMtx_;
    std::atomic<bool> capturingActive_{false};

    std::wstring savedPath_, saveError_;
    bool hasSavedNotice_ = false;
    mutable std::mutex noticeMtx_;

    ClipRing ramRing_;
    DiskRing diskRing_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> forceWinRefresh_{true};
    std::atomic<bool> uiVisible_{true};
    std::atomic<int> activeSaves_{0};
    std::thread worker_;
};

} // namespace snapback
