// audio_waveform.cpp — C++20, Windows 10/11 x64. Async audio-only MF waveform peak/RMS LRU cache.
#include "audio_waveform.hpp"

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <objbase.h>
#include <propvarutil.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace snapback {
namespace {

using Microsoft::WRL::ComPtr;

constexpr DWORD kMaxScanStreams = 16;
constexpr uint32_t kMaxReadIterations = 2000000u;
constexpr uint32_t kMaxEmptyReads = 16u;
constexpr size_t kMaxDynChunks = 65536;
constexpr double kInvPcm16 = 1.0 / 32768.0;
constexpr double kInvPcm16Sq = 1.0 / (32768.0 * 32768.0);
constexpr double kInvPcm32 = 1.0 / 2147483648.0;

struct WorkerComMfGuard {
    bool comInit = false;
    bool mfInit = false;

    WorkerComMfGuard() {
        comInit = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        mfInit = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET));
    }
    ~WorkerComMfGuard() {
        if (mfInit) MFShutdown();
        if (comInit) CoUninitialize();
    }
    WorkerComMfGuard(const WorkerComMfGuard&) = delete;
    WorkerComMfGuard& operator=(const WorkerComMfGuard&) = delete;
};

struct DynChunk {
    LONGLONG startTs = 0;
    LONGLONG endTs = 0;
    float peak = 0.0f;
    double sqSum = 0.0;
    uint64_t count = 0;
};

struct StreamAccum {
    DWORD streamIdx = 0;
    uint32_t channels = 2;
    uint32_t sampleRate = 48000;
    uint32_t bitsPerSample = 16;
    bool ended = false;
    LONGLONG nextFallbackTs = 0;
    LONGLONG maxEnd100ns = 0;

    std::array<float, WaveformTrack::kBins> binPeak{};
    std::array<double, WaveformTrack::kBins> binSqSum{};
    std::array<uint64_t, WaveformTrack::kBins> binCount{};
    std::vector<DynChunk> dynChunks;
};

void readNegotiatedPcmFormat(IMFSourceReader* reader, DWORD streamIdx, StreamAccum& acc) {
    ComPtr<IMFMediaType> curMt;
    if (FAILED(reader->GetCurrentMediaType(streamIdx, &curMt)) || !curMt) return;
    UINT32 ch = 0, sr = 0, bps = 0;
    if (SUCCEEDED(curMt->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch)) && ch > 0 && ch <= 16) {
        acc.channels = ch;
    }
    if (SUCCEEDED(curMt->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sr)) && sr >= 1000 && sr <= 384000) {
        acc.sampleRate = sr;
    }
    if (SUCCEEDED(curMt->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bps)) && (bps == 16 || bps == 32)) {
        acc.bitsPerSample = bps;
    }
}

bool configurePcm16Stream(IMFSourceReader* reader, DWORD streamIdx, StreamAccum& acc) {
    if (FAILED(reader->SetStreamSelection(streamIdx, TRUE))) return false;

    UINT32 nativeCh = 0, nativeSr = 0;
    ComPtr<IMFMediaType> nativeMt;
    if (SUCCEEDED(reader->GetNativeMediaType(streamIdx, 0, &nativeMt)) && nativeMt) {
        nativeMt->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &nativeCh);
        nativeMt->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &nativeSr);
    }

    ComPtr<IMFMediaType> pcmMt;
    if (FAILED(MFCreateMediaType(&pcmMt)) || !pcmMt) return false;
    pcmMt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    pcmMt->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    pcmMt->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    if (nativeCh > 0 && nativeCh <= 16) {
        pcmMt->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, nativeCh);
    }
    if (nativeSr >= 1000 && nativeSr <= 384000) {
        pcmMt->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, nativeSr);
    }

    HRESULT hr = reader->SetCurrentMediaType(streamIdx, nullptr, pcmMt.Get());
    if (FAILED(hr)) {
        // Fallback for SBR/HE-AAC where decoder output rate differs from native header
        ComPtr<IMFMediaType> minMt;
        if (FAILED(MFCreateMediaType(&minMt)) || !minMt) return false;
        minMt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        minMt->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        minMt->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        hr = reader->SetCurrentMediaType(streamIdx, nullptr, minMt.Get());
        if (FAILED(hr)) return false;
    }

    acc.streamIdx = streamIdx;
    readNegotiatedPcmFormat(reader, streamIdx, acc);
    return true;
}

