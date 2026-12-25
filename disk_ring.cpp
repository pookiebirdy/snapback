// disk_ring.cpp — C++20, Windows 10/11 x64. Single-write buffered GOP disk ring with lock-free telemetry.
#include "disk_ring.hpp"
#include "paths.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace snapback {
namespace {
constexpr uint32_t kGopMagicV2 = 0x32474253u; // 'SBG2'

void appendBytes(std::vector<uint8_t>& dst, const void* src, size_t n) {
    const size_t pos = dst.size();
    dst.resize(pos + n);
    if (n > 0) std::memcpy(dst.data() + pos, src, n);
}

void serializeVec(std::vector<uint8_t>& dst, const std::vector<EncodedPacket>& vec) {
    const uint32_t n = static_cast<uint32_t>(vec.size());
    appendBytes(dst, &n, 4);
    for (const auto& p : vec) {
        const uint8_t kf = p.keyframe ? 1 : 0;
        const uint32_t sz = static_cast<uint32_t>(p.data.size());
        appendBytes(dst, &p.pts100ns, 8);
        appendBytes(dst, &p.dur100ns, 8);
        appendBytes(dst, &kf, 1);
        appendBytes(dst, &sz, 4);
        if (sz > 0) appendBytes(dst, p.data.data(), sz);
    }
}

bool readVec(std::ifstream& is, std::vector<EncodedPacket>& out) {
    uint32_t n = 0; if (!is.read(reinterpret_cast<char*>(&n), 4) || n > 100000u) return false;
    for (uint32_t i = 0; i < n; ++i) {
        EncodedPacket p{}; uint8_t kf = 0; uint32_t sz = 0;
        if (!is.read(reinterpret_cast<char*>(&p.pts100ns), 8) || !is.read(reinterpret_cast<char*>(&p.dur100ns), 8) ||
            !is.read(reinterpret_cast<char*>(&kf), 1) || !is.read(reinterpret_cast<char*>(&sz), 4) || sz > (32u << 20)) return false;
        p.keyframe = (kf != 0); p.data.resize(sz);
        if (sz > 0 && !is.read(reinterpret_cast<char*>(p.data.data()), sz)) return false;
        out.push_back(std::move(p));
    }
    return true;
}
} // namespace

DiskRing::DiskRing(std::wstring tempDir) : tempDir_(tempDir.empty() ? paths::diskRingDir() : std::move(tempDir)) {}
DiskRing::~DiskRing() { clear(); }

void DiskRing::setTempDir(std::wstring tempDir) {
    std::lock_guard<std::mutex> lk(mtx_);
    tempDir_ = tempDir.empty() ? paths::diskRingDir() : std::move(tempDir);
    dirReady_ = false;
}

void DiskRing::updateMetricsLocked() {
    ramBytesAtomic_.store(curRamBytes_, std::memory_order_relaxed);
    diskBytesAtomic_.store(totalDiskBytes_, std::memory_order_relaxed);
    if (gops_.empty() && curV_.size() < 2) { bufferedSec_.store(0.0, std::memory_order_relaxed); return; }
    const int64_t first = !gops_.empty() ? gops_.front().startPts : curV_.front().pts100ns;
    const int64_t last = !curV_.empty() ? curV_.back().pts100ns : gops_.back().endPts;
    bufferedSec_.store(std::max(0.0, static_cast<double>(last - first) / 10000000.0), std::memory_order_relaxed);
}

void DiskRing::configure(int maxSeconds, size_t maxDiskBytes, VideoCodec codec, uint32_t w, uint32_t h, uint32_t fps, uint32_t bitrateBps) {
    std::lock_guard<std::mutex> lk(mtx_);
    maxSeconds_ = std::clamp(maxSeconds, 5, 1205);
    maxDiskBytes_ = std::max<size_t>(maxDiskBytes, 32ULL << 20);
    if (codec != codec_ || w != width_ || h != height_ || fps != fps_) {
        std::error_code ec;
        for (const auto& g : gops_) std::filesystem::remove(g.path, ec);
        gops_.clear(); curV_.clear(); curA_.clear(); curG_.clear(); curM_.clear();
        curRamBytes_ = totalDiskBytes_ = 0;
    }
    codec_ = codec; width_ = w; height_ = h; fps_ = fps; bitrateBps_ = bitrateBps;
    pruneLocked();
    updateMetricsLocked();
}

void DiskRing::setHeaders(std::vector<uint8_t> videoHeader, std::vector<uint8_t> aacConfig) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!videoHeader.empty()) videoHeader_ = std::move(videoHeader);
    if (!aacConfig.empty()) aacConfig_ = std::move(aacConfig);
}

bool DiskRing::writeGopFile(const std::wstring& path, const std::vector<EncodedPacket>& v,
                            const std::vector<EncodedPacket>& a, const std::vector<EncodedPacket>& g,
                            const std::vector<EncodedPacket>& m) {
    size_t est = 20 + (v.size() + a.size() + g.size() + m.size()) * 24;
    for (const auto& p : v) est += p.data.size();
    for (const auto& p : a) est += p.data.size();
    for (const auto& p : g) est += p.data.size();
    for (const auto& p : m) est += p.data.size();
    std::vector<uint8_t> blob; blob.reserve(est);
    appendBytes(blob, &kGopMagicV2, 4);
    serializeVec(blob, v); serializeVec(blob, a); serializeVec(blob, g); serializeVec(blob, m);
    std::ofstream os(path, std::ios::binary | std::ios::trunc);
    if (!os) return false;
    os.write(reinterpret_cast<const char*>(blob.data()), static_cast<std::streamsize>(blob.size()));
    return os.good();
}

