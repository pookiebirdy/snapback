// mf_share.cpp — C++20, Windows 10/11 x64. Mixed Game+Mic MP4 exporter (passthrough & target-size), ClipExporter, chime.
#include "mf_trim.hpp"
#include "mf_mux.hpp"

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
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <limits>
#include <vector>

namespace snapback::trim {
namespace {

constexpr UINT32 kSampleRate = 48000;
constexpr UINT32 kChannels = 2;
constexpr size_t kAacFrameSamples = 1024;
constexpr int64_t kHnsPerSec = 10000000LL;
constexpr int64_t kJitterSnapFrames = 48; // 1 ms @ 48 kHz
constexpr int kMaxPhase1Iters = 30000;
constexpr int kMaxPullIters = 2000000;
constexpr int kMaxNullStreak = 64;

int64_t hnsToFrames(int64_t deltaHns) noexcept {
    constexpr double kFramesPerHns = static_cast<double>(kSampleRate) / static_cast<double>(kHnsPerSec);
    return static_cast<int64_t>(std::llround(static_cast<double>(deltaHns) * kFramesPerHns));
}

int64_t framesToHns(int64_t frames) noexcept {
    return (frames * kHnsPerSec) / static_cast<int64_t>(kSampleRate);
}

// C1-continuous soft limiter: linear up to kKnee (0.85), smooth tanh asymptote across kHead (0.15).
float softLimitSample(float x) noexcept {
    if (!std::isfinite(x)) return 0.0f;
    constexpr float kKnee = 0.85f;
    constexpr float kHead = 0.15f;
    const float a = std::fabs(x);
    if (a <= kKnee) return x;
    const float shaped = kKnee + kHead * std::tanh((a - kKnee) / kHead);
    return std::copysign(shaped, x);
}

int16_t floatToPcm16(float x) noexcept {
    const float lim = softLimitSample(x);
    const long v = std::lrintf(lim * 32767.0f);
    return static_cast<int16_t>(std::clamp(v, -32768L, 32767L));
}

float sanitizeGain(float vol, bool muted) noexcept {
    if (muted || !std::isfinite(vol) || vol <= 0.0f) return 0.0f;
    return std::clamp(vol, 0.0f, 4.0f);
}

// Sample-accurate stereo 48 kHz PCM queue aligned strictly to video base100.
// Stores sparse chunks by timeline frame index so long gaps consume zero silence RAM.
struct TimedPcmBuffer {
    struct Chunk {
        int64_t startFrame = 0;
        size_t offsetFrames = 0;
        std::vector<int16_t> data; // interleaved L, R
        size_t remFrames() const noexcept { return (data.size() / kChannels) - offsetFrames; }
    };

    std::deque<Chunk> chunks;
    int64_t nextFrame = 0;
    int64_t endFrame = 0;
    bool eof = false;
    int nullStreak = 0;

    int64_t bufferedFrames() const noexcept {
        return std::max<int64_t>(0, endFrame - nextFrame);
    }

    int64_t cursorPts100(int64_t base100) const noexcept {
        return base100 + framesToHns(endFrame);
    }

    void push(int64_t ts100, int64_t base100, const int16_t* samples, size_t numFrames) {
        if (!samples || numFrames == 0) return;
        int64_t start = hnsToFrames(ts100 - base100);
        if (endFrame > 0 && std::llabs(start - endFrame) <= kJitterSnapFrames) {
            start = endFrame;
        }
        const int64_t floorFrame = std::max(endFrame, nextFrame);
        size_t srcOff = 0;
        size_t count = numFrames;
        if (start < floorFrame) {
            const int64_t skip = floorFrame - start;
            if (skip >= static_cast<int64_t>(count)) return;
            srcOff = static_cast<size_t>(skip);
            count -= srcOff;
            start = floorFrame;
        }
        Chunk c;
        c.startFrame = start;
        c.offsetFrames = 0;
        c.data.assign(samples + srcOff * kChannels, samples + (srcOff + count) * kChannels);
        chunks.push_back(std::move(c));
        endFrame = start + static_cast<int64_t>(count);
    }

    void consume(int16_t* dst, size_t wantFrames) {
        std::memset(dst, 0, wantFrames * kChannels * sizeof(int16_t));
        const int64_t targetEnd = nextFrame + static_cast<int64_t>(wantFrames);
        while (!chunks.empty()) {
            Chunk& c = chunks.front();
            if (c.startFrame >= targetEnd) break;
            const int64_t cEnd = c.startFrame + static_cast<int64_t>(c.remFrames());
            if (cEnd <= nextFrame) {
                chunks.pop_front();
                continue;
            }
            const int64_t copyStart = std::max(nextFrame, c.startFrame);
            const int64_t copyEnd = std::min(targetEnd, cEnd);
            const size_t copyCount = static_cast<size_t>(copyEnd - copyStart);
            const size_t dstOff = static_cast<size_t>(copyStart - nextFrame);
            const size_t chunkSkip = static_cast<size_t>(copyStart - c.startFrame);
            std::memcpy(dst + dstOff * kChannels,
                        c.data.data() + (c.offsetFrames + chunkSkip) * kChannels,
                        copyCount * kChannels * sizeof(int16_t));
            const size_t consumed = chunkSkip + copyCount;
            c.offsetFrames += consumed;
            c.startFrame += static_cast<int64_t>(consumed);
            if (c.remFrames() == 0) chunks.pop_front();
            if (copyEnd >= targetEnd) break;
        }
        nextFrame = targetEnd;
        if (endFrame < nextFrame) endFrame = nextFrame;
    }
};

bool configureReaderPcm48kStereo(IMFSourceReader* reader, DWORD streamIdx) {
    if (!reader || streamIdx == MAXDWORD) return false;
    Microsoft::WRL::ComPtr<IMFMediaType> pcm;
    if (FAILED(MFCreateMediaType(&pcm))) return false;
    pcm->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    pcm->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    pcm->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    pcm->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kSampleRate);
    pcm->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, kChannels);
    if (FAILED(reader->SetCurrentMediaType(streamIdx, nullptr, pcm.Get()))) return false;
    return SUCCEEDED(reader->SetStreamSelection(streamIdx, TRUE));
}