void compactDynChunks(std::vector<DynChunk>& chunks) {
    const size_t n = chunks.size();
    size_t out = 0;
    for (size_t i = 0; i < n; i += 2) {
        if (i + 1 < n) {
            DynChunk merged{};
            merged.startTs = chunks[i].startTs;
            merged.endTs = chunks[i + 1].endTs;
            merged.peak = std::max(chunks[i].peak, chunks[i + 1].peak);
            merged.sqSum = chunks[i].sqSum + chunks[i + 1].sqSum;
            merged.count = chunks[i].count + chunks[i + 1].count;
            chunks[out++] = merged;
        } else {
            chunks[out++] = chunks[i];
        }
    }
    chunks.resize(out);
}

void accumulateRangePcm(const uint8_t* data, uint32_t startFrame, uint32_t endFrame,
                        uint32_t channels, uint32_t bitsPerSample,
                        float& outPeak, double& outSqSum, uint64_t& outSamples) {
    const uint32_t frames = endFrame - startFrame;
    const size_t totalSamples = static_cast<size_t>(frames) * channels;
    outSamples = static_cast<uint64_t>(totalSamples);

    if (bitsPerSample == 16) {
        const uint8_t* p = data + static_cast<size_t>(startFrame) * channels * 2;
        int32_t peakInt = 0;
        uint64_t sqInt = 0;
        for (size_t i = 0; i < totalSamples; ++i) {
            int16_t s = 0;
            std::memcpy(&s, p + i * 2, sizeof(int16_t));
            const int32_t a = std::abs(static_cast<int32_t>(s));
            if (a > peakInt) peakInt = a;
            sqInt += static_cast<uint64_t>(a) * static_cast<uint64_t>(a);
        }
        outPeak = static_cast<float>(std::min(1.0, static_cast<double>(peakInt) * kInvPcm16));
        outSqSum = static_cast<double>(sqInt) * kInvPcm16Sq;
    } else if (bitsPerSample == 32) {
        const uint8_t* p = data + static_cast<size_t>(startFrame) * channels * 4;
        double peakD = 0.0;
        double sqD = 0.0;
        for (size_t i = 0; i < totalSamples; ++i) {
            int32_t s = 0;
            std::memcpy(&s, p + i * 4, sizeof(int32_t));
            const double v = std::abs(static_cast<double>(s)) * kInvPcm32;
            if (v > peakD) peakD = v;
            sqD += v * v;
        }
        outPeak = static_cast<float>(std::min(1.0, peakD));
        outSqSum = sqD;
    } else {
        outPeak = 0.0f;
        outSqSum = 0.0;
        outSamples = 0;
    }
}

void accumulatePacket(StreamAccum& acc, const uint8_t* data, DWORD cbLen,
                      LONGLONG sampleTs100ns, LONGLONG dur100ns) {
    const uint32_t bps = acc.bitsPerSample;
    const uint32_t ch = acc.channels;
    const uint32_t sr = acc.sampleRate;
    if ((bps != 16 && bps != 32) || ch == 0 || sr == 0) return;

    const uint32_t frameBytes = ch * (bps / 8);
    if (frameBytes == 0 || cbLen < frameBytes) return;
    const uint32_t frameCount = cbLen / frameBytes;

    LONGLONG ts = (sampleTs100ns >= 0) ? sampleTs100ns : acc.nextFallbackTs;
    const LONGLONG pktDur100ns = (static_cast<LONGLONG>(frameCount) * 10000000LL) / sr;
    const LONGLONG endTs = ts + pktDur100ns;
    acc.nextFallbackTs = endTs;
    if (endTs > acc.maxEnd100ns) acc.maxEnd100ns = endTs;

    if (dur100ns > 0) {
        constexpr double kBinsD = static_cast<double>(WaveformTrack::kBins);
        const double invDur = kBinsD / static_cast<double>(dur100ns);
        const double stepPerFrame = (10000000.0 / static_cast<double>(sr)) * invDur;
        double curBinPos = static_cast<double>(ts) * invDur;

        uint32_t f = 0;
        while (f < frameCount) {
            int binIdx = static_cast<int>(curBinPos);
            uint32_t nextF = frameCount;
            if (binIdx < 0) {
                binIdx = 0;
                if (stepPerFrame > 0.0) {
                    const double framesToZero = (0.0 - curBinPos) / stepPerFrame;
                    if (framesToZero > 1.0 && framesToZero < static_cast<double>(frameCount - f)) {
                        nextF = f + static_cast<uint32_t>(std::ceil(framesToZero));
                    }
                }
            } else if (binIdx >= static_cast<int>(WaveformTrack::kBins)) {
                binIdx = static_cast<int>(WaveformTrack::kBins) - 1;
            } else if (stepPerFrame > 0.0) {
                const double framesToNext = (static_cast<double>(binIdx + 1) - curBinPos) / stepPerFrame;
                if (framesToNext < static_cast<double>(frameCount - f)) {
                    const uint32_t step = std::max<uint32_t>(1u, static_cast<uint32_t>(std::ceil(framesToNext)));
                    nextF = std::min(frameCount, f + step);
                }
            }

            float pk = 0.0f;
            double sq = 0.0;
            uint64_t cnt = 0;
            accumulateRangePcm(data, f, nextF, ch, bps, pk, sq, cnt);

            const size_t b = static_cast<size_t>(binIdx);
            if (pk > acc.binPeak[b]) acc.binPeak[b] = pk;
            acc.binSqSum[b] += sq;
            acc.binCount[b] += cnt;

            curBinPos += static_cast<double>(nextF - f) * stepPerFrame;
            f = nextF;
        }
    } else {
        float pk = 0.0f;
        double sq = 0.0;
        uint64_t cnt = 0;
        accumulateRangePcm(data, 0, frameCount, ch, bps, pk, sq, cnt);
        if (cnt > 0) {
            if (acc.dynChunks.size() >= kMaxDynChunks) {
                compactDynChunks(acc.dynChunks);
            }
            acc.dynChunks.push_back(DynChunk{ts, endTs, pk, sq, cnt});
        }
    }
}