bool DiskRing::readGopFile(const std::wstring& path, std::vector<EncodedPacket>& v,
                           std::vector<EncodedPacket>& a, std::vector<EncodedPacket>& g,
                           std::vector<EncodedPacket>& m) {
    std::ifstream is(path, std::ios::binary);
    uint32_t magic = 0;
    if (!is || !is.read(reinterpret_cast<char*>(&magic), 4) || magic != kGopMagicV2) return false;
    return readVec(is, v) && readVec(is, a) && readVec(is, g) && readVec(is, m);
}

void DiskRing::flushCurrentLocked() {
    if (curV_.empty()) return;
    std::error_code ec;
    if (!dirReady_) { std::filesystem::create_directories(tempDir_, ec); dirReady_ = true; }
    const uint64_t seq = nextSeq_++;
    const std::wstring path = (std::filesystem::path(tempDir_) / (L"gop_" + std::to_wstring(seq) + L".sbk")).wstring();
    if (writeGopFile(path, curV_, curA_, curG_, curM_)) {
        const size_t sz = static_cast<size_t>(std::filesystem::file_size(path, ec));
        gops_.push_back({seq, curV_.front().pts100ns, curV_.back().pts100ns, sz, path});
        totalDiskBytes_ += sz;
    }
    std::vector<EncodedPacket>().swap(curV_); std::vector<EncodedPacket>().swap(curA_);
    std::vector<EncodedPacket>().swap(curG_); std::vector<EncodedPacket>().swap(curM_);
    curRamBytes_ = 0;
    pruneLocked();
    updateMetricsLocked();
}

void DiskRing::pushVideo(EncodedPacket pkt) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (pkt.keyframe && !curV_.empty()) flushCurrentLocked();
    if (curV_.empty() && !pkt.keyframe) return;
    curRamBytes_ += pkt.data.size(); curV_.push_back(std::move(pkt));
    updateMetricsLocked();
}

void DiskRing::pushAudio(EncodedPacket pkt) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!curV_.empty()) { curRamBytes_ += pkt.data.size(); curA_.push_back(std::move(pkt)); ramBytesAtomic_.store(curRamBytes_, std::memory_order_relaxed); }
}

void DiskRing::pushGameAudio(EncodedPacket pkt) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!curV_.empty()) { curRamBytes_ += pkt.data.size(); curG_.push_back(std::move(pkt)); ramBytesAtomic_.store(curRamBytes_, std::memory_order_relaxed); }
}

void DiskRing::pushMicAudio(EncodedPacket pkt) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!curV_.empty()) { curRamBytes_ += pkt.data.size(); curM_.push_back(std::move(pkt)); ramBytesAtomic_.store(curRamBytes_, std::memory_order_relaxed); }
}

void DiskRing::pruneLocked() {
    if (gops_.empty()) return;
    const int64_t newest = curV_.empty() ? gops_.back().endPts : curV_.back().pts100ns;
    const int64_t cutoff = newest - static_cast<int64_t>(maxSeconds_ + 4) * 10000000LL;
    std::error_code ec;
    while (!gops_.empty() && (gops_.front().endPts < cutoff || totalDiskBytes_ > maxDiskBytes_)) {
        std::filesystem::remove(gops_.front().path, ec);
        totalDiskBytes_ -= std::min(totalDiskBytes_, gops_.front().diskSize); gops_.pop_front();
    }
}

void DiskRing::clear() {
    std::lock_guard<std::mutex> lk(mtx_); std::error_code ec;
    for (const auto& g : gops_) std::filesystem::remove(g.path, ec);
    gops_.clear(); curV_.clear(); curA_.clear(); curG_.clear(); curM_.clear(); curRamBytes_ = totalDiskBytes_ = 0;
    updateMetricsLocked();
}

bool DiskRing::snapshotLastSeconds(int seconds, ClipSnapshot& out) const {
    std::lock_guard<std::mutex> lk(mtx_);
    if ((gops_.empty() && curV_.empty()) || videoHeader_.empty()) return false;
    const int64_t newest = curV_.empty() ? gops_.back().endPts : curV_.back().pts100ns;
    const int64_t targetStart = newest - static_cast<int64_t>(std::clamp(seconds, 1, maxSeconds_)) * 10000000LL;
    out = {}; out.codec = codec_; out.width = width_; out.height = height_; out.fps = fps_; out.bitrateBps = bitrateBps_;
    out.videoHeader = videoHeader_; out.aacConfig = aacConfig_;
    size_t startGop = gops_.size();
    for (size_t i = 0; i < gops_.size(); ++i) {
        if (startGop == gops_.size()) startGop = i;
        if (gops_[i].startPts <= targetStart) startGop = i; else break;
    }
    for (size_t i = startGop; i < gops_.size(); ++i) readGopFile(gops_[i].path, out.video, out.audio, out.gameAudio, out.micAudio);
    out.video.insert(out.video.end(), curV_.begin(), curV_.end());
    out.audio.insert(out.audio.end(), curA_.begin(), curA_.end());
    out.gameAudio.insert(out.gameAudio.end(), curG_.begin(), curG_.end());
    out.micAudio.insert(out.micAudio.end(), curM_.begin(), curM_.end());
    if (!out.video.empty()) {
        const int64_t b = out.video.front().pts100ns - 250000LL, e = out.video.back().pts100ns + std::max<int64_t>(out.video.back().dur100ns, 10000LL) + 250000LL;
        auto trim = [&](std::vector<EncodedPacket>& v) { v.erase(std::remove_if(v.begin(), v.end(), [&](const EncodedPacket& p) { return p.pts100ns < b || p.pts100ns > e; }), v.end()); };
        trim(out.audio); trim(out.gameAudio); trim(out.micAudio);
    }
    out.momentPeaks = extractMomentsFromPackets(out.video);
    return !out.video.empty();
}

} // namespace snapback
