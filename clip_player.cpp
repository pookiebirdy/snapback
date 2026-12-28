// clip_player.cpp — C++20, Windows 10/11 x64. Dual-thread HW-DXVA video + demand-driven dual-audio mixer, instant scrub.
#include "clip_player.hpp"
#include "audio_loopback.hpp"

#include <audioclient.h>
#include <d3d10.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <propvarutil.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace snapback {
namespace {

constexpr double kHnsPerSec = 10000000.0;
constexpr size_t kAudioChunkSamples = 960;   // 10 ms at 48 kHz stereo (480 frames)
constexpr size_t kMaxQueueSamples = 96000;   // 1.0 s hard ceiling per stem queue
constexpr double kScrubBudgetMs = 60.0;
constexpr double kSeekBudgetMs = 240.0;
constexpr int kScrubMaxRefineFrames = 40;
constexpr int kSeekMaxRefineFrames = 180;
constexpr int kMaxConsecutiveVideoSkips = 4;

struct PcmQueue {
    std::vector<int16_t> buf;
    size_t head = 0;
    double startPts = -1.0;

    size_t size() const { return (buf.size() > head) ? (buf.size() - head) : 0; }
    bool empty() const { return size() == 0; }
    const int16_t* data() const { return buf.data() + head; }

    void clear() {
        buf.clear();
        head = 0;
        startPts = -1.0;
    }

    void append(const int16_t* src, size_t nSamples, double ptsSec) {
        if (!src || nSamples == 0) return;
        if (empty()) {
            buf.clear();
            head = 0;
            startPts = ptsSec;
        }
        buf.insert(buf.end(), src, src + nSamples);
        if (size() > kMaxQueueSamples) {
            consume((size() - kMaxQueueSamples) & ~size_t(1));
        }
    }

    void consume(size_t nSamples) {
        const size_t avail = size();
        const size_t take = std::min(nSamples, avail);
        head += take;
        if (startPts >= 0.0) {
            startPts += static_cast<double>(take) / 96000.0;
        }
        if (head >= buf.size()) {
            buf.clear();
            head = 0;
            startPts = -1.0;
        } else if (head >= 32768 && head * 2 >= buf.size()) {
            const size_t rem = buf.size() - head;
            std::memmove(buf.data(), buf.data() + head, rem * sizeof(int16_t));
            buf.resize(rem);
            head = 0;
        }
    }
};

struct VideoFormatInfo {
    uint32_t w = 0;
    uint32_t h = 0;
    uint32_t rawW = 0;
    uint32_t rawH = 0;
    uint32_t cropX = 0;
    uint32_t cropY = 0;
    LONG stride = 0;
    float fps = 60.0f;
};

struct GpuReadbackState {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> stagingTex;
    uint32_t w = 0;
    uint32_t h = 0;
    DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
};

inline int16_t softLimitSample(float v) {
    constexpr float kKnee = 0.85f;
    constexpr float kHead = 1.0f - kKnee;
    constexpr float kScale = 32767.0f;
    const float x = v * (1.0f / kScale);
    const float ax = std::abs(x);
    float y = x;
    if (ax > kKnee) {
        const float ex = ax - kKnee;
        const float lim = kKnee + kHead * (ex / (ex + kHead));
        y = (x < 0.0f) ? -lim : lim;
    }
    const float out = y * kScale;
    const int rounded = static_cast<int>(out >= 0.0f ? (out + 0.5f) : (out - 0.5f));
    return static_cast<int16_t>(std::clamp(rounded, -32768, 32767));
}

float computePcmPeak(const int16_t* s16, size_t nSamples) {
    if (!s16 || nSamples == 0) return 0.0f;
    int peak = 0;
    for (size_t i = 0; i < nSamples; ++i) {
        const int a = (s16[i] == -32768) ? 32768 : std::abs(static_cast<int>(s16[i]));
        if (a > peak) peak = a;
    }
    return std::clamp(static_cast<float>(peak) / 32768.0f, 0.0f, 1.0f);
}

double elapsedMsSince(const std::chrono::steady_clock::time_point& t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

DWORD findVideoStream(IMFSourceReader* r) {
    for (DWORD i = 0; i < 8; ++i) {
        Microsoft::WRL::ComPtr<IMFMediaType> mt;
        if (FAILED(r->GetNativeMediaType(i, 0, &mt))) break;
        GUID maj{};
        if (SUCCEEDED(mt->GetMajorType(&maj)) && maj == MFMediaType_Video) {
            return i;
        }
    }
    return MAXDWORD;
}

void findAudioStreams(IMFSourceReader* r, DWORD audIdx[4], int& audCnt) {
    audIdx[0] = audIdx[1] = audIdx[2] = audIdx[3] = MAXDWORD;
    audCnt = 0;
    for (DWORD i = 0; i < 8 && audCnt < 4; ++i) {
        Microsoft::WRL::ComPtr<IMFMediaType> mt;
        if (FAILED(r->GetNativeMediaType(i, 0, &mt))) break;
        GUID maj{};
        if (SUCCEEDED(mt->GetMajorType(&maj)) && maj == MFMediaType_Audio) {
            audIdx[audCnt++] = i;
        }
    }
}

void refreshVideoFormat(IMFSourceReader* r, DWORD vidIdx, VideoFormatInfo& fmt) {
    Microsoft::WRL::ComPtr<IMFMediaType> vCur;
    if (FAILED(r->GetCurrentMediaType(vidIdx, &vCur)) || !vCur) return;

    uint32_t nw = 0, nh = 0;
    if (SUCCEEDED(MFGetAttributeSize(vCur.Get(), MF_MT_FRAME_SIZE, &nw, &nh)) && nw > 0 && nh > 0) {
        fmt.rawW = nw;
        fmt.rawH = nh;
        fmt.w = nw;
        fmt.h = nh;
        fmt.cropX = 0;
        fmt.cropY = 0;
    }

    // Crop macroblock padding (e.g. 1088 -> 1080) to eliminate green bottom YUV padding lines.
    MFVideoArea area{};
    UINT32 areaBytes = 0;
    const bool hasMinAp = SUCCEEDED(vCur->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE,
                                                  reinterpret_cast<UINT8*>(&area), sizeof(area), &areaBytes)) &&
                          areaBytes == sizeof(area);
    const bool hasGeoAp = !hasMinAp &&
                          SUCCEEDED(vCur->GetBlob(MF_MT_GEOMETRIC_APERTURE,
                                                  reinterpret_cast<UINT8*>(&area), sizeof(area), &areaBytes)) &&
                          areaBytes == sizeof(area);
    if (hasMinAp || hasGeoAp) {
        const uint32_t ox = (area.OffsetX.value > 0) ? static_cast<uint32_t>(area.OffsetX.value) : 0u;
        const uint32_t oy = (area.OffsetY.value > 0) ? static_cast<uint32_t>(area.OffsetY.value) : 0u;
        if (area.Area.cx > 0 && ox + static_cast<uint32_t>(area.Area.cx) <= fmt.rawW) {
            fmt.cropX = ox;
            fmt.w = static_cast<uint32_t>(area.Area.cx);
        }
        if (area.Area.cy > 0 && oy + static_cast<uint32_t>(area.Area.cy) <= fmt.rawH) {
            fmt.cropY = oy;
            fmt.h = static_cast<uint32_t>(area.Area.cy);
        }
    } else {
        Microsoft::WRL::ComPtr<IMFMediaType> vNat;
        uint32_t natW = 0, natH = 0;
        if (SUCCEEDED(r->GetNativeMediaType(vidIdx, 0, &vNat)) && vNat &&
            SUCCEEDED(MFGetAttributeSize(vNat.Get(), MF_MT_FRAME_SIZE, &natW, &natH))) {
            if (natW > 0 && natW < fmt.w) fmt.w = natW;
            if (natH > 0 && natH < fmt.h) fmt.h = natH;
        }
    }

    UINT32 st = 0;
    if (SUCCEEDED(vCur->GetUINT32(MF_MT_DEFAULT_STRIDE, &st)) && st != 0) {
        fmt.stride = static_cast<LONG>(st);
    } else if (fmt.rawW > 0) {
        fmt.stride = static_cast<LONG>(fmt.rawW * 4u);
    } else if (fmt.w > 0) {
        fmt.stride = static_cast<LONG>(fmt.w * 4u);
    }

    UINT32 fNum = 0, fDen = 0;
    if (SUCCEEDED(MFGetAttributeRatio(vCur.Get(), MF_MT_FRAME_RATE, &fNum, &fDen)) && fNum > 0 && fDen > 0) {
        const float f = static_cast<float>(fNum) / static_cast<float>(fDen);
        if (f >= 1.0f && f <= 240.0f) fmt.fps = f;
    } else {
        Microsoft::WRL::ComPtr<IMFMediaType> vNat;
        if (SUCCEEDED(r->GetNativeMediaType(vidIdx, 0, &vNat)) && vNat &&
            SUCCEEDED(MFGetAttributeRatio(vNat.Get(), MF_MT_FRAME_RATE, &fNum, &fDen)) && fNum > 0 && fDen > 0) {
            const float f = static_cast<float>(fNum) / static_cast<float>(fDen);
            if (f >= 1.0f && f <= 240.0f) fmt.fps = f;
        }
    }
}

void copyFromScanline0(const uint8_t* scan0, uint32_t w, uint32_t h, LONG pitch, std::vector<uint8_t>& dst) {
    const size_t rowBytes = static_cast<size_t>(w) * 4;
    dst.resize(rowBytes * h);
    if (pitch > 0 && static_cast<size_t>(pitch) == rowBytes) {
        std::memcpy(dst.data(), scan0, rowBytes * h);
        return;
    }
    const ptrdiff_t step = static_cast<ptrdiff_t>(pitch);
    for (uint32_t y = 0; y < h; ++y) {
        std::memcpy(dst.data() + static_cast<size_t>(y) * rowBytes,
                    scan0 + static_cast<ptrdiff_t>(y) * step,
                    rowBytes);
    }
}

bool tryExtractDxgiFrame(IMFMediaBuffer* buf, ID3D11Device* d3dDev, ID3D11DeviceContext* d3dCtx,
                         const VideoFormatInfo& fmt, GpuReadbackState& rb, std::vector<uint8_t>& dst) {
    if (!buf || !d3dDev || !d3dCtx || fmt.w == 0 || fmt.h == 0) return false;
    Microsoft::WRL::ComPtr<IMFDXGIBuffer> dxgiBuf;
    if (FAILED(buf->QueryInterface(IID_PPV_ARGS(&dxgiBuf))) || !dxgiBuf) return false;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> srcTex;
    UINT subIdx = 0;
    if (FAILED(dxgiBuf->GetResource(IID_PPV_ARGS(&srcTex))) || !srcTex) return false;
    if (FAILED(dxgiBuf->GetSubresourceIndex(&subIdx))) subIdx = 0;

    D3D11_TEXTURE2D_DESC td{};
    srcTex->GetDesc(&td);
    if (td.Format != DXGI_FORMAT_B8G8R8A8_UNORM && td.Format != DXGI_FORMAT_B8G8R8X8_UNORM) {
        return false;
    }
    if (fmt.cropX + fmt.w > td.Width || fmt.cropY + fmt.h > td.Height) return false;
    const uint32_t copyW = fmt.w;
    const uint32_t copyH = fmt.h;

    if (!rb.stagingTex || rb.w != copyW || rb.h != copyH || rb.fmt != td.Format) {
        rb.stagingTex.Reset();
        D3D11_TEXTURE2D_DESC sd{};
        sd.Width = copyW;
        sd.Height = copyH;
        sd.MipLevels = 1;
        sd.ArraySize = 1;
        sd.Format = td.Format;
        sd.SampleDesc.Count = 1;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(d3dDev->CreateTexture2D(&sd, nullptr, &rb.stagingTex)) || !rb.stagingTex) {
            return false;
        }
        rb.w = copyW;
        rb.h = copyH;
        rb.fmt = td.Format;
    }

