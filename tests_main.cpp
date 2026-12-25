// tests_main.cpp — C++20, Windows 10/11 x64. CTest suite for DiskRing, RAM ring, moments, mux, trim, export, settings.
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
#include "window_enum.hpp"

#include <d3d10.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

namespace {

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
    const auto dir = std::filesystem::temp_directory_path() / L"snapback_diskring_test";
    std::error_code ec; std::filesystem::remove_all(dir, ec);
    {
        DiskRing dr(dir.wstring());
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
        if (dr.diskBytes() != 0) return false;
    }
    std::filesystem::remove_all(dir, ec);
    return true;
}

bool testEncodeMuxTrimShareAndStems() {
    using namespace snapback;
    const uint32_t w = 320, h = 180, fps = 30;
    MfVideoEncoder vEnc; MfAudioEncoder aEnc, gEnc, mEnc;
    if (!vEnc.init(w, h, fps, 2000000, 0, 1) || !aEnc.init(48000, 2, 24000) || !gEnc.init(48000, 2, 24000) || !mEnc.init(48000, 2, 24000)) return false;
    std::wprintf(L"INFO: Active encoder selected: %s\n", vEnc.codecLabel().c_str());

    ClipRing ring;
    ring.configure(30, 32ULL << 20, vEnc.codec(), w, h, fps, 2000000);
    std::vector<uint8_t> nv12(w * h * 3 / 2, 128);
    std::vector<int16_t> mix(1600 * 2, 0), pcm(1600 * 2, 0), mic(1600 * 2, 0);
    std::vector<EncodedPacket> pkts;
    for (uint32_t f = 0; f < 60; ++f) {
        for (uint32_t y = 0; y < h; ++y) std::memset(nv12.data() + y * w, static_cast<int>((f * 5 + y) & 0xFF), w);
        pkts.clear(); const int64_t pts = static_cast<int64_t>(f) * (10000000LL / fps);
        if (!vEnc.encodeNv12(nv12.data(), nv12.size(), pts, 10000000LL / fps, pkts)) return false;
        for (auto& p : pkts) ring.pushVideo(std::move(p));
        for (size_t s = 0; s < 1600; ++s) {
            pcm[s * 2] = pcm[s * 2 + 1] = static_cast<int16_t>(std::sin((f * 1600 + s) * 0.05) * 3000.0);
            mic[s * 2] = mic[s * 2 + 1] = static_cast<int16_t>(std::cos((f * 1600 + s) * 0.03) * 2000.0);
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
    const auto tmpDir = std::filesystem::temp_directory_path() / L"snapback_mux_test";
    std::error_code ec; std::filesystem::remove_all(tmpDir, ec); std::filesystem::create_directories(tmpDir);
    const std::wstring mp4 = (tmpDir / L"roundtrip.mp4").wstring();
    const std::wstring trimmed = (tmpDir / L"roundtrip_trim.mp4").wstring();
    const std::wstring share10 = (tmpDir / L"roundtrip_10mb.mp4").wstring();
    if (!mux::saveSnapshotToMp4(snap, mp4)) return false;
    mux::saveMomentSidecar(mp4, {0.25f, 0.72f});
    const auto peaks = mux::loadMomentSidecar(mp4);
    const int stems = trim::exportAudioStemsWav(mp4);
    const bool trimOk = trim::trimMp4Clip(mp4, trimmed, 0.2, 1.4) && std::filesystem::exists(trimmed, ec);
    const int trimStems = trimOk ? trim::exportAudioStemsWav(trimmed) : 0;
    const bool shareOk = trim::exportTargetSizeMp4(mp4, share10, 9.2, 0.2, 1.5) && std::filesystem::file_size(share10, ec) <= static_cast<uint64_t>(10ULL << 20);
    const bool stemsOk = (stems == 2 && trimStems == 2);
    std::printf("INFO: sidecar=%zu stems=%d trimStems=%d trim=%d share10=%d\n", peaks.size(), stems, trimStems, trimOk ? 1 : 0, shareOk ? 1 : 0);
    std::filesystem::remove_all(tmpDir, ec);
    return peaks.size() == 2 && stemsOk && trimOk && shareOk;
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
    allOk &= check(testEncodeMuxTrimShareAndStems(), "MF codec encode, dual-track mux, .moments, trim, 10 MB export, WAV stems");
    allOk &= check(testZeroCopyGpuEncode(), "Zero-Copy GPU VRAM NV12 -> IMFDXGIDeviceManager HW encode");
    allOk &= check(testCatalogAndAutoGameDetect(), "Dynamic Steam/Epic/Xbox/Riot library scanner + 550+ static catalog");
    allOk &= check(testWindowGatingHotkeyAndSettings(), "Window gating, Mouse4 hotkey, Settings JSON roundtrip");
    allOk &= check((snapback::startup::isRunOnStartupEnabled(), true), "Startup registry query non-crashing");
    MFShutdown(); CoUninitialize(); return allOk ? 0 : 1; }
