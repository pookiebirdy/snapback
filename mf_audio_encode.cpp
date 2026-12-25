// mf_audio_encode.cpp — C++20, Windows 10/11 x64. Media Foundation AAC live MFT encoder.
#include "mf_encode.hpp"

#include <mfapi.h>
#include <mferror.h>

#include <algorithm>
#include <cstring>

namespace snapback {

bool MfAudioEncoder::init(uint32_t sampleRate, uint32_t channels, uint32_t bytesPerSec) {
    shutdown(); sampleRate_ = sampleRate; channels_ = channels;
    MFT_REGISTER_TYPE_INFO inR{MFMediaType_Audio, MFAudioFormat_PCM}, outR{MFMediaType_Audio, MFAudioFormat_AAC};
    IMFActivate** acts = nullptr; UINT32 cnt = 0;
    if (FAILED(MFTEnumEx(MFT_CATEGORY_AUDIO_ENCODER, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER,
                         &inR, &outR, &acts, &cnt)) || cnt == 0) return false;
    const HRESULT hrAct = acts[0]->ActivateObject(IID_PPV_ARGS(&mft_));
    for (UINT32 i = 0; i < cnt; ++i) acts[i]->Release();
    CoTaskMemFree(acts);
    if (FAILED(hrAct)) return false;

    Microsoft::WRL::ComPtr<IMFMediaType> inT, outT;
    MFCreateMediaType(&inT);
    inT->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); inT->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    inT->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16); inT->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate_);
    inT->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels_); inT->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, channels_ * 2);
    inT->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, sampleRate_ * channels_ * 2);
    if (FAILED(mft_->SetInputType(0, inT.Get(), 0))) return false;

    MFCreateMediaType(&outT);
    outT->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); outT->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    outT->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16); outT->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate_);
    outT->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels_); outT->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, bytesPerSec);
    outT->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0); outT->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29);
    if (FAILED(mft_->SetOutputType(0, outT.Get(), 0))) return false;

    MFT_OUTPUT_STREAM_INFO osi{}; mft_->GetOutputStreamInfo(0, &osi);
    callerAllocOut_ = ((osi.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) == 0);
    outBufBytes_ = std::max<DWORD>(osi.cbSize, 8192);
    mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    Microsoft::WRL::ComPtr<IMFMediaType> curOut;
    if (SUCCEEDED(mft_->GetOutputCurrentType(0, &curOut))) {
        UINT32 sz = 0;
        if (SUCCEEDED(curOut->GetBlobSize(MF_MT_USER_DATA, &sz)) && sz > 0) {
            asc_.resize(sz); curOut->GetBlob(MF_MT_USER_DATA, asc_.data(), sz, nullptr);
        }
    }
    return true;
}

void MfAudioEncoder::pullOutputs(std::vector<EncodedPacket>& outPackets) {
    for (;;) {
        MFT_OUTPUT_DATA_BUFFER db{}; Microsoft::WRL::ComPtr<IMFSample> s;
        if (callerAllocOut_) {
            Microsoft::WRL::ComPtr<IMFMediaBuffer> mb; MFCreateMemoryBuffer(outBufBytes_, &mb);
            MFCreateSample(&s); s->AddBuffer(mb.Get()); db.pSample = s.Get();
        }
        DWORD st = 0; const HRESULT hr = mft_->ProcessOutput(0, 1, &db, &st);
        if (db.pEvents) db.pEvents->Release();
        if (FAILED(hr) || !db.pSample) break;
        Microsoft::WRL::ComPtr<IMFMediaBuffer> flat;
        if (SUCCEEDED(db.pSample->ConvertToContiguousBuffer(&flat))) {
            BYTE* ptr = nullptr; DWORD curLen = 0;
            if (SUCCEEDED(flat->Lock(&ptr, nullptr, &curLen)) && curLen > 0) {
                EncodedPacket pkt{}; db.pSample->GetSampleTime(&pkt.pts100ns); db.pSample->GetSampleDuration(&pkt.dur100ns);
                pkt.keyframe = true; pkt.data.assign(ptr, ptr + curLen); outPackets.push_back(std::move(pkt));
                flat->Unlock();
            }
        }
        if (!callerAllocOut_) db.pSample->Release();
    }
}

bool MfAudioEncoder::encodePcm(const int16_t* pcmSamples, size_t sampleFrames, int64_t pts100ns, std::vector<EncodedPacket>& outPackets) {
    if (!mft_ || !pcmSamples || sampleFrames == 0) return false;
    const DWORD bytes = static_cast<DWORD>(sampleFrames * channels_ * sizeof(int16_t));
    const int64_t dur = static_cast<int64_t>(sampleFrames) * 10000000LL / sampleRate_;
    Microsoft::WRL::ComPtr<IMFMediaBuffer> mb; if (FAILED(MFCreateMemoryBuffer(bytes, &mb))) return false;
    BYTE* dst = nullptr; if (FAILED(mb->Lock(&dst, nullptr, nullptr))) return false;
    std::memcpy(dst, pcmSamples, bytes); mb->Unlock(); mb->SetCurrentLength(bytes);
    Microsoft::WRL::ComPtr<IMFSample> inSamp; if (FAILED(MFCreateSample(&inSamp))) return false;
    inSamp->AddBuffer(mb.Get()); inSamp->SetSampleTime(pts100ns); inSamp->SetSampleDuration(dur);
    HRESULT hr = mft_->ProcessInput(0, inSamp.Get(), 0);
    if (hr == MF_E_NOTACCEPTING) { pullOutputs(outPackets); hr = mft_->ProcessInput(0, inSamp.Get(), 0); }
    if (FAILED(hr)) return false;
    pullOutputs(outPackets); return true;
}

void MfAudioEncoder::drain(std::vector<EncodedPacket>& outPackets) { if (mft_) { mft_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0); pullOutputs(outPackets); } }
void MfAudioEncoder::shutdown() { mft_.Reset(); asc_.clear(); }

} // namespace snapback
