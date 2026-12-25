// clip_ring.cpp — C++20, Windows 10/11 x64. RAM rolling buffer and zero-cost GOP entropy action-peak detector.
#include "clip_ring.hpp"

#include <algorithm>
#include <numeric>

namespace snapback {

std::vector<float> extractMomentsFromPackets(const std::vector<EncodedPacket>& video) {
    std::vector<float> peaks;
    if (video.size() < 4) return peaks;
    const int64_t basePts = video.front().pts100ns;
    const int64_t span = std::max<int64_t>(1, video.back().pts100ns - basePts);

    struct GopStat { int64_t pts; size_t bytes; };
    std::vector<GopStat> gops;
    size_t curBytes = 0; int64_t curPts = basePts;
    for (size_t i = 0; i < video.size(); ++i) {
        if (i > 0 && video[i].keyframe && curBytes > 0) {
            gops.push_back({curPts, curBytes}); curBytes = 0; curPts = video[i].pts100ns;
        }
        curBytes += video[i].data.size();
    }
    if (curBytes > 0) gops.push_back({curPts, curBytes});
    if (gops.size() < 3) return peaks;

    std::vector<size_t> sorted; sorted.reserve(gops.size());
    for (const auto& g : gops) sorted.push_back(g.bytes);
    std::sort(sorted.begin(), sorted.end());
    const size_t median = std::max<size_t>(1, sorted[sorted.size() / 2]);
    const size_t maxB = sorted.back();
    const double thresh = std::max(static_cast<double>(median) * 1.38, static_cast<double>(maxB) * 0.62);

    std::vector<GopStat> cand;
    for (const auto& g : gops) if (static_cast<double>(g.bytes) >= thresh) cand.push_back(g);
    std::sort(cand.begin(), cand.end(), [](const GopStat& a, const GopStat& b) { return a.bytes > b.bytes; });

    for (const auto& c : cand) {
        const float norm = std::clamp(static_cast<float>(c.pts - basePts) / static_cast<float>(span), 0.02f, 0.98f);
        bool tooClose = false;
        for (float existing : peaks) if (std::abs(existing - norm) < 0.07f) { tooClose = true; break; }
        if (!tooClose) peaks.push_back(norm);
        if (peaks.size() >= 8) break;
    }
    std::sort(peaks.begin(), peaks.end());
    return peaks;
}

void ClipRing::configure(int maxSeconds, size_t maxBytes, VideoCodec codec, uint32_t w, uint32_t h, uint32_t fps, uint32_t bitrateBps) {
    std::lock_guard<std::mutex> lk(mtx_);
    maxSeconds_ = std::clamp(maxSeconds, 5, 1205);
    maxBytes_ = std::max<size_t>(maxBytes, 8ULL * 1024ULL * 1024ULL);
    if (codec != codec_ || w != width_ || h != height_ || fps != fps_) {
        video_.clear(); audio_.clear(); gameAudio_.clear(); micAudio_.clear(); totalBytes_ = 0;
    }
    codec_ = codec; width_ = w; height_ = h; fps_ = fps; bitrateBps_ = bitrateBps;
    pruneLocked();
}

void ClipRing::setHeaders(std::vector<uint8_t> videoHeader, std::vector<uint8_t> aacConfig) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!videoHeader.empty()) videoHeader_ = std::move(videoHeader);
    if (!aacConfig.empty()) aacConfig_ = std::move(aacConfig);
}

void ClipRing::pushVideo(EncodedPacket pkt) {
    std::lock_guard<std::mutex> lk(mtx_); totalBytes_ += pkt.data.size(); video_.push_back(std::move(pkt)); pruneLocked();
}
void ClipRing::pushAudio(EncodedPacket pkt) {
    std::lock_guard<std::mutex> lk(mtx_); totalBytes_ += pkt.data.size(); audio_.push_back(std::move(pkt)); pruneLocked();
}
void ClipRing::pushGameAudio(EncodedPacket pkt) {
    std::lock_guard<std::mutex> lk(mtx_); totalBytes_ += pkt.data.size(); gameAudio_.push_back(std::move(pkt)); pruneLocked();
}
void ClipRing::pushMicAudio(EncodedPacket pkt) {
    std::lock_guard<std::mutex> lk(mtx_); totalBytes_ += pkt.data.size(); micAudio_.push_back(std::move(pkt)); pruneLocked();
}
void ClipRing::clear() {
    std::lock_guard<std::mutex> lk(mtx_); video_.clear(); audio_.clear(); gameAudio_.clear(); micAudio_.clear(); totalBytes_ = 0;
}