bool addWriterAacStream(IMFSinkWriter* writer, UINT32 avgBytesPerSec, DWORD& outStreamIdx) {
    Microsoft::WRL::ComPtr<IMFMediaType> aacOut, pcmIn;
    if (FAILED(MFCreateMediaType(&aacOut)) || FAILED(MFCreateMediaType(&pcmIn))) return false;
    aacOut->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    aacOut->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    aacOut->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    aacOut->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kSampleRate);
    aacOut->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, kChannels);
    aacOut->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, avgBytesPerSec);

    pcmIn->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    pcmIn->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    pcmIn->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    pcmIn->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kSampleRate);
    pcmIn->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, kChannels);
    pcmIn->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, kChannels * 2);
    pcmIn->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, kSampleRate * kChannels * 2);

    return SUCCEEDED(writer->AddStream(aacOut.Get(), &outStreamIdx)) &&
           SUCCEEDED(writer->SetInputMediaType(outStreamIdx, pcmIn.Get(), nullptr));
}

bool writePcmSample(IMFSinkWriter* writer, DWORD streamIdx, const int16_t* pcm, size_t numFrames,
                    int64_t pts100, int64_t dur100) {
    const DWORD byteCount = static_cast<DWORD>(numFrames * kChannels * sizeof(int16_t));
    Microsoft::WRL::ComPtr<IMFMediaBuffer> buf;
    if (FAILED(MFCreateMemoryBuffer(byteCount, &buf))) return false;
    BYTE* dst = nullptr;
    if (FAILED(buf->Lock(&dst, nullptr, nullptr)) || !dst) return false;
    std::memcpy(dst, pcm, byteCount);
    buf->Unlock();
    buf->SetCurrentLength(byteCount);

    Microsoft::WRL::ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample))) return false;
    sample->AddBuffer(buf.Get());
    sample->SetSampleTime(pts100);
    sample->SetSampleDuration(std::max<int64_t>(dur100, 10000LL));
    return SUCCEEDED(writer->WriteSample(streamIdx, sample.Get()));
}

void copyOrDefaultU32(IMFMediaType* dst, IMFMediaType* pref1, IMFMediaType* pref2, REFGUID key, UINT32 defVal) {
    UINT32 v = 0;
    if (pref1 && SUCCEEDED(pref1->GetUINT32(key, &v))) dst->SetUINT32(key, v);
    else if (pref2 && SUCCEEDED(pref2->GetUINT32(key, &v))) dst->SetUINT32(key, v);
    else dst->SetUINT32(key, defVal);
}

void shiftVideoSampleTimestamps(IMFSample* s, LONGLONG ts, int64_t base100, int64_t dtsBase100, bool shiftDts) {
    s->SetSampleTime(std::max<LONGLONG>(0, ts - base100));
    if (!shiftDts) return;
    UINT64 rawDts = 0;
    if (SUCCEEDED(s->GetUINT64(MFSampleExtension_DecodeTimestamp, &rawDts))) {
        const int64_t shifted = static_cast<int64_t>(rawDts) - dtsBase100;
        s->SetUINT64(MFSampleExtension_DecodeTimestamp, static_cast<UINT64>(std::max<int64_t>(0, shifted)));
    }
}

std::wstring uniqueOutputPath(const std::wstring& srcPath, const std::wstring& suffix) {
    namespace fs = std::filesystem;
    const fs::path src(srcPath);
    const fs::path dir = src.parent_path();
    const std::wstring stem = src.stem().wstring();
    std::error_code ec;
    fs::path cand = dir / (stem + suffix + L".mp4");
    for (int i = 2; i < 100 && fs::exists(cand, ec); ++i) {
        cand = dir / (stem + suffix + L"_" + std::to_wstring(i) + L".mp4");
    }
    return cand.wstring();
}

} // namespace

