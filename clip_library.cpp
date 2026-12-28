// clip_library.cpp — C++20, Windows 10/11 x64. Off-thread MP4 probe, LRU thumbnails, persistent favorites, tray RAM release.
#include "clip_library.hpp"
#include "game_catalog.hpp"
#include "mf_mux.hpp"
#include "paths.hpp"
#include "theme.hpp"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>
#include <shlobj.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <set>

namespace snapback {
namespace {

constexpr size_t kMaxThumbQueue = 24;
constexpr size_t kMaxCpuThumbs = 32;
constexpr size_t kMaxFavLines = 65536;
constexpr size_t kMaxScannedFiles = 65536;

bool isMp4Ext(const std::filesystem::path& p) {
    std::wstring ext = p.extension().wstring();
    for (wchar_t& c : ext) c = static_cast<wchar_t>(std::towlower(c));
    return ext == L".mp4";
}

std::filesystem::path favoritesPath() {
    PWSTR appData = nullptr;
    std::filesystem::path base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) && appData) {
        base = appData;
        CoTaskMemFree(appData);
    } else {
        base = std::filesystem::current_path();
    }
    return base / paths::kAppDataDir / L"favorites.txt";
}

std::string toUtf8(const std::wstring& ws) {
    if (ws.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring fromUtf8(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

uint32_t readBe32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}
uint64_t readBe64(const uint8_t* p) {
    return (static_cast<uint64_t>(readBe32(p)) << 32) | static_cast<uint64_t>(readBe32(p + 4));
}

bool probeMp4Fast(const std::wstring& path, ClipRecord& rec) {
    std::ifstream f(std::filesystem::path(path), std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    const int64_t fileLen = static_cast<int64_t>(f.tellg());
    if (fileLen < 16) return false;

    // Walk top-level boxes skipping mdat in O(1) to locate moov
    int64_t pos = 0;
    std::vector<uint8_t> moov;
    for (int guard = 0; guard < 128 && pos + 8 <= fileLen; ++guard) {
        f.seekg(pos, std::ios::beg);
        uint8_t hdr[16]{};
        if (!f.read(reinterpret_cast<char*>(hdr), 8)) break;
        uint64_t sz = readBe32(hdr);
        const uint32_t fcc = readBe32(hdr + 4);
        uint64_t hdrLen = 8;
        if (sz == 1) {
            if (pos + 16 > fileLen || !f.read(reinterpret_cast<char*>(hdr + 8), 8)) break;
            sz = readBe64(hdr + 8);
            hdrLen = 16;
        } else if (sz == 0) {
            sz = static_cast<uint64_t>(fileLen - pos);
        }
        if (sz < hdrLen || pos + static_cast<int64_t>(sz) > fileLen) break;
        if (fcc == 0x6D6F6F76u) { // 'moov'
            const uint64_t pay = sz - hdrLen;
            if (pay > 16ULL * 1024ULL * 1024ULL) return false;
            moov.resize(static_cast<size_t>(pay));
            f.seekg(pos + static_cast<int64_t>(hdrLen), std::ios::beg);
            if (!f.read(reinterpret_cast<char*>(moov.data()), static_cast<std::streamsize>(pay))) return false;
            break;
        }
        pos += static_cast<int64_t>(sz);
    }
    if (moov.empty()) return false;

    auto nextBox = [](const uint8_t* base, size_t end, size_t& off, uint32_t& fcc, size_t& pStart, size_t& pEnd) -> bool {
        if (off + 8 > end) return false;
        uint64_t sz = readBe32(base + off);
        fcc = readBe32(base + off + 4);
        size_t hlen = 8;
        if (sz == 1) {
            if (off + 16 > end) return false;
            sz = readBe64(base + off + 8); hlen = 16;
        } else if (sz == 0) {
            sz = end - off;
        }
        if (sz < hlen || off + sz > end) return false;
        pStart = off + hlen; pEnd = off + static_cast<size_t>(sz); off = pEnd;
        return true;
    };

    double durSec = 0.0; uint32_t vidW = 0, vidH = 0; int audCnt = 0;
    size_t off = 0, pS = 0, pE = 0; uint32_t fcc = 0;
    for (int g = 0; g < 128 && nextBox(moov.data(), moov.size(), off, fcc, pS, pE); ++g) {
        const size_t len = pE - pS;
        if (fcc == 0x6D766864u && len >= 20) { // 'mvhd'
            const uint8_t ver = moov[pS];
            if (ver == 0) {
                const uint32_t ts = readBe32(&moov[pS + 12]), du = readBe32(&moov[pS + 16]);
                if (ts > 0) durSec = static_cast<double>(du) / ts;
            } else if (ver == 1 && len >= 32) {
                const uint32_t ts = readBe32(&moov[pS + 20]); const uint64_t du = readBe64(&moov[pS + 24]);
                if (ts > 0) durSec = static_cast<double>(du) / ts;
            }
        } else if (fcc == 0x7472616Bu) { // 'trak'
            uint32_t tw = 0, th = 0, handler = 0;
            size_t toff = pS, ts = 0, te = 0; uint32_t tfcc = 0;
            for (int tg = 0; tg < 64 && nextBox(moov.data(), pE, toff, tfcc, ts, te); ++tg) {
                const size_t tlen = te - ts;
                if (tfcc == 0x746B6864u && tlen >= 84) { // 'tkhd'
                    const uint8_t ver = moov[ts];
                    if (ver == 0) { tw = readBe32(&moov[ts + 76]) >> 16; th = readBe32(&moov[ts + 80]) >> 16; }
                    else if (ver == 1 && tlen >= 96) { tw = readBe32(&moov[ts + 88]) >> 16; th = readBe32(&moov[ts + 92]) >> 16; }
                } else if (tfcc == 0x6D646961u) { // 'mdia'
                    size_t moff = ts, ms = 0, me = 0; uint32_t mfcc = 0;
                    for (int mg = 0; mg < 32 && nextBox(moov.data(), te, moff, mfcc, ms, me); ++mg) {
                        if (mfcc == 0x68646C72u && (me - ms) >= 12) { handler = readBe32(&moov[ms + 8]); break; }
                    }
                }
            }
            if (handler == 0x76696465u && vidW == 0 && tw > 0 && th > 0) { vidW = tw; vidH = th; }
            else if (handler == 0x736F756Eu) ++audCnt;
        }
    }
    if (durSec <= 0.0 || vidW == 0 || vidH == 0) return false;
    rec.durationSec = durSec; rec.width = vidW; rec.height = vidH; rec.audioTracks = audCnt;
    rec.momentPeaks = mux::loadMomentSidecar(path);
    return true;
}

} // namespace

ClipLibrary::ClipLibrary() {
    loadFavorites();
    worker_ = std::thread(&ClipLibrary::workerMain, this);
}

ClipLibrary::~ClipLibrary() {
    stop_.store(true);
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

void ClipLibrary::loadFavorites() {
    std::unordered_set<std::wstring> loaded;
    std::ifstream ifs(favoritesPath(), std::ios::binary);
    if (ifs) {
        std::string line;
        for (size_t count = 0; count < kMaxFavLines && std::getline(ifs, line); ++count) {
            if (count == 0 && line.size() >= 3 &&
                static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB &&
                static_cast<unsigned char>(line[2]) == 0xBF) {
                line.erase(0, 3);
            }
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
            if (line.empty()) continue;
            std::wstring wp = fromUtf8(line);
            if (!wp.empty()) loaded.insert(std::move(wp));
        }
    }
    std::lock_guard<std::mutex> lk(mtx_);
    favorites_ = std::move(loaded);
}

void ClipLibrary::saveFavorites() const {
    std::vector<std::wstring> snapshot;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        snapshot.reserve(favorites_.size());
        for (const auto& p : favorites_) snapshot.push_back(p);
    }
    std::sort(snapshot.begin(), snapshot.end());
    const std::filesystem::path outPath = favoritesPath();
    std::error_code ec;
    std::filesystem::create_directories(outPath.parent_path(), ec);
    std::ofstream ofs(outPath, std::ios::binary | std::ios::trunc);
    if (!ofs) return;
    for (const auto& p : snapshot) {
        const std::string utf8 = toUtf8(p);
        if (!utf8.empty()) ofs << utf8 << '\n';
    }
}

bool ClipLibrary::toggleFavorite(const std::wstring& fullPath) {
    if (fullPath.empty()) return false;
    bool nowFav = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (auto it = favorites_.find(fullPath); it != favorites_.end()) {
            favorites_.erase(it);
            nowFav = false;
        } else {
            favorites_.insert(fullPath);
            nowFav = true;
        }
        if (auto mit = metaCache_.find(fullPath); mit != metaCache_.end()) {
            mit->second.favorite = nowFav;
        }
    }
    for (auto& rec : items_) {
        if (rec.fullPath == fullPath) rec.favorite = nowFav;
    }
    saveFavorites();
    ++version_;
    return nowFav;
}

bool ClipLibrary::isFavorite(const std::wstring& fullPath) const {
    if (fullPath.empty()) return false;
    std::lock_guard<std::mutex> lk(mtx_);
    return favorites_.count(fullPath) > 0;
}

bool ClipLibrary::probeMp4(const std::wstring& path, ClipRecord& rec) {
    if (probeMp4Fast(path, rec)) return true;
    Microsoft::WRL::ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader))) return false;
    PROPVARIANT var{};
    if (SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &var))) {
        ULONGLONG d100 = 0; PropVariantToUInt64(var, &d100); PropVariantClear(&var);
        rec.durationSec = static_cast<double>(d100) / 10000000.0;
    }
    int audCnt = 0;
    for (DWORD i = 0; i < 8; ++i) {
        Microsoft::WRL::ComPtr<IMFMediaType> mt;
        if (FAILED(reader->GetNativeMediaType(i, 0, &mt))) break;
        GUID maj{};
        if (SUCCEEDED(mt->GetMajorType(&maj))) {
            if (maj == MFMediaType_Video && rec.width == 0) MFGetAttributeSize(mt.Get(), MF_MT_FRAME_SIZE, &rec.width, &rec.height);
            else if (maj == MFMediaType_Audio) ++audCnt;
        }
    }
    rec.audioTracks = audCnt;
    rec.momentPeaks = mux::loadMomentSidecar(path);
    return true;
}

