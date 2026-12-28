// thumb_strip.cpp — C++20, Windows 10/11 x64. Async 8x 160x90 BGRA scrub filmstrip + single D2D atlas.
#include "thumb_strip.hpp"

#include <d2d1_1helper.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <objbase.h>
#include <propvarutil.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace snapback {
namespace {

using Microsoft::WRL::ComPtr;

constexpr uint32_t kMaxUploadsPerFrame = 2;
constexpr int kMaxReadTriesPerSlot = 6;
constexpr size_t kSlotBytes = static_cast<size_t>(ClipThumbStrip::kSlotW) * ClipThumbStrip::kSlotH * 4;

struct StripComMfGuard {
    bool comInit = false;
    bool mfInit = false;

    StripComMfGuard() {
        comInit = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        mfInit = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET));
    }
    ~StripComMfGuard() {
        if (mfInit) MFShutdown();
        if (comInit) CoUninitialize();
    }
    StripComMfGuard(const StripComMfGuard&) = delete;
    StripComMfGuard& operator=(const StripComMfGuard&) = delete;
};

void readVideoFrameLayout(IMFSourceReader* reader, UINT32& outW, UINT32& outH, LONG& outStride) {
    ComPtr<IMFMediaType> mt;
    if (FAILED(reader->GetCurrentMediaType(
            static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &mt)) || !mt) {
        return;
    }
    UINT32 w = 0, h = 0;
    if (SUCCEEDED(MFGetAttributeSize(mt.Get(), MF_MT_FRAME_SIZE, &w, &h)) && w >= 16 && h >= 16) {
        outW = w;
        outH = h;
        outStride = static_cast<LONG>(w) * 4;
        UINT32 sTmp = 0;
        if (SUCCEEDED(mt->GetUINT32(MF_MT_DEFAULT_STRIDE, &sTmp))) {
            outStride = static_cast<LONG>(sTmp);
        }
    }
}

std::vector<uint8_t> downscaleBgraBox2x2(IMFSample* sample, UINT32 srcW, UINT32 srcH, LONG stride) {
    if (!sample || srcW < 16 || srcH < 16) return {};

    ComPtr<IMFMediaBuffer> buf;
    if (FAILED(sample->ConvertToContiguousBuffer(&buf)) || !buf) return {};

    BYTE* ptr = nullptr;
    DWORD len = 0;
    if (FAILED(buf->Lock(&ptr, nullptr, &len))) return {};

    std::vector<uint8_t> out;
    const uint32_t absPitch = (stride != 0) ? static_cast<uint32_t>(std::abs(stride)) : (srcW * 4u);
    const size_t minRequired = static_cast<size_t>(absPitch) * srcH;

    if (ptr && absPitch >= srcW * 4u && static_cast<size_t>(len) >= minRequired) {
        constexpr uint32_t dstW = ClipThumbStrip::kSlotW;
        constexpr uint32_t dstH = ClipThumbStrip::kSlotH;
        out.resize(kSlotBytes);

        const bool flipY = (stride < 0);
        auto rowPtr = [&](uint32_t y) -> const uint8_t* {
            const uint32_t sy = flipY ? (srcH - 1u - y) : y;
            return ptr + static_cast<size_t>(sy) * absPitch;
        };

        const uint32_t stepY = std::max(1u, srcH / (dstH * 2u));
        const uint32_t stepX = std::max(1u, srcW / (dstW * 2u));

        for (uint32_t y = 0; y < dstH; ++y) {
            const uint32_t sy0 = (y * srcH) / dstH;
            const uint32_t sy1 = std::min(srcH - 1u, sy0 + stepY);
            const uint8_t* r0 = rowPtr(sy0);
            const uint8_t* r1 = rowPtr(sy1);

            for (uint32_t x = 0; x < dstW; ++x) {
                const uint32_t sx0 = (x * srcW) / dstW;
                const uint32_t sx1 = std::min(srcW - 1u, sx0 + stepX);
                const uint8_t* p00 = r0 + static_cast<size_t>(sx0) * 4u;
                const uint8_t* p01 = r0 + static_cast<size_t>(sx1) * 4u;
                const uint8_t* p10 = r1 + static_cast<size_t>(sx0) * 4u;
                const uint8_t* p11 = r1 + static_cast<size_t>(sx1) * 4u;

                uint8_t* dst = &out[(static_cast<size_t>(y) * dstW + x) * 4u];
                dst[0] = static_cast<uint8_t>((static_cast<uint32_t>(p00[0]) + p01[0] + p10[0] + p11[0]) >> 2);
                dst[1] = static_cast<uint8_t>((static_cast<uint32_t>(p00[1]) + p01[1] + p10[1] + p11[1]) >> 2);
                dst[2] = static_cast<uint8_t>((static_cast<uint32_t>(p00[2]) + p01[2] + p10[2] + p11[2]) >> 2);
                dst[3] = 255;
            }
        }
    }

    buf->Unlock();
    return out;
}

} // namespace

