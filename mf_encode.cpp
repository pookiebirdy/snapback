// mf_encode.cpp — C++20, Windows 10/11 x64. Async/sync HW & SW VBR video encoder with pooled buffers.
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
                          int codecPref, int qualityPreset, ID3D11Device* d3dDev) {
    shutdown();
    width_ = width & ~1u; height_ = height & ~1u; fps_ = std::max(1u, fps); bitrateBps_ = bitrateBps;

    auto configure = [&](const CodecChoice& cc, bool tryZeroCopy) -> bool {
        if (!cc.mft) return false;
        mft_ = cc.mft; codec_ = cc.codec; isHw_ = cc.hardware; isAsync_ = cc.isAsync; label_ = cc.label; zeroCopyGpu_ = false;
        if (isAsync_ && (FAILED(mft_.As(&eventGen_)) || !eventGen_)) return false;

        if (tryZeroCopy && isHw_ && d3dDev) {
            UINT resetTok = 0;
            if (SUCCEEDED(MFCreateDXGIDeviceManager(&resetTok, &dxgiMgr_)) && dxgiMgr_ &&
                SUCCEEDED(dxgiMgr_->ResetDevice(d3dDev, resetTok)) &&
                SUCCEEDED(mft_->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(dxgiMgr_.Get())))) {
                zeroCopyGpu_ = true;
                label_ = cc.label + L" · ZC";
            } else {
                dxgiMgr_.Reset();
            }
        }

        Microsoft::WRL::ComPtr<ICodecAPI> api;
        if (SUCCEEDED(mft_.As(&api))) {
            const ULONG qVal = (qualityPreset == 0) ? 76u : (qualityPreset == 2 ? 94u : 86u);
            setU32(api.Get(), CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_PeakConstrainedVBR);
            setU32(api.Get(), CODECAPI_AVEncCommonQuality, qVal);
            setU32(api.Get(), CODECAPI_AVEncCommonMeanBitRate, bitrateBps_);
            setU32(api.Get(), CODECAPI_AVEncCommonMaxBitRate, bitrateBps_ * 2);
            setU32(api.Get(), CODECAPI_AVEncMPVGOPSize, fps_ * 2);
            setU32(api.Get(), CODECAPI_AVEncMPVDefaultBPictureCount, 0);
            setBool(api.Get(), CODECAPI_AVEncCommonLowLatency, true);
            if (codec_ == VideoCodec::H264) setBool(api.Get(), CODECAPI_AVEncH264CABACEnable, true);
        }
        auto applyColorTags = [](IMFMediaType* mt) {
            mt->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
            mt->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
            mt->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
            mt->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        };
        Microsoft::WRL::ComPtr<IMFMediaType> outT, inT;
        MFCreateMediaType(&outT);
        outT->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); outT->SetGUID(MF_MT_SUBTYPE, subtypeFor(codec_));
        outT->SetUINT32(MF_MT_AVG_BITRATE, bitrateBps_); outT->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        applyColorTags(outT.Get());
        MFSetAttributeSize(outT.Get(), MF_MT_FRAME_SIZE, width_, height_);
        MFSetAttributeRatio(outT.Get(), MF_MT_FRAME_RATE, fps_, 1); MFSetAttributeRatio(outT.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (codec_ == VideoCodec::H264) {
            outT->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
            if (FAILED(mft_->SetOutputType(0, outT.Get(), 0))) {
                outT->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
                if (FAILED(mft_->SetOutputType(0, outT.Get(), 0))) return false;
            }
        } else {
            if (FAILED(mft_->SetOutputType(0, outT.Get(), 0))) return false;
        }

        MFCreateMediaType(&inT);
        inT->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); inT->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        inT->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        applyColorTags(inT.Get());
        MFSetAttributeSize(inT.Get(), MF_MT_FRAME_SIZE, width_, height_);
        MFSetAttributeRatio(inT.Get(), MF_MT_FRAME_RATE, fps_, 1); MFSetAttributeRatio(inT.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (FAILED(mft_->SetInputType(0, inT.Get(), 0))) return false;

        MFT_OUTPUT_STREAM_INFO osi{}; mft_->GetOutputStreamInfo(0, &osi);
        callerAllocOut_ = ((osi.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) == 0);
        outBufBytes_ = std::max<DWORD>(osi.cbSize, width_ * height_);
        if (callerAllocOut_) {
            MFCreateMemoryBuffer(outBufBytes_, &outBufPool_);
            MFCreateSample(&outSampPool_);
            if (outSampPool_ && outBufPool_) outSampPool_->AddBuffer(outBufPool_.Get());
        }
        mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        pendingInputs_ = 0;

        Microsoft::WRL::ComPtr<IMFMediaType> curOut;
        if (SUCCEEDED(mft_->GetOutputCurrentType(0, &curOut))) {
            UINT32 sz = 0;
            if (SUCCEEDED(curOut->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &sz)) && sz > 0) {
                header_.resize(sz); curOut->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, header_.data(), sz, nullptr);
            }
        }
        return true;
    };

    if (d3dDev && configure(selectVideoEncoder(codecPref, true), true)) return true;
    shutdown();
    if (configure(selectVideoEncoder(codecPref, true), false)) return true;
    shutdown();
    return configure(selectVideoEncoder(3, false), false);
}

