// ui.cpp — C++20, Windows Direct2D. Single-pass Obsidian Studio shell: 40px titlebar, 204px nav rail, live dock.
#include "ui_tabs.hpp"
#include "window_enum.hpp"

#include <objbase.h>
#include <algorithm>
#include <cstdio>

namespace snapback {
namespace {

void drawTitlebar(GfxD2D& gfx, UiWidgets& w, const theme::Palette& pal, const AppRuntime& rt, float winW, FrameResult& res) {
    gfx.drawRoundedRect({0.f, 0.f, winW, 40.f}, 0.f, pal.bgBase, {0, 0, 0, 0}, 0.f);
    const float lineY = gfx.snapPx(39.5f) + 0.5f / gfx.dpiScale();
    gfx.setColor(pal.borderSubtle);
    gfx.dc()->DrawLine({0.f, lineY}, {winW, lineY}, gfx.brush(), 1.0f);

    const Rgba logoAcc = rt.engine.capturing ? pal.statusOk : pal.accent;
    gfx.drawSnapbackLogo({24.f, 20.f}, 8.8f, logoAcc);
    gfx.drawText(L"Snapback", {40.f, 0.f, 134.f, 40.f}, 1, pal.textPrimary);

    const wchar_t* crumb = (rt.activeTab == AppTab::Clip) ? L"Capture"
                         : (rt.activeTab == AppTab::Clips ? (rt.clipEditorOpen ? L"Library  /  Editor" : L"Library") : L"Settings");
    gfx.drawText(crumb, {220.f, 0.f, winW - 150.f, 40.f}, 3, pal.textMuted);

    // Native 3-button Win11 caption cluster
    if (w.iconButton(910, {winW - 118.f, 6.f, winW - 84.f, 34.f}, IconKind::Minimize, false, BtnStyle::Ghost)) res.trayClicked = true;
    if (w.iconButton(911, {winW - 80.f, 6.f, winW - 46.f, 34.f}, rt.windowMaximized ? IconKind::Restore : IconKind::Maximize, false, BtnStyle::Ghost)) res.maxClicked = true;
    if (w.iconButton(912, {winW - 42.f, 6.f, winW - 8.f, 34.f}, IconKind::Close, false, BtnStyle::Danger)) res.closeClicked = true;
}

void drawStudioRail(GfxD2D& gfx, UiWidgets& w, IconCache& icons, const theme::Palette& pal, const AppSettings& cfg, AppRuntime& rt,
                    ClipPlayer& player, const std::vector<WindowEntry>& wins, int clipCount, float railW, float winH, FrameResult& res) {
    const bool compact = (railW < 120.f);
    gfx.drawRoundedRect({0.f, 40.f, railW, winH}, 0.f, pal.bgRail, {0, 0, 0, 0}, 0.f);
    const float divX = gfx.snapPx(railW - 0.5f) + 0.5f / gfx.dpiScale();
    gfx.setColor(pal.borderSubtle);
    gfx.dc()->DrawLine({divX, 40.f}, {divX, winH}, gfx.brush(), 1.0f);

    float y = 54.f;
    if (!compact) { gfx.drawText(L"WORKSPACE", {16.f, y, railW - 12.f, y + 14.f}, 4, pal.textMuted); y += 20.f; }
    auto nav = [&](int id, AppTab tab, IconKind ic, const wchar_t* lbl, int badge) {
        if (w.navRailItem(id, {10.f, y, railW - 10.f, y + 36.f}, ic, lbl, badge, rt.activeTab == tab, compact) && rt.activeTab != tab) {
            if (rt.activeTab == AppTab::Clips && player.isOpen()) { player.close(); rt.clipEditorOpen = false; }
            rt.activeTab = tab; rt.tabAnim = 0.0f; rt.capturingHotkey = false; rt.confirmDeletePath.clear();
        }
        y += 40.f;
    };
    nav(901, AppTab::Clip, IconKind::Bolt, L"Capture", 0);
    nav(902, AppTab::Clips, IconKind::Film, L"Library", clipCount);
    nav(903, AppTab::Setup, IconKind::Gear, L"Settings", 0);

    // Persistent Engine Status Dock pinned at bottom of rail
    const auto& tel = rt.engine;
    const Rgba dotCol = tel.capturing ? pal.statusOk : (tel.pausedOccluded ? pal.statusWarn : (cfg.clip.autoDetectGame ? pal.accent : pal.textMuted));
    if (compact) {
        gfx.setColor(dotCol);
        gfx.dc()->FillEllipse(D2D1::Ellipse({railW * 0.5f, winH - 64.f}, 4.5f, 4.5f), gfx.brush());
        const bool canSnap = tel.capturing || tel.bufferedSec >= 0.6;
        if (w.iconButton(905, {12.f, winH - 46.f, railW - 12.f, winH - 14.f}, IconKind::Bolt, canSnap, BtnStyle::Secondary, canSnap)) res.clipNowClicked = true;
        return;
    }

    const D2D1_RECT_F dock{10.f, winH - 134.f, railW - 10.f, winH - 12.f};
    gfx.drawRoundedRect(dock, 9.f, pal.bgSurface, pal.borderSubtle, 1.0f);
    gfx.drawTopSheen(dock, 9.f, 0.05f);

    const WindowEntry* armedWin = nullptr;
    if (tel.armed && tel.armedHwnd != 0) {
        for (const auto& wn : wins) if (wn.hwndValue == tel.armedHwnd) { armedWin = &wn; break; }
    }
    ID2D1Bitmap1* dockIco = armedWin ? icons.getForWindow(gfx.dc(), *armedWin) : nullptr;
    float nameLeft = dock.left + 24.f;
    if (dockIco) {
        gfx.dc()->DrawBitmap(dockIco, {dock.left + 10.f, dock.top + 8.f, dock.left + 28.f, dock.top + 26.f}, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        gfx.setColor(dotCol);
        gfx.dc()->FillEllipse(D2D1::Ellipse({dock.left + 27.f, dock.top + 25.f}, 3.5f, 3.5f), gfx.brush());
        nameLeft = dock.left + 35.f;
    } else {
        gfx.setColor(dotCol);
        gfx.dc()->FillEllipse(D2D1::Ellipse({dock.left + 14.f, dock.top + 17.f}, 4.f, 4.f), gfx.brush());
    }
    const std::wstring targetLbl = tel.armed
        ? (tel.armedDisplay.empty() ? theme::shortGameLabel(tel.armedExe) : tel.armedDisplay)
        : (cfg.clip.autoDetectGame ? L"Auto-detect" : L"Idle");
    gfx.drawText(targetLbl, {nameLeft, dock.top + 7.f, dock.right - 10.f, dock.top + 27.f}, 2, pal.textPrimary);

    wchar_t line1[96]{}, line2[96]{};
    const wchar_t* ringMode = tel.diskRingActive ? L"Disk" : L"RAM";
    if (tel.pausedOccluded) std::swprintf(line1, 96, L"Paused · window covered");
    else if (tel.capturing) std::swprintf(line1, 96, L"%up%d · %s", tel.encodeH, cfg.clip.fps, tel.codecLabel.c_str());
    else std::swprintf(line1, 96, L"Waiting for game");
    std::swprintf(line2, 96, L"%s · %.0fs · %.1f MB", ringMode, tel.bufferedSec, tel.processWsMb);

    gfx.drawText(line1, {dock.left + 12.f, dock.top + 31.f, dock.right - 10.f, dock.top + 47.f}, 5, tel.capturing ? pal.statusOk : pal.textSecondary);
    gfx.drawText(line2, {dock.left + 12.f, dock.top + 49.f, dock.right - 10.f, dock.top + 65.f}, 6, pal.textMuted);

    const bool canSnap = tel.capturing || tel.bufferedSec >= 0.6;
    if (w.button(905, {dock.left + 10.f, dock.bottom - 40.f, dock.right - 10.f, dock.bottom - 10.f},
                 L"Snap Clip", BtnStyle::Primary, canSnap, winenum::formatHotkey(cfg.clip.hotkey))) {
        res.clipNowClicked = true;
    }
}

} // namespace

bool UiController::init(SceneBg& bg, float dpi) {
    scanMicsAsync();
    return gfx_.init(bg.device(), bg.swapChain(), dpi);
}

void UiController::onResize() { gfx_.releaseTarget(); }

void UiController::shutdown() {
    if (micThread_.joinable()) micThread_.join();
    icons_.releaseGpu();
    gfx_.shutdown();
}

void UiController::scanMicsAsync() {
    if (micScanning_.exchange(true)) return;
    if (micThread_.joinable()) micThread_.join();
    micThread_ = std::thread([this]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        auto list = enumerateMicDevices();
        { std::lock_guard<std::mutex> lk(micMtx_); micDevices_ = std::move(list); }
        CoUninitialize();
        micScanning_.store(false);
        micReady_.store(true, std::memory_order_relaxed);
    });
}

bool UiController::consumeAsyncReady() {
    const bool i = icons_.consumeReadyFlag();
    const bool m = micReady_.exchange(false, std::memory_order_relaxed);
    return i || m;
}

FrameResult UiController::render(SceneBg& bg, AppSettings& cfg, AppRuntime& rt, UiInput& inp,
                                 bool dblClick, ClipEngine& engine, ClipLibrary& lib, ClipPlayer& player,
                                 trim::ClipExporter& exporter) {
    FrameResult res{};
    if (!gfx_.hasTarget()) gfx_.bindTarget(bg.swapChain());

    if (rt.activeTab == AppTab::Setup && !micsRequestedForTab_) { scanMicsAsync(); micsRequestedForTab_ = true; }
    else if (rt.activeTab != AppTab::Setup) micsRequestedForTab_ = false;

    const float sc = gfx_.dpiScale();
    const float w = static_cast<float>(bg.width()) / sc;
    const float h = static_cast<float>(bg.height()) / sc;
    inp.timeSec = static_cast<float>(rt.elapsedSec);
    inp.winW = w; inp.winH = h;
    const theme::Palette pal = theme::buildPalette(cfg.style);

    gfx_.beginDraw();
    if (!gfx_.dc()) return res;

    widgets_.beginFrame(&gfx_, &pal, &cfg.style, &inp);
    icons_.beginFrame();

    if (rt.playerFullscreen) {
        renderClipFullscreen(widgets_, gfx_, pal, {0.f, 0.f, w, h}, rt, dblClick, lib, player, exporter, res);
    } else {
        gfx_.drawStudioBackdrop(w, h, pal, rt.engine.capturing, rt.clipPulse);
        drawTitlebar(gfx_, widgets_, pal, rt, w, res);

        if (const uint64_t wg = engine.windowsGeneration(); wg != seenWinsGen_) {
            cachedWins_ = engine.windowsSnapshot(); seenWinsGen_ = wg;
        }
        const float railW = (w < 880.f) ? 62.f : 204.f;
        drawStudioRail(gfx_, widgets_, icons_, pal, cfg, rt, player, cachedWins_, static_cast<int>(lib.items().size()), railW, h, res);

        rt.selectedWinDrop = inp.openDropdownId;
        const float fadeDy = (1.f - theme::easeOutCubic(rt.tabAnim)) * 6.f;
        const D2D1_RECT_F pane{railW + 20.f, 54.f + fadeDy, w - 20.f, h - 16.f + fadeDy};

        if (rt.activeTab == AppTab::Clip) {
            renderClipView(widgets_, gfx_, icons_, pal, pane, cfg, rt, engine, cachedWins_, inp.openDropdownId == 100, res);
        } else if (rt.activeTab == AppTab::Clips) {
            renderClipsView(widgets_, gfx_, pal, pane, cfg, rt, dblClick, lib, player, exporter, res);
        } else {
            std::vector<MicDevice> mics;
            { std::lock_guard<std::mutex> lk(micMtx_); mics = micDevices_; }
            renderSetupView(widgets_, gfx_, pal, pane, cfg, rt, mics, res);
        }

        if (!rt.windowMaximized) {
            gfx_.drawRoundedRect({0.5f, 0.5f, w - 0.5f, h - 0.5f}, 12.f, {0, 0, 0, 0}, pal.borderDefault, 1.0f);
        }
    }

    widgets_.endPopups();
    widgets_.toast({0.f, rt.playerFullscreen ? 12.f : 42.f, w, h}, rt.toast);
    gfx_.endDraw();

    res.anyAnimating = widgets_.hasActiveAnims() || rt.tabAnim < 0.999f || rt.clipPulse > 0.005f || rt.toast.timer > 0.0f;
    return res;
}

} // namespace snapback
