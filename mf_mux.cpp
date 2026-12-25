// mf_mux.cpp — C++20, Windows 10/11 x64. H.264/HEVC/AV1 + dual AAC MP4 muxer and .moments sidecar IO.
#include "mf_mux.hpp"
#include "game_catalog.hpp"
#include "paths.hpp"
#include "theme.hpp"

#include <codecapi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <ctime>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

namespace snapback::mux {
namespace {

bool writePacketSample(IMFSinkWriter* writer, DWORD streamIdx, const EncodedPacket& pkt, int64_t pts, bool isVideo) {
    Microsoft::WRL::ComPtr<IMFMediaBuffer> mb;
    if (FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(pkt.data.size()), &mb))) return false;
    BYTE* dst = nullptr; if (FAILED(mb->Lock(&dst, nullptr, nullptr))) return false;
    std::memcpy(dst, pkt.data.data(), pkt.data.size()); mb->Unlock(); mb->SetCurrentLength(static_cast<DWORD>(pkt.data.size()));
    Microsoft::WRL::ComPtr<IMFSample> s; if (FAILED(MFCreateSample(&s))) return false;
    s->AddBuffer(mb.Get()); s->SetSampleTime(pts); s->SetSampleDuration(std::max<int64_t>(pkt.dur100ns, 10000LL));
    if (isVideo && pkt.keyframe) s->SetUINT32(MFSampleExtension_CleanPoint, 1);
    return SUCCEEDED(writer->WriteSample(streamIdx, s.Get()));
}

GUID subtypeFor(VideoCodec c) {
    return (c == VideoCodec::Av1) ? MFVideoFormat_AV1 : (c == VideoCodec::Hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264);
}

} // namespace

std::wstring buildClipFilePath(const ClipConfig& cfg, const std::wstring& gameExe, int durationSec) {
    namespace fs = std::filesystem;
    fs::path root = cfg.outputFolder.empty() ? fs::path(paths::defaultClipsRoot()) : fs::path(cfg.outputFolder);
    const auto cat = catalog::lookup(gameExe);
    const std::wstring cleanGame = theme::sanitizeFolderName(cat.displayName.empty() ? L"Game" : cat.displayName);
    std::time_t now = std::time(nullptr); std::tm tmLocal{}; localtime_s(&tmLocal, &now);
    wchar_t dateBuf[32]{}, timeBuf[32]{}; wcsftime(dateBuf, 32, L"%Y-%m-%d", &tmLocal); wcsftime(timeBuf, 32, L"%H-%M-%S", &tmLocal);
    fs::path dir = root;
    if (cfg.organizeByGame) dir /= cleanGame;
    if (cfg.organizeByDate) dir /= dateBuf;
    std::error_code ec; fs::create_directories(dir, ec);
    return (dir / (cleanGame + L"_" + dateBuf + L"_" + timeBuf + L"_" + std::to_wstring(durationSec) + L"s.mp4")).wstring();
}

void saveMomentSidecar(const std::wstring& mp4Path, const std::vector<float>& peaks) {
    if (mp4Path.empty() || peaks.empty()) return;
    std::ofstream ofs(mp4Path + L".moments", std::ios::trunc);
    if (!ofs) return;
    for (size_t i = 0; i < peaks.size(); ++i) { if (i) ofs << ","; ofs << peaks[i]; }
}

std::vector<float> loadMomentSidecar(const std::wstring& mp4Path) {
    std::vector<float> out;
    std::ifstream ifs(mp4Path + L".moments");
    if (!ifs) return out;
    std::string tok;
    while (std::getline(ifs, tok, ',')) {
        try { const float v = std::stof(tok); if (v >= 0.f && v <= 1.f) out.push_back(v); } catch (...) {}
    }
    return out;
}

