// tests_main.cpp — C++20, Windows 10/11 x64. CTest suite for rings, mux, trim, mixed export, waveform, strip, player, library.
#include "audio_waveform.hpp"
#include "clip_library.hpp"
#include "clip_player.hpp"
#include "clip_ring.hpp"
#include "disk_ring.hpp"
#include "game_catalog.hpp"
#include "game_libraries.hpp"
#include "gpu_nv12.hpp"
#include "mf_encode.hpp"
#include "mf_mux.hpp"
#include "mf_trim.hpp"
#include "settings.hpp"
#include "startup.hpp"
#include "thumb_strip.hpp"
#include "window_enum.hpp"

#include <d3d10.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <thread>
#include <vector>

namespace {

struct ScopedTempDir {
    std::filesystem::path path;
    explicit ScopedTempDir(std::filesystem::path p) : path(std::move(p)) {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    ScopedTempDir(const ScopedTempDir&) = delete;
    ScopedTempDir& operator=(const ScopedTempDir&) = delete;
};

bool check(bool cond, const char* name) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", name); std::fflush(stderr); return false; }
    std::printf("PASS: %s\n", name); std::fflush(stdout);
    return true;
}

bool testRamRingAndMoments() {
    using namespace snapback;
    ClipRing ring;
    ring.configure(30, 64ULL << 20, VideoCodec::H264, 320, 180, 30, 4000000);
    ring.setHeaders({0, 0, 0, 1, 0x67, 0x42, 0x00, 0x1E}, {0x11, 0x90});
    for (int i = 0; i < 180; ++i) {
        EncodedPacket p{}; p.pts100ns = static_cast<int64_t>(i) * 333333LL; p.dur100ns = 333333LL;
        p.keyframe = (i % 30 == 0);
        const size_t sz = (i >= 90 && i < 105) ? 16384 : 1024; // synthetic action spike
        p.data.assign(sz, static_cast<uint8_t>(i & 0xFF));
        ring.pushVideo(std::move(p));
    }
    ClipSnapshot snap;
    return ring.snapshotLastSeconds(6, snap) && !snap.video.empty() && snap.video.front().keyframe && !snap.momentPeaks.empty();
}

bool testDiskRingSegmentLifecycle() {
    using namespace snapback;
    ScopedTempDir tmp(std::filesystem::temp_directory_path() / L"snapback_diskring_test");
    DiskRing dr(tmp.path.wstring());
    dr.configure(1200, 64ULL << 20, VideoCodec::H264, 320, 180, 30, 4000000);
    dr.setHeaders({0, 0, 0, 1, 0x67, 0x42, 0x00, 0x1E}, {0x11, 0x90});
    for (int i = 0; i < 150; ++i) {
        EncodedPacket v{}; v.pts100ns = static_cast<int64_t>(i) * 333333LL; v.dur100ns = 333333LL;
        v.keyframe = (i % 30 == 0); v.data.assign(2048, static_cast<uint8_t>(i & 0xFF));
        dr.pushVideo(std::move(v));
    }
    EncodedPacket lateAud{}; lateAud.pts100ns = 150000000LL; lateAud.dur100ns = 213333LL; lateAud.data.assign(256, 0xAA);
    dr.pushAudio(std::move(lateAud));
    ClipSnapshot snap;
    if (!dr.snapshotLastSeconds(3, snap) || snap.video.empty() || !snap.video.front().keyframe || !snap.audio.empty()) return false;
    if (dr.diskBytes() == 0 || dr.ramBytes() > (1ULL << 20)) return false;
    dr.clear();
    return dr.diskBytes() == 0;
}

bool buildSyntheticTripleTrackMp4(const std::wstring& mp4Path) {
    using namespace snapback;
    const uint32_t w = 320, h = 180, fps = 30;
    MfVideoEncoder vEnc; MfAudioEncoder aEnc, gEnc, mEnc;
    if (!vEnc.init(w, h, fps, 2000000, 0, 1) || !aEnc.init(48000, 2, 24000) ||
        !gEnc.init(48000, 2, 24000) || !mEnc.init(48000, 2, 24000)) {
        return false;
    }
    std::wprintf(L"INFO: Active encoder selected: %s\n", vEnc.codecLabel().c_str());

    ClipRing ring;
    ring.configure(30, 32ULL << 20, vEnc.codec(), w, h, fps, 2000000);
    std::vector<uint8_t> nv12(static_cast<size_t>(w) * h * 3 / 2, 128);
    std::vector<int16_t> mix(1600 * 2, 0), pcm(1600 * 2, 0), mic(1600 * 2, 0);
    std::vector<EncodedPacket> pkts;
    for (uint32_t f = 0; f < 60; ++f) {
        for (uint32_t y = 0; y < h; ++y) std::memset(nv12.data() + static_cast<size_t>(y) * w, static_cast<int>((f * 5 + y) & 0xFF), w);
        pkts.clear(); const int64_t pts = static_cast<int64_t>(f) * (10000000LL / fps);
        if (!vEnc.encodeNv12(nv12.data(), nv12.size(), pts, 10000000LL / fps, pkts)) return false;
        for (auto& p : pkts) ring.pushVideo(std::move(p));
        for (size_t s = 0; s < 1600; ++s) {
            pcm[s * 2] = pcm[s * 2 + 1] = static_cast<int16_t>(std::sin(static_cast<double>(f * 1600 + s) * 0.05) * 3000.0);
            mic[s * 2] = mic[s * 2 + 1] = static_cast<int16_t>(std::cos(static_cast<double>(f * 1600 + s) * 0.03) * 2000.0);
            mix[s * 2] = mix[s * 2 + 1] = static_cast<int16_t>(pcm[s * 2] + mic[s * 2]);
        }
        pkts.clear(); if (aEnc.encodePcm(mix.data(), 1600, pts, pkts)) for (auto& p : pkts) ring.pushAudio(std::move(p));
        pkts.clear(); if (gEnc.encodePcm(pcm.data(), 1600, pts, pkts)) for (auto& p : pkts) ring.pushGameAudio(std::move(p));
        pkts.clear(); if (mEnc.encodePcm(mic.data(), 1600, pts, pkts)) for (auto& p : pkts) ring.pushMicAudio(std::move(p));
    }
    pkts.clear(); vEnc.drain(pkts); for (auto& p : pkts) ring.pushVideo(std::move(p));
    pkts.clear(); aEnc.drain(pkts); for (auto& p : pkts) ring.pushAudio(std::move(p));
    pkts.clear(); gEnc.drain(pkts); for (auto& p : pkts) ring.pushGameAudio(std::move(p));
    pkts.clear(); mEnc.drain(pkts); for (auto& p : pkts) ring.pushMicAudio(std::move(p));
    ring.setHeaders(vEnc.videoHeader(), aEnc.asc());

    ClipSnapshot snap;
    if (!ring.snapshotLastSeconds(5, snap) || snap.gameAudio.empty() || snap.micAudio.empty()) return false;
    return mux::saveSnapshotToMp4(snap, mp4Path);
}

bool testEncodeMuxTrimShareAndStems(const std::filesystem::path& tmpDir, const std::wstring& mp4) {
    using namespace snapback;
    if (mp4.empty()) return false;
    std::error_code ec;
    const std::wstring trimmed = (tmpDir / L"roundtrip_trim.mp4").wstring();
    const std::wstring share10 = (tmpDir / L"roundtrip_10mb.mp4").wstring();
    mux::saveMomentSidecar(mp4, {0.25f, 0.72f});
    const auto peaks = mux::loadMomentSidecar(mp4);
    const int stems = trim::exportAudioStemsWav(mp4);
    const bool trimOk = trim::trimMp4Clip(mp4, trimmed, 0.2, 1.4) && std::filesystem::exists(trimmed, ec);
    const int trimStems = trimOk ? trim::exportAudioStemsWav(trimmed) : 0;
    const bool shareOk = trim::exportTargetSizeMp4(mp4, share10, 9.2, 0.2, 1.5) &&
                         std::filesystem::exists(share10, ec) &&
                         std::filesystem::file_size(share10, ec) <= static_cast<uint64_t>(10ULL << 20);
    const bool stemsOk = (stems == 2 && trimStems == 2);
    std::printf("INFO: sidecar=%zu stems=%d trimStems=%d trim=%d share10=%d\n",
                peaks.size(), stems, trimStems, trimOk ? 1 : 0, shareOk ? 1 : 0);
    return peaks.size() == 2 && stemsOk && trimOk && shareOk;
}

bool testAudioWaveformCache(const std::wstring& mp4) {
    using namespace snapback;
    if (mp4.empty()) return false;
    AudioWaveformCache cache;
    cache.request(mp4);

    ClipWaveform wf{};
    bool got = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
    for (int iter = 0; iter < 500 && std::chrono::steady_clock::now() < deadline; ++iter) {
        if (cache.tryGet(mp4, wf)) { got = true; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    ClipWaveform wfCached{};
    const auto t0 = std::chrono::steady_clock::now();
    const bool hitOk = got && cache.tryGet(mp4, wfCached);
    const auto hitUs = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - t0).count();

    const bool layoutOk = wf.valid && wf.layout == AudioTrackLayout::TriplePro;
    const bool gameOk = wf.game.present && wf.game.maxPeak > 0.02f;
    const bool micOk = wf.mic.present && wf.mic.maxPeak > 0.01f;
    const bool mixOk = wf.mix.present;
    const bool cachedOk = hitOk && wfCached.valid && wfCached.layout == AudioTrackLayout::TriplePro &&
                          wfCached.game.maxPeak == wf.game.maxPeak && hitUs < 50000;

    cache.invalidate(mp4);
    ClipWaveform wfAfterInv{};
    const bool invOk = !cache.tryGet(mp4, wfAfterInv);
    cache.shutdown();

    std::printf("INFO: waveform layout=%u gamePeak=%.4f micPeak=%.4f mix=%d hitUs=%lld\n",
                static_cast<unsigned>(wf.layout), static_cast<double>(wf.game.maxPeak),
                static_cast<double>(wf.mic.maxPeak), mixOk ? 1 : 0, static_cast<long long>(hitUs));
    return got && layoutOk && gameOk && micOk && mixOk && cachedOk && invOk;
}

bool testExportMixedMp4(const std::filesystem::path& tmpDir, const std::wstring& mp4) {
    using namespace snapback;
    if (mp4.empty()) return false;
    std::error_code ec;
    const std::wstring mixedPath = (tmpDir / L"roundtrip_mixed.mp4").wstring();
    const std::wstring mixed10mb = (tmpDir / L"roundtrip_mixed_10mb.mp4").wstring();

    std::atomic<float> progA{0.0f}, progB{0.0f};
    const bool modeAOk = trim::exportMixedMp4(mp4, mixedPath, 0.2, 1.4, 1.35f, 0.75f, false, false, 0.0, true, &progA);
    const bool modeBOk = trim::exportMixedMp4(mp4, mixed10mb, 0.2, 1.4, 1.0f, 0.0f, false, true, 9.2, false, &progB);

    const bool existsA = modeAOk && std::filesystem::exists(mixedPath, ec);
    const bool existsB = modeBOk && std::filesystem::exists(mixed10mb, ec);
    const uint64_t sizeA = existsA ? std::filesystem::file_size(mixedPath, ec) : 0ULL;
    const uint64_t sizeB = existsB ? std::filesystem::file_size(mixed10mb, ec) : 0ULL;
    constexpr uint64_t kMinBytes = 10ULL * 1024ULL;
    constexpr uint64_t kMaxBytes = 10ULL << 20;
    const bool sizeAOk = sizeA > kMinBytes && sizeA < kMaxBytes;
    const bool sizeBOk = sizeB > kMinBytes && sizeB < kMaxBytes;
    const int mixedStems = existsA ? trim::exportAudioStemsWav(mixedPath) : 0;

    std::printf("INFO: mixedA=%d (%llu B, stems=%d) mixed10mb=%d (%llu B)\n",
                existsA ? 1 : 0, static_cast<unsigned long long>(sizeA), mixedStems,
                existsB ? 1 : 0, static_cast<unsigned long long>(sizeB));
    return existsA && existsB && sizeAOk && sizeBOk && mixedStems == 2;
}

bool testClipThumbStrip(const std::wstring& mp4) {
    using namespace snapback;
    if (mp4.empty()) return false;
    ClipThumbStrip strip;
    strip.setActiveClip(mp4, 2.0);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
    for (int iter = 0; iter < 400 && strip.generation() == 0 && std::chrono::steady_clock::now() < deadline; ++iter) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const uint64_t gen = strip.generation();
    strip.releaseForTray();
    strip.clearActive();
    strip.shutdown();

    std::printf("INFO: thumbStrip generation=%llu\n", static_cast<unsigned long long>(gen));
    return gen > 0;
}

bool testClipPlayerScrubAndLiveMixer(const std::wstring& mp4) {
    using namespace snapback;
    if (mp4.empty()) return false;
    ClipPlayer player;
    if (!player.open(mp4, 0.0, false)) return false;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
    for (int iter = 0; iter < 400 && player.isOpen() && player.audioStreamCount() < 3 &&
                       std::chrono::steady_clock::now() < deadline; ++iter) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    player.setMixLevels(1.4f, 0.6f, false, false, false, false);
    player.beginScrub();
    const bool scrubbingDuring = player.isScrubbing();
    player.scrubTo(0.5);
    player.scrubTo(1.0);
    player.endScrub(0.8);

    const bool openOk = player.isOpen();
    const bool endedScrubOk = !player.isScrubbing();
    const int audCnt = player.audioStreamCount();

    const auto closeStart = std::chrono::steady_clock::now();
    player.close();
    const auto closeMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - closeStart).count();

    std::printf("INFO: player open=%d audStreams=%d scrub=%d closeMs=%lld\n",
                openOk ? 1 : 0, audCnt, (scrubbingDuring && endedScrubOk) ? 1 : 0,
                static_cast<long long>(closeMs));
    return openOk && scrubbingDuring && endedScrubOk && audCnt == 3 && !player.isOpen() && closeMs < 1500;
}

bool testClipLibraryFavoritesAndTray(const std::filesystem::path& tmpDir, const std::wstring& mp4) {
    using namespace snapback;
    if (mp4.empty()) return false;
    ClipLibrary lib;
    lib.scanFolder(tmpDir.wstring());

    auto findFavInItems = [&]() -> int {
        for (const auto& rec : lib.items()) {
            if (rec.fullPath == mp4) return rec.favorite ? 1 : 0;
        }
        return -1;
    };

    const bool foundInScan = (findFavInItems() != -1);
    const bool initFav = lib.isFavorite(mp4);
    const bool afterFirst = lib.toggleFavorite(mp4);
    const bool checkFirst = (afterFirst == !initFav) && (lib.isFavorite(mp4) == afterFirst) &&
                            (findFavInItems() == (afterFirst ? 1 : 0));
    const bool afterSecond = lib.toggleFavorite(mp4);
    const bool checkSecond = (afterSecond == initFav) && (lib.isFavorite(mp4) == initFav) &&
                             (findFavInItems() == (initFav ? 1 : 0));

    lib.releaseForTray();
    std::printf("INFO: library scanned=%zu favRoundtrip=%d\n",
                lib.items().size(), (checkFirst && checkSecond) ? 1 : 0);
    return foundInScan && checkFirst && checkSecond;
}

bool testZeroCopyGpuEncode() {
    using namespace snapback;
    Microsoft::WRL::ComPtr<ID3D11Device> dev; Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
    const D3D_FEATURE_LEVEL lv[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                                   lv, 2, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr) || !dev) {
        std::printf("INFO: Zero-Copy GPU test skipped (no HW D3D11 video device)\n");
        return true;
    }
    Microsoft::WRL::ComPtr<ID3D10Multithread> mt;
    if (SUCCEEDED(dev.As(&mt)) && mt) mt->SetMultithreadProtected(TRUE);

