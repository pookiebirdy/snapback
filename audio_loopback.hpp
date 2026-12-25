// audio_loopback.hpp — C++20, Windows 10/11 x64. WASAPI loopback, mic selection, aligned split/mixed PCM.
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
    void drainPcm(std::vector<int16_t>& outMain, std::vector<int16_t>& outMic, bool separate, float gameVol, float micVol);
    void stop();
    bool usingProcessLoopback() const { return procLoopback_; }
    bool hasMic() const { return micCap_ != nullptr; }

private:
    bool initProcessLoopback(uint32_t pid, const WAVEFORMATEX& wfx);
    bool initEndpoint(int dataFlow, DWORD flags, const std::wstring& devId, const WAVEFORMATEX& wfx,
                      Microsoft::WRL::ComPtr<IAudioClient>& cli, Microsoft::WRL::ComPtr<IAudioCaptureClient>& cap);
    void readClientFrames(IAudioCaptureClient* cap, std::vector<int16_t>& dst);

    Microsoft::WRL::ComPtr<IAudioClient> gameCli_, micCli_;
    Microsoft::WRL::ComPtr<IAudioCaptureClient> gameCap_, micCap_;
    bool procLoopback_ = false;
    std::vector<int16_t> gameTmp_, micTmp_, gameAcc_, micAcc_;
};

namespace detail {
bool openWasapiRender(Microsoft::WRL::ComPtr<struct IAudioClient>& aCli, Microsoft::WRL::ComPtr<struct IAudioRenderClient>& aRen, UINT32& bufFrames);
void writeWasapiStereo(struct IAudioClient* cli, struct IAudioRenderClient* ren, UINT32 bufF,
                       const int16_t* s16, UINT32 totalF, float vol, const std::atomic<bool>& stopFlag);
} // namespace detail

} // namespace snapback