    const D3D11_BOX box{fmt.cropX, fmt.cropY, 0, fmt.cropX + copyW, fmt.cropY + copyH, 1};
    d3dCtx->CopySubresourceRegion(rb.stagingTex.Get(), 0, 0, 0, 0, srcTex.Get(), subIdx, &box);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(d3dCtx->Map(rb.stagingTex.Get(), 0, D3D11_MAP_READ, 0, &mapped)) || !mapped.pData) {
        return false;
    }
    const bool ok = (mapped.RowPitch >= copyW * 4u);
    if (ok) {
        copyFromScanline0(static_cast<const uint8_t*>(mapped.pData), copyW, copyH,
                          static_cast<LONG>(mapped.RowPitch), dst);
    }
    d3dCtx->Unmap(rb.stagingTex.Get(), 0);
    return ok;
}

bool extractVideoFrame(IMFSample* samp, ID3D11Device* d3dDev, ID3D11DeviceContext* d3dCtx,
                       const VideoFormatInfo& fmt, GpuReadbackState& rb, std::vector<uint8_t>& dst) {
    if (!samp || fmt.w == 0 || fmt.h == 0) return false;
    const size_t rowBytes = static_cast<size_t>(fmt.w) * 4;
    DWORD bufCount = 0;
    if (SUCCEEDED(samp->GetBufferCount(&bufCount)) && bufCount == 1) {
        Microsoft::WRL::ComPtr<IMFMediaBuffer> buf;
        if (SUCCEEDED(samp->GetBufferByIndex(0, &buf)) && buf) {
            if (tryExtractDxgiFrame(buf.Get(), d3dDev, d3dCtx, fmt, rb, dst)) {
                return true;
            }
            Microsoft::WRL::ComPtr<IMF2DBuffer> buf2d;
            if (SUCCEEDED(buf.As(&buf2d)) && buf2d) {
                BYTE* scan0 = nullptr;
                LONG pitch = 0;
                if (SUCCEEDED(buf2d->Lock2D(&scan0, &pitch))) {
                    bool ok = false;
                    const size_t absPitch = static_cast<size_t>(std::abs(pitch));
                    const size_t xOffBytes = static_cast<size_t>(fmt.cropX) * 4;
                    if (scan0 && pitch != 0 && absPitch >= xOffBytes + rowBytes) {
                        const uint8_t* start = scan0 +
                            static_cast<ptrdiff_t>(fmt.cropY) * static_cast<ptrdiff_t>(pitch) +
                            static_cast<ptrdiff_t>(xOffBytes);
                        copyFromScanline0(start, fmt.w, fmt.h, pitch, dst);
                        ok = true;
                    }
                    buf2d->Unlock2D();
                    if (ok) return true;
                }
            }
        }
    }

    Microsoft::WRL::ComPtr<IMFMediaBuffer> cbuf;
    BYTE* p = nullptr;
    DWORD len = 0;
    if (FAILED(samp->ConvertToContiguousBuffer(&cbuf)) || !cbuf || FAILED(cbuf->Lock(&p, nullptr, &len))) {
        return false;
    }
    bool ok = false;
    const LONG stride = (fmt.stride != 0) ? fmt.stride : static_cast<LONG>(rowBytes);
    const size_t absPitch = static_cast<size_t>(std::abs(stride));
    const size_t xOffBytes = static_cast<size_t>(fmt.cropX) * 4;
    if (p && absPitch >= xOffBytes + rowBytes && len >= absPitch * (fmt.cropY + fmt.h)) {
        const uint32_t totalRows = static_cast<uint32_t>(len / absPitch);
        const uint32_t baseRows = (fmt.rawH >= fmt.h && fmt.rawH <= totalRows) ? fmt.rawH : totalRows;
        const uint8_t* topRow = (stride < 0)
            ? (p + static_cast<size_t>(baseRows - 1) * absPitch)
            : p;
        const uint8_t* start = topRow +
            static_cast<ptrdiff_t>(fmt.cropY) * static_cast<ptrdiff_t>(stride) +
            static_cast<ptrdiff_t>(xOffBytes);
        copyFromScanline0(start, fmt.w, fmt.h, stride, dst);
        ok = true;
    }
    cbuf->Unlock();
    return ok;
}

void alignStemQueues(PcmQueue& qGame, PcmQueue& qMic, bool& needAlign, int& alignAttempts) {
    if (!needAlign || qGame.empty() || qMic.empty() || qGame.startPts < 0.0 || qMic.startPts < 0.0) return;
    const double diff = qMic.startPts - qGame.startPts;
    if (std::abs(diff) >= 0.5 || alignAttempts >= 4) {
        needAlign = false;
        return;
    }
    ++alignAttempts;
    if (diff > 0.002) {
        const size_t drop = static_cast<size_t>(diff * 48000.0) * 2;
        qGame.consume(std::min(drop, qGame.size() & ~size_t(1)));
    } else if (diff < -0.002) {
        const size_t drop = static_cast<size_t>((-diff) * 48000.0) * 2;
        qMic.consume(std::min(drop, qMic.size() & ~size_t(1)));
    }
    if (!qGame.empty() && !qMic.empty() && std::abs(qMic.startPts - qGame.startPts) <= 0.003) {
        needAlign = false;
    }
}

bool readAudioStreamIntoQueue(IMFSourceReader* reader, DWORD streamIdx, PcmQueue& q,
                              double& trimBeforeSec, bool& eofFlag) {
    if (!reader || streamIdx == MAXDWORD || eofFlag) return false;
    for (int iter = 0; iter < 64; ++iter) {
        DWORD actualStrm = 0, fl = 0;
        LONGLONG ts = 0;
        Microsoft::WRL::ComPtr<IMFSample> samp;
        if (FAILED(reader->ReadSample(streamIdx, 0, &actualStrm, &fl, &ts, &samp))) {
            eofFlag = true;
            return false;
        }
        if (fl & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) {
            eofFlag = true;
            return false;
        }
        if (!samp) continue;

        Microsoft::WRL::ComPtr<IMFMediaBuffer> buf;
        BYTE* p = nullptr;
        DWORD len = 0;
        if (FAILED(samp->ConvertToContiguousBuffer(&buf)) || !buf || FAILED(buf->Lock(&p, nullptr, &len))) {
            continue;
        }

        bool appended = false;
        if (p && len >= 4) {
            const auto* s16 = reinterpret_cast<const int16_t*>(p);
            size_t nS = (static_cast<size_t>(len) / 2) & ~size_t(1);
            double ptsSec = static_cast<double>(ts) / kHnsPerSec;

            if (trimBeforeSec >= 0.0) {
                const double endSec = ptsSec + static_cast<double>(nS) / 96000.0;
                if (endSec <= trimBeforeSec) {
                    buf->Unlock();
                    continue;
                }
                if (ptsSec < trimBeforeSec) {
                    const size_t dropFrames = static_cast<size_t>((trimBeforeSec - ptsSec) * 48000.0);
                    const size_t dropSamples = std::min(dropFrames * 2, nS);
                    s16 += dropSamples;
                    nS -= dropSamples;
                    ptsSec += static_cast<double>(dropSamples) / 96000.0;
                }
                trimBeforeSec = -1.0;
            }

            if (nS >= 2) {
                q.append(s16, nS, ptsSec);
                appended = true;
            }
        }
        buf->Unlock();
        if (appended) return true;
    }
    return false;
}