bool exportMixedMp4(const std::wstring& srcPath, const std::wstring& dstPath,
                    double inSec, double outSec,
                    float gameVol, float micVol,
                    bool gameMute, bool micMute,
                    double targetMb,
                    bool preserveStems,
                    std::atomic<float>* progressOut) {
    if (progressOut) progressOut->store(0.0f, std::memory_order_relaxed);
    if (srcPath.empty() || dstPath.empty()) return false;

    const bool reencodeMode = (targetMb > 0.0);

    Microsoft::WRL::ComPtr<IMFAttributes> rAttr;
    if (reencodeMode) {
        if (FAILED(MFCreateAttributes(&rAttr, 2))) return false;
        rAttr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        rAttr->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    }

    Microsoft::WRL::ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(srcPath.c_str(), rAttr.Get(), &reader))) return false;

    DWORD srcVid = MAXDWORD;
    DWORD srcAud[3]{MAXDWORD, MAXDWORD, MAXDWORD};
    int audCount = 0;
    for (DWORD i = 0; i < 16; ++i) {
        Microsoft::WRL::ComPtr<IMFMediaType> mt;
        if (FAILED(reader->GetNativeMediaType(i, 0, &mt))) break;
        GUID maj{};
        if (SUCCEEDED(mt->GetMajorType(&maj))) {
            if (maj == MFMediaType_Video && srcVid == MAXDWORD) srcVid = i;
            else if (maj == MFMediaType_Audio && audCount < 3) srcAud[audCount++] = i;
        }
    }
    if (srcVid == MAXDWORD) return false;

    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    reader->SetStreamSelection(srcVid, TRUE);

    // Multi-track audio routing: 0T, 1T (aud[0]=Game), 2T (Game, Mic), 3T (Mix, Game, Mic -> decode Game+Mic only)
    DWORD gameSrcStream = MAXDWORD;
    DWORD micSrcStream = MAXDWORD;
    bool hasGame = false;
    bool hasMic = false;

    if (audCount >= 3) {
        reader->SetStreamSelection(srcAud[0], FALSE);
        const bool gOk = configureReaderPcm48kStereo(reader.Get(), srcAud[1]);
        const bool mOk = configureReaderPcm48kStereo(reader.Get(), srcAud[2]);
        if (gOk || mOk) {
            if (gOk) { gameSrcStream = srcAud[1]; hasGame = true; }
            if (mOk) { micSrcStream = srcAud[2]; hasMic = true; }
        } else {
            reader->SetStreamSelection(srcAud[1], FALSE);
            reader->SetStreamSelection(srcAud[2], FALSE);
            if (configureReaderPcm48kStereo(reader.Get(), srcAud[0])) {
                gameSrcStream = srcAud[0];
                hasGame = true;
            }
        }
    } else if (audCount == 2) {
        if (configureReaderPcm48kStereo(reader.Get(), srcAud[0])) { gameSrcStream = srcAud[0]; hasGame = true; }
        if (configureReaderPcm48kStereo(reader.Get(), srcAud[1])) { micSrcStream = srcAud[1]; hasMic = true; }
    } else if (audCount == 1) {
        if (configureReaderPcm48kStereo(reader.Get(), srcAud[0])) { gameSrcStream = srcAud[0]; hasGame = true; }
    }
    const bool hasAnyAudio = hasGame || hasMic;

    PROPVARIANT dv{};
    PropVariantInit(&dv);
    double fullDur = 10.0;
    if (SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &dv))) {
        ULONGLONG d100 = 0;
        if (SUCCEEDED(PropVariantToUInt64(dv, &d100))) {
            fullDur = std::max(0.5, static_cast<double>(d100) / static_cast<double>(kHnsPerSec));
        }
        PropVariantClear(&dv);
    }

    const double startS = std::clamp(inSec, 0.0, std::max(0.0, fullDur - 0.25));
    const double endS = (outSec > startS + 0.25) ? std::min(outSec, fullDur) : fullDur;
    const double durSec = std::max(0.25, endS - startS);
    const int64_t in100 = static_cast<int64_t>(startS * static_cast<double>(kHnsPerSec));
    const int64_t out100 = static_cast<int64_t>(endS * static_cast<double>(kHnsPerSec));
    const bool trimActive = (startS > 0.05) || (outSec > startS + 0.25 && outSec < fullDur - 0.05);

    if (startS > 0.05) {
        PROPVARIANT sp{};
        InitPropVariantFromInt64(in100, &sp);
        reader->SetCurrentPosition(GUID_NULL, sp);
        PropVariantClear(&sp);
    }

    Microsoft::WRL::ComPtr<IMFMediaType> nativeVidType;
    if (FAILED(reader->GetNativeMediaType(srcVid, 0, &nativeVidType))) return false;

    Microsoft::WRL::ComPtr<IMFMediaType> curVidType;
    UINT32 w = 0, h = 0, fpsN = 30, fpsD = 1;
    if (reencodeMode) {
        Microsoft::WRL::ComPtr<IMFMediaType> decVid;
        if (FAILED(MFCreateMediaType(&decVid))) return false;
        decVid->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        decVid->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        if (FAILED(reader->SetCurrentMediaType(srcVid, nullptr, decVid.Get()))) {
            decVid->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
            if (FAILED(reader->SetCurrentMediaType(srcVid, nullptr, decVid.Get()))) return false;
        }
        if (FAILED(reader->GetCurrentMediaType(srcVid, &curVidType))) return false;
        MFGetAttributeSize(curVidType.Get(), MF_MT_FRAME_SIZE, &w, &h);
        if (w == 0 || h == 0) MFGetAttributeSize(nativeVidType.Get(), MF_MT_FRAME_SIZE, &w, &h);
        if (w == 0 || h == 0) return false;
        if (FAILED(MFGetAttributeRatio(curVidType.Get(), MF_MT_FRAME_RATE, &fpsN, &fpsD)) || fpsN == 0 || fpsD == 0) {
            if (FAILED(MFGetAttributeRatio(nativeVidType.Get(), MF_MT_FRAME_RATE, &fpsN, &fpsD)) || fpsN == 0 || fpsD == 0) {
                fpsN = 30;
                fpsD = 1;
            }
        }
    }

    const std::filesystem::path dp(dstPath);
    std::error_code ec;
    if (!dp.parent_path().empty()) std::filesystem::create_directories(dp.parent_path(), ec);
    const std::wstring tmpPath = (dp.parent_path() / (dp.stem().wstring() + L".tmp.mp4")).wstring();
    std::filesystem::remove(tmpPath, ec);

    Microsoft::WRL::ComPtr<IMFAttributes> wAttr;
    if (FAILED(MFCreateAttributes(&wAttr, 2))) return false;
    wAttr->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
    if (reencodeMode) wAttr->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);

    Microsoft::WRL::ComPtr<IMFSinkWriter> writer;
    if (FAILED(MFCreateSinkWriterFromURL(tmpPath.c_str(), nullptr, wAttr.Get(), &writer))) return false;

    auto cleanupTmp = [&]() {
        writer.Reset();
        reader.Reset();
        std::error_code rmEc;
        std::filesystem::remove(tmpPath, rmEc);
    };

    const UINT32 audBytesPerSec = reencodeMode ? ((durSec > 180.0) ? 12000u : 16000u) : 24000u;

    DWORD dstVid = 0;
    if (!reencodeMode) {
        // Mode A: lossless H.264 / HEVC / AV1 passthrough
        if (FAILED(writer->AddStream(nativeVidType.Get(), &dstVid)) ||
            FAILED(writer->SetInputMediaType(dstVid, nativeVidType.Get(), nullptr))) {
            cleanupTmp();
            return false;
        }
    } else {
        // Mode B: HW NV12 H.264 target-size re-encode preserving BT.709 colorimetry
        const double totalBits = targetMb * 1024.0 * 1024.0 * 8.0 * 0.92;
        const double audBits = hasAnyAudio ? (static_cast<double>(audBytesPerSec) * 8.0 * durSec) : 0.0;
        const UINT32 vidBps = static_cast<UINT32>(std::clamp((totalBits - audBits) / durSec, 150000.0, 20000000.0));

        Microsoft::WRL::ComPtr<IMFMediaType> h264Out;
        if (FAILED(MFCreateMediaType(&h264Out))) { cleanupTmp(); return false; }
        h264Out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        h264Out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        h264Out->SetUINT32(MF_MT_AVG_BITRATE, vidBps);
        h264Out->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(h264Out.Get(), MF_MT_FRAME_SIZE, w, h);
        MFSetAttributeRatio(h264Out.Get(), MF_MT_FRAME_RATE, std::max(1u, fpsN), std::max(1u, fpsD));
        MFSetAttributeRatio(h264Out.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        copyOrDefaultU32(h264Out.Get(), nativeVidType.Get(), curVidType.Get(), MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
        copyOrDefaultU32(h264Out.Get(), nativeVidType.Get(), curVidType.Get(), MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        copyOrDefaultU32(h264Out.Get(), nativeVidType.Get(), curVidType.Get(), MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
        copyOrDefaultU32(h264Out.Get(), nativeVidType.Get(), curVidType.Get(), MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);

        if (FAILED(writer->AddStream(h264Out.Get(), &dstVid)) ||
            FAILED(writer->SetInputMediaType(dstVid, curVidType.Get(), nullptr))) {
            cleanupTmp();
            return false;
        }
    }

    DWORD dstAudMix = MAXDWORD, dstAudGame = MAXDWORD, dstAudMic = MAXDWORD;
    bool mixAudOk = false, gameStemOk = false, micStemOk = false;
    const bool wantStems = (!reencodeMode) && preserveStems && hasMic;
    if (hasAnyAudio) {
        mixAudOk = addWriterAacStream(writer.Get(), audBytesPerSec, dstAudMix);
        if (mixAudOk && wantStems) {
            gameStemOk = addWriterAacStream(writer.Get(), audBytesPerSec, dstAudGame);
            micStemOk = addWriterAacStream(writer.Get(), audBytesPerSec, dstAudMic);
        }
    }
    const bool writeStems = wantStems && (gameStemOk || micStemOk);

    if (FAILED(writer->BeginWriting())) {
        cleanupTmp();
        return false;
    }

    const float gEff = hasGame ? sanitizeGain(gameVol, gameMute) : 0.0f;
    const float mEff = hasMic ? sanitizeGain(micVol, micMute) : 0.0f;

    // Phase 1: Pull video first to latch GOP keyframe base100 (Mode A) or first in-range frame (Mode B).
    int64_t base100 = -1;
    int64_t dtsBase100 = -1;
    int64_t lastVidPts100 = 0;
    int64_t vidEndPts100 = 0;
    uint32_t wroteVid = 0;
    bool vidDone = false;
    int vidNullStreak = 0;

    for (int iter = 0; iter < kMaxPhase1Iters && !vidDone && base100 < 0; ++iter) {
        DWORD actualIdx = 0, flags = 0;
        LONGLONG ts = 0;
        Microsoft::WRL::ComPtr<IMFSample> s;
        const HRESULT hr = reader->ReadSample(srcVid, 0, &actualIdx, &flags, &ts, &s);
        if (FAILED(hr) || (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR))) {
            vidDone = true;
            break;
        }
        if (!s) {
            if (++vidNullStreak > kMaxNullStreak) { vidDone = true; break; }
            continue;
        }
        vidNullStreak = 0;

        if (!reencodeMode) {
            UINT32 cp = 0;
            s->GetUINT32(MFSampleExtension_CleanPoint, &cp);
            if (!cp) continue;
            base100 = ts;
            UINT64 rawDts = 0;
            dtsBase100 = SUCCEEDED(s->GetUINT64(MFSampleExtension_DecodeTimestamp, &rawDts))
                             ? std::min<int64_t>(base100, static_cast<int64_t>(rawDts))
                             : base100;
        } else {
            if (trimActive && ts < in100 - 200000LL) continue;
            base100 = ts;
            dtsBase100 = ts;
        }

        LONGLONG sDur = 0;
        s->GetSampleDuration(&sDur);
        lastVidPts100 = ts;
        vidEndPts100 = ts + std::max<int64_t>(sDur, 10000LL);
        shiftVideoSampleTimestamps(s.Get(), ts, base100, dtsBase100, !reencodeMode);
        if (SUCCEEDED(writer->WriteSample(dstVid, s.Get()))) ++wroteVid;
    }

    if (base100 < 0 || wroteVid == 0) {
        cleanupTmp();
        return false;
    }

    const double span100 = std::max(1000000.0, static_cast<double>(out100 - base100));

    TimedPcmBuffer gameBuf, micBuf;
    gameBuf.eof = !hasGame || !mixAudOk;
    micBuf.eof = !hasMic || !mixAudOk;

    std::vector<int16_t> gPcm(kAacFrameSamples * kChannels, 0);
    std::vector<int16_t> mPcm(kAacFrameSamples * kChannels, 0);
    std::vector<int16_t> mixPcm(kAacFrameSamples * kChannels, 0);
    std::vector<int16_t> gOutPcm(writeStems ? kAacFrameSamples * kChannels : 0, 0);
    std::vector<int16_t> mOutPcm(writeStems ? kAacFrameSamples * kChannels : 0, 0);
    int64_t emittedAudioFrames = 0;

    auto emitReadyAudio = [&](int maxChunks) {
        if (!hasAnyAudio || !mixAudOk) return;
        for (int n = 0; n < maxChunks; ++n) {
            const bool gameReady = !hasGame || gameBuf.eof || (gameBuf.bufferedFrames() >= static_cast<int64_t>(kAacFrameSamples));
            const bool micReady = !hasMic || micBuf.eof || (micBuf.bufferedFrames() >= static_cast<int64_t>(kAacFrameSamples));
            if (!gameReady || !micReady) break;

            const bool anyData = (hasGame && gameBuf.bufferedFrames() > 0) ||
                                 (hasMic && micBuf.bufferedFrames() > 0);
            if (!anyData) break;

            const int64_t pts100 = framesToHns(emittedAudioFrames);
            if (vidDone && pts100 > std::max<int64_t>(0, vidEndPts100 - base100) + 50000LL) {
                gameBuf.eof = true;
                micBuf.eof = true;
                break;
            }
            if (trimActive && pts100 > std::max<int64_t>(0, out100 - base100) + 50000LL) {
                gameBuf.eof = true;
                micBuf.eof = true;
                break;
            }

            if (hasGame) gameBuf.consume(gPcm.data(), kAacFrameSamples);
            else std::memset(gPcm.data(), 0, gPcm.size() * sizeof(int16_t));

            if (hasMic) micBuf.consume(mPcm.data(), kAacFrameSamples);
            else std::memset(mPcm.data(), 0, mPcm.size() * sizeof(int16_t));

            constexpr float kInv32768 = 1.0f / 32768.0f;
            for (size_t i = 0; i < kAacFrameSamples * kChannels; ++i) {
                const float gf = static_cast<float>(gPcm[i]) * kInv32768 * gEff;
                const float mf = static_cast<float>(mPcm[i]) * kInv32768 * mEff;
                mixPcm[i] = floatToPcm16(gf + mf);
                if (writeStems) {
                    gOutPcm[i] = floatToPcm16(gf);
                    mOutPcm[i] = floatToPcm16(mf);
                }
            }

            const int64_t nextPts100 = framesToHns(emittedAudioFrames + static_cast<int64_t>(kAacFrameSamples));
            const int64_t dur100 = nextPts100 - pts100;
            writePcmSample(writer.Get(), dstAudMix, mixPcm.data(), kAacFrameSamples, pts100, dur100);
            if (writeStems) {
                if (gameStemOk) writePcmSample(writer.Get(), dstAudGame, gOutPcm.data(), kAacFrameSamples, pts100, dur100);
                if (micStemOk) writePcmSample(writer.Get(), dstAudMic, mOutPcm.data(), kAacFrameSamples, pts100, dur100);
            }
            emittedAudioFrames += static_cast<int64_t>(kAacFrameSamples);
        }
    };

    // Phase 2: Demand-driven lowestPtsStream pull loop keeping video, game, and mic tightly aligned.
    for (int iter = 0; iter < kMaxPullIters; ++iter) {
        DWORD lowestPtsStream = MAXDWORD;
        int64_t minPts = std::numeric_limits<int64_t>::max();

        if (!vidDone && lastVidPts100 < minPts) {
            minPts = lastVidPts100;
            lowestPtsStream = srcVid;
        }
        if (hasGame && !gameBuf.eof) {
            const int64_t gPts = gameBuf.cursorPts100(base100);
            if (gPts < minPts) {
                minPts = gPts;
                lowestPtsStream = gameSrcStream;
            }
        }
        if (hasMic && !micBuf.eof) {
            const int64_t mPts = micBuf.cursorPts100(base100);
            if (mPts < minPts) {
                minPts = mPts;
                lowestPtsStream = micSrcStream;
            }
        }
        if (lowestPtsStream == MAXDWORD) break;

        DWORD actualIdx = 0, flags = 0;
        LONGLONG ts = 0;
        Microsoft::WRL::ComPtr<IMFSample> s;
        const HRESULT hr = reader->ReadSample(lowestPtsStream, 0, &actualIdx, &flags, &ts, &s);

        if (lowestPtsStream == srcVid) {
            if (FAILED(hr) || (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR))) {
                vidDone = true;
            } else if (!s) {
                if (++vidNullStreak > kMaxNullStreak) vidDone = true;
            } else {
                vidNullStreak = 0;
                if (trimActive && ts > out100) {
                    vidDone = true;
                } else {
                    LONGLONG sDur = 0;
                    s->GetSampleDuration(&sDur);
                    lastVidPts100 = ts;
                    vidEndPts100 = std::max<int64_t>(vidEndPts100, ts + std::max<int64_t>(sDur, 10000LL));
                    shiftVideoSampleTimestamps(s.Get(), ts, base100, dtsBase100, !reencodeMode);
                    if (SUCCEEDED(writer->WriteSample(dstVid, s.Get()))) ++wroteVid;
                    if (progressOut) {
                        const float prog = static_cast<float>(
                            std::clamp(static_cast<double>(ts - base100) / span100, 0.0, 1.0)) * 0.94f;
                        progressOut->store(prog, std::memory_order_relaxed);
                    }
                }
            }
        } else {
            TimedPcmBuffer& targetBuf = (lowestPtsStream == gameSrcStream) ? gameBuf : micBuf;
            if (FAILED(hr) || (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR))) {
                targetBuf.eof = true;
            } else if (!s) {
                if (++targetBuf.nullStreak > kMaxNullStreak) targetBuf.eof = true;
            } else {
                targetBuf.nullStreak = 0;
                const int64_t audioCut100 = vidDone
                                                ? (vidEndPts100 + 50000LL)
                                                : (trimActive ? (out100 + 250000LL) : std::numeric_limits<int64_t>::max());
                if (ts > audioCut100) {
                    targetBuf.eof = true;
                } else {
                    Microsoft::WRL::ComPtr<IMFMediaBuffer> buf;
                    BYTE* p = nullptr;
                    DWORD len = 0;
                    if (SUCCEEDED(s->ConvertToContiguousBuffer(&buf)) && SUCCEEDED(buf->Lock(&p, nullptr, &len))) {
                        if (p && len >= kChannels * sizeof(int16_t)) {
                            const size_t nFrames = static_cast<size_t>(len / (kChannels * sizeof(int16_t)));
                            targetBuf.push(ts, base100, reinterpret_cast<const int16_t*>(p), nFrames);
                        }
                        buf->Unlock();
                    }
                }
            }
        }

        emitReadyAudio(32);
    }

    // Flush any remaining tail PCM samples (< 1024 frames zero-padded cleanly to 1024).
    gameBuf.eof = true;
    micBuf.eof = true;
    emitReadyAudio(256);

    if (progressOut) progressOut->store(0.96f, std::memory_order_relaxed);

    const bool ok = (wroteVid > 0) && SUCCEEDED(writer->Finalize());
    writer.Reset();
    reader.Reset();
    if (!ok) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }

    std::filesystem::remove(dstPath, ec);
    std::filesystem::rename(tmpPath, dstPath, ec);
    if (ec) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }

    // Preserve and remap any .moments sidecar peaks into [startS, endS].
    if (const auto srcPeaks = mux::loadMomentSidecar(srcPath); !srcPeaks.empty() && fullDur > 0.5) {
        std::vector<float> kept;
        const double span = std::max(0.25, endS - startS);
        for (float pk : srcPeaks) {
            const double sec = static_cast<double>(pk) * fullDur;
            if (sec >= startS && sec <= endS) {
                kept.push_back(static_cast<float>(std::clamp((sec - startS) / span, 0.0, 1.0)));
            }
        }
        if (!kept.empty()) mux::saveMomentSidecar(dstPath, kept);
    }

    if (progressOut) progressOut->store(1.0f, std::memory_order_relaxed);
    return true;
}

