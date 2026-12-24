// ui_capture.cpp — C++20, Windows Direct2D. Clip tab: icon window picker, auto-game mode, length, toggles.
#include "ui_tabs.hpp"
#include "game_catalog.hpp"
#include "window_enum.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace snapback {
namespace {
D2D1_RECT_F mv(D2D1_RECT_F r, float dx, float dy) { return {r.left + dx, r.top + dy, r.right + dx, r.bottom + dy}; }
} // namespace

void renderClipView(UiWidgets& w, GfxD2D& gfx, IconCache& icons, const theme::Palette& pal, D2D1_RECT_F pane,
                    AppSettings& cfg, AppRuntime& rt, ClipEngine& engine,
                    const std::vector<WindowEntry>& wins, FrameResult& res) {
    const float ta = rt.tabAnim;
    auto snap = [&](float delay, float ox, float oy) { const float k = theme::snapFactor(ta, delay); return std::pair<float, float>{ox * k, oy * k}; };
    auto [cx0, cy0] = snap(0.00f, 0.f, 34.f);
    const D2D1_RECT_F card = mv({pane.left + 124.f, pane.top + 14.f, pane.right - 124.f, pane.bottom - 14.f}, cx0, cy0);
    gfx.drawGlassCard(card, cfg.style.cornerRadius, pal, 0.28f);

    const float x = card.left + 32.f, cw = card.right - card.left - 64.f;
    float y = card.top + 22.f;

    std::vector<DropItem> items;
    items.push_back({L"None (Idle)", L"", L"", nullptr, 0x475569, false});
    items.push_back({L"Auto — Known Games", L"Fortnite, STRAFTAT, R.E.P.O., Among Us & 300+ games", L"AUTO", nullptr, 0x3B82F6, false});

    int currentIdx = cfg.clip.autoDetectGame ? 1 : 0;
    const size_t maxWins = std::min<size_t>(wins.size(), 24);
    for (size_t i = 0; i < maxWins; ++i) {
        const auto& wn = wins[i];
        ID2D1Bitmap1* ico = icons.getForWindow(gfx.dc(), wn);
        const std::wstring name = wn.displayName.empty() ? theme::shortGameLabel(wn.exeName) : wn.displayName;
        std::wstring sub = wn.title;
        if (sub == name) sub = wn.exeName;
        if (sub.size() > 40) sub = sub.substr(0, 40) + L"...";
        std::wstring badge = catalog::categoryTag(wn.category);
        if (wn.pinned) badge = L"PIN";
        items.push_back({name, sub, badge, ico, wn.brandRgb, wn.pinned});
        if (wn.selected || (!cfg.clip.autoDetectGame && rt.engine.armed && wn.hwndValue == rt.engine.armedHwnd)) {
            currentIdx = static_cast<int>(i + 2);
        }
    }

    static int dropVal = 0, lastEngineIdx = 0;
    if (dropVal != lastEngineIdx) {
        if (dropVal <= 0) {
            cfg.clip.autoDetectGame = false;
            engine.selectOnlyWindow(0);
            res.settingsDirty = true;
        } else if (dropVal == 1) {
            cfg.clip.autoDetectGame = true;
            engine.selectOnlyWindow(0);
            res.settingsDirty = true;
        } else if (static_cast<size_t>(dropVal - 2) < maxWins) {
            cfg.clip.autoDetectGame = false;
            engine.selectOnlyWindow(wins[static_cast<size_t>(dropVal - 2)].hwndValue);
            res.settingsDirty = true;
        }
        lastEngineIdx = dropVal;
    } else if (rt.selectedWinDrop != 100) {
        dropVal = lastEngineIdx = currentIdx;
    }
    auto [dx1, dy1] = snap(0.04f, -68.f, -34.f);
    w.iconDropdown(100, mv({x, y, x + cw - 98.f, y + 50.f}, dx1, dy1), L"Game / App Window", items, dropVal);

    auto [dx2, dy2] = snap(0.08f, 68.f, -34.f);
    const bool canPin = (currentIdx >= 2 && static_cast<size_t>(currentIdx - 2) < maxWins);
    const bool isPinned = canPin && wins[static_cast<size_t>(currentIdx - 2)].pinned;
    if (w.button(101, mv({x + cw - 88.f, y + 17.f, x + cw, y + 50.f}, dx2, dy2), isPinned ? L"Pinned" : L"Pin", isPinned, canPin)) {
        engine.toggleExePinned(wins[static_cast<size_t>(currentIdx - 2)].exeName, cfg); res.settingsDirty = true;
    }

    y += 68.f;
    auto [dx3, dy3] = snap(0.11f, 64.f, 0.f);
    gfx.drawText(L"Replay Duration", mv({x, y, x + cw, y + 16.f}, dx3, dy3), 3, pal.textMuted);
    y += 19.f;
    const int prevPre = cfg.clip.durationPreset;
    if (w.segmented(102, mv({x, y, x + cw, y + 32.f}, dx3, dy3), {L"15s", L"30s", L"60s", L"5m", L"Custom"}, cfg.clip.durationPreset) &&
        cfg.clip.durationPreset != prevPre) {
        const int mapD[4] = {15, 30, 60, 300};
        if (cfg.clip.durationPreset < 4) cfg.clip.durationSec = mapD[cfg.clip.durationPreset];
        res.settingsDirty = true;
    }

    y += 46.f;
    auto [dx4, dy4] = snap(0.15f, -64.f, 0.f);
    float durF = static_cast<float>(cfg.clip.durationSec);
    const float maxDur = cfg.clip.useDiskRing ? 1200.f : 180.f;
    if (w.slider(103, mv({x, y, x + cw, y + 44.f}, dx4, dy4), L"Custom Length", durF, 5.f, maxDur, L"s")) {
        cfg.clip.durationSec = static_cast<int>(std::round(durF));
        cfg.clip.durationPreset = (cfg.clip.durationSec == 15 ? 0 : cfg.clip.durationSec == 30 ? 1 : cfg.clip.durationSec == 60 ? 2 : cfg.clip.durationSec == 300 ? 3 : 4);
        res.settingsDirty = true;
    }

    y += 58.f;
    auto [dx5, dy5] = snap(0.19f, -56.f, 38.f);
    auto [dx6, dy6] = snap(0.22f, 56.f, 38.f);
    const std::wstring hkLbl = winenum::formatHotkey(cfg.clip.hotkey);
    if (w.button(104, mv({x, y, x + cw - 150.f, y + 40.f}, dx5, dy5), L"Snap Clip  (" + hkLbl + L")", true, rt.engine.capturing || rt.engine.bufferedSec >= 0.6)) res.clipNowClicked = true;
    if (w.button(105, mv({x + cw - 140.f, y, x + cw, y + 40.f}, dx6, dy6), L"Open Folder", false)) res.openFolderClicked = true;

    y += 54.f;
    auto [tx1, ty1] = snap(0.25f, -46.f, 22.f);
    if (w.toggle(106, mv({x, y, x + cw, y + 30.f}, tx1, ty1), L"Selected Windows Only", L"", cfg.clip.onlySelectedWindows)) res.settingsDirty = true;
    y += 37.f;
    auto [tx2, ty2] = snap(0.29f, 46.f, 22.f);
    if (w.toggle(107, mv({x, y, x + cw, y + 30.f}, tx2, ty2), L"Record Microphone", L"", cfg.audio.captureMic)) res.settingsDirty = true;
    y += 37.f;
    auto [tx3, ty3] = snap(0.33f, -46.f, 26.f);
    if (w.toggle(108, mv({x, y, x + cw, y + 30.f}, tx3, ty3), L"Separate Game & Mic Tracks", L"", cfg.audio.separateAudioTracks)) res.settingsDirty = true;

    wchar_t foot[192]{};
    const auto& tel = rt.engine;
    const wchar_t* ringMode = tel.diskRingActive ? L"Disk" : L"RAM";
    if (tel.pausedOccluded) std::swprintf(foot, 192, L"Paused · window covered · %s · %.0fs · %.1f MB", ringMode, tel.bufferedSec, tel.processWsMb);
    else if (tel.capturing) std::swprintf(foot, 192, L"%s · %ux%u · %s · %s · %.0fs · %.1f MB", tel.armedDisplay.c_str(), tel.encodeW, tel.encodeH, tel.codecLabel.c_str(), ringMode, tel.bufferedSec, tel.processWsMb);
    else if (cfg.clip.autoDetectGame) std::swprintf(foot, 192, L"Auto-game armed (%zu titles) · %s · %.1f MB", catalog::entryCount(), ringMode, tel.processWsMb);
    else std::swprintf(foot, 192, L"Idle · %s · %.1f MB", ringMode, tel.processWsMb);
    auto [fx, fy] = snap(0.36f, 0.f, 24.f);
    gfx.drawText(foot, mv({x, card.bottom - 28.f, x + cw, card.bottom - 8.f}, fx, fy), 4, tel.capturing ? pal.statusOk : (tel.pausedOccluded ? pal.accent : pal.textMuted), DWRITE_TEXT_ALIGNMENT_CENTER);
}

} // namespace snapback
