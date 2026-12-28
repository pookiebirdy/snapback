// clip_player.cpp — C++20, Windows 10/11 x64. Low-latency HW A/V player, instant scrub, live stem mixer, O(1) D2D swap.
#include "clip_player.hpp"
#include "audio_loopback.hpp"

#include <audioclient.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <propvarutil.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace snapback {
namespace {

constexpr double kHnsPerSec = 10000000.0;
constexpr size_t kMixChunkSamples = 1920;   // 20 ms at 48 kHz stereo (960 frames)
constexpr size_t kStallDrainSamples = 9600; // 100 ms fallback drain if partner track stalls
constexpr size_t kMaxQueueSamples = 96000;  // 1.0 s hard ceiling per stem queue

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
    int peak = 0;
    for (size_t i = 0; i < nSamples; ++i) {
        const int a = (s16[i] == -32768) ? 32768 : std::abs(static_cast<int>(s16[i]));
        if (a > peak) peak = a;
    }
    return std::clamp(static_cast<float>(peak) / 32768.0f, 0.0f, 1.0f);
}

void findStreams(IMFSourceReader* r, DWORD& vidIdx, DWORD audIdx[3], int& audCnt) {
    vidIdx = MAXDWORD;
    audIdx[0] = audIdx[1] = audIdx[2] = MAXDWORD;
    audCnt = 0;
    for (DWORD i = 0; i < 8; ++i) {
        Microsoft::WRL::ComPtr<IMFMediaType> mt;
        if (FAILED(r->GetNativeMediaType(i, 0, &mt))) break;
        GUID maj{};
        if (SUCCEEDED(mt->GetMajorType(&maj))) {
            if (maj == MFMediaType_Video && vidIdx == MAXDWORD) vidIdx = i;
            else if (maj == MFMediaType_Audio && audCnt < 3) audIdx[audCnt++] = i;
        }
    }
}