void ClipLibrary::runScanInternal(const std::wstring& rootFolder, std::vector<ClipRecord>& outItems, std::vector<std::wstring>& outGames) {
    namespace fs = std::filesystem;
    outItems.clear(); outGames = {L"All"};
    std::set<std::wstring> gSet; std::unordered_set<std::wstring> alive; std::error_code ec;
    if (rootFolder.empty() || !fs::exists(rootFolder, ec)) return;

    const fs::path rootPath(rootFolder);
    size_t visited = 0;
    for (fs::recursive_directory_iterator it(rootPath, ec), end; it != end && !ec && visited < kMaxScannedFiles; it.increment(ec), ++visited) {
        if (stop_.load()) return;
        if (!it->is_regular_file(ec) || !isMp4Ext(it->path())) continue;
        const std::wstring fp = it->path().wstring();
        const uint64_t sz = it->file_size(ec);
        const auto ftime = it->last_write_time(ec);
        const int64_t epoch = static_cast<int64_t>(ftime.time_since_epoch().count());
        alive.insert(fp);

        ClipRecord rec{};
        bool cached = false;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (auto cit = metaCache_.find(fp); cit != metaCache_.end() && cit->second.sizeBytes == sz && cit->second.mtimeEpoch == epoch) {
                rec = cit->second; cached = true;
            }
        }
        if (!cached) {
            rec.fullPath = fp; rec.fileName = it->path().filename().wstring(); rec.sizeBytes = sz; rec.mtimeEpoch = epoch;
            fs::path rel = fs::relative(it->path(), rootPath, ec);
            auto rit = rel.begin();
            rec.gameFolder = (rit != rel.end() && std::next(rit) != rel.end()) ? rit->wstring() : L"General";
            const auto cat = catalog::lookupByLabel(rec.gameFolder);
            rec.displayGame = cat.displayName;
            rec.brandRgb = cat.brandRgb;
            const auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                ftime - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
            const std::time_t tt = std::chrono::system_clock::to_time_t(sctp);
            std::tm tmv{}; localtime_s(&tmv, &tt);
            wchar_t dbuf[32]{}; wcsftime(dbuf, 32, L"%b %d %H:%M", &tmv);
            rec.dateLabel = dbuf;
            probeMp4(fp, rec);
            rec.durLabel = theme::fmtDuration(rec.durationSec);
            rec.sizeLabel = theme::fmtBytes(rec.sizeBytes);
            rec.metaLabel = rec.height > 0
                ? (rec.dateLabel + L" \u00B7 " + std::to_wstring(rec.height) + L"p")
                : rec.dateLabel;
            std::lock_guard<std::mutex> lk(mtx_);
            metaCache_[fp] = rec;
        }
        gSet.insert(rec.displayGame.empty() ? rec.gameFolder : rec.displayGame);
        outItems.push_back(std::move(rec));
    }
    for (const auto& g : gSet) outGames.push_back(g);
    std::sort(outItems.begin(), outItems.end(), [](const ClipRecord& a, const ClipRecord& b) { return a.mtimeEpoch > b.mtimeEpoch; });

    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& rec : outItems) {
        rec.favorite = (favorites_.count(rec.fullPath) > 0);
    }
    for (auto it = metaCache_.begin(); it != metaCache_.end();) {
        if (!alive.count(it->first)) it = metaCache_.erase(it);
        else ++it;
    }
}

