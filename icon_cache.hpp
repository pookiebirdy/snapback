// icon_cache.hpp — C++20, Windows Direct2D/Win32. Async background HICON extractor + D2D bitmap cache.
#pragma once

#include "app_state.hpp"

#include <d2d1_1.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace snapback {

class IconCache {
public:
    IconCache();
    ~IconCache();

    void beginFrame() { uploadsThisFrame_ = 0; }
    ID2D1Bitmap1* getForWindow(ID2D1DeviceContext* dc, const WindowEntry& win);
    bool consumeReadyFlag() { return readyDirty_.exchange(false, std::memory_order_relaxed); }
    void releaseGpu() { gpuCache_.clear(); }
    void clear();

private:
    struct Req { std::wstring key, exePath; uint64_t hwndValue = 0; };
    void workerMain();

    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<ID2D1Bitmap1>> gpuCache_;
    std::unordered_map<std::wstring, std::vector<uint8_t>> cpuCache_; // empty vec = known missing
    std::unordered_set<std::wstring> queued_;
    std::deque<Req> reqQueue_;
    mutable std::mutex mtx_;
    std::condition_variable cv_;
    std::atomic<bool> stop_{false}, readyDirty_{false};
    int uploadsThisFrame_ = 0;
    std::thread worker_;
};

} // namespace snapback