bool exportTargetSizeMp4(const std::wstring& srcPath, const std::wstring& dstPath, double targetMb,
                         double inSec, double outSec) {
    if (srcPath.empty() || dstPath.empty() || targetMb < 1.0) return false;
    return exportMixedMp4(srcPath, dstPath, inSec, outSec, 1.0f, 1.0f, false, false, targetMb, false, nullptr);
}

void ClipExporter::shutdown() {
    if (worker_.joinable()) worker_.join();
    busy_.store(false, std::memory_order_relaxed);
    kind_.store(ExportKind::None, std::memory_order_relaxed);
    progress_.store(0.0f, std::memory_order_relaxed);
}

void ClipExporter::launch(ExportKind kind, std::wstring src, double a, double b, double c, MixSettings mix) {
    if (worker_.joinable()) worker_.join();
    progress_.store(0.0f, std::memory_order_relaxed);
    busy_.store(true, std::memory_order_relaxed);
    kind_.store(kind, std::memory_order_relaxed);
    worker_ = std::thread([this, kind, src = std::move(src), a, b, c, mix]() {
        const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::wstring msg, outPath;
        bool refresh = false;
        if (kind == ExportKind::Trim) {
            outPath = uniqueOutputPath(src, L"_cut");
            const bool ok = trimMp4Clip(src, outPath, a, b);
            progress_.store(ok ? 1.0f : 0.0f, std::memory_order_relaxed);
            msg = ok ? L"Added cut clip to Clips" : L"Save failed";
            if (!ok) outPath.clear();
            refresh = ok;
        } else if (kind == ExportKind::Share10Mb) {
            outPath = uniqueOutputPath(src, L"_10mb");
            const bool ok = exportMixedMp4(src, outPath, b, c,
                                           mix.gameVol, mix.micVol, mix.gameMute, mix.micMute,
                                           a, false, &progress_);
            msg = ok ? L"Added 10 MB clip to Clips" : L"10 MB export failed";
            if (!ok) outPath.clear();
            refresh = ok;
        } else if (kind == ExportKind::MixedExport) {
            const bool isTargetSize = (c > 0.0);
            outPath = uniqueOutputPath(src, isTargetSize ? L"_10mb" : L"_edit");
            const bool ok = exportMixedMp4(src, outPath, a, b,
                                           mix.gameVol, mix.micVol, mix.gameMute, mix.micMute,
                                           c, mix.preserveStems, &progress_);
            msg = ok ? (isTargetSize ? L"Added 10 MB clip to Clips" : L"Added edited clip to Clips")
                     : (isTargetSize ? L"10 MB export failed" : L"Save failed");
            if (!ok) outPath.clear();
            refresh = ok;
        } else if (kind == ExportKind::Stems) {
            const int n = exportAudioStemsWav(src, a, b);
            progress_.store((n > 0) ? 1.0f : 0.0f, std::memory_order_relaxed);
            msg = (n > 0) ? (L"Exported " + std::to_wstring(n) + L" WAV stems") : L"No audio stream found";
        }
        {
            std::lock_guard<std::mutex> lk(mtx_);
            resultMsg_ = std::move(msg);
            resultPath_ = std::move(outPath);
            refreshClips_ = refresh;
            hasResult_ = true;
        }
        if (SUCCEEDED(coHr)) CoUninitialize();
        kind_.store(ExportKind::None, std::memory_order_relaxed);
        busy_.store(false, std::memory_order_release);
    });
}

