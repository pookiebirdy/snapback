// clip_player.cpp — C++20, Windows 10/11 x64. A/V playback thread, Mix/Game/Mic switching, seek/loop/speed.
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
#include <cstring>

namespace snapback {
namespace {

void findStreams(IMFSourceReader* r, DWORD& vidIdx, DWORD audIdx[2], int& audCnt) {
    vidIdx = MAXDWORD; audIdx[0] = audIdx[1] = MAXDWORD; audCnt = 0;
    for (DWORD i = 0; i < 8; ++i) {
        Microsoft::WRL::ComPtr<IMFMediaType> mt; if (FAILED(r->GetNativeMediaType(i, 0, &mt))) break;
        GUID maj{}; if (SUCCEEDED(mt->GetMajorType(&maj))) {
            if (maj == MFMediaType_Video && vidIdx == MAXDWORD) vidIdx = i;
            else if (maj == MFMediaType_Audio && audCnt < 2) audIdx[audCnt++] = i;
        }
    }
}
} // namespace

bool ClipPlayer::open(const std::wstring& filePath) {
    close();
    if (filePath.empty()) return false;
    currentPath_ = filePath; stop_.store(false); open_.store(true); playing_.store(true);
    posSec_.store(0.0); durSec_.store(0.0); seekReqSec_.store(-1.0); audCount_.store(0);
    rangeInSec_.store(0.0); rangeOutSec_.store(0.0);
    worker_ = std::thread(&ClipPlayer::playLoop, this, filePath);
    return true;
}

void ClipPlayer::close() {
    stop_.store(true); if (worker_.joinable()) worker_.join();
    open_.store(false); playing_.store(false); currentPath_.clear();
    { std::lock_guard<std::mutex> lk(frameMtx_); frameRgba_.clear(); frameW_ = frameH_ = 0; frameDirty_ = false; }
    bmp_.Reset();
}

void ClipPlayer::togglePlay() {
    if (!open_.load()) return;
    const double rIn = rangeInSec_.load(), rOut = rangeOutSec_.load();
    const double endLim = (rOut > rIn + 0.25) ? rOut : durSec_.load();
    if (!playing_.load() && endLim > 0.2 && (posSec_.load() >= endLim - 0.12 || posSec_.load() < rIn - 0.1)) seekReqSec_.store(rIn);
    playing_.store(!playing_.load());
}
void ClipPlayer::seek(double sec) { if (open_.load()) seekReqSec_.store(std::clamp(sec, 0.0, std::max(0.0, durSec_.load()))); }
void ClipPlayer::stepBy(double deltaSec) { if (open_.load()) seek(posSec_.load() + deltaSec); }
void ClipPlayer::setVolume(float vol) { volume_.store(std::clamp(vol, 0.0f, 1.0f)); }
void ClipPlayer::setSpeed(float sp) { speed_.store(std::clamp(sp, 0.25f, 2.0f)); }
void ClipPlayer::setLoop(bool lp) { loop_.store(lp); }
void ClipPlayer::setPreviewRange(double inSec, double outSec) {
    rangeInSec_.store(std::max(0.0, inSec));
    rangeOutSec_.store(std::max(0.0, outSec));
}

ID2D1Bitmap1* ClipPlayer::tickAndGetBitmap(ID2D1DeviceContext* dc) {
    if (!dc) return nullptr;
    std::lock_guard<std::mutex> lk(frameMtx_);
    if (frameDirty_ && frameW_ > 0 && frameH_ > 0 && frameRgba_.size() >= static_cast<size_t>(frameW_) * frameH_ * 4) {
        if (!bmp_ || bmp_->GetPixelSize().width != frameW_ || bmp_->GetPixelSize().height != frameH_) {
            bmp_.Reset();
            const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
            dc->CreateBitmap(D2D1::SizeU(frameW_, frameH_), frameRgba_.data(), frameW_ * 4, &bp, &bmp_);
        } else { const D2D1_RECT_U rc{0, 0, frameW_, frameH_}; bmp_->CopyFromMemory(&rc, frameRgba_.data(), frameW_ * 4); }
        frameDirty_ = false;
    }
    return bmp_.Get();
}

void ClipPlayer::playLoop(std::wstring filePath) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Microsoft::WRL::ComPtr<IMFAttributes> attr; MFCreateAttributes(&attr, 1); attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    Microsoft::WRL::ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(filePath.c_str(), attr.Get(), &reader))) { open_.store(false); CoUninitialize(); return; }
    DWORD vidIdx = MAXDWORD, audIdx[2]{MAXDWORD, MAXDWORD}; int audCnt = 0; findStreams(reader.Get(), vidIdx, audIdx, audCnt);
    if (vidIdx == MAXDWORD) { open_.store(false); CoUninitialize(); return; }
    Microsoft::WRL::ComPtr<IMFMediaType> rgb, pcm, vCur;
    MFCreateMediaType(&rgb); rgb->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); rgb->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    reader->SetCurrentMediaType(vidIdx, nullptr, rgb.Get());
    uint32_t w = 0, h = 0; if (SUCCEEDED(reader->GetCurrentMediaType(vidIdx, &vCur))) MFGetAttributeSize(vCur.Get(), MF_MT_FRAME_SIZE, &w, &h);
    PROPVARIANT dv{};
    if (SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &dv))) {
        ULONGLONG d100 = 0; PropVariantToUInt64(dv, &d100); PropVariantClear(&dv); durSec_.store(d100 / 10000000.0);
    }
    int activeAudCnt = 0;
    for (int k = 0; k < audCnt; ++k) {
        MFCreateMediaType(&pcm); pcm->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); pcm->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        pcm->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16); pcm->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000); pcm->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        if (SUCCEEDED(reader->SetCurrentMediaType(audIdx[k], nullptr, pcm.Get()))) ++activeAudCnt;
    }
    audCount_.store(activeAudCnt);
    Microsoft::WRL::ComPtr<IAudioClient> aCli; Microsoft::WRL::ComPtr<IAudioRenderClient> aRen; UINT32 bufFrames = 0;
    if (activeAudCnt > 0) detail::openWasapiRender(aCli, aRen, bufFrames);
    auto clockAnchor = std::chrono::steady_clock::now(); double mediaAnchor = 0.0, seekTarget = -1.0;
    bool vidEof = false, audEof[2]{activeAudCnt < 1, activeAudCnt < 2}, forceOneFrame = false;
    std::vector<int16_t> q[2], mix; int seekSkipCount = 0;
    while (!stop_.load()) {
        if (const double req = seekReqSec_.exchange(-1.0); req >= 0.0) {
            reader->Flush(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS));
            PROPVARIANT sp{}; InitPropVariantFromInt64(static_cast<LONGLONG>(req * 10000000.0), &sp);
            reader->SetCurrentPosition(GUID_NULL, sp); PropVariantClear(&sp);
            if (aCli) { aCli->Stop(); aCli->Reset(); aCli->Start(); }
            q[0].clear(); q[1].clear();
            posSec_.store(req); mediaAnchor = req; seekTarget = req; seekSkipCount = 0;
            clockAnchor = std::chrono::steady_clock::now(); vidEof = false; audEof[0] = activeAudCnt < 1; audEof[1] = activeAudCnt < 2;
            forceOneFrame = !playing_.load();
        }
        if (!playing_.load() && !forceOneFrame) { mediaAnchor = posSec_.load(); clockAnchor = std::chrono::steady_clock::now(); std::this_thread::sleep_for(std::chrono::milliseconds(16)); continue; }
        DWORD strm = 0, fl = 0; LONGLONG ts = 0; Microsoft::WRL::ComPtr<IMFSample> samp;
        if (FAILED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_ANY_STREAM), 0, &strm, &fl, &ts, &samp))) break;
        const int aSlot = (strm == audIdx[0]) ? 0 : ((strm == audIdx[1]) ? 1 : -1);
        if (fl & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) {
            if (strm == vidIdx) vidEof = true; else if (aSlot >= 0) audEof[aSlot] = true; else break;
            if (vidEof && (forceOneFrame || (audEof[0] && audEof[1]))) {
                forceOneFrame = false; seekTarget = -1.0;
                if (loop_.load() && playing_.load()) seekReqSec_.store(0.0); else playing_.store(false);
            }
            continue;
        }
        if (!samp) continue;
        Microsoft::WRL::ComPtr<IMFMediaBuffer> buf; BYTE* p = nullptr; DWORD len = 0;
        if (FAILED(samp->ConvertToContiguousBuffer(&buf)) || FAILED(buf->Lock(&p, nullptr, &len))) continue;
        const double ptsSec = ts / 10000000.0;
        if (strm == vidIdx) {
            if (seekTarget >= 0.0) {
                if (ptsSec < seekTarget - 0.04 && ++seekSkipCount < 240) { buf->Unlock(); continue; }
                seekTarget = -1.0; mediaAnchor = ptsSec; clockAnchor = std::chrono::steady_clock::now(); forceOneFrame = false;
            } else {
                const double waitS = (ptsSec - mediaAnchor) / std::max(0.25f, speed_.load()) - std::chrono::duration<double>(std::chrono::steady_clock::now() - clockAnchor).count();
                if (waitS > 0.002 && waitS < 0.5) std::this_thread::sleep_for(std::chrono::duration<double>(waitS));
            }
            if (w > 0 && h > 0 && len >= w * h * 4) { std::lock_guard<std::mutex> lk(frameMtx_); frameW_ = w; frameH_ = h; frameRgba_.assign(p, p + w * h * 4); frameDirty_ = true; }
            posSec_.store(ptsSec);
            const double rIn = rangeInSec_.load(), rOut = rangeOutSec_.load();
            if (playing_.load() && seekTarget < 0.0 && rOut > rIn + 0.25 && ptsSec >= rOut - 0.02) {
                if (loop_.load()) seekReqSec_.store(rIn); else playing_.store(false);
            }
        } else if (seekTarget < 0.0 && playing_.load() && aSlot >= 0 && aRen && std::abs(speed_.load() - 1.0f) < 0.1f && len >= 4) {
            const int mode = (activeAudCnt == 2) ? audioMode_.load() : 1;
            const int16_t* s16 = reinterpret_cast<const int16_t*>(p); const size_t nS = len / 2;
            if (activeAudCnt == 1 || mode != 0) {
                if ((mode == 1 && aSlot == 0) || (mode == 2 && aSlot == 1)) detail::writeWasapiStereo(aCli.Get(), aRen.Get(), bufFrames, s16, static_cast<UINT32>(nS / 2), volume_.load());
            } else {
                q[aSlot].insert(q[aSlot].end(), s16, s16 + nS);
                const size_t nMix = std::min(q[0].size(), q[1].size());
                if (nMix >= 1920) {
                    mix.resize(nMix);
                    for (size_t i = 0; i < nMix; ++i) mix[i] = static_cast<int16_t>(std::clamp(static_cast<int>(q[0][i]) + q[1][i], -32768, 32767));
                    detail::writeWasapiStereo(aCli.Get(), aRen.Get(), bufFrames, mix.data(), static_cast<UINT32>(nMix / 2), volume_.load());
                    q[0].erase(q[0].begin(), q[0].begin() + static_cast<ptrdiff_t>(nMix)); q[1].erase(q[1].begin(), q[1].begin() + static_cast<ptrdiff_t>(nMix));
                }
            }
        }
        buf->Unlock();
    }
    if (aCli) aCli->Stop();
    CoUninitialize();
}
} // namespace snapback