WaveformTrack finalizeTrack(const StreamAccum& acc, LONGLONG dur100ns) {
    WaveformTrack trk{};
    trk.present = true;

    if (dur100ns > 0) {
        for (size_t i = 0; i < WaveformTrack::kBins; ++i) {
            const float pk = std::clamp(acc.binPeak[i], 0.0f, 1.0f);
            trk.peak[i] = pk;
            if (acc.binCount[i] > 0) {
                const double meanSq = acc.binSqSum[i] / static_cast<double>(acc.binCount[i]);
                trk.rms[i] = std::clamp(static_cast<float>(std::sqrt(std::max(0.0, meanSq))), 0.0f, pk);
            }
            if (pk > trk.maxPeak) trk.maxPeak = pk;
        }
        return trk;
    }

    if (acc.dynChunks.empty()) return trk;

    std::array<float, WaveformTrack::kBins> binPeak{};
    std::array<double, WaveformTrack::kBins> binSqSum{};
    std::array<uint64_t, WaveformTrack::kBins> binCount{};

    const LONGLONG totalDur = std::max<LONGLONG>(1LL, acc.maxEnd100ns);
    constexpr double kBinsD = static_cast<double>(WaveformTrack::kBins);
    const double scale = kBinsD / static_cast<double>(totalDur);

    for (const DynChunk& c : acc.dynChunks) {
        int b0 = std::clamp(static_cast<int>(static_cast<double>(c.startTs) * scale),
                            0, static_cast<int>(WaveformTrack::kBins) - 1);
        int b1 = std::clamp(static_cast<int>(static_cast<double>(c.endTs) * scale),
                            b0, static_cast<int>(WaveformTrack::kBins) - 1);
        const int span = b1 - b0 + 1;
        const double sqShare = c.sqSum / static_cast<double>(span);
        const uint64_t cntShare = std::max<uint64_t>(1ULL, c.count / static_cast<uint64_t>(span));
        for (int b = b0; b <= b1; ++b) {
            const size_t idx = static_cast<size_t>(b);
            if (c.peak > binPeak[idx]) binPeak[idx] = c.peak;
            binSqSum[idx] += sqShare;
            binCount[idx] += cntShare;
        }
    }

    for (size_t i = 0; i < WaveformTrack::kBins; ++i) {
        const float pk = std::clamp(binPeak[i], 0.0f, 1.0f);
        trk.peak[i] = pk;
        if (binCount[i] > 0) {
            const double meanSq = binSqSum[i] / static_cast<double>(binCount[i]);
            trk.rms[i] = std::clamp(static_cast<float>(std::sqrt(std::max(0.0, meanSq))), 0.0f, pk);
        }
        if (pk > trk.maxPeak) trk.maxPeak = pk;
    }
    return trk;
}

