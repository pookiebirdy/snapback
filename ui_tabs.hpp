// ui_tabs.hpp — C++20, Windows 10/11 x64. Studio UI controller, async mic/icon caches, granular dirty results.
#pragma once

#include "audio_loopback.hpp"
#include "clip_engine.hpp"
#include "clip_library.hpp"
#include "clip_player.hpp"
#include "icon_cache.hpp"
#include "mf_trim.hpp"
#include "scene_bg.hpp"
#include "widgets.hpp"

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

namespace snapback {

struct WindowCtx {
    uint32_t winW = 1040, winH = 640;
    float dpi = 96.f;
    float mx = -10000.f, my = -10000.f;
    bool pendingPress = false, pendingRelease = false, pendingDblClick = false, resized = false, mouseTracked = false;
    bool inputDirty = true;
    bool keyF = false, keyEsc = false, keySpace = false;
    bool keyLeft = false, keyRight = false, keyI = false, keyO = false, keyM = false;
    uint32_t capturedVk = 0, capturedMods = 0;
    LPARAM pendingTrayLp = 0;
    bool pendingTray = false, pendingWake = false, pendingTaskbar = false;
    UINT wmTaskbar = 0;
    float pendingWheel = 0.f;
    UiInput inp{};
};

struct FrameResult {
    bool trayClicked = false, maxClicked = false, closeClicked = false;
    bool clipNowClicked = false, openFolderClicked = false, browseFolderClicked = false;
    bool refreshWindowsClicked = false, refreshClipsClicked = false;
    bool configDirty = false, hotkeyDirty = false, startupDirty = false, resetClicked = false;
    bool anyAnimating = false;
    std::wstring revealClipPath;
};

class UiController {
public:
    ~UiController() { shutdown(); }
    bool init(SceneBg& bg, float dpi);
    void setDpi(float dpi) { gfx_.setDpi(dpi); }
    void onResize();
    void shutdown();
    bool consumeAsyncReady();

    FrameResult render(SceneBg& bg, AppSettings& cfg, AppRuntime& rt, UiInput& inp,
                       bool dblClick, ClipEngine& engine, ClipLibrary& lib, ClipPlayer& player,
                       trim::ClipExporter& exporter);

private:
    void scanMicsAsync();

    GfxD2D gfx_{};
    UiWidgets widgets_{};
    IconCache icons_{};
    std::vector<WindowEntry> cachedWins_;
    uint64_t seenWinsGen_ = 0;

    std::mutex micMtx_;
    std::vector<MicDevice> micDevices_ = {{L"", L"Default Microphone"}};
    std::atomic<bool> micScanning_{false}, micReady_{false};
    std::thread micThread_;
    bool micsRequestedForTab_ = false;
};

void renderClipView(UiWidgets& w, GfxD2D& gfx, IconCache& icons, const theme::Palette& pal, D2D1_RECT_F pane,
                    AppSettings& cfg, AppRuntime& rt, ClipEngine& engine,
                    const std::vector<WindowEntry>& wins, bool dropOpen, FrameResult& res);

void renderClipsView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                     AppSettings& cfg, AppRuntime& rt, bool dblClick, ClipLibrary& lib, ClipPlayer& player,
                     trim::ClipExporter& exporter, FrameResult& res);

void renderClipEditorView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                          AppSettings& cfg, AppRuntime& rt, bool dblClick, ClipLibrary& lib, ClipPlayer& player,
                          trim::ClipExporter& exporter, FrameResult& res);

void renderClipFullscreen(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                          AppRuntime& rt, bool dblClick, ClipLibrary& lib, ClipPlayer& player,
                          trim::ClipExporter& exporter, FrameResult& res);

void renderSetupView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                     AppSettings& cfg, AppRuntime& rt, const std::vector<MicDevice>& mics, FrameResult& res);

} // namespace snapback