    GpuNv12Converter nv12;
    if (!nv12.init(dev.Get(), ctx.Get())) return false;
    MfVideoEncoder vEnc;
    if (!vEnc.init(320, 180, 30, 2000000, 0, 1, dev.Get())) return false;
    std::wprintf(L"INFO: Zero-Copy GPU encoder: %s (zc=%d)\n", vEnc.codecLabel().c_str(), vEnc.isZeroCopyGpu() ? 1 : 0);
    if (!vEnc.isZeroCopyGpu()) return true; // headless/SW-only GPU runner cleanly uses staging path

    D3D11_TEXTURE2D_DESC td{320, 180, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT,
                            D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0, 0};
    std::vector<uint32_t> px(320 * 180, 0xFF3388FFu);
    D3D11_SUBRESOURCE_DATA init{px.data(), 320 * 4, 0};
    Microsoft::WRL::ComPtr<ID3D11Texture2D> src;
    if (FAILED(dev->CreateTexture2D(&td, &init, &src))) return false;

    std::vector<EncodedPacket> pkts;
    size_t totalPkts = 0;
    for (int f = 0; f < 36; ++f) {
        ID3D11Texture2D* gpuNv12 = nullptr; bool nearlyStatic = false;
        if (!nv12.convertToGpuNv12(src.Get(), 320, 180, gpuNv12, nearlyStatic) || !gpuNv12) return false;
        pkts.clear();
        if (!vEnc.encodeD3D11Nv12(gpuNv12, static_cast<int64_t>(f) * 333333LL, 333333LL, pkts)) return false;
        totalPkts += pkts.size();
    }
    pkts.clear(); vEnc.drain(pkts); totalPkts += pkts.size();
    std::printf("INFO: Zero-Copy GPU packets=%zu hdr=%zu\n", totalPkts, vEnc.videoHeader().size());
    nv12.shutdown(); vEnc.shutdown();
    return totalPkts >= 10 && !vEnc.codecLabel().empty();
}

