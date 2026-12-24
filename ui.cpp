// ui.cpp — C++20, Windows Direct2D/D3D11. 920x580 smoked-glass 3-tab shell, Snapback emblem, fullscreen router.
#include "ui_tabs.hpp"

#include <algorithm>

namespace snapback {
namespace {

void drawHeader(GfxD2D& gfx, UiWidgets& w, const theme::Palette& pal, AppRuntime& rt,
                const UiInput& inp, float winW, FrameResult& res) {
    const D2D1_RECT_F trayRc{winW - 84.f, 12.f, winW - 56.f, 40.f};
    const D2D1_RECT_F clsRc{winW - 46.f, 12.f, winW - 18.f, 40.f};
    auto inRc = [&](D2D1_RECT_F r) { return inp.mx >= r.left && inp.mx <= r.right && inp.my >= r.top && inp.my <= r.bottom; };
    const bool hovTray = inRc(trayRc), hovCls = inRc(clsRc);

    const D2D1_RECT_F tabsRc{winW * 0.5f - 126.f, 12.f, winW * 0.5f + 126.f, 42.f};
    if (inp.pressed && inp.my < 52.f && !hovTray && !hovCls && !inRc(tabsRc)) res.titlebarDrag = true;
    if (hovTray && inp.pressed) res.trayClicked = true;
    if (hovCls && inp.pressed) res.closeClicked = true;

    const Rgba logoAcc = rt.engine.capturing ? pal.statusOk : pal.accent;
    gfx.drawSnapbackLogo({28.f, 27.f}, 9.5f, logoAcc);
    gfx.drawText(L"Snapback", {44.f, 12.f, 128.f, 42.f}, 1, pal.textPrimary);
    const std::wstring exeShort = rt.engine.armed ? (rt.engine.armedDisplay.empty() ? theme::shortGameLabel(rt.engine.armedExe) : rt.engine.armedDisplay) : L"Idle";
    gfx.drawText(exeShort, {126.f, 12.f, tabsRc.left - 12.f, 42.f}, 3, rt.engine.capturing ? pal.statusOk : pal.textMuted);

    int tabIdx = static_cast<int>(rt.activeTab);
    if (w.segmented(900, tabsRc, {L"Clip", L"Clips", L"Setup"}, tabIdx)) {
        rt.activeTab = static_cast<AppTab>(tabIdx);
        rt.tabAnim = 0.0f;
        rt.capturingHotkey = false;
    }

    auto cap = [&](D2D1_RECT_F r, IconKind ic, bool hov, Rgba t) {
        gfx.drawRoundedRect(r, 14.f, hov ? t : Rgba{0.06f, 0.065f, 0.09f, 0.45f}, hov ? Rgba{1, 1, 1, 0.35f} : Rgba{1, 1, 1, 0.09f}, 1.f);
        gfx.drawIcon(ic, r, pal.textPrimary);
    };
    cap(trayRc, IconKind::Minimize, hovTray, {0.16f, 0.18f, 0.24f, 0.85f});
    cap(clsRc, IconKind::Close, hovCls, theme::withAlpha(pal.statusWarn, 0.78f));
}

} // namespace

bool UiController::init(SceneBg& bg) {
    micDevices_ = enumerateMicDevices();
    micsScanned_ = true;
    return gfx_.init(bg.device(), bg.swapChain());
}

void UiController::onResize(ClipLibrary& lib, ClipPlayer& player) {
    icons_.clear(); lib.clearThumbs(); player.resetBitmap(); gfx_.releaseTarget();
}

void UiController::shutdown() { icons_.clear(); gfx_.shutdown(); }

FrameResult UiController::render(SceneBg& bg, AppSettings& cfg, AppRuntime& rt, UiInput& inp,
                                 bool dblClick, ClipEngine& engine, ClipLibrary& lib, ClipPlayer& player,
                                 float parX, float parY) {
    FrameResult res{};
    if (!gfx_.hasTarget()) gfx_.bindTarget(bg.swapChain());
    if (rt.activeTab == AppTab::Setup && !micsScanned_) { micDevices_ = enumerateMicDevices(); micsScanned_ = true; }
    else if (rt.activeTab != AppTab::Setup) micsScanned_ = false;

    const float w = static_cast<float>(bg.width()), h = static_cast<float>(bg.height());
    inp.timeSec = static_cast<float>(rt.elapsedSec);
    const theme::Palette pal = theme::buildPalette(cfg.style);

    bg.renderBackdrop(cfg.style, inp.timeSec, parX, parY, rt.clipPulse);
    gfx_.beginDraw();
    if (!gfx_.dc()) return res;

    const float sc = rt.playerFullscreen ? 1.0f : (0.97f + 0.03f * theme::easeOutCubic(rt.openAnim));
    const D2D1::Matrix3x2F xform = D2D1::Matrix3x2F::Scale(sc, sc, D2D1::Point2F(w * 0.5f, h * 0.5f));
    gfx_.dc()->SetTransform(xform);
    widgets_.beginFrame(&bg, &gfx_, &pal, &cfg.style, &inp);
    icons_.beginFrame();

    if (rt.playerFullscreen) {
        renderClipsView(widgets_, gfx_, pal, {0.f, 0.f, w, h}, cfg, rt, dblClick, lib, player, res);
    } else {
        gfx_.drawRoundedRect({0.6f, 0.6f, w - 0.6f, h - 0.6f}, cfg.style.cornerRadius, {0, 0, 0, 0}, {1, 1, 1, 0.11f}, 1.0f);
        drawHeader(gfx_, widgets_, pal, rt, inp, w, res);
        rt.selectedWinDrop = inp.openDropdownId;
        const D2D1_RECT_F pane{26.f, 56.f, w - 26.f, h - 22.f};
        const auto wins = engine.windowsSnapshot();
        if (rt.activeTab == AppTab::Clip) renderClipView(widgets_, gfx_, icons_, pal, pane, cfg, rt, engine, wins, res);
        else if (rt.activeTab == AppTab::Clips) renderClipsView(widgets_, gfx_, pal, pane, cfg, rt, dblClick, lib, player, res);
        else renderSetupView(widgets_, gfx_, pal, pane, cfg, rt, micDevices_, res);
    }

    widgets_.toast({26.f, 56.f, w - 26.f, h - 22.f}, rt.toast);
    gfx_.dc()->SetTransform(D2D1::Matrix3x2F::Identity());
    gfx_.endDraw();

    bg.flushUiSdf();
    gfx_.beginDraw();
    if (gfx_.dc()) {
        gfx_.dc()->SetTransform(xform);
        res.settingsDirty |= widgets_.endPopupsAndTopIcons();
        gfx_.dc()->SetTransform(D2D1::Matrix3x2F::Identity());
        gfx_.endDraw();
    }
    return res;
}

} // namespace snapback