ClipThumbStrip::ClipThumbStrip() {
    worker_ = std::thread(&ClipThumbStrip::workerMain, this);
}

ClipThumbStrip::~ClipThumbStrip() {
    shutdown();
}

void ClipThumbStrip::shutdown() {
    stop_.store(true, std::memory_order_release);
    cancelToken_.fetch_add(1, std::memory_order_acq_rel);
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    resetGpu();
}

void ClipThumbStrip::setActiveClip(const std::wstring& mp4Path, double durationHintSec) {
    if (mp4Path.empty()) {
        clearActive();
        return;
    }

    bool wakeWorker = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (activePath_ == mp4Path) {
            if (durationHintSec > 0.0 && activeDurHint_ <= 0.0) {
                activeDurHint_ = durationHintSec;
            }
            if (auto it = cache_.find(mp4Path); it != cache_.end()) {
                lruOrder_.splice(lruOrder_.begin(), lruOrder_, it->second.lruIt);
                if (it->second.strip.complete) return;
            }
            if (activeJobToken_ != 0 && activeJobToken_ == cancelToken_.load(std::memory_order_acquire)) {
                return;
            }
        }

        const uint64_t token = cancelToken_.fetch_add(1, std::memory_order_acq_rel) + 1;
        activePath_ = mp4Path;
        activeDurHint_ = durationHintSec;
        activeJobToken_ = token;

        if (auto it = cache_.find(mp4Path); it != cache_.end()) {
            lruOrder_.splice(lruOrder_.begin(), lruOrder_, it->second.lruIt);
            if (it->second.strip.complete) {
                generation_.fetch_add(1, std::memory_order_release);
                return;
            }
        }
        wakeWorker = true;
    }

    if (wakeWorker) {
        cv_.notify_one();
    }
}

void ClipThumbStrip::clearActive() {
    std::lock_guard<std::mutex> lk(mtx_);
    cancelToken_.fetch_add(1, std::memory_order_acq_rel);
    activePath_.clear();
    activeDurHint_ = 0.0;
    activeJobToken_ = 0;
}

void ClipThumbStrip::resetGpu() {
    atlas_.Reset();
    gpuPath_.clear();
    gpuUploadedMask_ = 0;
}

void ClipThumbStrip::releaseForTray() {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        cancelToken_.fetch_add(1, std::memory_order_acq_rel);
        activePath_.clear();
        activeDurHint_ = 0.0;
        activeJobToken_ = 0;
        cache_.clear();
        lruOrder_.clear();
    }
    resetGpu();
}

void ClipThumbStrip::syncGpuAtlas(ID2D1DeviceContext* dc) {
    if (!dc) return;

    struct PendingUpload {
        uint32_t slot = 0;
        std::vector<uint8_t> bgra;
    };
    std::array<PendingUpload, kMaxUploadsPerFrame> uploads{};
    size_t uploadCount = 0;
    std::wstring curPath;
    bool pathChanged = false;

    bool morePending = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        curPath = activePath_;
        pathChanged = (curPath != gpuPath_);
        const uint8_t uploadedMask = pathChanged ? 0u : gpuUploadedMask_;

        if (!curPath.empty()) {
            if (auto it = cache_.find(curPath); it != cache_.end()) {
                lruOrder_.splice(lruOrder_.begin(), lruOrder_, it->second.lruIt);
                const uint8_t pendingMask = static_cast<uint8_t>(it->second.strip.readyMask & ~uploadedMask);
                for (uint32_t s = 0; s < kSlots; ++s) {
                    if ((pendingMask & (1u << s)) != 0 && it->second.strip.bgra[s].size() == kSlotBytes) {
                        if (uploadCount < kMaxUploadsPerFrame) {
                            uploads[uploadCount].slot = s;
                            uploads[uploadCount].bgra = it->second.strip.bgra[s];
                            ++uploadCount;
                        } else {
                            morePending = true;
                        }
                    }
                }
            }
        }
    }
    if (morePending) generation_.fetch_add(1, std::memory_order_release);

    if (pathChanged) {
        gpuPath_ = curPath;
        gpuUploadedMask_ = 0;
    }

    if (curPath.empty() || uploadCount == 0) return;

    if (!atlas_) {
        const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
        const HRESULT hr = dc->CreateBitmap(D2D1::SizeU(kAtlasW, kSlotH), nullptr, 0, &bp, &atlas_);
        if (FAILED(hr) || !atlas_) return;
        gpuUploadedMask_ = 0;
    }

    for (size_t i = 0; i < uploadCount; ++i) {
        const uint32_t s = uploads[i].slot;
        const D2D1_RECT_U dstRect = D2D1::RectU(s * kSlotW, 0, (s + 1u) * kSlotW, kSlotH);
        if (SUCCEEDED(atlas_->CopyFromMemory(&dstRect, uploads[i].bgra.data(), kSlotW * 4u))) {
            gpuUploadedMask_ = static_cast<uint8_t>(gpuUploadedMask_ | (1u << s));
        }
    }
}