bool ClipExporter::startTrim(const std::wstring& srcPath, double inSec, double outSec) {
    if (busy_.load(std::memory_order_relaxed) || srcPath.empty()) return false;
    launch(ExportKind::Trim, srcPath, inSec, outSec, 0.0, {});
    return true;
}

bool ClipExporter::startShare10Mb(const std::wstring& srcPath, double targetMb, double inSec, double outSec,
                                  const MixSettings& mix) {
    if (busy_.load(std::memory_order_relaxed) || srcPath.empty()) return false;
    launch(ExportKind::Share10Mb, srcPath, targetMb, inSec, outSec, mix);
    return true;
}

bool ClipExporter::startMixedExport(const std::wstring& srcPath, double inSec, double outSec,
                                    const MixSettings& mix, double targetMb) {
    if (busy_.load(std::memory_order_relaxed) || srcPath.empty()) return false;
    launch(ExportKind::MixedExport, srcPath, inSec, outSec, targetMb, mix);
    return true;
}

bool ClipExporter::startStems(const std::wstring& srcPath, double inSec, double outSec) {
    if (busy_.load(std::memory_order_relaxed) || srcPath.empty()) return false;
    launch(ExportKind::Stems, srcPath, inSec, outSec, 0.0, {});
    return true;
}

bool ClipExporter::consumeResult(std::wstring& outMessage, bool& outRefreshClips, std::wstring* outSavedPath) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!hasResult_) return false;
    outMessage = std::move(resultMsg_);
    if (outSavedPath) *outSavedPath = std::move(resultPath_);
    else resultPath_.clear();
    outRefreshClips = refreshClips_;
    hasResult_ = false;
    return true;
}