bool openVideoReader(const std::wstring& filePath, IMFDXGIDeviceManager* dxgiMgr,
                     Microsoft::WRL::ComPtr<IMFSourceReader>& outReader, DWORD& outVidIdx) {
    auto tryOpen = [&](bool useDxgi, bool useHwTransforms) -> bool {
        Microsoft::WRL::ComPtr<IMFAttributes> attr;
        if (FAILED(MFCreateAttributes(&attr, 4)) || !attr) return false;
        if (useDxgi && dxgiMgr) {
            // ADVANCED_VIDEO_PROCESSING is required with MF_SOURCE_READER_D3D_MANAGER (VIDEO_PROCESSING returns E_INVALIDARG!)
            attr->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
            attr->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, dxgiMgr);
        } else {
            attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        }
        attr->SetUINT32(MF_LOW_LATENCY, TRUE);
        if (useHwTransforms) {
            attr->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
        }

        Microsoft::WRL::ComPtr<IMFSourceReader> r;
        if (FAILED(MFCreateSourceReaderFromURL(filePath.c_str(), attr.Get(), &r)) || !r) {
            return false;
        }
        const DWORD vIdx = findVideoStream(r.Get());
        if (vIdx == MAXDWORD) return false;

        r->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        r->SetStreamSelection(vIdx, TRUE);

        Microsoft::WRL::ComPtr<IMFMediaType> rgb;
        if (FAILED(MFCreateMediaType(&rgb)) || !rgb) return false;
        rgb->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        rgb->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        if (FAILED(r->SetCurrentMediaType(vIdx, nullptr, rgb.Get()))) {
            return false;
        }

        outReader = std::move(r);
        outVidIdx = vIdx;
        return true;
    };

    if (dxgiMgr && tryOpen(true, true)) return true;
    if (tryOpen(false, true)) return true;
    return tryOpen(false, false);
}

} // namespace

void ClipPlayer::setFrameReadyCallback(std::function<void()> cb) {
    std::lock_guard<std::mutex> lk(cbMtx_);
    onFrameReady_ = std::move(cb);
}

void ClipPlayer::wakeWorkers() {
    { std::lock_guard<std::mutex> lk(wakeMtx_); }
    wakeCv_.notify_all();
}

void ClipPlayer::notifyFrameReady() {
    std::function<void()> cb;
    {
        std::lock_guard<std::mutex> lk(cbMtx_);
        cb = onFrameReady_;
    }
    if (cb) cb();
}

double ClipPlayer::clampPos(double sec) const {
    const double dur = durSec_.load(std::memory_order_relaxed);
    if (dur > 0.0) return std::clamp(sec, 0.0, dur);
    return std::max(0.0, sec);
}

bool ClipPlayer::open(const std::wstring& filePath, double startSec, bool autoPlay) {
    close();
    if (filePath.empty()) return false;
    const double clampedStart = std::max(0.0, startSec);
    currentPath_ = filePath;
    stop_.store(false, std::memory_order_relaxed);
    open_.store(true, std::memory_order_relaxed);
    playing_.store(autoPlay, std::memory_order_relaxed);
    scrubbing_.store(false, std::memory_order_relaxed);
    resumeAfterScrub_.store(false, std::memory_order_relaxed);
    seekPending_.store(clampedStart > 0.02, std::memory_order_relaxed);
    posSec_.store(clampedStart, std::memory_order_relaxed);
    durSec_.store(0.0, std::memory_order_relaxed);
    seekReqSec_.store(-1.0, std::memory_order_relaxed);
    audSeekReqSec_.store(-1.0, std::memory_order_relaxed);
    scrubTargetSec_.store(clampedStart, std::memory_order_relaxed);
    seekSeq_.store(0, std::memory_order_relaxed);
    audSeekSeq_.store(0, std::memory_order_relaxed);
    scrubSeq_.store(0, std::memory_order_relaxed);
    audCount_.store(0, std::memory_order_relaxed);
    rangeInSec_.store(0.0, std::memory_order_relaxed);
    rangeOutSec_.store(0.0, std::memory_order_relaxed);
    audioClockSec_.store(clampedStart, std::memory_order_relaxed);
    audioClockLive_.store(false, std::memory_order_relaxed);
    hasNewFrame_.store(false, std::memory_order_relaxed);
    clipFps_.store(60.0f, std::memory_order_relaxed);
    playGamePeak_.store(0.0f, std::memory_order_relaxed);
    playMicPeak_.store(0.0f, std::memory_order_relaxed);
    cancelGen_.fetch_add(1, std::memory_order_acq_rel);

    videoWorker_ = std::thread(&ClipPlayer::videoLoop, this, filePath, clampedStart);
    audioWorker_ = std::thread(&ClipPlayer::audioLoop, this, filePath, clampedStart);
    return true;
}

void ClipPlayer::close() {
    stop_.store(true, std::memory_order_release);
    audioClockLive_.store(false, std::memory_order_release);
    cancelGen_.fetch_add(1, std::memory_order_acq_rel);
    wakeWorkers();
    if (videoWorker_.joinable()) videoWorker_.join();
    if (audioWorker_.joinable()) audioWorker_.join();
    open_.store(false, std::memory_order_relaxed);
    playing_.store(false, std::memory_order_relaxed);
    scrubbing_.store(false, std::memory_order_relaxed);
    resumeAfterScrub_.store(false, std::memory_order_relaxed);
    seekPending_.store(false, std::memory_order_relaxed);
    hasNewFrame_.store(false, std::memory_order_relaxed);
    audioClockLive_.store(false, std::memory_order_relaxed);
    audCount_.store(0, std::memory_order_relaxed);
    playGamePeak_.store(0.0f, std::memory_order_relaxed);
    playMicPeak_.store(0.0f, std::memory_order_relaxed);
    currentPath_.clear();
    {
        std::lock_guard<std::mutex> lk(frameMtx_);
        std::vector<uint8_t>().swap(frameRgba_);
        frameW_ = frameH_ = framePitch_ = 0;
        frameDirty_ = false;
    }
    std::vector<uint8_t>().swap(uploadBuf_);
    uploadW_ = uploadH_ = uploadPitch_ = 0;
    bmpNeedsUpload_ = false;
    bmp_.Reset();
}

void ClipPlayer::setPlaying(bool play) {
    if (!open_.load(std::memory_order_relaxed)) return;
    if (scrubbing_.load(std::memory_order_acquire)) {
        resumeAfterScrub_.store(play, std::memory_order_relaxed);
        return;
    }
    if (play) {
        const double rIn = rangeInSec_.load(std::memory_order_relaxed);
        const double rOut = rangeOutSec_.load(std::memory_order_relaxed);
        const double dur = durSec_.load(std::memory_order_relaxed);
        const double endLim = (rOut > rIn + 0.25) ? rOut : dur;
        const double cur = posSec_.load(std::memory_order_relaxed);
        if (endLim > 0.2 && (cur >= endLim - 0.12 || cur < rIn - 0.1)) {
            seek(rIn);
        }
    } else {
        audioClockLive_.store(false, std::memory_order_release);
        cancelGen_.fetch_add(1, std::memory_order_acq_rel);
        playGamePeak_.store(0.0f, std::memory_order_relaxed);
        playMicPeak_.store(0.0f, std::memory_order_relaxed);
    }
    playing_.store(play, std::memory_order_release);
    wakeWorkers();
}

void ClipPlayer::togglePlay() { setPlaying(!playing_.load(std::memory_order_relaxed)); }

void ClipPlayer::seek(double sec) {
    if (!open_.load(std::memory_order_relaxed)) return;
    const double clamped = clampPos(sec);
    posSec_.store(clamped, std::memory_order_relaxed);
    seekReqSec_.store(clamped, std::memory_order_relaxed);
    audSeekReqSec_.store(clamped, std::memory_order_relaxed);
    seekPending_.store(true, std::memory_order_relaxed);
    audioClockLive_.store(false, std::memory_order_release);
    seekSeq_.fetch_add(1, std::memory_order_release);
    audSeekSeq_.fetch_add(1, std::memory_order_release);
    cancelGen_.fetch_add(1, std::memory_order_acq_rel);
    wakeWorkers();
}

void ClipPlayer::stepBy(double deltaSec) {
    if (open_.load(std::memory_order_relaxed)) {
        seek(posSec_.load(std::memory_order_relaxed) + deltaSec);
    }
}

