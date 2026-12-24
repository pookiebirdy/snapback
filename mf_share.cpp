// mf_share.cpp — C++20, Windows 10/11 x64. Trim-aware target-size (10 MB) MP4 export and capture chime.
#include "mf_trim.hpp"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmsystem.h>
#include <propvarutil.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace snapback::trim {

bool exportTargetSizeMp4(const std::wstring& srcPath, const std::wstring& dstPath, double targetMb,
                         double inSec, double outSec) {
    if (srcPath.empty() || dstPath.empty() || targetMb < 1.0) return false;
    Microsoft::WRL::ComPtr<IMFAttributes> rAttr; MFCreateAttributes(&rAttr, 1);
    rAttr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    Microsoft::WRL::ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(srcPath.c_str(), rAttr.Get(), &reader))) return false;

    DWORD srcVid = MAXDWORD, srcAud[2]{MAXDWORD, MAXDWORD}; int audCount = 0;
    for (DWORD i = 0; i < 8; ++i) {
        Microsoft::WRL::ComPtr<IMFMediaType> mt; if (FAILED(reader->GetNativeMediaType(i, 0, &mt))) break;
        GUID maj{}; if (SUCCEEDED(mt->GetMajorType(&maj))) {
            if (maj == MFMediaType_Video && srcVid == MAXDWORD) srcVid = i;
            else if (maj == MFMediaType_Audio && audCount < 2) srcAud[audCount++] = i;
        }
    }
    if (srcVid == MAXDWORD) return false;

    PROPVARIANT dv{}; double fullDur = 10.0;
    if (SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &dv))) {
        ULONGLONG d100 = 0; PropVariantToUInt64(dv, &d100); PropVariantClear(&dv);
        fullDur = std::max(0.5, d100 / 10000000.0);
    }
    const double startS = std::clamp(inSec, 0.0, std::max(0.0, fullDur - 0.25));
    const double endS = (outSec > startS + 0.25) ? std::min(outSec, fullDur) : fullDur;
    const double durSec = std::max(0.5, endS - startS);
    const int64_t in100 = static_cast<int64_t>(startS * 10000000.0);
    const int64_t out100 = static_cast<int64_t>(endS * 10000000.0);
    if (startS > 0.05) {
        PROPVARIANT sp{}; InitPropVariantFromInt64(in100, &sp);
        reader->SetCurrentPosition(GUID_NULL, sp); PropVariantClear(&sp);
    }

    // Reserve audio budget (128 kbps per track) + 6% container overhead margin
    const double totalBits = targetMb * 1024.0 * 1024.0 * 8.0 * 0.94;
    const double audBits = static_cast<double>(audCount) * 128000.0 * durSec;
    const UINT32 vidBps = static_cast<UINT32>(std::clamp((totalBits - audBits) / durSec, 300000.0, 20000000.0));

    Microsoft::WRL::ComPtr<IMFMediaType> rgbIn, curVid, aIn;
    MFCreateMediaType(&rgbIn); rgbIn->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); rgbIn->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (FAILED(reader->SetCurrentMediaType(srcVid, nullptr, rgbIn.Get())) || FAILED(reader->GetCurrentMediaType(srcVid, &curVid))) return false;
    UINT32 w = 0, h = 0, fpsN = 30, fpsD = 1;
    MFGetAttributeSize(curVid.Get(), MF_MT_FRAME_SIZE, &w, &h);
    MFGetAttributeRatio(curVid.Get(), MF_MT_FRAME_RATE, &fpsN, &fpsD);

    bool audOk[2]{false, false};
    for (int k = 0; k < audCount; ++k) {
        MFCreateMediaType(&aIn); aIn->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); aIn->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        aIn->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16); aIn->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000); aIn->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        audOk[k] = SUCCEEDED(reader->SetCurrentMediaType(srcAud[k], nullptr, aIn.Get()));
    }

    Microsoft::WRL::ComPtr<IMFAttributes> wAttr; MFCreateAttributes(&wAttr, 1);
    wAttr->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    Microsoft::WRL::ComPtr<IMFSinkWriter> writer;
    if (FAILED(MFCreateSinkWriterFromURL(dstPath.c_str(), nullptr, wAttr.Get(), &writer))) return false;

    Microsoft::WRL::ComPtr<IMFMediaType> h264Out; MFCreateMediaType(&h264Out);
    h264Out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); h264Out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    h264Out->SetUINT32(MF_MT_AVG_BITRATE, vidBps); h264Out->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(h264Out.Get(), MF_MT_FRAME_SIZE, w, h); MFSetAttributeRatio(h264Out.Get(), MF_MT_FRAME_RATE, std::max(1u, fpsN), std::max(1u, fpsD));
    MFSetAttributeRatio(h264Out.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    DWORD vOut = 0, aOut[2]{0, 0};
    if (FAILED(writer->AddStream(h264Out.Get(), &vOut)) || FAILED(writer->SetInputMediaType(vOut, curVid.Get(), nullptr))) return false;
    for (int k = 0; k < audCount; ++k) {
        if (!audOk[k]) continue;
        Microsoft::WRL::ComPtr<IMFMediaType> aacOut, curA; reader->GetCurrentMediaType(srcAud[k], &curA);
        MFCreateMediaType(&aacOut); aacOut->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); aacOut->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        aacOut->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16); aacOut->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        aacOut->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2); aacOut->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 16000);
        if (FAILED(writer->AddStream(aacOut.Get(), &aOut[k])) || FAILED(writer->SetInputMediaType(aOut[k], curA.Get(), nullptr))) audOk[k] = false;
    }
    if (FAILED(writer->BeginWriting())) return false;

    const bool trimActive = (startS > 0.05 || endS < fullDur - 0.05);
    int64_t base100 = -1; uint32_t wroteVid = 0;
    bool vidDone = false, audDone[2]{!audOk[0], !audOk[1]};
    for (int iter = 0; iter < 500000 && (!vidDone || !audDone[0] || !audDone[1]); ++iter) {
        DWORD idx = 0, fl = 0; LONGLONG ts = 0; Microsoft::WRL::ComPtr<IMFSample> s;
        if (FAILED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_ANY_STREAM), 0, &idx, &fl, &ts, &s))) break;
        const int aSlot = (idx == srcAud[0]) ? 0 : ((idx == srcAud[1]) ? 1 : -1);
        if ((fl & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) || (trimActive && s && ts > out100 && base100 >= 0)) {
            if (idx == srcVid) { vidDone = true; reader->SetStreamSelection(srcVid, FALSE); }
            else if (aSlot >= 0) { audDone[aSlot] = true; reader->SetStreamSelection(idx, FALSE); }
            else break;
            continue;
        }
        if (!s) continue;
        if (trimActive && ts < in100 - 200000LL) continue;
        if (idx == srcVid) {
            if (base100 < 0) base100 = ts;
            if (trimActive) s->SetSampleTime(std::max<LONGLONG>(0, ts - base100));
            if (SUCCEEDED(writer->WriteSample(vOut, s.Get()))) ++wroteVid;
        } else if (aSlot >= 0 && audOk[aSlot] && (!trimActive || base100 >= 0)) {
            if (trimActive) s->SetSampleTime(std::max<LONGLONG>(0, ts - base100));
            writer->WriteSample(aOut[aSlot], s.Get());
        }
    }
    return wroteVid > 0 && SUCCEEDED(writer->Finalize());
}