void playSnapChime() {
    // Tactile hardware snap: tight muted mechanical click + warm low-mid wood/felt pluck (quiet, organic, ~230 ms)
    static const std::vector<uint8_t> kWav = []() {
        constexpr uint32_t sr = 48000;
        constexpr uint32_t ch = 2;
        constexpr uint32_t frames = (sr * 24) / 100; // 240 ms tight & crisp
        constexpr uint32_t dataBytes = frames * ch * sizeof(int16_t);
        std::vector<uint8_t> w(44 + dataBytes, 0);
        auto w32 = [&](size_t o, uint32_t v) { std::memcpy(w.data() + o, &v, 4); };
        auto w16 = [&](size_t o, uint16_t v) { std::memcpy(w.data() + o, &v, 2); };
        std::memcpy(w.data(), "RIFF", 4);
        w32(4, 36 + dataBytes);
        std::memcpy(w.data() + 8, "WAVEfmt ", 8);
        w32(16, 16);
        w16(20, 1);
        w16(22, ch);
        w32(24, sr);
        w32(28, sr * ch * 2);
        w16(32, ch * 2);
        w16(34, 16);
        std::memcpy(w.data() + 36, "data", 4);
        w32(40, dataBytes);

        constexpr double kTwoPi = 6.283185307179586;
        uint32_t rng = 0x5A17C0DEu;
        auto nextNoise = [&]() -> double {
            rng = rng * 1664525u + 1013904223u;
            return (static_cast<double>(rng & 0xFFFFu) / 32767.5) - 1.0;
        };

        // Soft warm wood/felt tap (rapid pitch settle + fast harmonic damping, zero harsh highs)
        auto woodTap = [](double lt, double baseHz, double bendHz, double decay) -> double {
            if (lt < 0.0) return 0.0;
            const double atk = std::min(1.0, lt / 0.0022);
            const double env = atk * std::exp(-lt * decay);
            const double phase = kTwoPi * (baseHz * lt + (bendHz / 110.0) * (1.0 - std::exp(-lt * 110.0)));
            const double f1 = std::sin(phase);
            const double f2 = 0.22 * std::sin(phase * 2.0) * std::exp(-lt * 48.0);
            const double body = 0.14 * std::sin(phase * 0.5) * std::exp(-lt * 22.0);
            return env * (f1 + f2 + body);
        };

        double lpL = 0.0, lpR = 0.0;
        double nHpPrev = 0.0, nLp = 0.0;
        constexpr double kMasterGain = 0.24; // Pleasant, never loud over headphones

        for (uint32_t i = 0; i < frames; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(sr);
            const double tailFade = (i > frames - 720) ? (static_cast<double>(frames - i) / 720.0) : 1.0;

            // Bandpassed micro mechanical latch transient (0..5 ms)
            const double rawN = nextNoise();
            const double hpN = rawN - 0.84 * nHpPrev;
            nHpPrev = rawN;
            nLp += 0.28 * (hpN - nLp);
            const double latch = nLp * std::exp(-t * 420.0) * 0.42;

            // Part 1 (0 ms): tactile low-mid "tk" latch body (245 -> 165 Hz)
            const double snap1 = woodTap(t, 185.0, 125.0, 44.0) * 0.62;
            // Part 2 (42 ms): crisp warm resonant "pop" resolve (392 Hz G4 -> 523.25 Hz C5 warm felt marimba)
            const double snap2L = woodTap(t - 0.042, 440.0, 55.0, 21.0) * 0.78
                                + woodTap(t - 0.044, 659.25, 22.0, 28.0) * 0.26;
            const double snap2R = woodTap(t - 0.043, 440.0, 55.0, 21.0) * 0.78
                                + woodTap(t - 0.042, 659.25, 22.0, 28.0) * 0.26;

            // Gentle 1-pole analog warmth filter (~5.5 kHz rolloff) so it never sounds sharp or synthetic
            const double inL = latch + snap1 + snap2L;
            const double inR = latch * 0.92 + snap1 + snap2R;
            lpL += 0.42 * (inL - lpL);
            lpR += 0.42 * (inR - lpR);

            const double outL = std::tanh(lpL * 1.15) * kMasterGain * tailFade;
            const double outR = std::tanh(lpR * 1.15) * kMasterGain * tailFade;
            const int16_t pcmL = static_cast<int16_t>(std::clamp(outL * 32767.0, -32767.0, 32767.0));
            const int16_t pcmR = static_cast<int16_t>(std::clamp(outR * 32767.0, -32767.0, 32767.0));
            const size_t off = 44 + static_cast<size_t>(i) * 4;
            std::memcpy(w.data() + off, &pcmL, 2);
            std::memcpy(w.data() + off + 2, &pcmR, 2);
        }
        return w;
    }();
    PlaySoundW(reinterpret_cast<LPCWSTR>(kWav.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

} // namespace snapback::trim
