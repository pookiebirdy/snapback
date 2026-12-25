// mf_encode.hpp — C++20, Windows 10/11 x64. Multi-codec async/sync HW & SW MF video & AAC encoders.
#pragma once

#include "clip_ring.hpp"

#include <d3d11.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <vector>

namespace snapback {

struct CodecChoice {
    VideoCodec codec = VideoCodec::H264;
    bool hardware = false;
    bool isAsync = false;
    std::wstring label = L"H.264 SW";
    Microsoft::WRL::ComPtr<IMFTransform> mft;
};

CodecChoice selectVideoEncoder(int codecPref, bool preferHw = true);
std::wstring codecLabelFor(VideoCodec codec, bool hardware);

class MfVideoEncoder {
public:
    bool init(uint32_t width, uint32_t height, uint32_t fps, uint32_t bitrateBps,
              int codecPref = 0, int qualityPreset = 1, ID3D11Device* d3dDev = nullptr);
    bool encodeD3D11Nv12(ID3D11Texture2D* nv12Tex, int64_t pts100ns, int64_t dur100ns,
                         std::vector<EncodedPacket>& outPackets);
    bool encodeNv12(const uint8_t* nv12Data, size_t byteCount, int64_t pts100ns, int64_t dur100ns,
                    std::vector<EncodedPacket>& outPackets);
    void drain(std::vector<EncodedPacket>& outPackets);
    void shutdown();

    const std::vector<uint8_t>& videoHeader() const { return header_; }
    VideoCodec codec() const { return codec_; }
    bool isHardware() const { return isHw_; }
    bool isZeroCopyGpu() const { return zeroCopyGpu_; }
    void disableZeroCopyGpu() { zeroCopyGpu_ = false; }
    const std::wstring& codecLabel() const { return label_; }
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    uint32_t fps() const { return fps_; }

private:
    bool submitSample(IMFSample* inSamp, std::vector<EncodedPacket>& outPackets);
    bool pullOneOutput(std::vector<EncodedPacket>& outPackets);
    void pullSyncOutputs(std::vector<EncodedPacket>& outPackets);
    void pumpAsyncEvents(std::vector<EncodedPacket>& outPackets, bool waitForInput, bool waitForDrain);
    void extractHeader(const uint8_t* buf, size_t len, bool& hasIdr);

    Microsoft::WRL::ComPtr<IMFTransform> mft_;
    Microsoft::WRL::ComPtr<IMFMediaEventGenerator> eventGen_;
    Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> dxgiMgr_;
    Microsoft::WRL::ComPtr<IMFSample> outSampPool_;
    Microsoft::WRL::ComPtr<IMFMediaBuffer> outBufPool_;
    std::vector<uint8_t> header_;
    VideoCodec codec_ = VideoCodec::H264;
    bool isHw_ = false, isAsync_ = false, zeroCopyGpu_ = false, callerAllocOut_ = true;
    int pendingInputs_ = 0;
    std::wstring label_ = L"H.264 SW";
    uint32_t width_ = 0, height_ = 0, fps_ = 60, bitrateBps_ = 10000000;
    DWORD outBufBytes_ = 0;
};

class MfAudioEncoder {
public:
    bool init(uint32_t sampleRate = 48000, uint32_t channels = 2, uint32_t bytesPerSec = 24000);
    bool encodePcm(const int16_t* pcmSamples, size_t sampleFrames, int64_t pts100ns,
                   std::vector<EncodedPacket>& outPackets);
    void drain(std::vector<EncodedPacket>& outPackets);
    void shutdown();
    const std::vector<uint8_t>& asc() const { return asc_; }

private:
    void pullOutputs(std::vector<EncodedPacket>& outPackets);
    Microsoft::WRL::ComPtr<IMFTransform> mft_;
    std::vector<uint8_t> asc_;
    uint32_t sampleRate_ = 48000, channels_ = 2;
    bool callerAllocOut_ = true;
    DWORD outBufBytes_ = 8192;
};

} // namespace snapback