bool saveSnapshotToMp4(const ClipSnapshot& snap, const std::wstring& outPath) {
    if (snap.video.empty() || snap.videoHeader.empty() || outPath.empty()) return false;
    std::error_code ec; std::filesystem::create_directories(std::filesystem::path(outPath).parent_path(), ec);
    Microsoft::WRL::ComPtr<IMFAttributes> attrs; MFCreateAttributes(&attrs, 1);
    attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    Microsoft::WRL::ComPtr<IMFSinkWriter> writer;
    if (FAILED(MFCreateSinkWriterFromURL(outPath.c_str(), nullptr, attrs.Get(), &writer))) return false;

    Microsoft::WRL::ComPtr<IMFMediaType> vidType; MFCreateMediaType(&vidType);
    vidType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); vidType->SetGUID(MF_MT_SUBTYPE, subtypeFor(snap.codec));
    vidType->SetUINT32(MF_MT_AVG_BITRATE, snap.bitrateBps); vidType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    vidType->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
    vidType->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
    vidType->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
    vidType->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
    if (snap.codec == VideoCodec::H264) vidType->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
    MFSetAttributeSize(vidType.Get(), MF_MT_FRAME_SIZE, snap.width, snap.height);
    MFSetAttributeRatio(vidType.Get(), MF_MT_FRAME_RATE, snap.fps, 1); MFSetAttributeRatio(vidType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    vidType->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, snap.videoHeader.data(), static_cast<UINT32>(snap.videoHeader.size()));

    DWORD vidIdx = 0;
    if (FAILED(writer->AddStream(vidType.Get(), &vidIdx)) || FAILED(writer->SetInputMediaType(vidIdx, vidType.Get(), nullptr))) return false;

    auto addAac = [&](DWORD& outIdx) -> bool {
        Microsoft::WRL::ComPtr<IMFMediaType> t; MFCreateMediaType(&t);
        t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); t->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16); t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2); t->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000);
        t->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);
        t->SetBlob(MF_MT_USER_DATA, snap.aacConfig.data(), static_cast<UINT32>(snap.aacConfig.size()));
        return SUCCEEDED(writer->AddStream(t.Get(), &outIdx)) && SUCCEEDED(writer->SetInputMediaType(outIdx, t.Get(), nullptr));
    };
    bool hasAud = !snap.audio.empty() && !snap.aacConfig.empty();
    bool hasGame = !snap.gameAudio.empty() && !snap.aacConfig.empty();
    bool hasMic = !snap.micAudio.empty() && !snap.aacConfig.empty();
    DWORD audIdx = 0, gameIdx = 0, micIdx = 0;
    if (hasAud && !addAac(audIdx)) hasAud = false;
    if (hasGame && !addAac(gameIdx)) hasGame = false;
    if (hasMic && !addAac(micIdx)) hasMic = false;
    if (FAILED(writer->BeginWriting())) return false;

    const int64_t basePts = snap.video.front().pts100ns;
    const int64_t vidEnd = std::max<int64_t>(0, snap.video.back().pts100ns - basePts + std::max<int64_t>(snap.video.back().dur100ns, 10000LL));
    size_t vi = 0, ai = 0, gi = 0, mi = 0;
    while (vi < snap.video.size() || (hasAud && ai < snap.audio.size()) || (hasGame && gi < snap.gameAudio.size()) || (hasMic && mi < snap.micAudio.size())) {
        while (hasAud && ai < snap.audio.size() && (snap.audio[ai].pts100ns - basePts) > vidEnd + 50000LL) ai = snap.audio.size();
        while (hasGame && gi < snap.gameAudio.size() && (snap.gameAudio[gi].pts100ns - basePts) > vidEnd + 50000LL) gi = snap.gameAudio.size();
        while (hasMic && mi < snap.micAudio.size() && (snap.micAudio[mi].pts100ns - basePts) > vidEnd + 50000LL) mi = snap.micAudio.size();
        const int64_t vP = (vi < snap.video.size()) ? std::max<int64_t>(0, snap.video[vi].pts100ns - basePts) : INT64_MAX;
        const int64_t aP = (hasAud && ai < snap.audio.size()) ? std::max<int64_t>(0, snap.audio[ai].pts100ns - basePts) : INT64_MAX;
        const int64_t gP = (hasGame && gi < snap.gameAudio.size()) ? std::max<int64_t>(0, snap.gameAudio[gi].pts100ns - basePts) : INT64_MAX;
        const int64_t mP = (hasMic && mi < snap.micAudio.size()) ? std::max<int64_t>(0, snap.micAudio[mi].pts100ns - basePts) : INT64_MAX;
        const int64_t mn = std::min({vP, aP, gP, mP});
        if (mn == INT64_MAX) break;
        if (vP == mn) writePacketSample(writer.Get(), vidIdx, snap.video[vi++], vP, true);
        else if (aP == mn) writePacketSample(writer.Get(), audIdx, snap.audio[ai++], aP, false);
        else if (gP == mn) writePacketSample(writer.Get(), gameIdx, snap.gameAudio[gi++], gP, false);
        else writePacketSample(writer.Get(), micIdx, snap.micAudio[mi++], mP, false);
    }
    const bool ok = SUCCEEDED(writer->Finalize());
    if (ok && !snap.momentPeaks.empty()) saveMomentSidecar(outPath, snap.momentPeaks);
    return ok;
}

void enforceStorageCap(const std::wstring& rootFolder, int maxGb) {
    if (maxGb <= 0 || rootFolder.empty()) return;
    namespace fs = std::filesystem; std::error_code ec; if (!fs::exists(rootFolder, ec)) return;
    struct FileItem { fs::path p; uint64_t sz; fs::file_time_type t; };
    std::vector<FileItem> files; uint64_t total = 0;
    for (fs::recursive_directory_iterator it(rootFolder, ec), end; it != end && !ec; it.increment(ec)) {
        if (!it->is_regular_file(ec) || it->path().extension() != L".mp4") continue;
        const uint64_t sz = it->file_size(ec); total += sz; files.push_back({it->path(), sz, it->last_write_time(ec)});
    }
    const uint64_t cap = static_cast<uint64_t>(maxGb) * 1024ULL * 1024ULL * 1024ULL;
    if (total <= cap) return;
    std::sort(files.begin(), files.end(), [](const FileItem& a, const FileItem& b) { return a.t < b.t; });
    for (const auto& f : files) {
        if (total <= cap) break;
        if (fs::remove(f.p, ec)) { fs::remove(f.p.wstring() + L".moments", ec); total -= f.sz; }
    }
}

} // namespace snapback::mux