void ClipLibrary::scanFolder(const std::wstring& rootFolder) {
    runScanInternal(rootFolder, items_, games_);
    ++version_;
}

void ClipLibrary::scanFolderAsync(const std::wstring& rootFolder) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        pendingScanRoot_ = rootFolder;
        hasPendingScan_ = true;
    }
    cv_.notify_one();
}

bool ClipLibrary::pollUpdates() {
    bool changed = anyDirty_.exchange(false, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lk(mtx_);
    if (scanResultReady_) {
        items_ = std::move(stagedItems_);
        games_ = std::move(stagedGames_);
        for (auto& rec : items_) {
            rec.favorite = (favorites_.count(rec.fullPath) > 0);
        }
        scanResultReady_ = false;
        ++version_;
        changed = true;
    }
    return changed;
}

ClipLibrary::CpuThumb ClipLibrary::decodeThumbCpu(const std::wstring& fullPath, double durHint) {
    // Software decode for single IDR frame 0: ~10ms & ~6MB vs ~400ms & ~200MB DXVA HW decoder init per clip
    Microsoft::WRL::ComPtr<IMFAttributes> attr; MFCreateAttributes(&attr, 1);
    attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    Microsoft::WRL::ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(fullPath.c_str(), attr.Get(), &reader))) return {};

    Microsoft::WRL::ComPtr<IMFMediaType> rgb; MFCreateMediaType(&rgb);
    rgb->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); rgb->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (FAILED(reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, rgb.Get()))) return {};
    Microsoft::WRL::ComPtr<IMFMediaType> mt;
    reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &mt);
    UINT32 w = 0, h = 0; MFGetAttributeSize(mt.Get(), MF_MT_FRAME_SIZE, &w, &h);
    LONG stride = static_cast<LONG>(w) * 4;
    if (mt) { UINT32 sTmp = 0; if (SUCCEEDED(mt->GetUINT32(MF_MT_DEFAULT_STRIDE, &sTmp))) stride = static_cast<LONG>(sTmp); }
    if (w < 16 || h < 16) return {};

    // Decode straight from IDR frame 0 (20x faster than mid-GOP seeking); advance only if pure black
    (void)durHint;
    for (int tries = 0; tries < 8 && !stop_.load(); ++tries) {
        DWORD fl = 0; LONGLONG ts = 0; Microsoft::WRL::ComPtr<IMFSample> samp;
        if (FAILED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &fl, &ts, &samp)) || !samp) break;
        Microsoft::WRL::ComPtr<IMFMediaBuffer> buf;
        if (SUCCEEDED(samp->ConvertToContiguousBuffer(&buf))) {
            BYTE* ptr = nullptr; DWORD len = 0;
            const uint32_t absPitch = static_cast<uint32_t>(std::abs(stride)) ? static_cast<uint32_t>(std::abs(stride)) : w * 4;
            if (SUCCEEDED(buf->Lock(&ptr, nullptr, &len))) {
                const uint64_t needBytes = static_cast<uint64_t>(absPitch) * h;
                if (ptr && len >= needBytes) {
                    const bool flipY = (stride < 0);
                    auto rowPtr = [&](uint32_t y) -> const uint8_t* {
                        const uint32_t sy = flipY ? (h - 1 - y) : y;
                        return ptr + static_cast<size_t>(sy) * absPitch;
                    };
                    uint64_t lumaSum = 0;
                    for (uint32_t s = 0; s < 32; ++s) {
                        const uint8_t* px = rowPtr((s * h) / 32) + ((s * 7) % w) * 4;
                        lumaSum += px[0] + px[1] + px[2];
                    }
                    if (lumaSum < 384 && tries < 5) { buf->Unlock(); continue; }
                    constexpr uint32_t tw = 320, th = 180;
                    CpuThumb ct{tw, th, std::vector<uint8_t>(tw * th * 4)};
                    // Fast 2x2 supersampled box filter for crisp non-aliased thumbnails
                    for (uint32_t y = 0; y < th; ++y) {
                        const uint32_t sy0 = (y * h) / th;
                        const uint32_t sy1 = std::min(h - 1, sy0 + std::max(1u, h / (th * 2)));
                        const uint8_t* r0 = rowPtr(sy0);
                        const uint8_t* r1 = rowPtr(sy1);
                        for (uint32_t x = 0; x < tw; ++x) {
                            const uint32_t sx0 = (x * w) / tw;
                            const uint32_t sx1 = std::min(w - 1, sx0 + std::max(1u, w / (tw * 2)));
                            const uint8_t* p00 = r0 + sx0 * 4; const uint8_t* p01 = r0 + sx1 * 4;
                            const uint8_t* p10 = r1 + sx0 * 4; const uint8_t* p11 = r1 + sx1 * 4;
                            uint8_t* dst = &ct.bgra[(y * tw + x) * 4];
                            dst[0] = static_cast<uint8_t>((p00[0] + p01[0] + p10[0] + p11[0]) >> 2);
                            dst[1] = static_cast<uint8_t>((p00[1] + p01[1] + p10[1] + p11[1]) >> 2);
                            dst[2] = static_cast<uint8_t>((p00[2] + p01[2] + p10[2] + p11[2]) >> 2);
                            dst[3] = 255;
                        }
                    }
                    buf->Unlock();
                    return ct;
                }
                buf->Unlock();
            }
        }
    }
    return {};
}