void MfVideoEncoder::extractHeader(const uint8_t* buf, size_t len, bool& hasIdr) {
    hasIdr = false;
    const bool needHdr = header_.empty();
    const size_t scanLim = needHdr ? len : std::min<size_t>(len, 128);
    for (size_t i = 0; i + 4 < scanLim; ++i) {
        if (buf[i] != 0 || buf[i + 1] != 0 || buf[i + 2] != 0 || buf[i + 3] != 1) continue;
        size_t next = len;
        if (needHdr) {
            for (size_t j = i + 4; j + 4 <= len; ++j)
                if (buf[j] == 0 && buf[j + 1] == 0 && buf[j + 2] == 0 && buf[j + 3] == 1) { next = j; break; }
        }
        if (codec_ == VideoCodec::Hevc) {
            const uint8_t nt = (buf[i + 4] >> 1) & 0x3F;
            if (nt == 19 || nt == 20) hasIdr = true;
            if (needHdr && header_.size() < 512 && (nt == 32 || nt == 33 || nt == 34)) header_.insert(header_.end(), buf + i, buf + next);
        } else {
            const uint8_t nt = buf[i + 4] & 0x1F;
            if (nt == 5) hasIdr = true;
            if (needHdr && header_.size() < 256 && (nt == 7 || nt == 8)) header_.insert(header_.end(), buf + i, buf + next);
        }
    }
}

bool MfVideoEncoder::pullOneOutput(std::vector<EncodedPacket>& outPackets) {
    MFT_OUTPUT_DATA_BUFFER db{};
    if (callerAllocOut_) {
        if (!outSampPool_ || !outBufPool_) return false;
        outBufPool_->SetCurrentLength(0);
        db.pSample = outSampPool_.Get();
    }
    DWORD status = 0;
    const HRESULT hr = mft_->ProcessOutput(0, 1, &db, &status);
    if (db.pEvents) db.pEvents->Release();
    if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT || hr == MF_E_TRANSFORM_STREAM_CHANGE || FAILED(hr) || !db.pSample) return false;
    Microsoft::WRL::ComPtr<IMFMediaBuffer> flat;
    if (SUCCEEDED(db.pSample->ConvertToContiguousBuffer(&flat))) {
        BYTE* ptr = nullptr; DWORD curLen = 0;
        if (SUCCEEDED(flat->Lock(&ptr, nullptr, &curLen)) && curLen > 0) {
            EncodedPacket pkt{};
            db.pSample->GetSampleTime(&pkt.pts100ns); db.pSample->GetSampleDuration(&pkt.dur100ns);
            UINT32 cp = 0; db.pSample->GetUINT32(MFSampleExtension_CleanPoint, &cp);
            bool hasIdr = false;
            if (header_.empty() || cp == 0) extractHeader(ptr, curLen, hasIdr);
            pkt.keyframe = (cp != 0) || hasIdr;
            pkt.data.assign(ptr, ptr + curLen);
            outPackets.push_back(std::move(pkt));
            flat->Unlock();
        }
    }
    if (!callerAllocOut_) db.pSample->Release();
    return true;
}

void MfVideoEncoder::pullSyncOutputs(std::vector<EncodedPacket>& outPackets) {
    while (pullOneOutput(outPackets)) {}
}

