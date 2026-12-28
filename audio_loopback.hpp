// audio_loopback.hpp — C++20, Windows 10/11 x64. Resilient 7.1-aware WASAPI loopback/mic, 3-track Mix+Stems, low-latency render.
#pragma once

#include <audioclient.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace snapback {

struct MicDevice { std::wstring id, name; };
std::vector<MicDevice> enumerateMicDevices();

class AudioCapturer {
public:
    bool start(uint32_t targetPid, bool gameAudio, bool processOnly, bool captureMic, const std::wstring& micId = L"");
    void drainPcm(std::vector<int16_t>& outMix, std::vector<int16_t>& outGame, std::vector<int16_t>& outMic,
                  bool separate, float gameVol, float micVol);
    void stop();
    bool usingProcessLoopback() const { return procLoopback_; }
    bool hasGameAudio() const { return gameCap_ != nullptr; }
    bool hasMic() const { return micCap_ != nullptr; }
    float gamePeak() const { return gamePeak_; }
    float micPeak() const { return micPeak_; }

private:
    struct StreamFmt { uint32_t rate = 48000; uint16_t channels = 2; uint16_t bits = 16; bool isFloat = false; };

    bool initProcessLoopback(uint32_t pid);
    bool initEndpoint(int dataFlow, DWORD flags, const std::wstring& devId,
                      Microsoft::WRL::ComPtr<IAudioClient>& cli, Microsoft::WRL::ComPtr<IAudioCaptureClient>& cap,
                      StreamFmt& outFmt, bool skipVirtualDefault = false, bool* outIsVirtual = nullptr);
    bool readClientFrames(IAudioCaptureClient* cap, const StreamFmt& fmt, std::vector<int16_t>& dst, bool& outInvalidated);

    Microsoft::WRL::ComPtr<IAudioClient> gameCli_, micCli_;
    Microsoft::WRL::ComPtr<IAudioCaptureClient> gameCap_, micCap_;
    StreamFmt gameFmt_{}, micFmt_{};
    bool wantGame_ = false, wantMic_ = false, procLoopback_ = false, procSawSound_ = false;
    bool micSawSound_ = false, triedMicFallback_ = false, micIsVirtual_ = false;
    std::wstring savedMicId_;
    int procSilentTicks_ = 0, micSilentTicks_ = 0;
    float gamePeak_ = 0.0f, micPeak_ = 0.0f;
    std::vector<int16_t> gameTmp_, micTmp_, gameAcc_, micAcc_;
};

namespace detail {
bool openWasapiRender(Microsoft::WRL::ComPtr<struct IAudioClient>& aCli,
                      Microsoft::WRL::ComPtr<struct IAudioRenderClient>& aRen,
                      UINT32& bufFrames, uint32_t bufferMs = 60);
bool writeWasapiStereo(struct IAudioClient* cli, struct IAudioRenderClient* ren, UINT32 bufF,
                       const int16_t* s16, UINT32 totalF, float vol,
                       const std::atomic<bool>& stopFlag,
                       const std::atomic<uint64_t>* cancelGen = nullptr, uint64_t expectedGen = 0);
} // namespace detail

} // namespace snapback