void ClipLibrary::workerMain() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    while (!stop_.load()) {
        std::wstring scanRoot;
        bool doScan = false;
        std::pair<std::wstring, double> thumbJob{};
        bool doThumb = false;
        {
            std::unique_lock<std::mutex> lk(mtx_);
            cv_.wait(lk, [&]() { return stop_.load() || hasPendingScan_ || !thumbQueue_.empty(); });
            if (stop_.load()) break;
            if (hasPendingScan_) { scanRoot = pendingScanRoot_; hasPendingScan_ = false; doScan = true; }
            else if (!thumbQueue_.empty()) { thumbJob = std::move(thumbQueue_.front()); thumbQueue_.pop_front(); doThumb = true; }
        }
        if (doScan) {
            std::vector<ClipRecord> items; std::vector<std::wstring> games;
            runScanInternal(scanRoot, items, games);
            {
                std::lock_guard<std::mutex> lk(mtx_);
                stagedItems_ = std::move(items); stagedGames_ = std::move(games); scanResultReady_ = true;
            }
            anyDirty_.store(true, std::memory_order_relaxed);
        } else if (doThumb) {
            CpuThumb ct = decodeThumbCpu(thumbJob.first, thumbJob.second);
            {
                std::lock_guard<std::mutex> lk(mtx_);
                if (!ct.bgra.empty()) {
                    while (cpuThumbs_.size() >= kMaxCpuThumbs) {
                        cpuThumbs_.erase(cpuThumbs_.begin());
                    }
                    cpuThumbs_[thumbJob.first] = std::move(ct);
                }
                thumbQueued_.erase(thumbJob.first);
            }
            if (!ct.bgra.empty()) anyDirty_.store(true, std::memory_order_relaxed);
        }
    }
    CoUninitialize();
}

