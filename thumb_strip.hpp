// thumb_strip.hpp — C++20, Windows 10/11 x64. Async 8x 160x90 BGRA scrub filmstrip + single D2D atlas.
#pragma once

#include <d2d1_1.h>
#include <wrl/client.h>

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <list>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace snapback {

class ClipThumbStrip {
public:
    static constexpr uint32_t kSlots = 8;
    static constexpr uint32_t kSlotW = 160;
    static constexpr uint32_t kSlotH = 90;
    static constexpr uint32_t kAtlasW = kSlotW * kSlots;
    static constexpr size_t kMaxCachedStrips = 4;

    ClipThumbStrip();
    ~ClipThumbStrip();

    ClipThumbStrip(const ClipThumbStrip&) = delete;
    ClipThumbStrip& operator=(const ClipThumbStrip&) = delete;

    void setActiveClip(const std::wstring& mp4Path, double durationHintSec = 0.0);
    void clearActive();

    bool getPreviewRect(ID2D1DeviceContext* dc, float normPos,
                        ID2D1Bitmap1*& outAtlas, D2D1_RECT_F& outSrcRect);
    ID2D1Bitmap1* atlas(ID2D1DeviceContext* dc, uint8_t& outReadyMask);

    uint64_t generation() const noexcept { return generation_.load(std::memory_order_acquire); }
    void resetGpu();
    void releaseForTray();
    void shutdown();

private:
    struct StripCpu {
        std::array<std::vector<uint8_t>, kSlots> bgra;
        uint8_t readyMask = 0;
        bool complete = false;
    };
    struct CacheEntry {
        StripCpu strip;
        std::list<std::wstring>::iterator lruIt;
    };

    void workerMain();
    void decodeStripForClip(const std::wstring& path, double durHint, uint64_t jobToken);
    void syncGpuAtlas(ID2D1DeviceContext* dc);

    mutable std::mutex mtx_;
    std::condition_variable cv_;
    std::wstring activePath_;
    double activeDurHint_ = 0.0;
    uint64_t activeJobToken_ = 0;

    std::list<std::wstring> lruOrder_;
    std::unordered_map<std::wstring, CacheEntry> cache_;

    std::wstring gpuPath_;
    uint8_t gpuUploadedMask_ = 0;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> atlas_;

    std::atomic<uint64_t> generation_{0};
    std::atomic<uint64_t> cancelToken_{0};
    std::atomic<bool> stop_{false};
    std::thread worker_;
};

} // namespace snapback
