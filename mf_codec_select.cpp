// mf_codec_select.cpp — C++20, Windows 10/11 x64. Hardware async/sync AV1/HEVC/H.264 MFT enumerator + SW fallback.
#include "mf_encode.hpp"

#include <mfapi.h>
#include <wmcodecdsp.h>

#include <vector>

namespace snapback {
namespace {

GUID subtypeFor(VideoCodec c) {
    if (c == VideoCodec::Av1) return MFVideoFormat_AV1;
    if (c == VideoCodec::Hevc) return MFVideoFormat_HEVC;
    return MFVideoFormat_H264;
}

bool hasDecoderFor(VideoCodec codec) {
    if (codec == VideoCodec::H264) return true;
    MFT_REGISTER_TYPE_INFO inR{MFMediaType_Video, subtypeFor(codec)};
    IMFActivate** acts = nullptr; UINT32 cnt = 0;
    const UINT32 flags = MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_LOCALMFT;
    const bool ok = SUCCEEDED(MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER, flags, &inR, nullptr, &acts, &cnt)) && cnt > 0;
    if (acts) { for (UINT32 i = 0; i < cnt; ++i) acts[i]->Release(); CoTaskMemFree(acts); }
    return ok;
}

bool tryActivateHw(VideoCodec codec, Microsoft::WRL::ComPtr<IMFTransform>& outMft, bool& outIsAsync) {
    outIsAsync = false;
    MFT_REGISTER_TYPE_INFO outR{MFMediaType_Video, subtypeFor(codec)};
    IMFActivate** acts = nullptr; UINT32 cnt = 0;
    const UINT32 flags = MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER;
    if (FAILED(MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, flags, nullptr, &outR, &acts, &cnt)) || cnt == 0) return false;
    bool ok = false;
    for (UINT32 i = 0; i < cnt && !ok; ++i) {
        Microsoft::WRL::ComPtr<IMFTransform> cand;
        if (SUCCEEDED(acts[i]->ActivateObject(IID_PPV_ARGS(&cand))) && cand) {
            UINT32 isAsync = 0;
            Microsoft::WRL::ComPtr<IMFAttributes> attr;
            if (SUCCEEDED(cand->GetAttributes(&attr)) && attr) {
                attr->GetUINT32(MF_TRANSFORM_ASYNC, &isAsync);
                if (isAsync) {
                    if (FAILED(attr->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE))) {
                        acts[i]->ShutdownObject();
                        continue;
                    }
                    Microsoft::WRL::ComPtr<IMFMediaEventGenerator> gen;
                    if (FAILED(cand.As(&gen)) || !gen) {
                        acts[i]->ShutdownObject();
                        continue;
                    }
                }
            }
            outMft = std::move(cand);
            outIsAsync = (isAsync != 0);
            ok = true;
        }
    }
    for (UINT32 i = 0; i < cnt; ++i) acts[i]->Release();
    CoTaskMemFree(acts);
    return ok;
}

} // namespace

std::wstring codecLabelFor(VideoCodec codec, bool hardware) {
    const wchar_t* name = (codec == VideoCodec::Av1) ? L"AV1" : (codec == VideoCodec::Hevc ? L"HEVC" : L"H.264");
    return std::wstring(name) + (hardware ? L" HW" : L" SW");
}

CodecChoice selectVideoEncoder(int codecPref, bool preferHw) {
    CodecChoice cc{};
    std::vector<VideoCodec> order;
    if (codecPref == 1) order = {VideoCodec::Av1, VideoCodec::Hevc, VideoCodec::H264};
    else if (codecPref == 2) order = {VideoCodec::Hevc, VideoCodec::H264};
    else if (codecPref == 3) order = {VideoCodec::H264};
    else order = {VideoCodec::Av1, VideoCodec::Hevc, VideoCodec::H264};

    if (preferHw) {
        for (VideoCodec c : order) {
            if (codecPref == 0 && !hasDecoderFor(c)) continue;
            Microsoft::WRL::ComPtr<IMFTransform> mft;
            bool isAsync = false;
            if (tryActivateHw(c, mft, isAsync)) {
                cc.codec = c; cc.hardware = true; cc.isAsync = isAsync;
                cc.label = codecLabelFor(c, true); cc.mft = std::move(mft);
                return cc;
            }
        }
    }
    Microsoft::WRL::ComPtr<IMFTransform> sw;
    CoCreateInstance(CLSID_CMSH264EncoderMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sw));
    cc.codec = VideoCodec::H264; cc.hardware = false; cc.isAsync = false; cc.label = L"H.264 SW"; cc.mft = std::move(sw);
    return cc;
}

} // namespace snapback
