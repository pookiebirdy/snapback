// clip_library.cpp — C++20, Windows 10/11 x64. Recursive .mp4 scanner, track-count & moment loader, D2D thumbs.
#include "clip_library.hpp"
#include "mf_mux.hpp"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <set>

namespace snapback {

bool ClipLibrary::probeMp4(const std::wstring& path, ClipRecord& rec) {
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

void ClipLibrary::scanFolder(const std::wstring& rootFolder) {
    namespace fs = std::filesystem;
    items_.clear(); games_ = {L"All"};
    std::set<std::wstring> gSet; std::error_code ec;
    if (rootFolder.empty() || !fs::exists(rootFolder, ec)) return;

    const fs::path rootPath(rootFolder);
    for (fs::recursive_directory_iterator it(rootPath, ec), end; it != end && !ec; it.increment(ec)) {
        if (!it->is_regular_file(ec) || it->path().extension() != L".mp4") continue;
        const std::wstring fp = it->path().wstring();
        const uint64_t sz = it->file_size(ec);
        const auto ftime = it->last_write_time(ec);
        const int64_t epoch = static_cast<int64_t>(ftime.time_since_epoch().count());

        ClipRecord rec{};
        if (auto cit = metaCache_.find(fp); cit != metaCache_.end() && cit->second.sizeBytes == sz && cit->second.mtimeEpoch == epoch) {
            rec = cit->second;
        } else {
            rec.fullPath = fp; rec.fileName = it->path().filename().wstring(); rec.sizeBytes = sz; rec.mtimeEpoch = epoch;
            fs::path rel = fs::relative(it->path(), rootPath, ec);
            auto rit = rel.begin();
            rec.gameFolder = (rit != rel.end() && std::next(rit) != rel.end()) ? rit->wstring() : L"General";
            const auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                ftime - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
            const std::time_t tt = std::chrono::system_clock::to_time_t(sctp);
            std::tm tmv{}; localtime_s(&tmv, &tt);
            wchar_t dbuf[32]{}; wcsftime(dbuf, 32, L"%b %d %H:%M", &tmv);
            rec.dateLabel = dbuf;
            probeMp4(fp, rec);
            metaCache_[fp] = rec;
        }
        gSet.insert(rec.gameFolder);
        items_.push_back(std::move(rec));
    }
    for (const auto& g : gSet) games_.push_back(g);
    std::sort(items_.begin(), items_.end(), [](const ClipRecord& a, const ClipRecord& b) { return a.mtimeEpoch > b.mtimeEpoch; });
}

ID2D1Bitmap1* ClipLibrary::getOrLoadThumb(ID2D1DeviceContext* dc, const std::wstring& fullPath) {
    if (!dc || fullPath.empty()) return nullptr;
    if (auto it = thumbs_.find(fullPath); it != thumbs_.end()) return it->second.Get();
    if (thumbExtractedThisFrame_) return nullptr;
    thumbExtractedThisFrame_ = true;

    Microsoft::WRL::ComPtr<IMFAttributes> attr; MFCreateAttributes(&attr, 1);
    attr->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    Microsoft::WRL::ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(fullPath.c_str(), attr.Get(), &reader))) { thumbs_[fullPath] = nullptr; return nullptr; }

    Microsoft::WRL::ComPtr<IMFMediaType> rgb; MFCreateMediaType(&rgb);
    rgb->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); rgb->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (FAILED(reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, rgb.Get()))) {
        thumbs_[fullPath] = nullptr; return nullptr;
    }
    Microsoft::WRL::ComPtr<IMFMediaType> mt;
    reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &mt);
    UINT32 w = 0, h = 0; MFGetAttributeSize(mt.Get(), MF_MT_FRAME_SIZE, &w, &h);
    LONG stride = static_cast<LONG>(w) * 4;
    if (mt) { UINT32 sTmp = 0; if (SUCCEEDED(mt->GetUINT32(MF_MT_DEFAULT_STRIDE, &sTmp))) stride = static_cast<LONG>(sTmp); }

    LONGLONG seekPos = 10000000LL;
    if (auto cit = metaCache_.find(fullPath); cit != metaCache_.end() && cit->second.durationSec < 1.5) seekPos = 0LL;
    PROPVARIANT seek{}; InitPropVariantFromInt64(seekPos, &seek);
    reader->SetCurrentPosition(GUID_NULL, seek); PropVariantClear(&seek);

    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bmp;
    for (int tries = 0; tries < 12; ++tries) {
        DWORD fl = 0; LONGLONG ts = 0; Microsoft::WRL::ComPtr<IMFSample> samp;
        if (FAILED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &fl, &ts, &samp)) || !samp) break;
        Microsoft::WRL::ComPtr<IMFMediaBuffer> buf;
        if (SUCCEEDED(samp->ConvertToContiguousBuffer(&buf))) {
            BYTE* ptr = nullptr; DWORD len = 0;
            if (SUCCEEDED(buf->Lock(&ptr, nullptr, &len)) && len >= w * h * 4 && w > 0 && h > 0) {
                const UINT32 pitch = static_cast<UINT32>(std::abs(stride)) ? static_cast<UINT32>(std::abs(stride)) : w * 4;
                uint64_t lumaSum = 0;
                for (uint32_t s = 0; s < 32; ++s) {
                    const uint8_t* px = ptr + static_cast<size_t>((s * h) / 32) * pitch + ((s * 7) % w) * 4;
                    lumaSum += px[0] + px[1] + px[2];
                }
                if (lumaSum < 384 && tries < 6) { buf->Unlock(); continue; }
                const uint32_t tw = 160, th = 90; std::vector<uint8_t> thumbBuf(tw * th * 4);
                for (uint32_t y = 0; y < th; ++y) {
                    const uint8_t* srcRow = ptr + static_cast<size_t>((y * h) / th) * pitch;
                    for (uint32_t x = 0; x < tw; ++x) std::memcpy(&thumbBuf[(y * tw + x) * 4], &srcRow[((x * w) / tw) * 4], 4);
                }
                const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
                    D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
                dc->CreateBitmap(D2D1::SizeU(tw, th), thumbBuf.data(), tw * 4, &bp, &bmp);
                buf->Unlock();
                break;
            }
        }
    }
    thumbs_[fullPath] = bmp;
    return bmp.Get();
}

void ClipLibrary::clearThumbs() { thumbs_.clear(); }

bool ClipLibrary::deleteClip(const std::wstring& fullPath) {
    std::error_code ec;
    const bool ok = std::filesystem::remove(fullPath, ec);
    std::filesystem::remove(fullPath + L".moments", ec);
    if (ok) { thumbs_.erase(fullPath); metaCache_.erase(fullPath); }
    return ok;
}

} // namespace snapback