WaveformTrack synthesizeMix(const WaveformTrack& game, const WaveformTrack& mic) {
    WaveformTrack mix{};
    mix.present = game.present || mic.present;
    if (!mix.present) return mix;

    for (size_t i = 0; i < WaveformTrack::kBins; ++i) {
        const float gp = game.present ? game.peak[i] : 0.0f;
        const float mp = mic.present ? mic.peak[i] : 0.0f;
        const float gr = game.present ? game.rms[i] : 0.0f;
        const float mr = mic.present ? mic.rms[i] : 0.0f;
        const float pk = std::clamp(std::sqrt(gp * gp + mp * mp), 0.0f, 1.0f);
        const float rm = std::clamp(std::sqrt(gr * gr + mr * mr), 0.0f, pk);
        mix.peak[i] = pk;
        mix.rms[i] = rm;
        if (pk > mix.maxPeak) mix.maxPeak = pk;
    }
    return mix;
}

bool decodeSelectedStreams(IMFSourceReader* reader, LONGLONG dur100ns,
                           const DWORD* streamIds, size_t count,
                           const std::atomic<bool>& stopFlag,
                           WaveformTrack* outTracks, double& outObservedDurSec) {
    if (!reader || count == 0 || count > 2) return false;

    StreamAccum slots[2]{};
    for (size_t k = 0; k < count; ++k) {
        if (!configurePcm16Stream(reader, streamIds[k], slots[k])) {
            return false;
        }
    }

    const DWORD readStream = (count == 1) ? streamIds[0]
                                          : static_cast<DWORD>(MF_SOURCE_READER_ANY_STREAM);
    uint32_t emptyReads = 0;

    for (uint32_t iter = 0; iter < kMaxReadIterations; ++iter) {
        if (stopFlag.load(std::memory_order_acquire)) return false;

        bool allEnded = true;
        for (size_t k = 0; k < count; ++k) {
            if (!slots[k].ended) {
                allEnded = false;
                break;
            }
        }
        if (allEnded) break;

        DWORD actualStream = 0;
        DWORD flags = 0;
        LONGLONG ts = 0;
        ComPtr<IMFSample> sample;
        const HRESULT hr = reader->ReadSample(readStream, 0, &actualStream, &flags, &ts, &sample);
        if (FAILED(hr)) break;

        size_t slotIdx = count;
        if (count == 1) {
            slotIdx = 0;
        } else {
            for (size_t k = 0; k < count; ++k) {
                if (slots[k].streamIdx == actualStream) {
                    slotIdx = k;
                    break;
                }
            }
        }
        if (slotIdx >= count) {
            if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) && !sample) break;
            continue;
        }

        StreamAccum& acc = slots[slotIdx];
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            readNegotiatedPcmFormat(reader, acc.streamIdx, acc);
        }

        if (sample) {
            emptyReads = 0;
            ComPtr<IMFMediaBuffer> buf;
            if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && buf) {
                BYTE* ptr = nullptr;
                DWORD len = 0;
                if (SUCCEEDED(buf->Lock(&ptr, nullptr, &len))) {
                    if (ptr && len > 0) {
                        accumulatePacket(acc, ptr, len, ts, dur100ns);
                    }
                    buf->Unlock();
                }
            }
        } else if ((flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED |
                             MF_SOURCE_READERF_STREAMTICK)) == 0) {
            if (++emptyReads >= kMaxEmptyReads) break;
        }

        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            acc.ended = true;
            if (count > 1) {
                reader->SetStreamSelection(acc.streamIdx, FALSE);
            }
        }
    }

    if (stopFlag.load(std::memory_order_acquire)) return false;

    LONGLONG maxEnd = 0;
    for (size_t k = 0; k < count; ++k) {
        if (slots[k].maxEnd100ns > maxEnd) maxEnd = slots[k].maxEnd100ns;
    }
    if (maxEnd > 0) {
        outObservedDurSec = std::max(outObservedDurSec, static_cast<double>(maxEnd) / 10000000.0);
    }

    for (size_t k = 0; k < count; ++k) {
        outTracks[k] = finalizeTrack(slots[k], dur100ns);
    }
    return true;
}

} // namespace

AudioWaveformCache::AudioWaveformCache() {
    worker_ = std::thread(&AudioWaveformCache::workerMain, this);
}

AudioWaveformCache::~AudioWaveformCache() {
    shutdown();
}