void playSnapChime() {
    static const std::vector<uint8_t> kWav = []() {
        const uint32_t sr = 44100, frames = sr / 6;
        std::vector<uint8_t> w(44 + frames * 2, 0);
        auto w32 = [&](size_t o, uint32_t v) { std::memcpy(w.data() + o, &v, 4); };
        auto w16 = [&](size_t o, uint16_t v) { std::memcpy(w.data() + o, &v, 2); };
        std::memcpy(w.data(), "RIFF", 4); w32(4, static_cast<uint32_t>(w.size() - 8));
        std::memcpy(w.data() + 8, "WAVEfmt ", 8); w32(16, 16); w16(20, 1); w16(22, 1);
        w32(24, sr); w32(28, sr * 2); w16(32, 2); w16(34, 16);
        std::memcpy(w.data() + 36, "data", 4); w32(40, frames * 2);
        double ph = 0.0;
        for (uint32_t i = 0; i < frames; ++i) {
            const double t = static_cast<double>(i) / frames;
            ph += 6.2831853 * (780.0 + 660.0 * t) / sr;
            const int16_t sm = static_cast<int16_t>(std::sin(ph) * std::sin(3.1415926 * t) * std::exp(-t * 3.8) * 8400.0);
            std::memcpy(w.data() + 44 + i * 2, &sm, 2);
        }
        return w;
    }();
    PlaySoundW(reinterpret_cast<LPCWSTR>(kWav.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

} // namespace snapback::trim
