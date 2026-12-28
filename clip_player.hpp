// clip_player.hpp — C++20, Windows 10/11 x64. Dual-thread HW-DXVA video + demand-driven dual-audio mixer, instant scrub.
#pragma once

#include <d2d1_1.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace snapback {

class ClipPlayer {
public:
    ~ClipPlayer() { close(); }

    void setFrameReadyCallback(std::function<void()> cb);

    bool open(const std::wstring& filePath, double startSec = 0.0, bool autoPlay = true);
    void close();

    void togglePlay();
    void setPlaying(bool play);
    void seek(double sec);
    void stepBy(double deltaSec);
    void setVolume(float vol);
    void setSpeed(float speed);
    void setLoop(bool loop);
    void setPreviewRange(double inSec, double outSec);

    // Smooth non-blocking scrub protocol (UI thread -> coalesced atomic video worker)
    void beginScrub();
    void scrubTo(double sec);
    void endScrub(double sec);

    // Real-time Editor & Theater audio mixing (demand-driven dual-stream mixer: always blends Game + Mic!)
    void setMixLevels(float gameVol, float micVol,
                      bool gameMute, bool micMute,
                      bool gameSolo, bool micSolo);
    void setAudioMode(int mode);

    ID2D1Bitmap1* tickAndGetBitmap(ID2D1DeviceContext* dc);
    void resetBitmap();
    bool consumeNewFrameFlag() { return hasNewFrame_.exchange(false, std::memory_order_relaxed); }

    bool isOpen() const { return open_.load(std::memory_order_relaxed); }
    bool isPlaying() const { return playing_.load(std::memory_order_relaxed); }
    bool isScrubbing() const { return scrubbing_.load(std::memory_order_relaxed); }
    bool hasPendingSeek() const { return seekPending_.load(std::memory_order_relaxed); }
    bool isLooping() const { return loop_.load(std::memory_order_relaxed); }
    int audioStreamCount() const { return audCount_.load(std::memory_order_relaxed); }
    int audioMode() const { return audioMode_.load(std::memory_order_relaxed); }
    double positionSec() const { return posSec_.load(std::memory_order_relaxed); }
    double durationSec() const { return durSec_.load(std::memory_order_relaxed); }
    float volume() const { return volume_.load(std::memory_order_relaxed); }
    float speed() const { return speed_.load(std::memory_order_relaxed); }
    float clipFps() const { return clipFps_.load(std::memory_order_relaxed); }
    float playGamePeak() const { return playGamePeak_.load(std::memory_order_relaxed); }
    float playMicPeak() const { return playMicPeak_.load(std::memory_order_relaxed); }
    const std::wstring& currentPath() const { return currentPath_; }

private:
    void wakeWorkers();
    void notifyFrameReady();
    void videoLoop(std::wstring filePath, double startSec);
    void audioLoop(std::wstring filePath, double startSec);
    double clampPos(double sec) const;

    std::wstring currentPath_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bmp_;
    std::vector<uint8_t> uploadBuf_;
    uint32_t uploadW_ = 0, uploadH_ = 0, uploadPitch_ = 0;
    bool bmpNeedsUpload_ = false;

    std::mutex cbMtx_;
    std::function<void()> onFrameReady_;

    std::atomic<bool> stop_{false}, open_{false}, playing_{false}, loop_{true};
    std::atomic<bool> hasNewFrame_{false}, seekPending_{false};
    std::atomic<bool> scrubbing_{false}, resumeAfterScrub_{false};
    std::atomic<int> audCount_{0}, audioMode_{0};
    std::atomic<double> posSec_{0.0}, durSec_{0.0};
    std::atomic<double> seekReqSec_{-1.0}, audSeekReqSec_{-1.0}, scrubTargetSec_{0.0};
    std::atomic<double> rangeInSec_{0.0}, rangeOutSec_{0.0};
    std::atomic<double> audioClockSec_{0.0};
    std::atomic<bool> audioClockLive_{false};
    std::atomic<uint64_t> seekSeq_{0}, audSeekSeq_{0}, scrubSeq_{0}, cancelGen_{0};
    std::atomic<float> volume_{0.85f}, speed_{1.0f}, clipFps_{60.0f};

    std::atomic<float> rawGameVol_{1.0f}, rawMicVol_{1.0f};
    std::atomic<float> effGameVol_{1.0f}, effMicVol_{1.0f};
    std::atomic<bool> useDefaultMix_{false};
    std::atomic<uint32_t> mixGen_{0};
    std::atomic<float> playGamePeak_{0.0f}, playMicPeak_{0.0f};

    std::mutex wakeMtx_;
    std::condition_variable wakeCv_;

    std::mutex frameMtx_;
    std::vector<uint8_t> frameRgba_;
    uint32_t frameW_ = 0, frameH_ = 0, framePitch_ = 0;
    bool frameDirty_ = false;

    std::thread videoWorker_;
    std::thread audioWorker_;
};

} // namespace snapback
