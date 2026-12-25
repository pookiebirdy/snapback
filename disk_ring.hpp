// disk_ring.hpp — C++20, Windows 10/11 x64. Disk-backed GOP ring with lock-free telemetry atomics.
#pragma once

#include "clip_ring.hpp"

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace snapback {

class DiskRing {
public:
    explicit DiskRing(std::wstring tempDir = {});
    ~DiskRing();

    void configure(int maxSeconds, size_t maxDiskBytes, VideoCodec codec, uint32_t w, uint32_t h, uint32_t fps, uint32_t bitrateBps);
    void setTempDir(std::wstring tempDir);
    void setHeaders(std::vector<uint8_t> videoHeader, std::vector<uint8_t> aacConfig);
    void pushVideo(EncodedPacket pkt);
    void pushAudio(EncodedPacket pkt);
    void pushGameAudio(EncodedPacket pkt);
    void pushMicAudio(EncodedPacket pkt);
    void clear();

    bool snapshotLastSeconds(int seconds, ClipSnapshot& out) const;
    double bufferedSeconds() const { return bufferedSec_.load(std::memory_order_relaxed); }
    size_t ramBytes() const { return ramBytesAtomic_.load(std::memory_order_relaxed); }
    size_t diskBytes() const { return diskBytesAtomic_.load(std::memory_order_relaxed); }

private:
    struct GopMeta { uint64_t seq = 0; int64_t startPts = 0, endPts = 0; size_t diskSize = 0; std::wstring path; };
    void flushCurrentLocked();
    void pruneLocked();
    void updateMetricsLocked();
    static bool writeGopFile(const std::wstring& path, const std::vector<EncodedPacket>& v,
                             const std::vector<EncodedPacket>& a, const std::vector<EncodedPacket>& g,
                             const std::vector<EncodedPacket>& m);
    static bool readGopFile(const std::wstring& path, std::vector<EncodedPacket>& v,
                            std::vector<EncodedPacket>& a, std::vector<EncodedPacket>& g,
                            std::vector<EncodedPacket>& m);

    mutable std::mutex mtx_;
    std::wstring tempDir_;
    bool dirReady_ = false;
    VideoCodec codec_ = VideoCodec::H264;
    int maxSeconds_ = 120;
    size_t maxDiskBytes_ = 2ULL << 30;
    uint32_t width_ = 0, height_ = 0, fps_ = 60, bitrateBps_ = 10000000;
    uint64_t nextSeq_ = 1;
    std::vector<uint8_t> videoHeader_, aacConfig_;
    std::vector<EncodedPacket> curV_, curA_, curG_, curM_;
    std::deque<GopMeta> gops_;
    size_t curRamBytes_ = 0, totalDiskBytes_ = 0;
    std::atomic<double> bufferedSec_{0.0};
    std::atomic<size_t> ramBytesAtomic_{0}, diskBytesAtomic_{0};
};

} // namespace snapback