void ClipPlayer::setVolume(float vol) {
    const float clamped = std::clamp(vol, 0.0f, 1.0f);
    const float prev = volume_.exchange(clamped, std::memory_order_relaxed);
    if (clamped <= 0.001f) {
        audioClockLive_.store(false, std::memory_order_release);
        cancelGen_.fetch_add(1, std::memory_order_acq_rel);
        playGamePeak_.store(0.0f, std::memory_order_relaxed);
        playMicPeak_.store(0.0f, std::memory_order_relaxed);
        wakeWorkers();
    } else if (prev <= 0.001f) {
        wakeWorkers();
    }
}

void ClipPlayer::setSpeed(float sp) {
    const float clamped = std::clamp(sp, 0.25f, 2.0f);
    speed_.store(clamped, std::memory_order_relaxed);
    if (std::abs(clamped - 1.0f) >= 0.1f) {
        audioClockLive_.store(false, std::memory_order_release);
        cancelGen_.fetch_add(1, std::memory_order_acq_rel);
    }
    wakeWorkers();
}

void ClipPlayer::setLoop(bool lp) { loop_.store(lp, std::memory_order_relaxed); }

void ClipPlayer::setPreviewRange(double inSec, double outSec) {
    rangeInSec_.store(std::max(0.0, inSec), std::memory_order_relaxed);
    rangeOutSec_.store(std::max(0.0, outSec), std::memory_order_relaxed);
}

void ClipPlayer::beginScrub() {
    if (!open_.load(std::memory_order_relaxed)) return;
    if (scrubbing_.exchange(true, std::memory_order_acq_rel)) return;
    const bool wasPlaying = playing_.exchange(false, std::memory_order_acq_rel);
    resumeAfterScrub_.store(wasPlaying, std::memory_order_relaxed);
    scrubTargetSec_.store(posSec_.load(std::memory_order_relaxed), std::memory_order_relaxed);
    audioClockLive_.store(false, std::memory_order_release);
    playGamePeak_.store(0.0f, std::memory_order_relaxed);
    playMicPeak_.store(0.0f, std::memory_order_relaxed);
    cancelGen_.fetch_add(1, std::memory_order_acq_rel);
    wakeWorkers();
}

void ClipPlayer::scrubTo(double sec) {
    if (!open_.load(std::memory_order_relaxed)) return;
    if (!scrubbing_.load(std::memory_order_acquire)) beginScrub();
    const double clamped = clampPos(sec);
    scrubTargetSec_.store(clamped, std::memory_order_relaxed);
    posSec_.store(clamped, std::memory_order_relaxed);
    scrubSeq_.fetch_add(1, std::memory_order_release);
    wakeWorkers();
}

void ClipPlayer::endScrub(double sec) {
    if (!open_.load(std::memory_order_relaxed)) return;
    const double clamped = clampPos(sec);
    const bool resume = resumeAfterScrub_.exchange(false, std::memory_order_acq_rel);
    posSec_.store(clamped, std::memory_order_relaxed);
    seekReqSec_.store(clamped, std::memory_order_relaxed);
    audSeekReqSec_.store(clamped, std::memory_order_relaxed);
    seekPending_.store(true, std::memory_order_relaxed);
    audioClockLive_.store(false, std::memory_order_release);
    seekSeq_.fetch_add(1, std::memory_order_release);
    audSeekSeq_.fetch_add(1, std::memory_order_release);
    cancelGen_.fetch_add(1, std::memory_order_acq_rel);
    scrubbing_.store(false, std::memory_order_release);
    if (resume) playing_.store(true, std::memory_order_release);
    wakeWorkers();
}

void ClipPlayer::setMixLevels(float gameVol, float micVol,
                              bool gameMute, bool micMute,
                              bool gameSolo, bool micSolo) {
    const float gRaw = std::clamp(gameVol, 0.0f, 2.0f);
    const float mRaw = std::clamp(micVol, 0.0f, 2.5f);
    float gEff = 0.0f;
    float mEff = 0.0f;
    if (gameSolo || micSolo) {
        gEff = (gameSolo && !gameMute) ? gRaw : 0.0f;
        mEff = (micSolo && !micMute) ? mRaw : 0.0f;
    } else {
        gEff = gameMute ? 0.0f : gRaw;
        mEff = micMute ? 0.0f : mRaw;
    }

    const float prevG = effGameVol_.exchange(gEff, std::memory_order_relaxed);
    const float prevM = effMicVol_.exchange(mEff, std::memory_order_relaxed);
    rawGameVol_.store(gRaw, std::memory_order_relaxed);
    rawMicVol_.store(mRaw, std::memory_order_relaxed);

    const bool isDefault = !gameMute && !micMute && !gameSolo && !micSolo &&
                           std::abs(gEff - 1.0f) < 0.005f && std::abs(mEff - 1.0f) < 0.005f;
    useDefaultMix_.store(isDefault, std::memory_order_relaxed);
    const int mode = isDefault ? 0 : ((gEff > 0.001f && mEff <= 0.001f) ? 1 : ((mEff > 0.001f && gEff <= 0.001f) ? 2 : 0));
    audioMode_.store(mode, std::memory_order_relaxed);
    mixGen_.fetch_add(1, std::memory_order_release);

    const bool nowSilent = (gEff <= 0.001f && mEff <= 0.001f);
    const bool wasSilent = (prevG <= 0.001f && prevM <= 0.001f);
    if (nowSilent) {
        audioClockLive_.store(false, std::memory_order_release);
        cancelGen_.fetch_add(1, std::memory_order_acq_rel);
        playGamePeak_.store(0.0f, std::memory_order_relaxed);
        playMicPeak_.store(0.0f, std::memory_order_relaxed);
        wakeWorkers();
    } else if (wasSilent) {
        wakeWorkers();
    }
}

void ClipPlayer::setAudioMode(int mode) {
    const int clamped = std::clamp(mode, 0, 2);
    audioMode_.store(clamped, std::memory_order_relaxed);
    const float gRaw = rawGameVol_.load(std::memory_order_relaxed);
    const float mRaw = rawMicVol_.load(std::memory_order_relaxed);
    float gEff = gRaw;
    float mEff = mRaw;
    bool isDefault = false;
    if (clamped == 0) {
        isDefault = std::abs(gRaw - 1.0f) < 0.005f && std::abs(mRaw - 1.0f) < 0.005f;
    } else if (clamped == 1) {
        mEff = 0.0f;
    } else {
        gEff = 0.0f;
    }
    effGameVol_.store(gEff, std::memory_order_relaxed);
    effMicVol_.store(mEff, std::memory_order_relaxed);
    useDefaultMix_.store(isDefault, std::memory_order_relaxed);
    mixGen_.fetch_add(1, std::memory_order_release);
    if (gEff <= 0.001f && mEff <= 0.001f) {
        audioClockLive_.store(false, std::memory_order_release);
        cancelGen_.fetch_add(1, std::memory_order_acq_rel);
        playGamePeak_.store(0.0f, std::memory_order_relaxed);
        playMicPeak_.store(0.0f, std::memory_order_relaxed);
    }
    wakeWorkers();
}

void ClipPlayer::resetBitmap() {
    bmp_.Reset();
    if (!uploadBuf_.empty() && uploadW_ > 0 && uploadH_ > 0) {
        bmpNeedsUpload_ = true;
    } else {
        std::lock_guard<std::mutex> lk(frameMtx_);
        if (!frameRgba_.empty() && frameW_ > 0 && frameH_ > 0) {
            frameDirty_ = true;
        }
    }
}

ID2D1Bitmap1* ClipPlayer::tickAndGetBitmap(ID2D1DeviceContext* dc) {
    if (!dc) return nullptr;
    {
        std::lock_guard<std::mutex> lk(frameMtx_);
        if (frameDirty_ && frameW_ > 0 && frameH_ > 0 && framePitch_ >= frameW_ * 4 &&
            frameRgba_.size() >= static_cast<size_t>(framePitch_) * frameH_) {
            uploadBuf_.swap(frameRgba_);
            uploadW_ = frameW_;
            uploadH_ = frameH_;
            uploadPitch_ = framePitch_;
            frameDirty_ = false;
            bmpNeedsUpload_ = true;
        }
    }
    if (bmpNeedsUpload_ && uploadW_ > 0 && uploadH_ > 0 &&
        uploadBuf_.size() >= static_cast<size_t>(uploadPitch_) * uploadH_) {
        if (!bmp_ || bmp_->GetPixelSize().width != uploadW_ || bmp_->GetPixelSize().height != uploadH_) {
            bmp_.Reset();
            const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
                D2D1_BITMAP_OPTIONS_NONE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
            if (SUCCEEDED(dc->CreateBitmap(D2D1::SizeU(uploadW_, uploadH_), uploadBuf_.data(), uploadPitch_, &bp, &bmp_))) {
                bmpNeedsUpload_ = false;
            }
        } else {
            const D2D1_RECT_U rc{0, 0, uploadW_, uploadH_};
            if (SUCCEEDED(bmp_->CopyFromMemory(&rc, uploadBuf_.data(), uploadPitch_))) {
                bmpNeedsUpload_ = false;
            }
        }
    }
    return bmp_.Get();
}