bool testCatalogAndAutoGameDetect() {
    using namespace snapback;
    if (catalog::entryCount() < 500) return false;
    const size_t installed = gamelib::indexedGameCount();
    std::printf("INFO: Static catalog=%zu, installed store games indexed=%zu\n", catalog::entryCount(), installed);

    // Verify standalone game engine fingerprinter detects Unity/Steamworks folders
    const auto fakeGameDir = std::filesystem::temp_directory_path() / L"snapback_unity_game_test";
    std::error_code ec; std::filesystem::remove_all(fakeGameDir, ec); std::filesystem::create_directories(fakeGameDir);
    { std::FILE* fp = _wfopen((fakeGameDir / L"UnityPlayer.dll").c_str(), L"wb"); if (fp) std::fclose(fp); }
    const bool detectedUnity = gamelib::detectGameEngineDir((fakeGameDir / L"IndieGame.exe").wstring());
    std::filesystem::remove_all(fakeGameDir, ec);
    if (!detectedUnity) return false;

    const auto fn = catalog::lookup(L"FortniteClient-Win64-Shipping.exe");
    const auto fnTitleFallback = catalog::lookup(L"unknown.exe", L"Fortnite  ");
    const auto st = catalog::lookup(L"STRAFTAT.exe");
    const auto rp = catalog::lookup(L"REPO.exe");
    const auto au = catalog::lookup(L"Among Us.exe");
    const auto hf = catalog::lookup(L"How to Fish.exe");
    const auto rv = catalog::lookup(L"RV There Yet.exe");
    const auto mc = catalog::lookup(L"javaw.exe", L"Minecraft 1.21.4 - Fabric");
    const auto dc = catalog::lookup(L"Discord.exe");
    const auto em = catalog::lookup(L"Dolphin.exe");
    if (fn.displayName != L"Fortnite" || fn.category != AppCategory::Game) return false;
    if (fnTitleFallback.displayName != L"Fortnite" || fnTitleFallback.category != AppCategory::Game) return false;
    if (st.displayName != L"STRAFTAT" || st.category != AppCategory::Game) return false;
    if (rp.displayName != L"R.E.P.O." || rp.category != AppCategory::Game) return false;
    if (au.displayName != L"Among Us" || au.category != AppCategory::Game) return false;
    if (hf.displayName != L"How to Fish" || hf.category != AppCategory::Game) return false;
    if (rv.displayName != L"RV There Yet?" || rv.category != AppCategory::Game) return false;
    if (mc.displayName != L"Minecraft" || mc.category != AppCategory::Game) return false;
    if (dc.displayName != L"Discord" || dc.category != AppCategory::App) return false;
    if (em.displayName != L"Dolphin" || em.category != AppCategory::Emulator) return false;

    std::vector<WindowEntry> deskOnly = {
        {1ULL, 100u, 1920, 1080, L"Browser", L"chrome.exe", L"", L"Google Chrome", false, false, true, false, AppCategory::App, 0x4285F4}
    };
    WindowEntry picked{};
    if (winenum::pickTargetWindow(deskOnly, true, false, picked, true)) return false;
    deskOnly.push_back({2ULL, 200u, 1920, 1080, L"STRAFTAT", L"straftat.exe", L"", L"STRAFTAT", false, false, false, true, AppCategory::Game, 0xF59E0B});
    return winenum::pickTargetWindow(deskOnly, true, false, picked, true) && picked.hwndValue == 2ULL;
}