void AudioWaveformCache::shutdown() {
    stop_.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lk(mtx_);
        queue_.clear();
        inFlight_.clear();
    }
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void AudioWaveformCache::request(const std::wstring& mp4Path, uint64_t fileSize, int64_t mtimeEpoch) {
    if (mp4Path.empty() || stop_.load(std::memory_order_acquire)) return;

    std::lock_guard<std::mutex> lk(mtx_);
    if (auto it = cache_.find(mp4Path); it != cache_.end()) {
        const bool sizeOk = (fileSize == 0 || it->second.data.fileSize == fileSize);
        const bool mtimeOk = (mtimeEpoch == 0 || it->second.data.mtimeEpoch == mtimeEpoch);
        if (sizeOk && mtimeOk) {
            lruOrder_.splice(lruOrder_.begin(), lruOrder_, it->second.lruIt);
            return;
        }
        lruOrder_.erase(it->second.lruIt);
        cache_.erase(it);
    }

    if (inFlight_.find(mp4Path) != inFlight_.end()) return;

    inFlight_.insert(mp4Path);
    queue_.push_front(PendingJob{mp4Path, fileSize, mtimeEpoch});
    while (queue_.size() > kMaxQueueDepth) {
        inFlight_.erase(queue_.back().path);
        queue_.pop_back();
    }
    cv_.notify_one();
}

bool AudioWaveformCache::tryGet(const std::wstring& mp4Path, ClipWaveform& outData,
                                uint64_t expectedSize, int64_t expectedMtime) {
    if (mp4Path.empty()) return false;

    std::lock_guard<std::mutex> lk(mtx_);
    auto it = cache_.find(mp4Path);
    if (it == cache_.end()) return false;
    if ((expectedSize != 0 && it->second.data.fileSize != expectedSize) ||
        (expectedMtime != 0 && it->second.data.mtimeEpoch != expectedMtime)) {
        return false;
    }

    lruOrder_.splice(lruOrder_.begin(), lruOrder_, it->second.lruIt);
    outData = it->second.data;
    return true;
}

void AudioWaveformCache::invalidate(const std::wstring& mp4Path) {
    if (mp4Path.empty()) return;

    std::lock_guard<std::mutex> lk(mtx_);
    if (auto it = cache_.find(mp4Path); it != cache_.end()) {
        lruOrder_.erase(it->second.lruIt);
        cache_.erase(it);
    }
    for (auto qit = queue_.begin(); qit != queue_.end();) {
        if (qit->path == mp4Path) {
            qit = queue_.erase(qit);
            inFlight_.erase(mp4Path);
        } else {
            ++qit;
        }
    }
}

void AudioWaveformCache::clear() {
    std::lock_guard<std::mutex> lk(mtx_);
    lruOrder_.clear();
    cache_.clear();
    for (const PendingJob& job : queue_) {
        inFlight_.erase(job.path);
    }
    queue_.clear();
}

void AudioWaveformCache::workerMain() {
    WorkerComMfGuard mfGuard;

    while (!stop_.load(std::memory_order_acquire)) {
        PendingJob job{};
        {
            std::unique_lock<std::mutex> lk(mtx_);
            cv_.wait(lk, [&]() { return stop_.load(std::memory_order_acquire) || !queue_.empty(); });
            if (stop_.load(std::memory_order_acquire)) break;
            job = std::move(queue_.front());
            queue_.pop_front();
        }

        ClipWaveform wf{};
        if (mfGuard.mfInit) {
            wf = extractWaveform(job.path, job.fileSize, job.mtimeEpoch);
        }

        if (stop_.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(mtx_);
            inFlight_.erase(job.path);
            break;
        }

        {
            std::lock_guard<std::mutex> lk(mtx_);
            inFlight_.erase(job.path);
            if (!wf.valid) {
                wf.layout = AudioTrackLayout::None;
                wf.fileSize = job.fileSize;
                wf.mtimeEpoch = job.mtimeEpoch;
                wf.valid = true;
            }
            if (auto it = cache_.find(job.path); it != cache_.end()) {
                lruOrder_.splice(lruOrder_.begin(), lruOrder_, it->second.lruIt);
                it->second.data = std::move(wf);
            } else {
                while (cache_.size() >= kMaxCachedClips && !lruOrder_.empty()) {
                    cache_.erase(lruOrder_.back());
                    lruOrder_.pop_back();
                }
                lruOrder_.push_front(job.path);
                cache_.emplace(job.path, CacheEntry{std::move(wf), lruOrder_.begin()});
            }
            generation_.fetch_add(1, std::memory_order_release);
        }
    }
}