void ClipPlayer::audioLoop(std::wstring filePath, double startSec) {
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    auto coCleanup = [&]() {
        audioClockLive_.store(false, std::memory_order_release);
        playGamePeak_.store(0.0f, std::memory_order_relaxed);
        playMicPeak_.store(0.0f, std::memory_order_relaxed);
        if (SUCCEEDED(coHr)) CoUninitialize();
    };

    Microsoft::WRL::ComPtr<IMFAttributes> attr;
    if (SUCCEEDED(MFCreateAttributes(&attr, 3)) && attr) {
        attr->SetUINT32(MF_LOW_LATENCY, TRUE);
        attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, FALSE);
        attr->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, FALSE);
    }

    Microsoft::WRL::ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(filePath.c_str(), attr.Get(), &reader)) || !reader) {
        coCleanup();
        return;
    }

    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);

    DWORD rawAudIdx[4]{MAXDWORD, MAXDWORD, MAXDWORD, MAXDWORD};
    int rawAudCnt = 0;
    findAudioStreams(reader.Get(), rawAudIdx, rawAudCnt);

    DWORD audIdx[4]{MAXDWORD, MAXDWORD, MAXDWORD, MAXDWORD};
    int activeAudCnt = 0;
    for (int k = 0; k < rawAudCnt; ++k) {
        Microsoft::WRL::ComPtr<IMFMediaType> pcm;
        if (FAILED(MFCreateMediaType(&pcm)) || !pcm) continue;
        pcm->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        pcm->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        pcm->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        pcm->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        pcm->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        if (SUCCEEDED(reader->SetCurrentMediaType(rawAudIdx[k], nullptr, pcm.Get()))) {
            audIdx[activeAudCnt++] = rawAudIdx[k];
        }
    }

    audCount_.store(activeAudCnt, std::memory_order_release);
    if (activeAudCnt == 0) {
        coCleanup();
        return;
    }

    // Routing:
    //   3+ tracks (aud[0]=Mix, aud[1]=Game, aud[2]=Mic) -> pull Game + Mic directly (demand-driven)
    //   2 tracks  (aud[0]=Game, aud[1]=Mic)             -> pull Game + Mic directly (demand-driven)
    //   1 track   (aud[0]=Game)                         -> pull Game directly
    DWORD gameStream = MAXDWORD;
    DWORD micStream = MAXDWORD;
    bool hasDual = false;
    if (activeAudCnt >= 3) {
        gameStream = audIdx[1];
        micStream = audIdx[2];
        hasDual = true;
    } else if (activeAudCnt == 2) {
        gameStream = audIdx[0];
        micStream = audIdx[1];
        hasDual = true;
    } else {
        gameStream = audIdx[0];
        hasDual = false;
    }

    reader->SetStreamSelection(gameStream, TRUE);
    if (hasDual) {
        reader->SetStreamSelection(micStream, TRUE);
    }

    Microsoft::WRL::ComPtr<IAudioClient> aCli;
    Microsoft::WRL::ComPtr<IAudioRenderClient> aRen;
    UINT32 bufFrames = 0;
    detail::openWasapiRender(aCli, aRen, bufFrames, 60);

    PcmQueue qGame, qMic;
    std::vector<int16_t> mixBuf;
    mixBuf.reserve(kAudioChunkSamples);

    bool audRunning = false;
    bool audBaseSet = false;
    double audBasePts = 0.0;
    uint64_t framesWritten = 0;
    bool needAlign = true;
    int alignAttempts = 0;
    bool needResyncOnResume = false;
    bool gameEof = false;
    bool micEof = !hasDual;
    double gameTrimSec = -1.0;
    double micTrimSec = -1.0;

    auto stopAndResetWasapi = [&]() {
        if (aCli) {
            if (audRunning) {
                aCli->Stop();
                audRunning = false;
            }
            aCli->Reset();
        }
        audBaseSet = false;
        framesWritten = 0;
        audioClockLive_.store(false, std::memory_order_release);
    };

    auto seekAudioTo = [&](double targetSec) {
        stopAndResetWasapi();
        qGame.clear();
        qMic.clear();
        needAlign = true;
        alignAttempts = 0;
        gameEof = false;
        micEof = !hasDual;
        const double clamped = std::max(0.0, targetSec);
        reader->Flush(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS));
        PROPVARIANT sp{};
        InitPropVariantFromInt64(static_cast<LONGLONG>(clamped * kHnsPerSec), &sp);
        reader->SetCurrentPosition(GUID_NULL, sp);
        PropVariantClear(&sp);
        const double trim = (clamped > 0.02) ? std::max(0.0, clamped - 0.01) : -1.0;
        gameTrimSec = trim;
        micTrimSec = hasDual ? trim : -1.0;
        needResyncOnResume = false;
        playGamePeak_.store(0.0f, std::memory_order_relaxed);
        playMicPeak_.store(0.0f, std::memory_order_relaxed);
    };

    if (startSec > 0.02) {
        seekAudioTo(startSec);
    }

    while (!stop_.load(std::memory_order_relaxed)) {
        if (const double req = audSeekReqSec_.exchange(-1.0, std::memory_order_acq_rel); req >= 0.0) {
            seekAudioTo(req);
        }

        const bool isPlay = playing_.load(std::memory_order_acquire);
        const bool isScrub = scrubbing_.load(std::memory_order_acquire);
        const bool isSeeking = seekPending_.load(std::memory_order_acquire);
        const float curSpeed = speed_.load(std::memory_order_relaxed);
        const float masterVol = volume_.load(std::memory_order_relaxed);
        const float effG = effGameVol_.load(std::memory_order_relaxed);
        const float effM = effMicVol_.load(std::memory_order_relaxed);
        const bool isMuted = (masterVol <= 0.001f) ||
                             (!hasDual && effG <= 0.001f) ||
                             (hasDual && effG <= 0.001f && effM <= 0.001f);
        const bool wantAudio = (aCli != nullptr) && isPlay && !isScrub && !isSeeking &&
                               (std::abs(curSpeed - 1.0f) < 0.1f) && !isMuted;

        if (!wantAudio) {
            if (audRunning || audBaseSet) {
                stopAndResetWasapi();
                qGame.clear();
                qMic.clear();
                needAlign = true;
                alignAttempts = 0;
                needResyncOnResume = true;
            } else {
                audioClockLive_.store(false, std::memory_order_release);
            }
            playGamePeak_.store(0.0f, std::memory_order_relaxed);
            playMicPeak_.store(0.0f, std::memory_order_relaxed);

            std::unique_lock<std::mutex> lk(wakeMtx_);
            wakeCv_.wait_for(lk, std::chrono::milliseconds(50), [&]() {
                if (stop_.load(std::memory_order_relaxed)) return true;
                if (audSeekReqSec_.load(std::memory_order_relaxed) >= 0.0) return true;
                if (!aCli) return false;
                if (!playing_.load(std::memory_order_acquire)) return false;
                if (scrubbing_.load(std::memory_order_acquire)) return false;
                if (seekPending_.load(std::memory_order_acquire)) return false;
                if (std::abs(speed_.load(std::memory_order_relaxed) - 1.0f) >= 0.1f) return false;
                const float mv = volume_.load(std::memory_order_relaxed);
                const float eg = effGameVol_.load(std::memory_order_relaxed);
                const float em = effMicVol_.load(std::memory_order_relaxed);
                const bool m = (mv <= 0.001f) || (!hasDual && eg <= 0.001f) || (hasDual && eg <= 0.001f && em <= 0.001f);
                return !m;
            });
            continue;
        }

        if (needResyncOnResume) {
            seekAudioTo(posSec_.load(std::memory_order_relaxed));
        }

        const uint64_t expectedGen = cancelGen_.load(std::memory_order_acquire);

        // Explicit per-stream demand-driven pull: always fill whichever stem has fewer buffered samples.
        for (int pull = 0; pull < 16; ++pull) {
            if (stop_.load(std::memory_order_relaxed) ||
                cancelGen_.load(std::memory_order_relaxed) != expectedGen ||
                audSeekReqSec_.load(std::memory_order_relaxed) >= 0.0) {
                break;
            }
            if (hasDual) {
                const bool gReady = (qGame.size() >= kAudioChunkSamples) || gameEof;
                const bool mReady = (qMic.size() >= kAudioChunkSamples) || micEof;
                if (gReady && mReady) break;

                if (!gameEof && !micEof) {
                    if (qGame.size() <= qMic.size()) {
                        readAudioStreamIntoQueue(reader.Get(), gameStream, qGame, gameTrimSec, gameEof);
                    } else {
                        readAudioStreamIntoQueue(reader.Get(), micStream, qMic, micTrimSec, micEof);
                    }
                } else if (!gameEof) {
                    readAudioStreamIntoQueue(reader.Get(), gameStream, qGame, gameTrimSec, gameEof);
                } else if (!micEof) {
                    readAudioStreamIntoQueue(reader.Get(), micStream, qMic, micTrimSec, micEof);
                } else {
                    break;
                }
            } else {
                if (qGame.size() >= kAudioChunkSamples || gameEof) break;
                readAudioStreamIntoQueue(reader.Get(), gameStream, qGame, gameTrimSec, gameEof);
            }
        }

        if (stop_.load(std::memory_order_relaxed) ||
            cancelGen_.load(std::memory_order_relaxed) != expectedGen ||
            audSeekReqSec_.load(std::memory_order_relaxed) >= 0.0) {
            continue;
        }

        if (hasDual) {
            alignStemQueues(qGame, qMic, needAlign, alignAttempts);
        }

        size_t chunkSamples = 0;
        if (hasDual) {
            const size_t gAvail = qGame.size() & ~size_t(1);
            const size_t mAvail = qMic.size() & ~size_t(1);
            if (gAvail >= kAudioChunkSamples && mAvail >= kAudioChunkSamples) {
                chunkSamples = kAudioChunkSamples;
            } else if (micEof && gAvail > 0) {
                chunkSamples = std::min(gAvail, kAudioChunkSamples);
            } else if (gameEof && mAvail > 0) {
                chunkSamples = std::min(mAvail, kAudioChunkSamples);
            } else if (gameEof && micEof) {
                chunkSamples = std::min(std::max(gAvail, mAvail), kAudioChunkSamples);
            }
        } else {
            const size_t gAvail = qGame.size() & ~size_t(1);
            if (gAvail >= kAudioChunkSamples || (gameEof && gAvail > 0)) {
                chunkSamples = std::min(gAvail, kAudioChunkSamples);
            }
        }

        if (chunkSamples == 0) {
            if (gameEof && micEof) {
                // Drain remaining WASAPI hardware buffer while updating master clock, then idle until seek/loop.
                if (audRunning && audBaseSet) {
                    UINT32 pad = 0;
                    if (SUCCEEDED(aCli->GetCurrentPadding(&pad)) && pad > 0) {
                        const uint64_t played = (framesWritten > static_cast<uint64_t>(pad))
                            ? (framesWritten - static_cast<uint64_t>(pad)) : 0ULL;
                        audioClockSec_.store(audBasePts + static_cast<double>(played) / 48000.0,
                                             std::memory_order_release);
                        audioClockLive_.store(true, std::memory_order_release);
                        std::unique_lock<std::mutex> lk(wakeMtx_);
                        wakeCv_.wait_for(lk, std::chrono::milliseconds(10), [&]() {
                            return stop_.load(std::memory_order_relaxed) ||
                                   audSeekReqSec_.load(std::memory_order_relaxed) >= 0.0 ||
                                   !playing_.load(std::memory_order_acquire) ||
                                   scrubbing_.load(std::memory_order_acquire);
                        });
                        continue;
                    }
                    stopAndResetWasapi();
                }
                playGamePeak_.store(0.0f, std::memory_order_relaxed);
                playMicPeak_.store(0.0f, std::memory_order_relaxed);
                std::unique_lock<std::mutex> lk(wakeMtx_);
                wakeCv_.wait_for(lk, std::chrono::milliseconds(50), [&]() {
                    return stop_.load(std::memory_order_relaxed) ||
                           audSeekReqSec_.load(std::memory_order_relaxed) >= 0.0 ||
                           !playing_.load(std::memory_order_acquire) ||
                           scrubbing_.load(std::memory_order_acquire);
                });
            }
            continue;
        }

        double chunkPts = 0.0;
        if (!qGame.empty() && qGame.startPts >= 0.0) {
            chunkPts = (!qMic.empty() && qMic.startPts >= 0.0)
                ? std::min(qGame.startPts, qMic.startPts)
                : qGame.startPts;
        } else if (!qMic.empty() && qMic.startPts >= 0.0) {
            chunkPts = qMic.startPts;
        } else {
            chunkPts = posSec_.load(std::memory_order_relaxed);
        }

        const size_t gTake = std::min(chunkSamples, qGame.size() & ~size_t(1));
        const size_t mTake = hasDual ? std::min(chunkSamples, qMic.size() & ~size_t(1)) : 0;
        const int16_t* gPtr = (gTake > 0) ? qGame.data() : nullptr;
        const int16_t* mPtr = (mTake > 0) ? qMic.data() : nullptr;

        const float gGain = effG * masterVol;
        const float mGain = hasDual ? (effM * masterVol) : 0.0f;

        const float gPk = (gPtr && effG > 0.001f)
            ? std::clamp(computePcmPeak(gPtr, gTake) * effG, 0.0f, 1.0f)
            : 0.0f;
        const float mPk = (mPtr && hasDual && effM > 0.001f)
            ? std::clamp(computePcmPeak(mPtr, mTake) * effM, 0.0f, 1.0f)
            : 0.0f;
        playGamePeak_.store(gPk, std::memory_order_relaxed);
        playMicPeak_.store(mPk, std::memory_order_relaxed);

        mixBuf.resize(chunkSamples);
        for (size_t i = 0; i < chunkSamples; ++i) {
            const float gs = (i < gTake) ? static_cast<float>(gPtr[i]) : 0.0f;
            const float ms = (i < mTake) ? static_cast<float>(mPtr[i]) : 0.0f;
            mixBuf[i] = softLimitSample(gs * gGain + ms * mGain);
        }

        if (gTake > 0) qGame.consume(gTake);
        if (mTake > 0) qMic.consume(mTake);

        if (!audBaseSet) {
            audBasePts = chunkPts;
            framesWritten = 0;
            audBaseSet = true;
        }
        if (!audRunning) {
            if (FAILED(aCli->Start())) {
                stopAndResetWasapi();
                aRen.Reset();
                aCli.Reset();
                detail::openWasapiRender(aCli, aRen, bufFrames, 60);
                continue;
            }
            audRunning = true;
        }

        const UINT32 chunkFrames = static_cast<UINT32>(chunkSamples / 2);
        const bool wrote = detail::writeWasapiStereo(aCli.Get(), aRen.Get(), bufFrames,
                                                     mixBuf.data(), chunkFrames, 1.0f,
                                                     stop_, &cancelGen_, expectedGen);
        if (wrote) {
            framesWritten += chunkFrames;
            UINT32 pad = 0;
            if (SUCCEEDED(aCli->GetCurrentPadding(&pad))) {
                const uint64_t played = (framesWritten > static_cast<uint64_t>(pad))
                    ? (framesWritten - static_cast<uint64_t>(pad)) : 0ULL;
                const double liveSec = audBasePts + static_cast<double>(played) / 48000.0;
                audioClockSec_.store(liveSec, std::memory_order_release);
                audioClockLive_.store(true, std::memory_order_release);
            }
        } else if (!stop_.load(std::memory_order_relaxed) &&
                   cancelGen_.load(std::memory_order_relaxed) == expectedGen) {
            UINT32 pad = 0;
            if (aCli->GetCurrentPadding(&pad) == AUDCLNT_E_DEVICE_INVALIDATED) {
                stopAndResetWasapi();
                aRen.Reset();
                aCli.Reset();
                detail::openWasapiRender(aCli, aRen, bufFrames, 60);
            }
        }
    }

    stopAndResetWasapi();
    coCleanup();
}

