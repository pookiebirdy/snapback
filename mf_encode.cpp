// mf_encode.cpp — C++20, Windows 10/11 x64. VBR/Quality-first live video encoder with GOP header extraction.
#include "mf_encode.hpp"

#include <codecapi.h>
#include <icodecapi.h>
#include <mfapi.h>
#include <mferror.h>

#include <algorithm>
#include <cstring>

namespace snapback {
namespace {

void setU32(ICodecAPI* api, const GUID& k, ULONG v) { VARIANT var{}; var.vt = VT_UI4; var.ulVal = v; api->SetValue(&k, &var); }
void setBool(ICodecAPI* api, const GUID& k, bool v) { VARIANT var{}; var.vt = VT_BOOL; var.boolVal = v ? VARIANT_TRUE : VARIANT_FALSE; api->SetValue(&k, &var); }
bool makeSample(const void* data, DWORD len, int64_t pts, int64_t dur, IMFSample** out) {
    Microsoft::WRL::ComPtr<IMFMediaBuffer> mb; if (FAILED(MFCreateMemoryBuffer(len, &mb))) return false;
    BYTE* dst = nullptr; if (FAILED(mb->Lock(&dst, nullptr, nullptr))) return false;
    std::memcpy(dst, data, len); mb->Unlock(); mb->SetCurrentLength(len);
    Microsoft::WRL::ComPtr<IMFSample> s; if (FAILED(MFCreateSample(&s))) return false;
    s->AddBuffer(mb.Get()); s->SetSampleTime(pts); s->SetSampleDuration(dur); *out = s.Detach(); return true;
}
GUID subtypeFor(VideoCodec c) { return (c == VideoCodec::Av1) ? MFVideoFormat_AV1 : (c == VideoCodec::Hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264); }

} // namespace

bool MfVideoEncoder::init(uint32_t width, uint32_t height, uint32_t fps, uint32_t bitrateBps,
                          int codecPref, int qualityPreset) {
    shutdown();
    width_ = width & ~1u; height_ = height & ~1u; fps_ = std::max(1u, fps); bitrateBps_ = bitrateBps;

    auto configure = [&](const CodecChoice& cc) -> bool {
        if (!cc.mft) return false;
        mft_ = cc.mft; codec_ = cc.codec; isHw_ = cc.hardware; label_ = cc.label;
        Microsoft::WRL::ComPtr<ICodecAPI> api;
        if (SUCCEEDED(mft_.As(&api))) {
            // Quality-biased VBR shrinks quiet menus dramatically while preserving fight clarity
            const ULONG qVal = (qualityPreset == 0) ? 68u : (qualityPreset == 2 ? 85u : 76u);
            setU32(api.Get(), CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_PeakConstrainedVBR);
            setU32(api.Get(), CODECAPI_AVEncCommonQuality, qVal);
            setU32(api.Get(), CODECAPI_AVEncCommonMeanBitRate, bitrateBps_);
            setU32(api.Get(), CODECAPI_AVEncCommonMaxBitRate, bitrateBps_ * 3 / 2);
            setU32(api.Get(), CODECAPI_AVEncMPVGOPSize, fps_);
            setU32(api.Get(), CODECAPI_AVEncMPVDefaultBPictureCount, 0);
            setBool(api.Get(), CODECAPI_AVEncCommonLowLatency, true);
        }
        Microsoft::WRL::ComPtr<IMFMediaType> outT, inT;
        MFCreateMediaType(&outT);
        outT->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); outT->SetGUID(MF_MT_SUBTYPE, subtypeFor(codec_));
        outT->SetUINT32(MF_MT_AVG_BITRATE, bitrateBps_); outT->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        if (codec_ == VideoCodec::H264) outT->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
        MFSetAttributeSize(outT.Get(), MF_MT_FRAME_SIZE, width_, height_);
        MFSetAttributeRatio(outT.Get(), MF_MT_FRAME_RATE, fps_, 1); MFSetAttributeRatio(outT.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (FAILED(mft_->SetOutputType(0, outT.Get(), 0))) return false;

        MFCreateMediaType(&inT);
        inT->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); inT->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        inT->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(inT.Get(), MF_MT_FRAME_SIZE, width_, height_);
        MFSetAttributeRatio(inT.Get(), MF_MT_FRAME_RATE, fps_, 1); MFSetAttributeRatio(inT.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (FAILED(mft_->SetInputType(0, inT.Get(), 0))) return false;

        MFT_OUTPUT_STREAM_INFO osi{}; mft_->GetOutputStreamInfo(0, &osi);
        callerAllocOut_ = ((osi.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) == 0);
        outBufBytes_ = std::max<DWORD>(osi.cbSize, width_ * height_);
        mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

        Microsoft::WRL::ComPtr<IMFMediaType> curOut;
        if (SUCCEEDED(mft_->GetOutputCurrentType(0, &curOut))) {
            UINT32 sz = 0;
            if (SUCCEEDED(curOut->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &sz)) && sz > 0) {
                header_.resize(sz); curOut->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, header_.data(), sz, nullptr);
            }
        }
        return true;
    };

    if (configure(selectVideoEncoder(codecPref, true))) return true;
    shutdown();
    return configure(selectVideoEncoder(3, false));
}