ID2D1Bitmap1* ClipLibrary::getOrLoadThumb(ID2D1DeviceContext* dc, const std::wstring& fullPath) {
    if (!dc || fullPath.empty()) return nullptr;
    if (auto it = gpuThumbs_.find(fullPath); it != gpuThumbs_.end()) {
        if (it->second.lruIt != gpuLru_.begin()) {
            gpuLru_.splice(gpuLru_.begin(), gpuLru_, it->second.lruIt);
        }
        return it->second.bmp.Get();
    }

    CpuThumb ready{};
    bool haveCpu = false;
    bool deferredUpload = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (auto cit = cpuThumbs_.find(fullPath); cit != cpuThumbs_.end()) {
            if (uploadsThisFrame_ < 3) {
                ready = std::move(cit->second);
                cpuThumbs_.erase(cit);
                haveCpu = true;
            } else {
                deferredUpload = true;
            }
        } else if (thumbQueued_.insert(fullPath).second) {
            double dur = 0.0;
            if (auto mit = metaCache_.find(fullPath); mit != metaCache_.end()) dur = mit->second.durationSec;
            thumbQueue_.push_front({fullPath, dur});
            while (thumbQueue_.size() > kMaxThumbQueue) {
                thumbQueued_.erase(thumbQueue_.back().first);
                thumbQueue_.pop_back();
            }
            cv_.notify_one();
        }
    }
    if (deferredUpload) {
        anyDirty_.store(true, std::memory_order_relaxed);
        return nullptr;
    }
    if (!haveCpu || ready.bgra.empty()) return nullptr;
    ++uploadsThisFrame_;

    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bmp;
    const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
    if (FAILED(dc->CreateBitmap(D2D1::SizeU(ready.w, ready.h), ready.bgra.data(), ready.w * 4, &bp, &bmp)) || !bmp) {
        return nullptr;
    }

    while (gpuThumbs_.size() >= kMaxGpuThumbs && !gpuLru_.empty()) {
        gpuThumbs_.erase(gpuLru_.back());
        gpuLru_.pop_back();
    }
    gpuLru_.push_front(fullPath);
    auto [insIt, inserted] = gpuThumbs_.emplace(fullPath, GpuThumbEntry{bmp, gpuLru_.begin()});
    (void)inserted;
    return insIt->second.bmp.Get();
}

