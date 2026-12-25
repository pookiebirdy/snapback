// clip_player.hpp — C++20, Windows 10/11 x64. CV-driven HW-accelerated A/V player with O(1) double buffer.
#pragma once

#include <d2d1_1.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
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
    void setPlaying(bool play);
    void seek(double sec);
    void stepBy(double deltaSec);
    void setVolume(float vol);
    void setSpeed(float speed);
    void setLoop(bool loop);
    void setPreviewRange(double inSec, double outSec);
    void setAudioMode(int mode);

    ID2D1Bitmap1* tickAndGetBitmap(ID2D1DeviceContext* dc);
    void resetBitmap();
    bool consumeNewFrameFlag() { return hasNewFrame_.exchange(false, std::memory_order_relaxed); }

    bool isOpen() const { return open_.load(std::memory_order_relaxed); }
    bool isPlaying() const { return playing_.load(std::memory_order_relaxed); }
    bool isLooping() const { return loop_.load(std::memory_order_relaxed); }
    int audioStreamCount() const { return audCount_.load(std::memory_order_relaxed); }
    int audioMode() const { return audioMode_.load(std::memory_order_relaxed); }
    double positionSec() const { return posSec_.load(std::memory_order_relaxed); }
    double durationSec() const { return durSec_.load(std::memory_order_relaxed); }
    float volume() const { return volume_.load(std::memory_order_relaxed); }
    float speed() const { return speed_.load(std::memory_order_relaxed); }
    const std::wstring& currentPath() const { return currentPath_; }

private:
    void wakeWorker();
    void playLoop(std::wstring filePath);

    std::wstring currentPath_;
    std::atomic<bool> stop_{false}, open_{false}, playing_{false}, loop_{true}, hasNewFrame_{false};
    std::atomic<int> audCount_{0}, audioMode_{0};
    std::atomic<double> posSec_{0.0}, durSec_{0.0}, seekReqSec_{-1.0};
    std::atomic<double> rangeInSec_{0.0}, rangeOutSec_{0.0};
    std::atomic<float> volume_{0.85f}, speed_{1.0f};

    std::mutex wakeMtx_;
    std::condition_variable wakeCv_;

    std::mutex frameMtx_;
    std::vector<uint8_t> frameRgba_;
    uint32_t frameW_ = 0, frameH_ = 0;
    bool frameDirty_ = false;

    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bmp_;
    std::thread worker_;
};

} // namespace snapback