void MfVideoEncoder::extractHeader(const uint8_t* buf, size_t len, bool& hasIdr) {
    hasIdr = false;
    std::vector<size_t> offs;
    for (size_t i = 0; i + 4 <= len; ++i)
        if (buf[i] == 0 && buf[i + 1] == 0 && buf[i + 2] == 0 && buf[i + 3] == 1) offs.push_back(i);
    for (size_t idx = 0; idx < offs.size(); ++idx) {
        const size_t s = offs[idx], e = (idx + 1 < offs.size()) ? offs[idx + 1] : len;
        if (s + 4 >= e) continue;
        if (codec_ == VideoCodec::Hevc) {
            const uint8_t nt = (buf[s + 4] >> 1) & 0x3F;
            if (nt == 19 || nt == 20) hasIdr = true;
            if (header_.size() < 512 && (nt == 32 || nt == 33 || nt == 34)) header_.insert(header_.end(), buf + s, buf + e);
        } else {
            const uint8_t nt = buf[s + 4] & 0x1F;
            if (nt == 5) hasIdr = true;
            if (header_.size() < 256 && (nt == 7 || nt == 8)) header_.insert(header_.end(), buf + s, buf + e);
        }
    }
}

void MfVideoEncoder::pullOutputs(std::vector<EncodedPacket>& outPackets) {
    for (;;) {
        MFT_OUTPUT_DATA_BUFFER db{}; Microsoft::WRL::ComPtr<IMFSample> outSamp;
        if (callerAllocOut_) {
            Microsoft::WRL::ComPtr<IMFMediaBuffer> mb; MFCreateMemoryBuffer(outBufBytes_, &mb);
            MFCreateSample(&outSamp); outSamp->AddBuffer(mb.Get()); db.pSample = outSamp.Get();
        }
        DWORD status = 0; const HRESULT hr = mft_->ProcessOutput(0, 1, &db, &status);
        if (db.pEvents) db.pEvents->Release();
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT || hr == MF_E_TRANSFORM_STREAM_CHANGE || FAILED(hr) || !db.pSample) break;
        Microsoft::WRL::ComPtr<IMFMediaBuffer> flat;
        if (SUCCEEDED(db.pSample->ConvertToContiguousBuffer(&flat))) {
            BYTE* ptr = nullptr; DWORD curLen = 0;
            if (SUCCEEDED(flat->Lock(&ptr, nullptr, &curLen)) && curLen > 0) {
                EncodedPacket pkt{};
                db.pSample->GetSampleTime(&pkt.pts100ns); db.pSample->GetSampleDuration(&pkt.dur100ns);
                UINT32 cp = 0; db.pSample->GetUINT32(MFSampleExtension_CleanPoint, &cp);
                bool hasIdr = false; extractHeader(ptr, curLen, hasIdr);
                pkt.keyframe = (cp != 0) || hasIdr; pkt.data.assign(ptr, ptr + curLen);
                outPackets.push_back(std::move(pkt)); flat->Unlock();
            }
        }
        if (!callerAllocOut_) db.pSample->Release();
    }
}

bool MfVideoEncoder::encodeNv12(const uint8_t* nv12Data, size_t byteCount, int64_t pts100ns, int64_t dur100ns,
                                std::vector<EncodedPacket>& outPackets) {
    if (!mft_ || !nv12Data) return false;
    Microsoft::WRL::ComPtr<IMFSample> inSamp;
    if (!makeSample(nv12Data, static_cast<DWORD>(byteCount), pts100ns, dur100ns, &inSamp)) return false;
    HRESULT hr = mft_->ProcessInput(0, inSamp.Get(), 0);
    if (hr == MF_E_NOTACCEPTING) { pullOutputs(outPackets); hr = mft_->ProcessInput(0, inSamp.Get(), 0); }
    if (FAILED(hr)) return false;
    pullOutputs(outPackets); return true;
}
void MfVideoEncoder::drain(std::vector<EncodedPacket>& outPackets) { if (mft_) { mft_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0); pullOutputs(outPackets); } }
void MfVideoEncoder::shutdown() { mft_.Reset(); header_.clear(); }

} // namespace snapback