void ClipPlayer::videoLoop(std::wstring filePath, double startSec) {
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    auto coCleanup = [&]() {
        if (SUCCEEDED(coHr)) CoUninitialize();
    };

    auto failOpen = [&]() {
        open_.store(false, std::memory_order_relaxed);
        playing_.store(false, std::memory_order_relaxed);
        seekPending_.store(false, std::memory_order_relaxed);
        audioClockLive_.store(false, std::memory_order_release);
        cancelGen_.fetch_add(1, std::memory_order_acq_rel);
        wakeWorkers();
        coCleanup();
    };

    // Dedicated HW-DXVA D3D11 device + MF DXGI Device Manager (gracefully falls back to SW if unavailable).
    Microsoft::WRL::ComPtr<ID3D11Device> d3dDev;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> d3dCtx;
    Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> dxgiMgr;
    UINT resetToken = 0;
    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0
    };
    if (SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                    D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                                    levels, static_cast<UINT>(sizeof(levels) / sizeof(levels[0])),
                                    D3D11_SDK_VERSION, &d3dDev, nullptr, &d3dCtx)) && d3dDev) {
        Microsoft::WRL::ComPtr<ID3D10Multithread> mt;
        if (SUCCEEDED(d3dDev.As(&mt)) && mt) {
            mt->SetMultithreadProtected(TRUE);
        }
        if (SUCCEEDED(MFCreateDXGIDeviceManager(&resetToken, &dxgiMgr)) && dxgiMgr) {
            if (FAILED(dxgiMgr->ResetDevice(d3dDev.Get(), resetToken))) {
                dxgiMgr.Reset();
            }
        }
    }

    GpuReadbackState gpuRb{};
    Microsoft::WRL::ComPtr<IMFSourceReader> reader;
    DWORD vidIdx = MAXDWORD;
    if (!openVideoReader(filePath, dxgiMgr.Get(), reader, vidIdx) || !reader) {
        failOpen();
        return;
    }

    VideoFormatInfo vfmt{};
    refreshVideoFormat(reader.Get(), vidIdx, vfmt);
    clipFps_.store(vfmt.fps, std::memory_order_relaxed);

    double durationSec = 0.0;
    PROPVARIANT dv{};
    if (SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE),
                                                   MF_PD_DURATION, &dv))) {
        ULONGLONG d100 = 0;
        PropVariantToUInt64(dv, &d100);
        PropVariantClear(&dv);
        durationSec = static_cast<double>(d100) / kHnsPerSec;
        durSec_.store(durationSec, std::memory_order_relaxed);
    }

    std::vector<uint8_t> staging;
    auto publishVideoSample = [&](IMFSample* samp) -> bool {
        if (!extractVideoFrame(samp, d3dDev.Get(), d3dCtx.Get(), vfmt, gpuRb, staging)) return false;
        {
            std::lock_guard<std::mutex> lk(frameMtx_);
            frameW_ = vfmt.w;
            frameH_ = vfmt.h;
            framePitch_ = vfmt.w * 4;
            frameRgba_.swap(staging);
            frameDirty_ = true;
        }
        hasNewFrame_.store(true, std::memory_order_release);
        notifyFrameReady();
        return true;
    };

    auto triggerSyncedLoopSeek = [&](double targetSec) {
        posSec_.store(targetSec, std::memory_order_relaxed);
        seekReqSec_.store(targetSec, std::memory_order_relaxed);
        audSeekReqSec_.store(targetSec, std::memory_order_relaxed);
        seekPending_.store(true, std::memory_order_relaxed);
        audioClockLive_.store(false, std::memory_order_release);
        seekSeq_.fetch_add(1, std::memory_order_release);
        audSeekSeq_.fetch_add(1, std::memory_order_release);
        cancelGen_.fetch_add(1, std::memory_order_acq_rel);
        wakeWorkers();
    };

    auto clockAnchor = std::chrono::steady_clock::now();
    double mediaAnchor = 0.0;
    double lastDecodedVidPts = -1.0;
    float lastSpeed = speed_.load(std::memory_order_relaxed);
    uint64_t lastHandledScrubSeq = 0;
    bool vidEof = false;
    bool forceOneFrame = !playing_.load(std::memory_order_relaxed);
    int consecSkips = 0;

    // Optional initial seek so opening at startSec never flashes frame 0.
    const double initStart = (durationSec > 0.0)
        ? std::clamp(startSec, 0.0, durationSec)
        : std::max(0.0, startSec);
    if (initStart > 0.02 && seekSeq_.load(std::memory_order_acquire) == 0 &&
        seekReqSec_.load(std::memory_order_relaxed) < 0.0) {
        seekReqSec_.store(initStart, std::memory_order_relaxed);
        if (std::abs(initStart - startSec) > 0.015) {
            audSeekReqSec_.store(initStart, std::memory_order_relaxed);
            audSeekSeq_.fetch_add(1, std::memory_order_release);
        }
        seekPending_.store(true, std::memory_order_relaxed);
        seekSeq_.fetch_add(1, std::memory_order_release);
        posSec_.store(initStart, std::memory_order_relaxed);
        mediaAnchor = initStart;
    }

    while (!stop_.load(std::memory_order_relaxed)) {
        // --- Instant Zero-Buffer Scrubbing ---
        if (scrubbing_.load(std::memory_order_acquire)) {
            seekPending_.store(false, std::memory_order_relaxed);
            forceOneFrame = false;
            consecSkips = 0;

            const uint64_t seq = scrubSeq_.load(std::memory_order_acquire);
            if (seq == lastHandledScrubSeq) {
                std::unique_lock<std::mutex> lk(wakeMtx_);
                wakeCv_.wait_for(lk, std::chrono::milliseconds(50), [&]() {
                    return stop_.load(std::memory_order_relaxed) ||
                           !scrubbing_.load(std::memory_order_acquire) ||
                           scrubSeq_.load(std::memory_order_acquire) != lastHandledScrubSeq;
                });
                continue;
            }

            lastHandledScrubSeq = seq;
            const double target = scrubTargetSec_.load(std::memory_order_relaxed);
            const auto budgetStart = std::chrono::steady_clock::now();
            const bool canForward = (lastDecodedVidPts >= 0.0 && target > lastDecodedVidPts &&
                                     (target - lastDecodedVidPts) <= 0.35 && !vidEof);

            if (canForward) {
                Microsoft::WRL::ComPtr<IMFSample> lastSamp;
                for (int step = 0; step < kScrubMaxRefineFrames; ++step) {
                    if (stop_.load(std::memory_order_relaxed) ||
                        !scrubbing_.load(std::memory_order_acquire) ||
                        scrubSeq_.load(std::memory_order_acquire) != seq ||
                        elapsedMsSince(budgetStart) >= kScrubBudgetMs) {
                        break;
                    }
                    DWORD strm = 0, fl = 0;
                    LONGLONG ts = 0;
                    Microsoft::WRL::ComPtr<IMFSample> samp;
                    if (FAILED(reader->ReadSample(vidIdx, 0, &strm, &fl, &ts, &samp))) break;
                    if (fl & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                        refreshVideoFormat(reader.Get(), vidIdx, vfmt);
                        clipFps_.store(vfmt.fps, std::memory_order_relaxed);
                    }
                    if (fl & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) {
                        vidEof = true;
                        break;
                    }
                    if (!samp) continue;
                    const double pts = static_cast<double>(ts) / kHnsPerSec;
                    lastDecodedVidPts = pts;
                    lastSamp = samp;
                    if (pts >= target - 0.02) {
                        publishVideoSample(samp.Get());
                        lastSamp.Reset();
                        break;
                    }
                }
                if (lastSamp && scrubSeq_.load(std::memory_order_acquire) == seq) {
                    publishVideoSample(lastSamp.Get());
                }
            } else {
                reader->Flush(vidIdx);
                PROPVARIANT sp{};
                InitPropVariantFromInt64(static_cast<LONGLONG>(target * kHnsPerSec), &sp);
                reader->SetCurrentPosition(GUID_NULL, sp);
                PropVariantClear(&sp);
                vidEof = false;

                // Publish the very first decoded keyframe immediately (~10-20ms).
                for (int tries = 0; tries < 12; ++tries) {
                    if (stop_.load(std::memory_order_relaxed) || !scrubbing_.load(std::memory_order_acquire)) break;
                    DWORD strm = 0, fl = 0;
                    LONGLONG ts = 0;
                    Microsoft::WRL::ComPtr<IMFSample> samp;
                    if (FAILED(reader->ReadSample(vidIdx, 0, &strm, &fl, &ts, &samp))) break;
                    if (fl & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                        refreshVideoFormat(reader.Get(), vidIdx, vfmt);
                        clipFps_.store(vfmt.fps, std::memory_order_relaxed);
                    }
                    if (fl & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) {
                        vidEof = true;
                        break;
                    }
                    if (!samp) continue;
                    lastDecodedVidPts = static_cast<double>(ts) / kHnsPerSec;
                    publishVideoSample(samp.Get());
                    break;
                }

                // Refine forward toward target under strict 60ms / 40-frame budget, aborting if scrubSeq_ changes.
                if (!vidEof && lastDecodedVidPts >= 0.0 && lastDecodedVidPts < target - 0.025) {
                    Microsoft::WRL::ComPtr<IMFSample> bestSamp;
                    for (int refine = 0; refine < kScrubMaxRefineFrames; ++refine) {
                        if (stop_.load(std::memory_order_relaxed) ||
                            !scrubbing_.load(std::memory_order_acquire) ||
                            scrubSeq_.load(std::memory_order_acquire) != seq ||
                            elapsedMsSince(budgetStart) >= kScrubBudgetMs) {
                            break;
                        }
                        DWORD strm = 0, fl = 0;
                        LONGLONG ts = 0;
                        Microsoft::WRL::ComPtr<IMFSample> samp;
                        if (FAILED(reader->ReadSample(vidIdx, 0, &strm, &fl, &ts, &samp))) break;
                        if (fl & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                            refreshVideoFormat(reader.Get(), vidIdx, vfmt);
                            clipFps_.store(vfmt.fps, std::memory_order_relaxed);
                        }
                        if (fl & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) {
                            vidEof = true;
                            break;
                        }
                        if (!samp) continue;
                        const double pts = static_cast<double>(ts) / kHnsPerSec;
                        lastDecodedVidPts = pts;
                        bestSamp = samp;
                        if (pts >= target - 0.02) {
                            publishVideoSample(samp.Get());
                            bestSamp.Reset();
                            break;
                        }
                    }
                    if (bestSamp && scrubSeq_.load(std::memory_order_acquire) == seq) {
                        publishVideoSample(bestSamp.Get());
                    }
                }
            }
            continue;
        }

        // --- Instant Zero-Buffer Click-Seek / End-Scrub Settle ---
        if (const double req = seekReqSec_.exchange(-1.0, std::memory_order_acq_rel); req >= 0.0) {
            const uint64_t mySeekSeq = seekSeq_.load(std::memory_order_acquire);
            const auto budgetStart = std::chrono::steady_clock::now();

            reader->Flush(vidIdx);
            PROPVARIANT sp{};
            InitPropVariantFromInt64(static_cast<LONGLONG>(req * kHnsPerSec), &sp);
            reader->SetCurrentPosition(GUID_NULL, sp);
            PropVariantClear(&sp);
            vidEof = false;
            consecSkips = 0;

            double settledPts = req;
            bool publishedFirst = false;

            // Publish the very first decoded keyframe immediately (~10-20ms) for zero buffering freeze.
            for (int tries = 0; tries < 12; ++tries) {
                if (stop_.load(std::memory_order_relaxed) ||
                    scrubbing_.load(std::memory_order_acquire) ||
                    seekSeq_.load(std::memory_order_acquire) != mySeekSeq) {
                    break;
                }
                DWORD strm = 0, fl = 0;
                LONGLONG ts = 0;
                Microsoft::WRL::ComPtr<IMFSample> samp;
                if (FAILED(reader->ReadSample(vidIdx, 0, &strm, &fl, &ts, &samp))) break;
                if (fl & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                    refreshVideoFormat(reader.Get(), vidIdx, vfmt);
                    clipFps_.store(vfmt.fps, std::memory_order_relaxed);
                }
                if (fl & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) {
                    vidEof = true;
                    break;
                }
                if (!samp) continue;
                const double pts = static_cast<double>(ts) / kHnsPerSec;
                lastDecodedVidPts = pts;
                settledPts = pts;
                publishVideoSample(samp.Get());
                publishedFirst = true;
                break;
            }

            // Refine forward toward exact target (keyframe is already visible; aborts instantly on newer seek/scrub).
            if (publishedFirst && !vidEof && settledPts < req - 0.025) {
                const auto refineStart = std::chrono::steady_clock::now();
                Microsoft::WRL::ComPtr<IMFSample> bestSamp;
                double bestPts = settledPts;
                for (int refine = 0; refine < kSeekMaxRefineFrames; ++refine) {
                    if (stop_.load(std::memory_order_relaxed) ||
                        scrubbing_.load(std::memory_order_acquire) ||
                        seekSeq_.load(std::memory_order_acquire) != mySeekSeq ||
                        elapsedMsSince(refineStart) >= kSeekBudgetMs) {
                        break;
                    }
                    DWORD strm = 0, fl = 0;
                    LONGLONG ts = 0;
                    Microsoft::WRL::ComPtr<IMFSample> samp;
                    if (FAILED(reader->ReadSample(vidIdx, 0, &strm, &fl, &ts, &samp))) break;
                    if (fl & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                        refreshVideoFormat(reader.Get(), vidIdx, vfmt);
                        clipFps_.store(vfmt.fps, std::memory_order_relaxed);
                    }
                    if (fl & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) {
                        vidEof = true;
                        break;
                    }
                    if (!samp) continue;
                    const double pts = static_cast<double>(ts) / kHnsPerSec;
                    lastDecodedVidPts = pts;
                    bestSamp = samp;
                    bestPts = pts;
                    if (pts >= req - 0.02) break;
                }
                if (bestSamp && !stop_.load(std::memory_order_relaxed) &&
                    !scrubbing_.load(std::memory_order_acquire) &&
                    seekSeq_.load(std::memory_order_acquire) == mySeekSeq) {
                    publishVideoSample(bestSamp.Get());
                    settledPts = bestPts;
                }
            }

            if (!stop_.load(std::memory_order_relaxed) &&
                !scrubbing_.load(std::memory_order_acquire) &&
                seekSeq_.load(std::memory_order_acquire) == mySeekSeq) {
                posSec_.store(settledPts, std::memory_order_relaxed);
                mediaAnchor = settledPts;
                clockAnchor = std::chrono::steady_clock::now();
                forceOneFrame = false;

                // Lock audio worker to the exact settled video frame timestamp before releasing seekPending_.
                if (std::abs(settledPts - req) > 0.015) {
                    audSeekReqSec_.store(settledPts, std::memory_order_relaxed);
                    audSeekSeq_.fetch_add(1, std::memory_order_release);
                    cancelGen_.fetch_add(1, std::memory_order_acq_rel);
                }
                seekPending_.store(false, std::memory_order_release);
                wakeWorkers();
            }
            continue;
        }

        const bool isPlay = playing_.load(std::memory_order_acquire);
        if (!isPlay && !forceOneFrame) {
            std::unique_lock<std::mutex> lk(wakeMtx_);
            wakeCv_.wait_for(lk, std::chrono::milliseconds(100), [&]() {
                return stop_.load(std::memory_order_relaxed) ||
                       playing_.load(std::memory_order_acquire) ||
                       scrubbing_.load(std::memory_order_acquire) ||
                       seekReqSec_.load(std::memory_order_relaxed) >= 0.0;
            });
            mediaAnchor = posSec_.load(std::memory_order_relaxed);
            clockAnchor = std::chrono::steady_clock::now();
            consecSkips = 0;
            continue;
        }

        const float curSpeed = speed_.load(std::memory_order_relaxed);
        if (std::abs(curSpeed - lastSpeed) > 0.01f) {
            lastSpeed = curSpeed;
            mediaAnchor = posSec_.load(std::memory_order_relaxed);
            clockAnchor = std::chrono::steady_clock::now();
        }

        DWORD strm = 0, fl = 0;
        LONGLONG ts = 0;
        Microsoft::WRL::ComPtr<IMFSample> samp;
        if (FAILED(reader->ReadSample(vidIdx, 0, &strm, &fl, &ts, &samp))) {
            break;
        }

        if (fl & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            refreshVideoFormat(reader.Get(), vidIdx, vfmt);
            clipFps_.store(vfmt.fps, std::memory_order_relaxed);
        }

        if (fl & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) {
            vidEof = true;
            forceOneFrame = false;
            seekPending_.store(false, std::memory_order_release);
            if (loop_.load(std::memory_order_relaxed) && playing_.load(std::memory_order_relaxed)) {
                triggerSyncedLoopSeek(rangeInSec_.load(std::memory_order_relaxed));
            } else {
                playing_.store(false, std::memory_order_release);
                audioClockLive_.store(false, std::memory_order_release);
                cancelGen_.fetch_add(1, std::memory_order_acq_rel);
                wakeWorkers();
            }
            continue;
        }
        if (!samp) continue;

        const double ptsSec = static_cast<double>(ts) / kHnsPerSec;
        lastDecodedVidPts = ptsSec;

        if (forceOneFrame) {
            mediaAnchor = ptsSec;
            clockAnchor = std::chrono::steady_clock::now();
            forceOneFrame = false;
            consecSkips = 0;
            publishVideoSample(samp.Get());
            posSec_.store(ptsSec, std::memory_order_relaxed);
            continue;
        }

        // Butter-smooth 60 FPS pacing against live WASAPI master clock (or wall-clock when muted / non-1x).
        const bool useAudClk = audioClockLive_.load(std::memory_order_acquire) &&
                               std::abs(curSpeed - 1.0f) < 0.05f;
        double clk = 0.0;
        if (useAudClk) {
            clk = audioClockSec_.load(std::memory_order_acquire);
            mediaAnchor = clk;
            clockAnchor = std::chrono::steady_clock::now();
        } else {
            const double elapsed = std::chrono::duration<double>(
                std::chrono::steady_clock::now() - clockAnchor).count();
            clk = mediaAnchor + elapsed * static_cast<double>(std::max(0.25f, curSpeed));
        }

        const double diff = ptsSec - clk;
        if (diff > 0.002) {
            if (diff > 0.6 && !useAudClk) {
                mediaAnchor = ptsSec;
                clockAnchor = std::chrono::steady_clock::now();
            } else {
                const double waitSec = std::min(diff / static_cast<double>(std::max(0.25f, curSpeed)), 0.5);
                std::unique_lock<std::mutex> lk(wakeMtx_);
                wakeCv_.wait_for(lk, std::chrono::duration<double>(waitSec), [&]() {
                    return stop_.load(std::memory_order_relaxed) ||
                           scrubbing_.load(std::memory_order_acquire) ||
                           seekReqSec_.load(std::memory_order_relaxed) >= 0.0 ||
                           !playing_.load(std::memory_order_acquire) ||
                           std::abs(speed_.load(std::memory_order_relaxed) - curSpeed) > 0.01f;
                });
                if (stop_.load(std::memory_order_relaxed) ||
                    scrubbing_.load(std::memory_order_acquire) ||
                    !playing_.load(std::memory_order_acquire) ||
                    seekReqSec_.load(std::memory_order_relaxed) >= 0.0) {
                    continue;
                }
            }
            consecSkips = 0;
        } else if (diff < -0.045) {
            if (consecSkips < kMaxConsecutiveVideoSkips) {
                ++consecSkips;
                continue;
            }
            consecSkips = 0;
            if (!useAudClk && diff < -0.25) {
                mediaAnchor = ptsSec;
                clockAnchor = std::chrono::steady_clock::now();
            }
        } else {
            consecSkips = 0;
        }

        publishVideoSample(samp.Get());
        posSec_.store(ptsSec, std::memory_order_relaxed);

        const double rIn = rangeInSec_.load(std::memory_order_relaxed);
        const double rOut = rangeOutSec_.load(std::memory_order_relaxed);
        if (playing_.load(std::memory_order_relaxed) && rOut > rIn + 0.25 && ptsSec >= rOut - 0.02) {
            if (loop_.load(std::memory_order_relaxed)) {
                triggerSyncedLoopSeek(rIn);
            } else {
                playing_.store(false, std::memory_order_release);
                audioClockLive_.store(false, std::memory_order_release);
                cancelGen_.fetch_add(1, std::memory_order_acq_rel);
                wakeWorkers();
            }
        }
    }

    playing_.store(false, std::memory_order_relaxed);
    open_.store(false, std::memory_order_relaxed);
    audioClockLive_.store(false, std::memory_order_release);
    cancelGen_.fetch_add(1, std::memory_order_acq_rel);
    wakeWorkers();
    coCleanup();
}

} // namespace snapback
