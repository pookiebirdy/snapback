// ui_tabs.hpp — C++20, Windows 10/11 x64. Matte obsidian UI controller, async waveform/strip/mic caches.
#pragma once

#include "audio_loopback.hpp"
#include "audio_waveform.hpp"
#include "clip_engine.hpp"
#include "clip_library.hpp"
#include "clip_player.hpp"
#include "icon_cache.hpp"
#include "mf_trim.hpp"
#include "scene_bg.hpp"
#include "thumb_strip.hpp"
#include "widgets.hpp"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace snapback {

struct WindowCtx {
    uint32_t winW = 1280, winH = 740;
    float dpi = 96.f;
    float mx = -10000.f, my = -10000.f;
    bool pendingPress = false, pendingRelease = false, pendingDblClick = false, resized = false, mouseTracked = false;
    bool inputDirty = true, isWin11 = false, isFullscreen = false, inSizeMove = false;
    bool keyF = false, keyEsc = false, keySpace = false;
    bool keyLeft = false, keyRight = false, keyI = false, keyO = false, keyM = false;
    bool keyJ = false, keyK = false, keyL = false, keyShift = false;
    bool searchFocused = false;
    std::wstring typedChars;
    bool keyBackspace = false;
    uint32_t capturedVk = 0, capturedMods = 0;
    LPARAM pendingTrayLp = 0;
    bool pendingTray = false, pendingWake = false, pendingTaskbar = false;
    UINT wmTaskbar = 0;
    float pendingWheel = 0.f;
    UiInput inp{};
    std::function<void(bool liveResize)> renderNow;
};

struct FrameResult {
    bool trayClicked = false, maxClicked = false, closeClicked = false;
    bool clipNowClicked = false, openFolderClicked = false, browseFolderClicked = false;
    bool refreshWindowsClicked = false, refreshClipsClicked = false;
    bool configDirty = false, hotkeyDirty = false, startupDirty = false, resetClicked = false;
    bool anyAnimating = false, deviceLost = false;
    std::wstring revealClipPath;
};

class UiController {
public:
    ~UiController() { shutdown(); }
    bool init(SceneBg& bg, float dpi);
    void setDpi(float dpi) { gfx_.setDpi(dpi); }
    void onResize();
    void releaseForTray();
    void shutdown();
    bool consumeAsyncReady();

    FrameResult render(SceneBg& bg, AppSettings& cfg, AppRuntime& rt, UiInput& inp,
                       bool dblClick, ClipEngine& engine, ClipLibrary& lib, ClipPlayer& player,
                       trim::ClipExporter& exporter);

private:
    void scanMicsAsync();
    void drawTopBar(D2D1_RECT_F barRc, AppSettings& cfg, AppRuntime& rt, ClipEngine& engine,
                    ClipLibrary& lib, ClipPlayer& player, trim::ClipExporter& exporter,
                    const theme::Palette& pal, FrameResult& res);
    void drawQuickTargetPopover(D2D1_RECT_F anchorRc, AppSettings& cfg, AppRuntime& rt,
                                ClipEngine& engine, const theme::Palette& pal, FrameResult& res);
    void drawSaveClipPopover(D2D1_RECT_F anchorRc, AppRuntime& rt, ClipLibrary& lib,
                             ClipPlayer& player, trim::ClipExporter& exporter, const theme::Palette& pal);

    GfxD2D gfx_{};
    UiWidgets widgets_{};
    IconCache icons_{};
    AudioWaveformCache waveforms_{};
    ClipThumbStrip thumbStrip_{};
    std::vector<WindowEntry> cachedWins_;
    uint64_t seenWinsGen_ = 0;
    uint64_t seenWaveGen_ = 0, seenStripGen_ = 0;

    std::mutex micMtx_;
    std::vector<MicDevice> micDevices_ = {{L"", L"Default Microphone"}};
    std::atomic<bool> micScanning_{false}, micReady_{false};
    std::thread micThread_;
    bool micsRequestedForTab_ = false;
};

// Shared helper to open/switch clip cleanly without resetting playback if already open on same path
void openOrSwitchClip(const ClipRecord& rec, AppRuntime& rt, ClipPlayer& player,
                      bool autoPlay, bool resetEditorMix = true);

void renderClipsView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                     AppSettings& cfg, AppRuntime& rt, bool dblClick, ClipLibrary& lib,
                     ClipPlayer& player, ClipThumbStrip& thumbStrip, trim::ClipExporter& exporter, FrameResult& res);

void renderClipEditorView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                          AppSettings& cfg, AppRuntime& rt, bool dblClick, ClipLibrary& lib,
                          ClipPlayer& player, AudioWaveformCache& waveforms, ClipThumbStrip& thumbStrip,
                          trim::ClipExporter& exporter, FrameResult& res);

void renderClipFullscreen(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                          AppRuntime& rt, bool dblClick, ClipLibrary& lib, ClipPlayer& player,
                          ClipThumbStrip& thumbStrip, trim::ClipExporter& exporter, FrameResult& res);

void renderSetupView(UiWidgets& w, GfxD2D& gfx, IconCache& icons, const theme::Palette& pal, D2D1_RECT_F pane,
                     AppSettings& cfg, AppRuntime& rt, ClipEngine& engine,
                     const std::vector<WindowEntry>& wins, const std::vector<MicDevice>& mics,
                     bool dropOpen, FrameResult& res);

void renderCaptureSettingsSection(UiWidgets& w, GfxD2D& gfx, IconCache& icons, const theme::Palette& pal,
                                  float x, float r, float& y, AppSettings& cfg, AppRuntime& rt,
                                  ClipEngine& engine, const std::vector<WindowEntry>& wins,
                                  bool dropOpen, FrameResult& res);

} // namespace snapback
