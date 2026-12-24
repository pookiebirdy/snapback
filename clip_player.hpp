// clip_player.hpp — C++20, Windows 10/11 x64. IMFSourceReader RGB32/dual-PCM playback controller.
#pragma once

#include <d2d1_1.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace snapback {

class ClipPlayer {
public:
    ~ClipPlayer() { close(); }
    bool open(const std::wstring& filePath);
    void close();
    void togglePlay();
    void seek(double sec);
    void stepBy(double deltaSec);
    void setVolume(float vol);
    void setSpeed(float speed);
    void setLoop(bool loop);
    void setPreviewRange(double inSec, double outSec);
    void setAudioMode(int mode) { audioMode_.store(mode); }

    ID2D1Bitmap1* tickAndGetBitmap(ID2D1DeviceContext* dc);
    void resetBitmap() { bmp_.Reset(); }

    bool isOpen() const { return open_.load(); }
    bool isPlaying() const { return playing_.load(); }
    bool isLooping() const { return loop_.load(); }
    int audioStreamCount() const { return audCount_.load(); }
    int audioMode() const { return audioMode_.load(); }
    double positionSec() const { return posSec_.load(); }
    double durationSec() const { return durSec_.load(); }
    float volume() const { return volume_.load(); }
    float speed() const { return speed_.load(); }
    const std::wstring& currentPath() const { return currentPath_; }

private:
    void playLoop(std::wstring filePath);

    std::wstring currentPath_;
    std::atomic<bool> stop_{false}, open_{false}, playing_{false}, loop_{true};
    std::atomic<int> audCount_{0}, audioMode_{0};
    std::atomic<double> posSec_{0.0}, durSec_{0.0}, seekReqSec_{-1.0};
    std::atomic<double> rangeInSec_{0.0}, rangeOutSec_{0.0};
    std::atomic<float> volume_{0.85f}, speed_{1.0f};

    std::mutex frameMtx_;
    std::vector<uint8_t> frameRgba_;
    uint32_t frameW_ = 0, frameH_ = 0;
    bool frameDirty_ = false;

    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bmp_;
    std::thread worker_;
};

} // namespace snapback