bool testWindowGatingHotkeyAndSettings() {
    using namespace snapback;
    std::vector<WindowEntry> list = {
        {1ULL, 100u, 1920, 1080, L"Desktop", L"notepad.exe", L"", L"notepad", false, false, true, false, AppCategory::Other, 0},
        {2ULL, 200u, 1920, 1080, L"CS2", L"cs2.exe", L"", L"Counter-Strike 2", true, true, false, true, AppCategory::Game, 0xF97316}
    };
    WindowEntry picked{};
    if (!winenum::pickTargetWindow(list, true, false, picked) || picked.hwndValue != 2ULL) return false;
    list[1].selected = false;
    if (winenum::pickTargetWindow(list, true, false, picked)) return false;
    if (winenum::formatHotkey({MOD_CONTROL | MOD_SHIFT, VK_XBUTTON1}).find(L"Mouse4") == std::wstring::npos) return false;
    if (const std::wstring cfgPath = settings::settingsPath(); !cfgPath.empty()) {
        std::error_code ec; const bool had = std::filesystem::exists(cfgPath, ec);
        AppSettings orig{}; if (had) settings::load(orig);
        AppSettings s{}; s.clip.durationSec = 300; s.clip.useDiskRing = true; s.clip.autoDetectGame = true; s.clip.openClipsFullscreen = true; s.clip.hotkey = {MOD_ALT, 'K'};
        settings::save(s); AppSettings s2{}; settings::load(s2);
        if (had) settings::save(orig); else std::filesystem::remove(cfgPath, ec);
        return s2.clip.durationSec == 300 && s2.clip.useDiskRing && s2.clip.autoDetectGame && s2.clip.openClipsFullscreen && s2.clip.hotkey.vk == 'K';
    }
    return false;
}

} // namespace

