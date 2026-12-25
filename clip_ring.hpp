// clip_ring.hpp — C++20, Windows 10/11 x64. GOP-aligned H.264/HEVC/AV1/AAC packet & motion-peak RAM ring.
#pragma once

#include "app_state.hpp"

#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

namespace snapback {

struct EncodedPacket {
    int64_t pts100ns = 0;
    int64_t dur100ns = 0;
    bool keyframe = false;
    std::vector<uint8_t> data;
};

struct ClipSnapshot {
    VideoCodec codec = VideoCodec::H264;
    uint32_t width = 0, height = 0, fps = 60, bitrateBps = 10000000;
    std::vector<uint8_t> videoHeader; // SPS/PPS (or VPS+SPS+PPS for HEVC)
    std::vector<uint8_t> aacConfig;
    std::vector<EncodedPacket> video;
    std::vector<EncodedPacket> audio;     // Track 1: Full Mix (Game+Mic) or single active audio
    std::vector<EncodedPacket> gameAudio; // Track 2 (when split): Isolated Game stem
    std::vector<EncodedPacket> micAudio;  // Track 3 (when split): Isolated Mic stem
    std::vector<float> momentPeaks;   // 0..1 high-action timestamps derived from GOP entropy
};

std::vector<float> extractMomentsFromPackets(const std::vector<EncodedPacket>& video);

class ClipRing {
public:
    void configure(int maxSeconds, size_t maxBytes, VideoCodec codec, uint32_t w, uint32_t h, uint32_t fps, uint32_t bitrateBps);
    void setHeaders(std::vector<uint8_t> videoHeader, std::vector<uint8_t> aacConfig);
    void pushVideo(EncodedPacket pkt);
    void pushAudio(EncodedPacket pkt);
    void pushGameAudio(EncodedPacket pkt);
    void pushMicAudio(EncodedPacket pkt);
    void clear();

    bool snapshotLastSeconds(int seconds, ClipSnapshot& out) const;
    double bufferedSeconds() const;
    size_t totalBytes() const;

private:
    void pruneLocked();

    mutable std::mutex mtx_;
    VideoCodec codec_ = VideoCodec::H264;
    int maxSeconds_ = 180;
    size_t maxBytes_ = 128ULL * 1024ULL * 1024ULL;
    uint32_t width_ = 0, height_ = 0, fps_ = 60, bitrateBps_ = 10000000;
    std::vector<uint8_t> videoHeader_, aacConfig_;
    std::deque<EncodedPacket> video_, audio_, gameAudio_, micAudio_;
    size_t totalBytes_ = 0;
};

} // namespace snapback