void ClipLibrary::clearThumbs() {
    gpuThumbs_.clear();
    gpuLru_.clear();
    uploadsThisFrame_ = 0;
}

void ClipLibrary::releaseForTray() {
    std::unordered_map<std::wstring, GpuThumbEntry>{}.swap(gpuThumbs_);
    gpuLru_.clear();
    uploadsThisFrame_ = 0;
    std::lock_guard<std::mutex> lk(mtx_);
    std::unordered_map<std::wstring, CpuThumb>{}.swap(cpuThumbs_);
    std::deque<std::pair<std::wstring, double>>{}.swap(thumbQueue_);
    std::unordered_set<std::wstring>{}.swap(thumbQueued_);
    std::vector<ClipRecord>{}.swap(stagedItems_);
    std::vector<std::wstring>{}.swap(stagedGames_);
    scanResultReady_ = false;
}

bool ClipLibrary::deleteClip(const std::wstring& fullPath) {
    std::error_code ec;
    const bool ok = std::filesystem::remove(fullPath, ec);
    std::filesystem::remove(fullPath + L".moments", ec);
    if (ok) {
        if (auto it = gpuThumbs_.find(fullPath); it != gpuThumbs_.end()) {
            gpuLru_.erase(it->second.lruIt);
            gpuThumbs_.erase(it);
        }
        bool favRemoved = false;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            cpuThumbs_.erase(fullPath);
            metaCache_.erase(fullPath);
            favRemoved = (favorites_.erase(fullPath) > 0);
        }
        if (favRemoved) saveFavorites();
    }
    return ok;
}

} // namespace snapback