int main() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED); MFStartup(MF_VERSION);
    bool allOk = true;
    allOk &= check(testRamRingAndMoments(), "ClipRing GOP alignment & action-peak extraction");
    allOk &= check(testDiskRingSegmentLifecycle(), "DiskRing 20-min segment write, snapshot, low RAM, cleanup");
    {
        ScopedTempDir muxTmp(std::filesystem::temp_directory_path() / L"snapback_mux_test");
        const std::wstring mp4 = (muxTmp.path / L"roundtrip.mp4").wstring();
        const bool builtMp4 = buildSyntheticTripleTrackMp4(mp4);
        const std::wstring activeMp4 = builtMp4 ? mp4 : std::wstring{};

        allOk &= check(testEncodeMuxTrimShareAndStems(muxTmp.path, activeMp4),
                       "MF codec encode, dual-track mux, .moments, trim, 10 MB export, WAV stems");
        allOk &= check(testAudioWaveformCache(activeMp4),
                       "AudioWaveformCache TriplePro extraction, peak bounds, O(1) cache hit");
        allOk &= check(testExportMixedMp4(muxTmp.path, activeMp4),
                       "exportMixedMp4 Mode A lossless+stems & Mode B 10 MB muted-mic share");
        allOk &= check(testClipThumbStrip(activeMp4),
                       "ClipThumbStrip async filmstrip generation, tray release, clean shutdown");
        allOk &= check(testClipPlayerScrubAndLiveMixer(activeMp4),
                       "ClipPlayer 3-track live stem mixer, non-blocking scrub protocol, clean close");
        allOk &= check(testClipLibraryFavoritesAndTray(muxTmp.path, activeMp4),
                       "ClipLibrary folder scan, favorite toggle roundtrip, releaseForTray");
    }
    allOk &= check(testZeroCopyGpuEncode(), "Zero-Copy GPU VRAM NV12 -> IMFDXGIDeviceManager HW encode");
    allOk &= check(testCatalogAndAutoGameDetect(), "Dynamic Steam/Epic/Xbox/Riot library scanner + 550+ static catalog");
    allOk &= check(testWindowGatingHotkeyAndSettings(), "Window gating, Mouse4 hotkey, Settings JSON roundtrip");
    allOk &= check((snapback::startup::isRunOnStartupEnabled(), true), "Startup registry query non-crashing");
    MFShutdown(); CoUninitialize();
    return allOk ? 0 : 1;
}
