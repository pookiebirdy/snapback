// audio_waveform.hpp — C++20, Windows 10/11 x64. Async audio-only MF waveform peak/RMS LRU cache.
#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <list>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace snapback {

enum class AudioTrackLayout : uint8_t {
    None = 0,        // 0 audio streams
    Single = 1,      // 1T: stream[0] -> game & mix
    DualGameMic = 2, // 2T: stream[0]=Game, stream[1]=Mic
    TriplePro = 3    // 3T: stream[0]=Mix, stream[1]=Game, stream[2]=Mic
};

struct WaveformTrack {
    static constexpr size_t kBins = 256;
    std::array<float, kBins> peak{};
    std::array<float, kBins> rms{};
    float maxPeak = 0.0f;
    bool present = false;
};

struct ClipWaveform {
    AudioTrackLayout layout = AudioTrackLayout::None;
    double durationSec = 0.0;
    uint64_t fileSize = 0;
    int64_t mtimeEpoch = 0;
    WaveformTrack game;
    WaveformTrack mic;
    WaveformTrack mix;
    bool valid = false;
};

class AudioWaveformCache {
public:
    static constexpr size_t kMaxCachedClips = 64;
    static constexpr size_t kMaxQueueDepth = 16;

    AudioWaveformCache();
    ~AudioWaveformCache();

    AudioWaveformCache(const AudioWaveformCache&) = delete;
    AudioWaveformCache& operator=(const AudioWaveformCache&) = delete;

    void request(const std::wstring& mp4Path, uint64_t fileSize = 0, int64_t mtimeEpoch = 0);
    bool tryGet(const std::wstring& mp4Path, ClipWaveform& outData,
                uint64_t expectedSize = 0, int64_t expectedMtime = 0);
    uint64_t generation() const noexcept { return generation_.load(std::memory_order_acquire); }

    void invalidate(const std::wstring& mp4Path);
    void clear();
    void shutdown();

private:
    struct CacheEntry {
        ClipWaveform data;
        std::list<std::wstring>::iterator lruIt;
    };
    struct PendingJob {
        std::wstring path;
        uint64_t fileSize = 0;
        int64_t mtimeEpoch = 0;
    };

    void workerMain();
    ClipWaveform extractWaveform(const std::wstring& path, uint64_t fileSize, int64_t mtimeEpoch);

    mutable std::mutex mtx_;
    std::condition_variable cv_;
    std::list<std::wstring> lruOrder_;
    std::unordered_map<std::wstring, CacheEntry> cache_;
    std::deque<PendingJob> queue_;
    std::unordered_set<std::wstring> inFlight_;
    std::atomic<uint64_t> generation_{0};
    std::atomic<bool> stop_{false};
    std::thread worker_;
};

} // namespace snapback
