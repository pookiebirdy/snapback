// mf_trim.cpp — C++20, Windows 10/11 x64. Atomic lossless GOP-aligned stream-copy MP4 trimmer + sidecar shift.
#include "mf_trim.hpp"
#include "mf_mux.hpp"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>

namespace snapback::trim {
namespace {

bool findStreams(IMFSourceReader* r, DWORD& outVid, DWORD outAud[3], int& audCount) {
    outVid = MAXDWORD; outAud[0] = outAud[1] = outAud[2] = MAXDWORD; audCount = 0;
    for (DWORD i = 0; i < 8; ++i) {
        Microsoft::WRL::ComPtr<IMFMediaType> mt;
        if (FAILED(r->GetNativeMediaType(i, 0, &mt))) break;
        GUID maj{};
        if (SUCCEEDED(mt->GetMajorType(&maj))) {
            if (maj == MFMediaType_Video && outVid == MAXDWORD) outVid = i;
            else if (maj == MFMediaType_Audio && audCount < 3) outAud[audCount++] = i;
        }
    }
    return outVid != MAXDWORD;
}

bool streamCopyTrim(const std::wstring& srcPath, const std::wstring& dstPath, double inSec, double outSec) {
    Microsoft::WRL::ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(srcPath.c_str(), nullptr, &reader))) return false;
    DWORD srcVid = MAXDWORD, srcAud[3]{MAXDWORD, MAXDWORD, MAXDWORD}; int audCount = 0;
    if (!findStreams(reader.Get(), srcVid, srcAud, audCount)) return false;

    PROPVARIANT dv{}; double fullDur = outSec;
    if (SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &dv))) {
        ULONGLONG d100 = 0; PropVariantToUInt64(dv, &d100); PropVariantClear(&dv);
        fullDur = std::max(0.5, d100 / 10000000.0);
    }

    Microsoft::WRL::ComPtr<IMFMediaType> vidType, audType[3];
    if (FAILED(reader->GetNativeMediaType(srcVid, 0, &vidType))) return false;
    reader->SetStreamSelection(srcVid, TRUE);
    for (int k = 0; k < audCount; ++k) {
        reader->GetNativeMediaType(srcAud[k], 0, &audType[k]);
        reader->SetStreamSelection(srcAud[k], TRUE);
    }

    PROPVARIANT pos{}; InitPropVariantFromInt64(static_cast<LONGLONG>(std::max(0.0, inSec) * 10000000.0), &pos);
    reader->SetCurrentPosition(GUID_NULL, pos); PropVariantClear(&pos);

    const std::filesystem::path dp(dstPath);
    const std::wstring tmpPath = (dp.parent_path() / (dp.stem().wstring() + L".tmp.mp4")).wstring();
    std::error_code ec; std::filesystem::remove(tmpPath, ec);
    Microsoft::WRL::ComPtr<IMFAttributes> wAttr; MFCreateAttributes(&wAttr, 1);
    wAttr->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
    Microsoft::WRL::ComPtr<IMFSinkWriter> writer;
    if (FAILED(MFCreateSinkWriterFromURL(tmpPath.c_str(), nullptr, wAttr.Get(), &writer))) return false;
    DWORD dstVid = 0, dstAud[3]{0, 0, 0}; bool audOk[3]{false, false, false};
    if (FAILED(writer->AddStream(vidType.Get(), &dstVid)) || FAILED(writer->SetInputMediaType(dstVid, vidType.Get(), nullptr))) return false;
    for (int k = 0; k < audCount; ++k) {
        if (audType[k] && SUCCEEDED(writer->AddStream(audType[k].Get(), &dstAud[k])) &&
            SUCCEEDED(writer->SetInputMediaType(dstAud[k], audType[k].Get(), nullptr))) audOk[k] = true;
    }
    if (FAILED(writer->BeginWriting())) { writer.Reset(); std::filesystem::remove(tmpPath, ec); return false; }

    const int64_t out100 = static_cast<int64_t>(outSec * 10000000.0);
    int64_t base100 = -1; bool vidStarted = false, vidDone = false, audDone[3]{!audOk[0], !audOk[1], !audOk[2]};
    uint32_t wroteVid = 0;
    for (int iter = 0; iter < 500000 && (!vidDone || !audDone[0] || !audDone[1] || !audDone[2]); ++iter) {
        DWORD idx = 0, flags = 0; LONGLONG ts = 0; Microsoft::WRL::ComPtr<IMFSample> s;
        if (FAILED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_ANY_STREAM), 0, &idx, &flags, &ts, &s))) break;
        const int aSlot = (idx == srcAud[0]) ? 0 : ((idx == srcAud[1]) ? 1 : ((idx == srcAud[2]) ? 2 : -1));
        if ((flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) || (s && ts > out100 && vidStarted)) {
            if (idx == srcVid) { vidDone = true; reader->SetStreamSelection(srcVid, FALSE); }
            else if (aSlot >= 0) { audDone[aSlot] = true; reader->SetStreamSelection(idx, FALSE); }
            else break;
            continue;
        }
        if (!s) continue;
        if (idx == srcVid) {
            if (!vidStarted) {
                UINT32 cp = 0; s->GetUINT32(MFSampleExtension_CleanPoint, &cp);
                if (!cp) continue;
                vidStarted = true; base100 = ts;
            }
            s->SetSampleTime(std::max<LONGLONG>(0, ts - base100));
            if (SUCCEEDED(writer->WriteSample(dstVid, s.Get()))) ++wroteVid;
        } else if (aSlot >= 0 && audOk[aSlot] && vidStarted && ts >= base100) {
            s->SetSampleTime(ts - base100);
            writer->WriteSample(dstAud[aSlot], s.Get());
        }
    }
    const bool ok = (wroteVid > 0) && SUCCEEDED(writer->Finalize());
    writer.Reset();
    if (!ok) { std::filesystem::remove(tmpPath, ec); return false; }
    std::filesystem::remove(dstPath, ec);
    std::filesystem::rename(tmpPath, dstPath, ec);
    if (ec) { std::filesystem::remove(tmpPath, ec); return false; }

    // Preserve and remap any action peaks inside the trimmed span
    if (const auto srcPeaks = mux::loadMomentSidecar(srcPath); !srcPeaks.empty() && fullDur > 0.5) {
        std::vector<float> kept;
        const double span = std::max(0.25, outSec - inSec);
        for (float pk : srcPeaks) {
            const double sec = pk * fullDur;
            if (sec >= inSec && sec <= outSec) kept.push_back(static_cast<float>((sec - inSec) / span));
        }
        if (!kept.empty()) mux::saveMomentSidecar(dstPath, kept);
    }
    return true;
}

} // namespace

bool trimMp4Clip(const std::wstring& srcPath, const std::wstring& dstPath, double inSec, double outSec) {
    if (outSec <= inSec + 0.25 || srcPath.empty() || dstPath.empty()) return false;
    return streamCopyTrim(srcPath, dstPath, inSec, outSec);
}

} // namespace snapback::trim