void MfVideoEncoder::pumpAsyncEvents(std::vector<EncodedPacket>& outPackets, bool waitForInput, bool waitForDrain) {
    if (!eventGen_) return;
    for (int iter = 0; iter < 64; ++iter) {
        const DWORD flags = (waitForDrain || (waitForInput && pendingInputs_ <= 0)) ? 0u : MF_EVENT_FLAG_NO_WAIT;
        Microsoft::WRL::ComPtr<IMFMediaEvent> ev;
        const HRESULT hr = eventGen_->GetEvent(flags, &ev);
        if (hr == MF_E_NO_EVENTS_AVAILABLE || FAILED(hr) || !ev) break;
        MediaEventType met = MEUnknown;
        ev->GetType(&met);
        if (met == METransformNeedInput) {
            ++pendingInputs_;
            if (waitForInput && !waitForDrain) break;
        } else if (met == METransformHaveOutput) {
            pullOneOutput(outPackets);
        } else if (met == METransformDrainComplete || met == MEError) {
            break;
        }
    }
}

bool MfVideoEncoder::submitSample(IMFSample* inSamp, std::vector<EncodedPacket>& outPackets) {
    if (!mft_ || !inSamp) return false;
    if (isAsync_) {
        pumpAsyncEvents(outPackets, pendingInputs_ <= 0, false);
        if (pendingInputs_ <= 0) return true;
        const HRESULT hr = mft_->ProcessInput(0, inSamp, 0);
        if (FAILED(hr)) return false;
        --pendingInputs_;
        pumpAsyncEvents(outPackets, false, false);
        return true;
    }

    HRESULT hr = mft_->ProcessInput(0, inSamp, 0);
    if (hr == MF_E_NOTACCEPTING) { pullSyncOutputs(outPackets); hr = mft_->ProcessInput(0, inSamp, 0); }
    if (FAILED(hr)) return false;
    pullSyncOutputs(outPackets);
    return true;
}

bool MfVideoEncoder::encodeD3D11Nv12(ID3D11Texture2D* nv12Tex, int64_t pts100ns, int64_t dur100ns,
                                     std::vector<EncodedPacket>& outPackets) {
    if (!mft_ || !nv12Tex || !zeroCopyGpu_) return false;
    Microsoft::WRL::ComPtr<IMFMediaBuffer> mb;
    if (FAILED(MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), nv12Tex, 0, FALSE, &mb)) || !mb) return false;
    Microsoft::WRL::ComPtr<IMF2DBuffer> buf2d;
    DWORD len = width_ * height_ * 3 / 2;
    if (SUCCEEDED(mb.As(&buf2d))) buf2d->GetContiguousLength(&len);
    mb->SetCurrentLength(len);
    Microsoft::WRL::ComPtr<IMFSample> inSamp;
    if (FAILED(MFCreateSample(&inSamp)) || !inSamp) return false;
    inSamp->AddBuffer(mb.Get());
    inSamp->SetSampleTime(pts100ns);
    inSamp->SetSampleDuration(dur100ns);
    return submitSample(inSamp.Get(), outPackets);
}

bool MfVideoEncoder::encodeNv12(const uint8_t* nv12Data, size_t byteCount, int64_t pts100ns, int64_t dur100ns,
                                std::vector<EncodedPacket>& outPackets) {
    if (!mft_ || !nv12Data) return false;
    Microsoft::WRL::ComPtr<IMFSample> inSamp;
    if (!makeSample(nv12Data, static_cast<DWORD>(byteCount), pts100ns, dur100ns, &inSamp)) return false;
    return submitSample(inSamp.Get(), outPackets);
}

void MfVideoEncoder::drain(std::vector<EncodedPacket>& outPackets) {
    if (!mft_) return;
    mft_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
    if (isAsync_) pumpAsyncEvents(outPackets, false, true);
    else pullSyncOutputs(outPackets);
}

void MfVideoEncoder::shutdown() {
    outSampPool_.Reset(); outBufPool_.Reset(); eventGen_.Reset(); mft_.Reset(); dxgiMgr_.Reset();
    header_.clear(); isAsync_ = false; zeroCopyGpu_ = false; pendingInputs_ = 0;
}

} // namespace snapback