ClipWaveform AudioWaveformCache::extractWaveform(const std::wstring& path,
                                                 uint64_t fileSize, int64_t mtimeEpoch) {
    if (path.empty() || stop_.load(std::memory_order_acquire)) return {};

    ComPtr<IMFAttributes> attr;
    if (FAILED(MFCreateAttributes(&attr, 1)) || !attr) return {};
    attr->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, FALSE);

    ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), attr.Get(), &reader)) || !reader) {
        return {};
    }

    LONGLONG dur100ns = 0;
    {
        PROPVARIANT var{};
        PropVariantInit(&var);
        if (SUCCEEDED(reader->GetPresentationAttribute(
                static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &var))) {
            ULONGLONG d100 = 0;
            if (SUCCEEDED(PropVariantToUInt64(var, &d100))) {
                dur100ns = static_cast<LONGLONG>(d100);
            }
        }
        PropVariantClear(&var);
    }

    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);

    std::array<DWORD, 3> audioStreams{};
    size_t audioCount = 0;
    for (DWORD i = 0; i < kMaxScanStreams && audioCount < audioStreams.size(); ++i) {
        ComPtr<IMFMediaType> nativeMt;
        const HRESULT hr = reader->GetNativeMediaType(i, 0, &nativeMt);
        if (hr == MF_E_INVALIDSTREAMNUMBER) break;
        if (FAILED(hr) || !nativeMt) continue;
        GUID majorType{};
        if (SUCCEEDED(nativeMt->GetMajorType(&majorType)) && majorType == MFMediaType_Audio) {
            audioStreams[audioCount++] = i;
        }
    }

    ClipWaveform res{};
    res.durationSec = (dur100ns > 0) ? (static_cast<double>(dur100ns) / 10000000.0) : 0.0;
    res.fileSize = fileSize;
    res.mtimeEpoch = mtimeEpoch;

    if (audioCount == 0) {
        res.layout = AudioTrackLayout::None;
        res.valid = true;
        return res;
    }

    double observedDurSec = 0.0;

    if (audioCount == 1) {
        res.layout = AudioTrackLayout::Single;
        WaveformTrack trk{};
        if (!decodeSelectedStreams(reader.Get(), dur100ns, &audioStreams[0], 1,
                                   stop_, &trk, observedDurSec)) {
            return {};
        }
        res.game = trk;
        res.mix = std::move(trk);
        res.mic = WaveformTrack{};
    } else if (audioCount == 2) {
        res.layout = AudioTrackLayout::DualGameMic;
        WaveformTrack trks[2]{};
        const DWORD ids[2] = {audioStreams[0], audioStreams[1]};
        if (!decodeSelectedStreams(reader.Get(), dur100ns, ids, 2, stop_, trks, observedDurSec)) {
            return {};
        }
        res.game = std::move(trks[0]);
        res.mic = std::move(trks[1]);
        res.mix = synthesizeMix(res.game, res.mic);
    } else {
        res.layout = AudioTrackLayout::TriplePro;
        WaveformTrack trks[2]{};
        const DWORD ids[2] = {audioStreams[1], audioStreams[2]};
        const bool dualOk = decodeSelectedStreams(reader.Get(), dur100ns, ids, 2,
                                                  stop_, trks, observedDurSec);
        if (stop_.load(std::memory_order_acquire)) return {};

        const bool bothSilent = (trks[0].maxPeak < 1e-6f && trks[1].maxPeak < 1e-6f);
        if (dualOk && !bothSilent) {
            res.game = std::move(trks[0]);
            res.mic = std::move(trks[1]);
            res.mix = synthesizeMix(res.game, res.mic);
        } else {
            reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
            PROPVARIANT pos{};
            PropVariantInit(&pos);
            pos.vt = VT_I8;
            pos.hVal.QuadPart = 0;
            const HRESULT hrSeek = reader->SetCurrentPosition(GUID_NULL, pos);
            PropVariantClear(&pos);

            ComPtr<IMFSourceReader> fbReader = reader;
            if (FAILED(hrSeek)) {
                fbReader.Reset();
                if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), attr.Get(), &fbReader)) || !fbReader) {
                    return {};
                }
                fbReader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
            }

            WaveformTrack mixTrk{};
            if (!decodeSelectedStreams(fbReader.Get(), dur100ns, &audioStreams[0], 1,
                                       stop_, &mixTrk, observedDurSec)) {
                return {};
            }
            res.mix = mixTrk;
            res.game = std::move(mixTrk);
            res.mic = WaveformTrack{};
        }
    }

    if (res.durationSec <= 0.0 && observedDurSec > 0.0) {
        res.durationSec = observedDurSec;
    }
    res.valid = true;
    return res;
}

} // namespace snapback