ID2D1Bitmap1* ClipThumbStrip::atlas(ID2D1DeviceContext* dc, uint8_t& outReadyMask) {
    outReadyMask = 0;
    if (!dc) return nullptr;

    syncGpuAtlas(dc);
    if (!atlas_ || gpuUploadedMask_ == 0 || gpuPath_.empty()) return nullptr;

    outReadyMask = gpuUploadedMask_;
    return atlas_.Get();
}

bool ClipThumbStrip::getPreviewRect(ID2D1DeviceContext* dc, float normPos,
                                    ID2D1Bitmap1*& outAtlas, D2D1_RECT_F& outSrcRect) {
    outAtlas = nullptr;
    outSrcRect = D2D1::RectF(0.0f, 0.0f, 0.0f, 0.0f);
    if (!dc) return false;

    syncGpuAtlas(dc);
    if (!atlas_ || gpuUploadedMask_ == 0 || gpuPath_.empty()) return false;

    const float clamped = std::clamp(normPos, 0.0f, 1.0f);
    const int targetSlot = std::clamp(
        static_cast<int>(clamped * static_cast<float>(kSlots)),
        0, static_cast<int>(kSlots) - 1);

    int chosenSlot = -1;
    if ((gpuUploadedMask_ & (1u << targetSlot)) != 0) {
        chosenSlot = targetSlot;
    } else {
        int bestDist = static_cast<int>(kSlots) + 1;
        for (int s = 0; s < static_cast<int>(kSlots); ++s) {
            if ((gpuUploadedMask_ & (1u << s)) != 0) {
                const int dist = std::abs(s - targetSlot);
                if (dist < bestDist) {
                    bestDist = dist;
                    chosenSlot = s;
                }
            }
        }
    }

    if (chosenSlot < 0) return false;

    outAtlas = atlas_.Get();
    const float x0 = static_cast<float>(static_cast<uint32_t>(chosenSlot) * kSlotW);
    outSrcRect = D2D1::RectF(x0, 0.0f, x0 + static_cast<float>(kSlotW), static_cast<float>(kSlotH));
    return true;
}

void ClipThumbStrip::workerMain() {
    StripComMfGuard mfGuard;
    uint64_t lastHandledToken = 0;

    while (!stop_.load(std::memory_order_acquire)) {
        std::wstring path;
        double durHint = 0.0;
        uint64_t jobToken = 0;
        {
            std::unique_lock<std::mutex> lk(mtx_);
            cv_.wait(lk, [&]() {
                return stop_.load(std::memory_order_acquire) ||
                       (!activePath_.empty() && activeJobToken_ != lastHandledToken);
            });
            if (stop_.load(std::memory_order_acquire)) break;
            path = activePath_;
            durHint = activeDurHint_;
            jobToken = activeJobToken_;
            lastHandledToken = jobToken;

            if (auto it = cache_.find(path); it != cache_.end() && it->second.strip.complete) {
                lruOrder_.splice(lruOrder_.begin(), lruOrder_, it->second.lruIt);
                continue;
            }
        }

        if (mfGuard.mfInit) {
            decodeStripForClip(path, durHint, jobToken);
        }
    }
}

