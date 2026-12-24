// ui_tabs.hpp — C++20, Windows 10/11 x64. UI controller, icon cache, window context, 3-tab views & studio editor.
#pragma once

#include "audio_loopback.hpp"
#include "clip_engine.hpp"
#include "clip_library.hpp"
#include "clip_player.hpp"
#include "icon_cache.hpp"
#include "scene_bg.hpp"
#include "widgets.hpp"

#include <vector>

namespace snapback {

struct WindowCtx {
    uint32_t winW = 920, winH = 580;
    float mx = 460.f, my = 290.f;
    bool pendingPress = false, pendingRelease = false, pendingDblClick = false, resized = false;
    bool keyF = false, keyEsc = false, keySpace = false;
    bool keyLeft = false, keyRight = false, keyI = false, keyO = false;
    uint32_t capturedVk = 0, capturedMods = 0;
    LPARAM pendingTrayLp = 0;
    bool pendingTray = false, pendingWake = false, pendingTaskbar = false;
    UINT wmTaskbar = 0;
    float pendingWheel = 0.f;
    UiInput inp{};
};

struct FrameResult {
    bool titlebarDrag = false, trayClicked = false, closeClicked = false;
    bool clipNowClicked = false, openFolderClicked = false, browseFolderClicked = false;
    bool refreshWindowsClicked = false, refreshClipsClicked = false;
    bool settingsDirty = false, resetClicked = false;
    std::wstring revealClipPath;
};

class UiController {
public:
    bool init(SceneBg& bg);
    void onResize(ClipLibrary& lib, ClipPlayer& player);
    void shutdown();

    FrameResult render(SceneBg& bg, AppSettings& cfg, AppRuntime& rt, UiInput& inp,
                       bool dblClick, ClipEngine& engine, ClipLibrary& lib, ClipPlayer& player,
                       float parX, float parY);

private:
    GfxD2D gfx_{};
    UiWidgets widgets_{};
    IconCache icons_{};
    std::vector<MicDevice> micDevices_;
    bool micsScanned_ = false;
};

void renderClipView(UiWidgets& w, GfxD2D& gfx, IconCache& icons, const theme::Palette& pal, D2D1_RECT_F pane,
                    AppSettings& cfg, AppRuntime& rt, ClipEngine& engine,
                    const std::vector<WindowEntry>& wins, FrameResult& res);

void renderClipsView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                     AppSettings& cfg, AppRuntime& rt, bool dblClick, ClipLibrary& lib, ClipPlayer& player, FrameResult& res);

void renderClipEditorView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                          AppSettings& cfg, AppRuntime& rt, bool dblClick, ClipLibrary& lib, ClipPlayer& player, FrameResult& res);

void renderClipFullscreen(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                          AppRuntime& rt, bool dblClick, ClipLibrary& lib, ClipPlayer& player, FrameResult& res);

void renderSetupView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                     AppSettings& cfg, AppRuntime& rt, const std::vector<MicDevice>& mics, FrameResult& res);

} // namespace snapback
