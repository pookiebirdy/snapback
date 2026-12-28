// clip_library.hpp — C++20, Windows 10/11 x64. Async MP4 scanner, LRU thumbnails, persistent favorites, tray release.
#pragma once

#include "app_state.hpp"

#include <d2d1_1.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <list>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace snapback {

class ClipLibrary {
public:
    static constexpr size_t kMaxGpuThumbs = 64;

    ClipLibrary();
    ~ClipLibrary();

    void scanFolder(const std::wstring& rootFolder);
    void scanFolderAsync(const std::wstring& rootFolder);
    bool pollUpdates();

    void beginUiFrame() { uploadsThisFrame_ = 0; }
    ID2D1Bitmap1* getOrLoadThumb(ID2D1DeviceContext* dc, const std::wstring& fullPath);
    void clearThumbs();
    void releaseForTray();
    bool deleteClip(const std::wstring& fullPath);

    bool toggleFavorite(const std::wstring& fullPath);
    bool isFavorite(const std::wstring& fullPath) const;

    const std::vector<ClipRecord>& items() const { return items_; }
    const std::vector<std::wstring>& games() const { return games_; }
    uint64_t version() const { return version_; }

private:
    struct CpuThumb { uint32_t w = 0, h = 0; std::vector<uint8_t> bgra; };
    struct GpuThumbEntry {
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> bmp;
        std::list<std::wstring>::iterator lruIt;
    };

    bool probeMp4(const std::wstring& path, ClipRecord& rec);
    void runScanInternal(const std::wstring& rootFolder, std::vector<ClipRecord>& outItems, std::vector<std::wstring>& outGames);
    CpuThumb decodeThumbCpu(const std::wstring& fullPath, double durHint);
    void loadFavorites();
    void saveFavorites() const;
    void workerMain();

    std::vector<ClipRecord> items_;
    std::vector<std::wstring> games_ = {L"All"};
    std::unordered_set<std::wstring> favorites_;
    uint64_t version_ = 1;

    std::list<std::wstring> gpuLru_;
    std::unordered_map<std::wstring, GpuThumbEntry> gpuThumbs_;
    int uploadsThisFrame_ = 0;

    mutable std::mutex mtx_;
    std::condition_variable cv_;
    std::unordered_map<std::wstring, ClipRecord> metaCache_;
    std::unordered_map<std::wstring, CpuThumb> cpuThumbs_;
    std::unordered_set<std::wstring> thumbQueued_;
    std::deque<std::pair<std::wstring, double>> thumbQueue_;
    std::wstring pendingScanRoot_;
    bool hasPendingScan_ = false;
    bool scanResultReady_ = false;
    std::vector<ClipRecord> stagedItems_;
    std::vector<std::wstring> stagedGames_;
    std::atomic<bool> stop_{false}, anyDirty_{false};
    std::thread worker_;
};

} // namespace snapback