void refreshVideoFormat(IMFSourceReader* r, DWORD vidIdx, uint32_t& w, uint32_t& h, LONG& stride, float& fps) {
    Microsoft::WRL::ComPtr<IMFMediaType> vCur;
    if (SUCCEEDED(r->GetCurrentMediaType(vidIdx, &vCur)) && vCur) {
        uint32_t nw = 0, nh = 0;
        if (SUCCEEDED(MFGetAttributeSize(vCur.Get(), MF_MT_FRAME_SIZE, &nw, &nh)) && nw > 0 && nh > 0) {
            w = nw;
            h = nh;
        }
        // Crop macroblock padding (e.g. 1088 -> 1080) to eliminate green bottom YUV padding lines
        MFVideoArea area{};
        UINT32 areaBytes = 0;
        if ((SUCCEEDED(vCur->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&area), sizeof(area), &areaBytes)) && areaBytes == sizeof(area)) ||
            (SUCCEEDED(vCur->GetBlob(MF_MT_GEOMETRIC_APERTURE, reinterpret_cast<UINT8*>(&area), sizeof(area), &areaBytes)) && areaBytes == sizeof(area))) {
            if (area.Area.cx > 0 && static_cast<uint32_t>(area.Area.cx) <= w) w = static_cast<uint32_t>(area.Area.cx);
            if (area.Area.cy > 0 && static_cast<uint32_t>(area.Area.cy) <= h) h = static_cast<uint32_t>(area.Area.cy);
        } else {
            Microsoft::WRL::ComPtr<IMFMediaType> vNat;
            uint32_t natW = 0, natH = 0;
            if (SUCCEEDED(r->GetNativeMediaType(vidIdx, 0, &vNat)) && vNat &&
                SUCCEEDED(MFGetAttributeSize(vNat.Get(), MF_MT_FRAME_SIZE, &natW, &natH))) {
                if (natW > 0 && natW < w) w = natW;
                if (natH > 0 && natH < h) h = natH;
            }
        }
        UINT32 st = 0;
        if (SUCCEEDED(vCur->GetUINT32(MF_MT_DEFAULT_STRIDE, &st)) && st != 0) {
            stride = static_cast<LONG>(st);
        } else if (nw > 0) {
            stride = static_cast<LONG>(nw * 4);
        } else if (w > 0) {
            stride = static_cast<LONG>(w * 4);
        }
        UINT32 fNum = 0, fDen = 0;
        if (SUCCEEDED(MFGetAttributeRatio(vCur.Get(), MF_MT_FRAME_RATE, &fNum, &fDen)) && fNum > 0 && fDen > 0) {
            const float f = static_cast<float>(fNum) / static_cast<float>(fDen);
            if (f >= 1.0f && f <= 240.0f) fps = f;
        } else {
            Microsoft::WRL::ComPtr<IMFMediaType> vNat;
            if (SUCCEEDED(r->GetNativeMediaType(vidIdx, 0, &vNat)) && vNat &&
                SUCCEEDED(MFGetAttributeRatio(vNat.Get(), MF_MT_FRAME_RATE, &fNum, &fDen)) && fNum > 0 && fDen > 0) {
                const float f = static_cast<float>(fNum) / static_cast<float>(fDen);
                if (f >= 1.0f && f <= 240.0f) fps = f;
            }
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

bool extractVideoFrame(IMFSample* samp, uint32_t w, uint32_t h, LONG defaultStride, std::vector<uint8_t>& dst) {
    if (!samp || w == 0 || h == 0) return false;
    const size_t rowBytes = static_cast<size_t>(w) * 4;
    DWORD bufCount = 0;
    if (SUCCEEDED(samp->GetBufferCount(&bufCount)) && bufCount == 1) {
        Microsoft::WRL::ComPtr<IMFMediaBuffer> buf;
        if (SUCCEEDED(samp->GetBufferByIndex(0, &buf)) && buf) {
            Microsoft::WRL::ComPtr<IMF2DBuffer> buf2d;
            if (SUCCEEDED(buf.As(&buf2d)) && buf2d) {
                BYTE* scan0 = nullptr;
                LONG pitch = 0;
                if (SUCCEEDED(buf2d->Lock2D(&scan0, &pitch))) {
                    bool ok = false;
                    if (scan0 && pitch != 0 && static_cast<size_t>(std::abs(pitch)) >= rowBytes) {
                        copyFromScanline0(scan0, w, h, pitch, dst);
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
    const LONG stride = (defaultStride != 0) ? defaultStride : static_cast<LONG>(rowBytes);
    const size_t absPitch = static_cast<size_t>(std::abs(stride));
    if (p && absPitch >= rowBytes && len >= absPitch * h) {
        const uint8_t* scan0 = (stride < 0)
            ? (p + static_cast<size_t>(h - 1) * absPitch)
            : p;
        copyFromScanline0(scan0, w, h, stride, dst);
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

} // namespace

void ClipPlayer::wakeWorker() {
    { std::lock_guard<std::mutex> lk(wakeMtx_); }
    wakeCv_.notify_all();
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
    scrubTargetSec_.store(clampedStart, std::memory_order_relaxed);
    scrubSeq_.store(0, std::memory_order_relaxed);
    audCount_.store(0, std::memory_order_relaxed);
    rangeInSec_.store(0.0, std::memory_order_relaxed);
    rangeOutSec_.store(0.0, std::memory_order_relaxed);
    hasNewFrame_.store(false, std::memory_order_relaxed);
    clipFps_.store(60.0f, std::memory_order_relaxed);
    playGamePeak_.store(0.0f, std::memory_order_relaxed);
    playMicPeak_.store(0.0f, std::memory_order_relaxed);
    cancelGen_.fetch_add(1, std::memory_order_acq_rel);
    worker_ = std::thread(&ClipPlayer::playLoop, this, filePath, clampedStart);
    return true;
}

void ClipPlayer::close() {
    stop_.store(true, std::memory_order_release);
    cancelGen_.fetch_add(1, std::memory_order_acq_rel);
    wakeWorker();
    if (worker_.joinable()) worker_.join();
    open_.store(false, std::memory_order_relaxed);
    playing_.store(false, std::memory_order_relaxed);
    scrubbing_.store(false, std::memory_order_relaxed);
    resumeAfterScrub_.store(false, std::memory_order_relaxed);
    seekPending_.store(false, std::memory_order_relaxed);
    hasNewFrame_.store(false, std::memory_order_relaxed);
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
        cancelGen_.fetch_add(1, std::memory_order_acq_rel);
        playGamePeak_.store(0.0f, std::memory_order_relaxed);
        playMicPeak_.store(0.0f, std::memory_order_relaxed);
    }
    playing_.store(play, std::memory_order_release);
    wakeWorker();
}

void ClipPlayer::togglePlay() { setPlaying(!playing_.load(std::memory_order_relaxed)); }

void ClipPlayer::seek(double sec) {
    if (!open_.load(std::memory_order_relaxed)) return;
    const double clamped = clampPos(sec);
    posSec_.store(clamped, std::memory_order_relaxed);
    seekReqSec_.store(clamped, std::memory_order_relaxed);
    seekPending_.store(true, std::memory_order_relaxed);
    seekSeq_.fetch_add(1, std::memory_order_release);
    cancelGen_.fetch_add(1, std::memory_order_acq_rel);
    wakeWorker();
}

void ClipPlayer::stepBy(double deltaSec) {
    if (open_.load(std::memory_order_relaxed)) {
        seek(posSec_.load(std::memory_order_relaxed) + deltaSec);
    }
}

void ClipPlayer::setVolume(float vol) {
    const float clamped = std::clamp(vol, 0.0f, 1.0f);
    volume_.store(clamped, std::memory_order_relaxed);
    if (clamped <= 0.001f) {
        cancelGen_.fetch_add(1, std::memory_order_acq_rel);
        playGamePeak_.store(0.0f, std::memory_order_relaxed);
        playMicPeak_.store(0.0f, std::memory_order_relaxed);
        wakeWorker();
    }
}

void ClipPlayer::setSpeed(float sp) {
    const float clamped = std::clamp(sp, 0.25f, 2.0f);
    speed_.store(clamped, std::memory_order_relaxed);
    if (std::abs(clamped - 1.0f) >= 0.1f) {
        cancelGen_.fetch_add(1, std::memory_order_acq_rel);
    }
    wakeWorker();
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
    playGamePeak_.store(0.0f, std::memory_order_relaxed);
    playMicPeak_.store(0.0f, std::memory_order_relaxed);
    cancelGen_.fetch_add(1, std::memory_order_acq_rel);
    wakeWorker();
}

void ClipPlayer::scrubTo(double sec) {
    if (!open_.load(std::memory_order_relaxed)) return;
    if (!scrubbing_.load(std::memory_order_acquire)) beginScrub();
    const double clamped = clampPos(sec);
    scrubTargetSec_.store(clamped, std::memory_order_relaxed);
    posSec_.store(clamped, std::memory_order_relaxed);
    scrubSeq_.fetch_add(1, std::memory_order_release);
    wakeWorker();
}

void ClipPlayer::endScrub(double sec) {
    if (!open_.load(std::memory_order_relaxed)) return;
    const double clamped = clampPos(sec);
    const bool resume = resumeAfterScrub_.exchange(false, std::memory_order_acq_rel);
    posSec_.store(clamped, std::memory_order_relaxed);
    seekReqSec_.store(clamped, std::memory_order_relaxed);
    seekPending_.store(true, std::memory_order_relaxed);
    seekSeq_.fetch_add(1, std::memory_order_release);
    cancelGen_.fetch_add(1, std::memory_order_acq_rel);
    scrubbing_.store(false, std::memory_order_release);
    if (resume) playing_.store(true, std::memory_order_release);
    wakeWorker();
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

    rawGameVol_.store(gRaw, std::memory_order_relaxed);
    rawMicVol_.store(mRaw, std::memory_order_relaxed);
    effGameVol_.store(gEff, std::memory_order_relaxed);
    effMicVol_.store(mEff, std::memory_order_relaxed);

    const bool isDefault = !gameMute && !micMute && !gameSolo && !micSolo &&
                           std::abs(gEff - 1.0f) < 0.005f && std::abs(mEff - 1.0f) < 0.005f;
    const bool prevDefault = useDefaultMix_.exchange(isDefault, std::memory_order_relaxed);
    const int mode = isDefault ? 0 : ((gEff > 0.001f && mEff <= 0.001f) ? 1 : ((mEff > 0.001f && gEff <= 0.001f) ? 2 : 0));
    audioMode_.store(mode, std::memory_order_relaxed);
    if (prevDefault != isDefault) {
        mixGen_.fetch_add(1, std::memory_order_release);
    }
    if (gEff <= 0.001f && mEff <= 0.001f) {
        cancelGen_.fetch_add(1, std::memory_order_acq_rel);
        playGamePeak_.store(0.0f, std::memory_order_relaxed);
        playMicPeak_.store(0.0f, std::memory_order_relaxed);
        wakeWorker();
    }
}

void ClipPlayer::setAudioMode(int mode) {
    const int clamped = std::clamp(mode, 0, 2);
    const int prev = audioMode_.exchange(clamped, std::memory_order_relaxed);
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
    const bool prevDefault = useDefaultMix_.exchange(isDefault, std::memory_order_relaxed);
    if (prev != clamped || prevDefault != isDefault) {
        mixGen_.fetch_add(1, std::memory_order_release);
        wakeWorker();
    }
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

void ClipPlayer::playLoop(std::wstring filePath, double startSec) {
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    auto coCleanup = [&]() {
        if (SUCCEEDED(coHr)) CoUninitialize();
    };

    auto failOpen = [&]() {
        open_.store(false, std::memory_order_relaxed);
        playing_.store(false, std::memory_order_relaxed);
        seekPending_.store(false, std::memory_order_relaxed);
        coCleanup();
    };

    Microsoft::WRL::ComPtr<IMFAttributes> attr;
    if (FAILED(MFCreateAttributes(&attr, 2))) {
        failOpen();
        return;
    }
    attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    attr->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);

    Microsoft::WRL::ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(filePath.c_str(), attr.Get(), &reader)) || !reader) {
        failOpen();
        return;
    }

    DWORD vidIdx = MAXDWORD;
    DWORD rawAudIdx[3]{MAXDWORD, MAXDWORD, MAXDWORD};
    int rawAudCnt = 0;
    findStreams(reader.Get(), vidIdx, rawAudIdx, rawAudCnt);
    if (vidIdx == MAXDWORD) {
        failOpen();
        return;
    }

    Microsoft::WRL::ComPtr<IMFMediaType> rgb;
    MFCreateMediaType(&rgb);
    rgb->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    rgb->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    reader->SetCurrentMediaType(vidIdx, nullptr, rgb.Get());

    uint32_t w = 0, h = 0;
    LONG stride = 0;
    float fps = 60.0f;
    refreshVideoFormat(reader.Get(), vidIdx, w, h, stride, fps);
    clipFps_.store(fps, std::memory_order_relaxed);

    double durationSec = 0.0;
    PROPVARIANT dv{};
    if (SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &dv))) {
        ULONGLONG d100 = 0;
        PropVariantToUInt64(dv, &d100);
        PropVariantClear(&dv);
        durationSec = static_cast<double>(d100) / kHnsPerSec;
        durSec_.store(durationSec, std::memory_order_relaxed);
    }

    // Compact valid audio stream indices and explicitly select every valid audio track.
    DWORD audIdx[3]{MAXDWORD, MAXDWORD, MAXDWORD};
    int activeAudCnt = 0;
    for (int k = 0; k < rawAudCnt; ++k) {
        Microsoft::WRL::ComPtr<IMFMediaType> pcm;
        MFCreateMediaType(&pcm);
        pcm->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        pcm->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        pcm->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        pcm->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        pcm->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        if (SUCCEEDED(reader->SetCurrentMediaType(rawAudIdx[k], nullptr, pcm.Get()))) {
            audIdx[activeAudCnt++] = rawAudIdx[k];
        }
    }
    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    reader->SetStreamSelection(vidIdx, TRUE);
    for (int k = 0; k < activeAudCnt; ++k) {
        reader->SetStreamSelection(audIdx[k], TRUE);
    }
    audCount_.store(activeAudCnt, std::memory_order_relaxed);

    Microsoft::WRL::ComPtr<IAudioClient> aCli;
    Microsoft::WRL::ComPtr<IAudioRenderClient> aRen;
    UINT32 bufFrames = 0;
    if (activeAudCnt > 0) {
        detail::openWasapiRender(aCli, aRen, bufFrames, 60);
    }

    auto clockAnchor = std::chrono::steady_clock::now();
    double mediaAnchor = 0.0;
    double seekTarget = -1.0;
    double settledAudMinPts = -1.0;
    double lastDecodedVidPts = -1.0;
    float lastSpeed = speed_.load(std::memory_order_relaxed);
    uint32_t lastMixGen = mixGen_.load(std::memory_order_acquire);
    uint64_t lastHandledScrubSeq = 0;

    bool vidEof = false;
    bool audEof[3]{activeAudCnt < 1, activeAudCnt < 2, activeAudCnt < 3};
    bool forceOneFrame = !playing_.load(std::memory_order_relaxed);
    bool audRunning = false;
    bool inScrubMode = false;
    bool needAlign = true;
    int alignAttempts = 0;
    int seekSkipCount = 0;

    PcmQueue qGame, qMic;
    std::vector<int16_t> mixBuf;
    std::vector<uint8_t> staging;

    auto stopAndResetWasapi = [&]() {
        if (aCli) {
            if (audRunning) {
                aCli->Stop();
                audRunning = false;
            }
            aCli->Reset();
        }
    };

    auto resetMixer = [&]() {
        qGame.clear();
        qMic.clear();
        needAlign = true;
        alignAttempts = 0;
    };

    auto publishVideoSample = [&](IMFSample* samp) -> bool {
        if (!extractVideoFrame(samp, w, h, stride, staging)) return false;
        {
            std::lock_guard<std::mutex> lk(frameMtx_);
            frameW_ = w;
            frameH_ = h;
            framePitch_ = w * 4;
            frameRgba_.swap(staging);
            frameDirty_ = true;
        }
        hasNewFrame_.store(true, std::memory_order_relaxed);
        return true;
    };

    auto writeAudioChecked = [&](const int16_t* s16, UINT32 frames, float vol, uint64_t expectedGen) {
        if (!aCli || !aRen || frames == 0) return;
        if (!audRunning) {
            if (FAILED(aCli->Start())) return;
            audRunning = true;
        }
        if (!detail::writeWasapiStereo(aCli.Get(), aRen.Get(), bufFrames, s16, frames, vol,
                                       stop_, &cancelGen_, expectedGen)) {
            if (!stop_.load(std::memory_order_relaxed) &&
                cancelGen_.load(std::memory_order_relaxed) == expectedGen) {
                UINT32 pad = 0;
                if (aCli->GetCurrentPadding(&pad) == AUDCLNT_E_DEVICE_INVALIDATED) {
                    audRunning = false;
                    aRen.Reset();
                    aCli.Reset();
                    detail::openWasapiRender(aCli, aRen, bufFrames, 60);
                }
            }
        }
    };

    auto drainDualMixer = [&](int gameSlot, int micSlot, float gGain, float mGain, uint64_t expectedGen) {
        alignStemQueues(qGame, qMic, needAlign, alignAttempts);
        const size_t nMix = std::min(qGame.size(), qMic.size()) & ~size_t(1);
        if (nMix >= kMixChunkSamples) {
            mixBuf.resize(nMix);
            const int16_t* gPtr = qGame.data();
            const int16_t* mPtr = qMic.data();
            for (size_t i = 0; i < nMix; ++i) {
                const float sum = static_cast<float>(gPtr[i]) * gGain + static_cast<float>(mPtr[i]) * mGain;
                mixBuf[i] = softLimitSample(sum);
            }
            writeAudioChecked(mixBuf.data(), static_cast<UINT32>(nMix / 2), 1.0f, expectedGen);
            qGame.consume(nMix);
            qMic.consume(nMix);
            return;
        }

        if ((audEof[micSlot] && qGame.size() >= kMixChunkSamples) ||
            (qMic.empty() && qGame.size() >= kStallDrainSamples)) {
            const size_t n = qGame.size() & ~size_t(1);
            mixBuf.resize(n);
            const int16_t* gPtr = qGame.data();
            for (size_t i = 0; i < n; ++i) {
                mixBuf[i] = softLimitSample(static_cast<float>(gPtr[i]) * gGain);
            }
            writeAudioChecked(mixBuf.data(), static_cast<UINT32>(n / 2), 1.0f, expectedGen);
            qGame.consume(n);
        } else if ((audEof[gameSlot] && qMic.size() >= kMixChunkSamples) ||
                   (qGame.empty() && qMic.size() >= kStallDrainSamples)) {
            const size_t n = qMic.size() & ~size_t(1);
            mixBuf.resize(n);
            const int16_t* mPtr = qMic.data();
            for (size_t i = 0; i < n; ++i) {
                mixBuf[i] = softLimitSample(static_cast<float>(mPtr[i]) * mGain);
            }
            writeAudioChecked(mixBuf.data(), static_cast<UINT32>(n / 2), 1.0f, expectedGen);
            qMic.consume(n);
        }
    };

    // Optional initial seek before first read so startSec never flashes frame 0.
    const double initStart = (durationSec > 0.0) ? std::clamp(startSec, 0.0, durationSec) : std::max(0.0, startSec);
    if (initStart > 0.02) {
        PROPVARIANT sp{};
        InitPropVariantFromInt64(static_cast<LONGLONG>(initStart * kHnsPerSec), &sp);
        reader->SetCurrentPosition(GUID_NULL, sp);
        PropVariantClear(&sp);
        seekTarget = initStart;
        seekSkipCount = 0;
        mediaAnchor = initStart;
        posSec_.store(initStart, std::memory_order_relaxed);
        seekPending_.store(true, std::memory_order_relaxed);
    }

    while (!stop_.load(std::memory_order_relaxed)) {
        // --- Smooth Non-Blocking Scrubbing ---
        if (scrubbing_.load(std::memory_order_acquire)) {
            if (!inScrubMode) {
                stopAndResetWasapi();
                for (int k = 0; k < activeAudCnt; ++k) {
                    reader->SetStreamSelection(audIdx[k], FALSE);
                }
                resetMixer();
                playGamePeak_.store(0.0f, std::memory_order_relaxed);
                playMicPeak_.store(0.0f, std::memory_order_relaxed);
                seekTarget = -1.0;
                forceOneFrame = false;
                seekPending_.store(false, std::memory_order_relaxed);
                inScrubMode = true;
            }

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
            const bool canForward = (lastDecodedVidPts >= 0.0 && target > lastDecodedVidPts &&
                                     (target - lastDecodedVidPts) <= 0.35 && !vidEof);

            if (canForward) {
                Microsoft::WRL::ComPtr<IMFSample> lastSamp;
                for (int step = 0; step < 36; ++step) {
                    if (stop_.load(std::memory_order_relaxed) ||
                        !scrubbing_.load(std::memory_order_acquire) ||
                        scrubSeq_.load(std::memory_order_acquire) != seq) {
                        break;
                    }
                    DWORD strm = 0, fl = 0;
                    LONGLONG ts = 0;
                    Microsoft::WRL::ComPtr<IMFSample> samp;
                    if (FAILED(reader->ReadSample(vidIdx, 0, &strm, &fl, &ts, &samp))) break;
                    if (fl & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                        refreshVideoFormat(reader.Get(), vidIdx, w, h, stride, fps);
                        clipFps_.store(fps, std::memory_order_relaxed);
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

                // Publish the very first decoded keyframe immediately (~10-15ms) for instant visual feedback.
                for (int tries = 0; tries < 8; ++tries) {
                    if (stop_.load(std::memory_order_relaxed) || !scrubbing_.load(std::memory_order_acquire)) break;
                    DWORD strm = 0, fl = 0;
                    LONGLONG ts = 0;
                    Microsoft::WRL::ComPtr<IMFSample> samp;
                    if (FAILED(reader->ReadSample(vidIdx, 0, &strm, &fl, &ts, &samp))) break;
                    if (fl & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                        refreshVideoFormat(reader.Get(), vidIdx, w, h, stride, fps);
                        clipFps_.store(fps, std::memory_order_relaxed);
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

                // Refine forward toward exact target, aborting the instant scrubSeq_ advances.
                if (!vidEof && lastDecodedVidPts >= 0.0 && lastDecodedVidPts < target - 0.03) {
                    for (int refine = 0; refine < 120; ++refine) {
                        if (stop_.load(std::memory_order_relaxed) ||
                            !scrubbing_.load(std::memory_order_acquire) ||
                            scrubSeq_.load(std::memory_order_acquire) != seq) {
                            break;
                        }
                        DWORD strm = 0, fl = 0;
                        LONGLONG ts = 0;
                        Microsoft::WRL::ComPtr<IMFSample> samp;
                        if (FAILED(reader->ReadSample(vidIdx, 0, &strm, &fl, &ts, &samp))) break;
                        if (fl & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                            refreshVideoFormat(reader.Get(), vidIdx, w, h, stride, fps);
                            clipFps_.store(fps, std::memory_order_relaxed);
                        }
                        if (fl & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) {
                            vidEof = true;
                            break;
                        }
                        if (!samp) continue;
                        const double pts = static_cast<double>(ts) / kHnsPerSec;
                        lastDecodedVidPts = pts;
                        if (pts >= target - 0.02) {
                            publishVideoSample(samp.Get());
                            break;
                        }
                    }
                }
            }
            continue;
        }

        // Exiting scrub mode: restore all valid audio streams before seek settle runs.
        if (inScrubMode) {
            for (int k = 0; k < activeAudCnt; ++k) {
                reader->SetStreamSelection(audIdx[k], TRUE);
            }
            inScrubMode = false;
        }

        const float curSpeed = speed_.load(std::memory_order_relaxed);
        if (std::abs(curSpeed - lastSpeed) > 0.01f) {
            lastSpeed = curSpeed;
            mediaAnchor = posSec_.load(std::memory_order_relaxed);
            clockAnchor = std::chrono::steady_clock::now();
        }

        const uint32_t curMixGen = mixGen_.load(std::memory_order_acquire);
        if (curMixGen != lastMixGen) {
            lastMixGen = curMixGen;
            resetMixer();
        }

        if (const double req = seekReqSec_.exchange(-1.0, std::memory_order_acq_rel); req >= 0.0) {
            reader->Flush(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS));
            PROPVARIANT sp{};
            InitPropVariantFromInt64(static_cast<LONGLONG>(req * kHnsPerSec), &sp);
            reader->SetCurrentPosition(GUID_NULL, sp);
            PropVariantClear(&sp);
            stopAndResetWasapi();
            resetMixer();
            posSec_.store(req, std::memory_order_relaxed);
            mediaAnchor = req;
            seekTarget = req;
            settledAudMinPts = -1.0;
            seekSkipCount = 0;
            clockAnchor = std::chrono::steady_clock::now();
            vidEof = false;
            audEof[0] = activeAudCnt < 1;
            audEof[1] = activeAudCnt < 2;
            audEof[2] = activeAudCnt < 3;
            forceOneFrame = !playing_.load(std::memory_order_relaxed);
        }

        const bool isPlay = playing_.load(std::memory_order_acquire);
        const float masterVol = volume_.load(std::memory_order_relaxed);
        const float effG = effGameVol_.load(std::memory_order_relaxed);
        const float effM = effMicVol_.load(std::memory_order_relaxed);
        const bool useDefMix = useDefaultMix_.load(std::memory_order_relaxed);
        const bool isMuted = (masterVol <= 0.001f) ||
                             (activeAudCnt == 1 && effG <= 0.001f) ||
                             (activeAudCnt >= 2 && !useDefMix && effG <= 0.001f && effM <= 0.001f);
        const bool wantAudio = (aCli != nullptr) && (activeAudCnt > 0) &&
                               isPlay && (std::abs(curSpeed - 1.0f) < 0.1f) && !isMuted;

        if (!wantAudio) {
            if (audRunning) {
                stopAndResetWasapi();
                resetMixer();
            }
            playGamePeak_.store(0.0f, std::memory_order_relaxed);
            playMicPeak_.store(0.0f, std::memory_order_relaxed);
        }

        if (!isPlay && !forceOneFrame) {
            stopAndResetWasapi();
            resetMixer();
            playGamePeak_.store(0.0f, std::memory_order_relaxed);
            playMicPeak_.store(0.0f, std::memory_order_relaxed);
            std::unique_lock<std::mutex> lk(wakeMtx_);
            wakeCv_.wait_for(lk, std::chrono::milliseconds(100), [&]() {
                return stop_.load(std::memory_order_relaxed) ||
                       playing_.load(std::memory_order_acquire) ||
                       scrubbing_.load(std::memory_order_acquire) ||
                       seekReqSec_.load(std::memory_order_relaxed) >= 0.0;
            });
            mediaAnchor = posSec_.load(std::memory_order_relaxed);
            clockAnchor = std::chrono::steady_clock::now();
            continue;
        }

        DWORD strm = 0, fl = 0;
        LONGLONG ts = 0;
        Microsoft::WRL::ComPtr<IMFSample> samp;
        if (FAILED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_ANY_STREAM), 0, &strm, &fl, &ts, &samp))) {
            break;
        }

        if ((fl & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) && strm == vidIdx) {
            refreshVideoFormat(reader.Get(), vidIdx, w, h, stride, fps);
            clipFps_.store(fps, std::memory_order_relaxed);
        }

        const int aSlot = (strm == audIdx[0]) ? 0 : ((strm == audIdx[1]) ? 1 : ((strm == audIdx[2]) ? 2 : -1));
        if (fl & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) {
            if (strm == vidIdx) vidEof = true;
            else if (aSlot >= 0) audEof[aSlot] = true;
            else break;

            if (vidEof && (forceOneFrame || seekTarget >= 0.0 || (audEof[0] && audEof[1] && audEof[2]))) {
                forceOneFrame = false;
                seekTarget = -1.0;
                seekPending_.store(false, std::memory_order_relaxed);
                if (loop_.load(std::memory_order_relaxed) && playing_.load(std::memory_order_relaxed)) {
                    seekReqSec_.store(rangeInSec_.load(std::memory_order_relaxed), std::memory_order_relaxed);
                } else {
                    playing_.store(false, std::memory_order_relaxed);
                }
            }
            continue;
        }
        if (!samp) continue;

        const double ptsSec = static_cast<double>(ts) / kHnsPerSec;
        if (strm == vidIdx) {
            if (seekTarget >= 0.0) {
                if (ptsSec < seekTarget - 0.04 && ++seekSkipCount < 150) continue;
                settledAudMinPts = ptsSec - 0.03;
                seekTarget = -1.0;
                seekPending_.store(false, std::memory_order_relaxed);
                mediaAnchor = ptsSec;
                clockAnchor = std::chrono::steady_clock::now();
                forceOneFrame = false;
            } else if (forceOneFrame) {
                mediaAnchor = ptsSec;
                clockAnchor = std::chrono::steady_clock::now();
                forceOneFrame = false;
            } else {
                const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - clockAnchor).count();
                const double waitS = (ptsSec - mediaAnchor) / std::max(0.25f, curSpeed) - elapsed;
                if (waitS > 0.002 && waitS < 0.5) {
                    std::unique_lock<std::mutex> lk(wakeMtx_);
                    wakeCv_.wait_for(lk, std::chrono::duration<double>(waitS), [&]() {
                        return stop_.load(std::memory_order_relaxed) ||
                               scrubbing_.load(std::memory_order_acquire) ||
                               seekReqSec_.load(std::memory_order_relaxed) >= 0.0 ||
                               !playing_.load(std::memory_order_acquire) ||
                               std::abs(speed_.load(std::memory_order_relaxed) - curSpeed) > 0.01f;
                    });
                    if (stop_.load(std::memory_order_relaxed) ||
                        scrubbing_.load(std::memory_order_acquire) ||
                        seekReqSec_.load(std::memory_order_relaxed) >= 0.0) {
                        continue;
                    }
                } else if (waitS < -0.25) {
                    mediaAnchor = ptsSec;
                    clockAnchor = std::chrono::steady_clock::now();
                }
            }

            publishVideoSample(samp.Get());
            lastDecodedVidPts = ptsSec;
            posSec_.store(ptsSec, std::memory_order_relaxed);

            const double rIn = rangeInSec_.load(std::memory_order_relaxed);
            const double rOut = rangeOutSec_.load(std::memory_order_relaxed);
            if (playing_.load(std::memory_order_relaxed) && seekTarget < 0.0 &&
                rOut > rIn + 0.25 && ptsSec >= rOut - 0.02) {
                if (loop_.load(std::memory_order_relaxed)) {
                    seekReqSec_.store(rIn, std::memory_order_relaxed);
                    seekPending_.store(true, std::memory_order_relaxed);
                } else {
                    playing_.store(false, std::memory_order_relaxed);
                }
            }
        } else if (aSlot >= 0 && seekTarget < 0.0 && playing_.load(std::memory_order_acquire) && wantAudio) {
            if (settledAudMinPts >= 0.0 && ptsSec < settledAudMinPts) continue;

            Microsoft::WRL::ComPtr<IMFMediaBuffer> buf;
            BYTE* p = nullptr;
            DWORD len = 0;
            if (FAILED(samp->ConvertToContiguousBuffer(&buf)) || !buf || FAILED(buf->Lock(&p, nullptr, &len))) {
                continue;
            }
            if (p && len >= 4) {
                const auto* s16 = reinterpret_cast<const int16_t*>(p);
                const size_t nS = (static_cast<size_t>(len) / 2) & ~size_t(1);
                const uint64_t expectedGen = cancelGen_.load(std::memory_order_acquire);

                if (activeAudCnt >= 3) {
                    // 3-track layout: slot 0 = Mix, slot 1 = Game, slot 2 = Mic.
                    if (aSlot == 1) {
                        const float pk = (effG <= 0.001f) ? 0.0f : std::clamp(computePcmPeak(s16, nS) * effG, 0.0f, 1.0f);
                        playGamePeak_.store(pk, std::memory_order_relaxed);
                    } else if (aSlot == 2) {
                        const float pk = (effM <= 0.001f) ? 0.0f : std::clamp(computePcmPeak(s16, nS) * effM, 0.0f, 1.0f);
                        playMicPeak_.store(pk, std::memory_order_relaxed);
                    }

                    if (nS >= 2) {
                        if (useDefMix) {
                            if (aSlot == 0) {
                                writeAudioChecked(s16, static_cast<UINT32>(nS / 2), masterVol, expectedGen);
                            }
                        } else {
                            if (aSlot == 1) qGame.append(s16, nS, ptsSec);
                            else if (aSlot == 2) qMic.append(s16, nS, ptsSec);
                            if (aSlot == 1 || aSlot == 2) {
                                drainDualMixer(1, 2, effG * masterVol, effM * masterVol, expectedGen);
                            }
                        }
                    }
                } else if (activeAudCnt == 2) {
                    // 2-track layout: slot 0 = Game, slot 1 = Mic.
                    if (aSlot == 0) {
                        const float pk = (effG <= 0.001f) ? 0.0f : std::clamp(computePcmPeak(s16, nS) * effG, 0.0f, 1.0f);
                        playGamePeak_.store(pk, std::memory_order_relaxed);
                    } else if (aSlot == 1) {
                        const float pk = (effM <= 0.001f) ? 0.0f : std::clamp(computePcmPeak(s16, nS) * effM, 0.0f, 1.0f);
                        playMicPeak_.store(pk, std::memory_order_relaxed);
                    }

                    if (nS >= 2) {
                        if (aSlot == 0) qGame.append(s16, nS, ptsSec);
                        else if (aSlot == 1) qMic.append(s16, nS, ptsSec);
                        drainDualMixer(0, 1, effG * masterVol, effM * masterVol, expectedGen);
                    }
                } else if (activeAudCnt == 1 && aSlot == 0) {
                    // 1-track layout: slot 0 = Master/Game.
                    const float pk = (effG <= 0.001f) ? 0.0f : std::clamp(computePcmPeak(s16, nS) * effG, 0.0f, 1.0f);
                    playGamePeak_.store(pk, std::memory_order_relaxed);
                    playMicPeak_.store(0.0f, std::memory_order_relaxed);

                    if (nS >= 2) {
                        const float gGain = effG * masterVol;
                        mixBuf.resize(nS);
                        for (size_t i = 0; i < nS; ++i) {
                            mixBuf[i] = softLimitSample(static_cast<float>(s16[i]) * gGain);
                        }
                        writeAudioChecked(mixBuf.data(), static_cast<UINT32>(nS / 2), 1.0f, expectedGen);
                    }
                }
            }
            buf->Unlock();
        }
    }

    stopAndResetWasapi();
    playing_.store(false, std::memory_order_relaxed);
    open_.store(false, std::memory_order_relaxed);
    coCleanup();
}

} // namespace snapback