void ClipRing::pruneLocked() {
    if (video_.empty()) return;
    const int64_t cutoff = video_.back().pts100ns - static_cast<int64_t>(maxSeconds_ + 3) * 10000000LL;
    while (video_.size() > 2) {
        size_t nextIdr = 1;
        while (nextIdr < video_.size() && !video_[nextIdr].keyframe) ++nextIdr;
        if (nextIdr >= video_.size()) break;
        if (video_[nextIdr].pts100ns >= cutoff && totalBytes_ <= maxBytes_) break;
        for (size_t i = 0; i < nextIdr; ++i) { totalBytes_ -= video_.front().data.size(); video_.pop_front(); }
    }
    const int64_t vidStart = video_.front().pts100ns - 500000LL;
    while (!audio_.empty() && audio_.front().pts100ns < vidStart) { totalBytes_ -= audio_.front().data.size(); audio_.pop_front(); }
    while (!gameAudio_.empty() && gameAudio_.front().pts100ns < vidStart) { totalBytes_ -= gameAudio_.front().data.size(); gameAudio_.pop_front(); }
    while (!micAudio_.empty() && micAudio_.front().pts100ns < vidStart) { totalBytes_ -= micAudio_.front().data.size(); micAudio_.pop_front(); }
}

bool ClipRing::snapshotLastSeconds(int seconds, ClipSnapshot& out) const {
    std::lock_guard<std::mutex> lk(mtx_);
    if (video_.empty() || videoHeader_.empty()) return false;
    const int64_t targetStart = video_.back().pts100ns - static_cast<int64_t>(std::clamp(seconds, 1, maxSeconds_)) * 10000000LL;
    size_t startIdx = video_.size();
    for (size_t i = 0; i < video_.size(); ++i) {
        if (!video_[i].keyframe) continue;
        if (startIdx == video_.size()) startIdx = i;
        if (video_[i].pts100ns <= targetStart) startIdx = i; else break;
    }
    if (startIdx >= video_.size()) return false;
    const int64_t basePts = video_[startIdx].pts100ns;
    const int64_t endPts = video_.back().pts100ns + std::max<int64_t>(video_.back().dur100ns, 10000LL);
    out = {}; out.codec = codec_; out.width = width_; out.height = height_; out.fps = fps_; out.bitrateBps = bitrateBps_;
    out.videoHeader = videoHeader_; out.aacConfig = aacConfig_;
    for (size_t i = startIdx; i < video_.size(); ++i) out.video.push_back(video_[i]);
    for (const auto& ap : audio_) if (ap.pts100ns >= basePts - 250000LL && ap.pts100ns <= endPts + 250000LL) out.audio.push_back(ap);
    for (const auto& gp : gameAudio_) if (gp.pts100ns >= basePts - 250000LL && gp.pts100ns <= endPts + 250000LL) out.gameAudio.push_back(gp);
    for (const auto& mp : micAudio_) if (mp.pts100ns >= basePts - 250000LL && mp.pts100ns <= endPts + 250000LL) out.micAudio.push_back(mp);
    out.momentPeaks = extractMomentsFromPackets(out.video);
    return !out.video.empty();
}

double ClipRing::bufferedSeconds() const {
    std::lock_guard<std::mutex> lk(mtx_);
    if (video_.size() < 2) return 0.0;
    return std::max(0.0, static_cast<double>(video_.back().pts100ns - video_.front().pts100ns) / 10000000.0);
}
size_t ClipRing::totalBytes() const { std::lock_guard<std::mutex> lk(mtx_); return totalBytes_; }

} // namespace snapback