void ClipThumbStrip::decodeStripForClip(const std::wstring& path, double durHint, uint64_t jobToken) {
    auto isCancelled = [&]() -> bool {
        return stop_.load(std::memory_order_acquire) ||
               cancelToken_.load(std::memory_order_acquire) != jobToken;
    };

    if (path.empty() || isCancelled()) return;

    uint8_t existingMask = 0;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (auto it = cache_.find(path); it != cache_.end()) {
            if (it->second.strip.complete) return;
            existingMask = it->second.strip.readyMask;
        }
    }

    ComPtr<IMFAttributes> attr;
    if (FAILED(MFCreateAttributes(&attr, 2)) || !attr) return;
    attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    attr->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, FALSE);

    ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), attr.Get(), &reader)) || !reader) {
        return;
    }

    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    if (FAILED(reader->SetStreamSelection(
            static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE))) {
        return;
    }

    ComPtr<IMFMediaType> rgbMt;
    if (FAILED(MFCreateMediaType(&rgbMt)) || !rgbMt) return;
    rgbMt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    rgbMt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (FAILED(reader->SetCurrentMediaType(
            static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, rgbMt.Get()))) {
        return;
    }

    UINT32 w = 0, h = 0;
    LONG stride = 0;
    readVideoFrameLayout(reader.Get(), w, h, stride);
    if (w < 16 || h < 16) return;

    double durSec = durHint;
    {
        PROPVARIANT var{};
        PropVariantInit(&var);
        if (SUCCEEDED(reader->GetPresentationAttribute(
                static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &var))) {
            ULONGLONG d100 = 0;
            if (SUCCEEDED(PropVariantToUInt64(var, &d100)) && d100 > 0) {
                durSec = static_cast<double>(d100) / 10000000.0;
            }
        }
        PropVariantClear(&var);
    }
    if (durSec <= 0.0) durSec = 1.0;

    for (uint32_t slot = 0; slot < kSlots; ++slot) {
        if (isCancelled()) return;
        if ((existingMask & (1u << slot)) != 0) continue;

        const double targetSec = durSec * ((static_cast<double>(slot) + 0.5) / static_cast<double>(kSlots));
        const LONGLONG target100ns = std::max<LONGLONG>(0LL, static_cast<LONGLONG>(targetSec * 10000000.0));

        PROPVARIANT pos{};
        PropVariantInit(&pos);
        pos.vt = VT_I8;
        pos.hVal.QuadPart = target100ns;
        const HRESULT hrSeek = reader->SetCurrentPosition(GUID_NULL, pos);
        PropVariantClear(&pos);
        if (FAILED(hrSeek) && slot > 0) continue;

        ComPtr<IMFSample> sample;
        for (int tries = 0; tries < kMaxReadTriesPerSlot; ++tries) {
            if (isCancelled()) return;
            DWORD flags = 0;
            LONGLONG ts = 0;
            ComPtr<IMFSample> s;
            const HRESULT hrRead = reader->ReadSample(
                static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                0, nullptr, &flags, &ts, &s);
            if (FAILED(hrRead)) break;

            if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                readVideoFrameLayout(reader.Get(), w, h, stride);
            }
            if (s) {
                sample = std::move(s);
                break;
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
        }

        if (!sample || isCancelled()) continue;

        std::vector<uint8_t> slotBgra = downscaleBgraBox2x2(sample.Get(), w, h, stride);
        if (slotBgra.size() != kSlotBytes || isCancelled()) continue;

        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (isCancelled()) return;

            auto it = cache_.find(path);
            if (it == cache_.end()) {
                while (cache_.size() >= kMaxCachedStrips && !lruOrder_.empty()) {
                    cache_.erase(lruOrder_.back());
                    lruOrder_.pop_back();
                }
                lruOrder_.push_front(path);
                auto [insertedIt, inserted] = cache_.emplace(path, CacheEntry{StripCpu{}, lruOrder_.begin()});
                (void)inserted;
                it = insertedIt;
            } else {
                lruOrder_.splice(lruOrder_.begin(), lruOrder_, it->second.lruIt);
            }

            it->second.strip.bgra[slot] = std::move(slotBgra);
            it->second.strip.readyMask = static_cast<uint8_t>(it->second.strip.readyMask | (1u << slot));
            if (it->second.strip.readyMask == 0xFFu) {
                it->second.strip.complete = true;
            }
            generation_.fetch_add(1, std::memory_order_release);
        }
    }

    if (!isCancelled()) {
        std::lock_guard<std::mutex> lk(mtx_);
        if (auto it = cache_.find(path); it != cache_.end() && !it->second.strip.complete) {
            it->second.strip.complete = true;
            generation_.fetch_add(1, std::memory_order_release);
        }
    }
}

} // namespace snapback
