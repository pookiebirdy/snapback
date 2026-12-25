// ui_capture.cpp — C++20, Windows Direct2D. Responsive Bento Capture view with lazy icon picker & live metrics.
#include "ui_tabs.hpp"
#include "game_catalog.hpp"
#include "window_enum.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace snapback {
namespace {

void drawMetricTile(GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F rc, const wchar_t* key, const std::wstring& val, Rgba valCol) {
    gfx.drawRoundedRect(rc, 7.f, pal.bgWell, pal.borderSubtle, 1.0f);
    gfx.drawText(key, {rc.left + 10.f, rc.top + 6.f, rc.right - 8.f, rc.top + 20.f}, 4, pal.textMuted);
    gfx.drawText(val, {rc.left + 10.f, rc.top + 22.f, rc.right - 8.f, rc.bottom - 6.f}, 5, valCol);
}

} // namespace

void renderClipView(UiWidgets& w, GfxD2D& gfx, IconCache& icons, const theme::Palette& pal, D2D1_RECT_F pane,
                    AppSettings& cfg, AppRuntime& rt, ClipEngine& engine,
                    const std::vector<WindowEntry>& wins, bool dropOpen, FrameResult& res) {
    const float pw = pane.right - pane.left;
    const auto& tel = rt.engine;

    // 1. Top Hero Card — Target Source Picker (iconDropdown + Pin + Refresh)
    const D2D1_RECT_F srcCard{pane.left, pane.top, pane.right, pane.top + 96.f};
    gfx.drawSurfaceCard(srcCard, 10.f, pal);
    const float sx = srcCard.left + 18.f, sr = srcCard.right - 18.f;
    gfx.drawText(L"CAPTURE TARGET", {sx, srcCard.top + 12.f, sr - 120.f, srcCard.top + 28.f}, 4, pal.textMuted);

    const wchar_t* stTxt = tel.capturing ? L"LIVE" : (tel.pausedOccluded ? L"PAUSED" : (cfg.clip.autoDetectGame ? L"AUTO-ARMED" : L"IDLE"));
    const Rgba stCol = tel.capturing ? pal.statusOk : (tel.pausedOccluded ? pal.statusWarn : (cfg.clip.autoDetectGame ? pal.accent : pal.textMuted));
    const D2D1_RECT_F stPill{sr - 88.f, srcCard.top + 11.f, sr, srcCard.top + 29.f};
    gfx.drawRoundedRect(stPill, 6.f, theme::withAlpha(stCol, 0.14f), theme::withAlpha(stCol, 0.42f), 1.0f);
    gfx.drawText(stTxt, stPill, 6, stCol, DWRITE_TEXT_ALIGNMENT_CENTER);

    int currentIdx = cfg.clip.autoDetectGame ? 1 : 0;
    const size_t maxWins = std::min<size_t>(wins.size(), 24);
    const WindowEntry* autoDetectedWin = nullptr;
    for (size_t i = 0; i < maxWins; ++i) {
        if (!cfg.clip.autoDetectGame && (wins[i].selected || (tel.armed && wins[i].hwndValue == tel.armedHwnd))) {
            currentIdx = static_cast<int>(i + 2);
            break;
        }
        if (cfg.clip.autoDetectGame) {
            if (tel.armed && wins[i].hwndValue == tel.armedHwnd) autoDetectedWin = &wins[i];
            else if (!autoDetectedWin && (wins[i].category == AppCategory::Game || wins[i].category == AppCategory::Emulator)) autoDetectedWin = &wins[i];
        }
    }

    std::vector<DropItem> items;
    items.reserve(maxWins + 2);
    items.push_back({L"None (Idle)", L"Pause capture until you pick a game", L"", nullptr, 0x475569, false});
    if (autoDetectedWin) {
        const std::wstring aname = autoDetectedWin->displayName.empty() ? theme::shortGameLabel(autoDetectedWin->exeName) : autoDetectedWin->displayName;
        ID2D1Bitmap1* aico = icons.getForWindow(gfx.dc(), *autoDetectedWin);
        items.push_back({aname, L"Auto-detected · " + autoDetectedWin->exeName, L"AUTO", aico, autoDetectedWin->brandRgb, autoDetectedWin->pinned});
    } else {
        items.push_back({L"Auto — Known Games", L"Auto-detects Steam, Epic, Xbox, Riot & all installed games", L"AUTO", nullptr, 0x3B82F6, false});
    }
    for (size_t i = 0; i < maxWins; ++i) {
        const auto& wn = wins[i];
        ID2D1Bitmap1* ico = (dropOpen || static_cast<int>(i + 2) == currentIdx) ? icons.getForWindow(gfx.dc(), wn) : nullptr;
        const std::wstring name = wn.displayName.empty() ? theme::shortGameLabel(wn.exeName) : wn.displayName;
        std::wstring sub = (wn.title == name) ? wn.exeName : wn.title;
        if (sub.size() > 44) sub = sub.substr(0, 44) + L"...";
        std::wstring badge = wn.pinned ? L"PIN" : catalog::categoryTag(wn.category);
        items.push_back({name, sub, badge, ico, wn.brandRgb, wn.pinned});
    }

    int dropIdx = currentIdx;
    const float rowY = srcCard.top + 38.f;
    if (w.iconDropdown(100, {sx, rowY, sr - 134.f, rowY + 38.f}, L"", items, dropIdx)) {
        if (dropIdx <= 0) {
            cfg.clip.autoDetectGame = false; engine.selectOnlyWindow(0); res.configDirty = true;
        } else if (dropIdx == 1) {
            cfg.clip.autoDetectGame = true; engine.selectOnlyWindow(0); res.configDirty = true;
        } else if (static_cast<size_t>(dropIdx - 2) < maxWins) {
            cfg.clip.autoDetectGame = false; engine.selectOnlyWindow(wins[static_cast<size_t>(dropIdx - 2)].hwndValue); res.configDirty = true;
        }
    }

    const WindowEntry* pinTarget = (currentIdx >= 2 && static_cast<size_t>(currentIdx - 2) < maxWins)
        ? &wins[static_cast<size_t>(currentIdx - 2)] : autoDetectedWin;
    const bool canPin = (pinTarget != nullptr);
    const bool isPinned = canPin && pinTarget->pinned;
    if (w.button(101, {sr - 126.f, rowY, sr - 46.f, rowY + 38.f}, isPinned ? L"Pinned" : L"Pin",
                 isPinned ? BtnStyle::Primary : BtnStyle::Secondary, canPin)) {
        engine.toggleExePinned(pinTarget->exeName, cfg); res.configDirty = true;
    }
    if (w.iconButton(109, {sr - 38.f, rowY, sr, rowY + 38.f}, IconKind::Refresh, false, BtnStyle::Secondary)) {
        res.refreshWindowsClicked = true;
    }

    // 2. Lower Responsive Split Grid (Left: Replay Buffer & CTA | Right: Quick Options & Live Pipeline)
    const float topY = srcCard.bottom + 14.f;
    const float leftW = std::floor((pw - 14.f) * 0.56f);
    const D2D1_RECT_F bufCard{pane.left, topY, pane.left + leftW, pane.bottom};
    gfx.drawSurfaceCard(bufCard, 10.f, pal);

    const float bx = bufCard.left + 18.f, br = bufCard.right - 18.f;
    float by = bufCard.top + 14.f;
    gfx.drawText(L"REPLAY BUFFER", {bx, by, br - 130.f, by + 16.f}, 4, pal.textMuted);
    const double estMb = (static_cast<double>(cfg.clip.bitrateMbps) * cfg.clip.durationSec) / 8.0;
    wchar_t estBuf[64]{}; std::swprintf(estBuf, 64, L"~%.0f MB %s", estMb, cfg.clip.useDiskRing ? L"on disk" : L"in RAM");
    gfx.drawText(estBuf, {br - 140.f, by, br, by + 16.f}, 5, pal.textSecondary, DWRITE_TEXT_ALIGNMENT_TRAILING);

    by += 26.f;
    const int prevPre = cfg.clip.durationPreset;
    if (w.segmented(102, {bx, by, br, by + 34.f}, {L"15s", L"30s", L"60s", L"5m", L"Custom"}, cfg.clip.durationPreset) &&
        cfg.clip.durationPreset != prevPre) {
        const int mapD[4] = {15, 30, 60, 300};
        if (cfg.clip.durationPreset < 4) cfg.clip.durationSec = mapD[cfg.clip.durationPreset];
        res.configDirty = true;
    }

    by += 48.f;
    float durF = static_cast<float>(cfg.clip.durationSec);
    const float maxDur = cfg.clip.useDiskRing ? 1200.f : 180.f;
    if (w.slider(103, {bx, by, br, by + 44.f}, L"Replay Length", durF, 5.f, maxDur, L"s")) {
        cfg.clip.durationSec = static_cast<int>(std::round(durF));
        cfg.clip.durationPreset = (cfg.clip.durationSec == 15 ? 0 : cfg.clip.durationSec == 30 ? 1 : cfg.clip.durationSec == 60 ? 2 : cfg.clip.durationSec == 300 ? 3 : 4);
        res.configDirty = true;
    }

    // Live buffer fill progress bar
    by += 58.f;
    const float fillRatio = (cfg.clip.durationSec > 0) ? std::clamp(static_cast<float>(tel.bufferedSec / cfg.clip.durationSec), 0.f, 1.f) : 0.f;
    wchar_t fillLbl[64]{}; std::swprintf(fillLbl, 64, L"%.0fs / %ds buffered", tel.bufferedSec, cfg.clip.durationSec);
    gfx.drawText(L"BUFFER FILL", {bx, by, br - 130.f, by + 15.f}, 4, pal.textMuted);
    gfx.drawText(fillLbl, {br - 140.f, by, br, by + 15.f}, 5, tel.capturing ? pal.statusOk : pal.textSecondary, DWRITE_TEXT_ALIGNMENT_TRAILING);
    by += 20.f;
    gfx.drawRoundedRect({bx, by, br, by + 7.f}, 3.5f, pal.bgWell, pal.borderSubtle, 1.0f);
    if (fillRatio > 0.01f) {
        gfx.drawRoundedRect({bx, by, bx + std::max(7.f, (br - bx) * fillRatio), by + 7.f}, 3.5f,
                            tel.capturing ? pal.statusOk : pal.accent, {0, 0, 0, 0}, 0.f);
    }

    // Active Configuration Summary Strip (balances Replay card cleanly above CTA)
    const float ctaY = bufCard.bottom - 58.f;
    if (ctaY - (by + 24.f) >= 84.f) {
        const float sy = by + 22.f, sh = 50.f, sw = (br - bx - 16.f) / 3.f;
        const wchar_t* codecNm[4] = {L"Auto", L"AV1", L"HEVC", L"H.264"};
        wchar_t vidMeta[48]{};
        std::swprintf(vidMeta, 48, L"%s · %d Mbps", codecNm[std::clamp(cfg.clip.codecPref, 0, 3)], cfg.clip.bitrateMbps);
        const std::wstring audMeta = cfg.audio.captureMic
            ? (cfg.audio.separateAudioTracks ? L"Game + Mic (2T)" : L"Game + Mic")
            : (cfg.audio.captureGameAudio ? L"Game Only" : L"Muted");
        drawMetricTile(gfx, pal, {bx, sy, bx + sw, sy + sh}, L"HOTKEY", winenum::formatHotkey(cfg.clip.hotkey), pal.textPrimary);
        const D2D1_RECT_F audTile{bx + sw + 8.f, sy, bx + sw * 2.f + 8.f, sy + sh};
        drawMetricTile(gfx, pal, audTile, L"AUDIO", audMeta, pal.textPrimary);
        if (tel.capturing) {
            const float mw = (audTile.right - audTile.left - 24.f) * 0.5f;
            const float my = audTile.bottom - 5.f;
            gfx.drawRoundedRect({audTile.left + 10.f, my, audTile.left + 10.f + mw, my + 2.5f}, 1.f, pal.bgSurface, {0, 0, 0, 0}, 0.f);
            if (tel.gameAudioPeak > 0.01f) gfx.drawRoundedRect({audTile.left + 10.f, my, audTile.left + 10.f + mw * std::clamp(tel.gameAudioPeak, 0.f, 1.f), my + 2.5f}, 1.f, pal.statusOk, {0, 0, 0, 0}, 0.f);
            gfx.drawRoundedRect({audTile.left + 14.f + mw, my, audTile.right - 10.f, my + 2.5f}, 1.f, pal.bgSurface, {0, 0, 0, 0}, 0.f);
            if (tel.micAudioPeak > 0.01f) gfx.drawRoundedRect({audTile.left + 14.f + mw, my, audTile.left + 14.f + mw + mw * std::clamp(tel.micAudioPeak, 0.f, 1.f), my + 2.5f}, 1.f, pal.accent, {0, 0, 0, 0}, 0.f);
        }
        drawMetricTile(gfx, pal, {bx + (sw + 8.f) * 2.f, sy, br, sy + sh}, L"PROFILE", vidMeta, pal.textPrimary);
    }

    // Primary CTA row anchored to bottom of Replay card
    const bool canSnap = tel.capturing || tel.bufferedSec >= 0.6;
    if (w.button(104, {bx, ctaY, br - 134.f, ctaY + 42.f}, L"Snap Clip", BtnStyle::Primary, canSnap, winenum::formatHotkey(cfg.clip.hotkey))) {
        res.clipNowClicked = true;
    }
    if (w.button(105, {br - 126.f, ctaY, br, ctaY + 42.f}, L"Open Folder", BtnStyle::Secondary)) res.openFolderClicked = true;
    if (!canSnap) {
        gfx.drawText(L"Pick a game above or choose Auto — Known Games to start buffering.",
                     {bx, ctaY - 22.f, br, ctaY - 6.f}, 4, pal.textMuted);
    }

    // Right Column: Quick Options Card + Live Pipeline Card
    const float rx0 = bufCard.right + 14.f;
    const float optH = std::min(198.f, (pane.bottom - topY - 14.f) * 0.54f);
    const D2D1_RECT_F optCard{rx0, topY, pane.right, topY + optH};
    gfx.drawSurfaceCard(optCard, 10.f, pal);
    const float ox = optCard.left + 16.f, orr = optCard.right - 16.f;
    float oy = optCard.top + 14.f;
    gfx.drawText(L"QUICK OPTIONS", {ox, oy, orr, oy + 15.f}, 4, pal.textMuted);
    oy += 22.f;
    const float rowGap = std::clamp((optCard.bottom - oy - 12.f) / 3.f, 40.f, 52.f);
    if (w.toggle(106, {ox, oy, orr, oy + rowGap - 4.f}, L"Selected Windows Only", L"Ignore desktop and unselected apps", cfg.clip.onlySelectedWindows)) res.configDirty = true;
    oy += rowGap;
    if (w.toggle(107, {ox, oy, orr, oy + rowGap - 4.f}, L"Record Microphone", L"Capture your voice with gameplay", cfg.audio.captureMic)) res.configDirty = true;
    oy += rowGap;
    if (w.toggle(108, {ox, oy, orr, oy + rowGap - 4.f}, L"Separate Audio Tracks", L"Split game & mic for editing", cfg.audio.separateAudioTracks, cfg.audio.captureMic)) res.configDirty = true;

    const D2D1_RECT_F metCard{rx0, optCard.bottom + 14.f, pane.right, pane.bottom};
    gfx.drawSurfaceCard(metCard, 10.f, pal);
    const float mx = metCard.left + 16.f, mr = metCard.right - 16.f;
    gfx.drawText(L"LIVE PIPELINE", {mx, metCard.top + 14.f, mr, metCard.top + 29.f}, 4, pal.textMuted);
    const float tw = (mr - mx - 10.f) * 0.5f;
    const float ty0 = metCard.top + 38.f, th = std::max(44.f, (metCard.bottom - ty0 - 24.f) * 0.5f);
    wchar_t outStr[48]{}, ramStr[48]{}, ringStr[48]{};
    if (tel.encodeW > 0) std::swprintf(outStr, 48, L"%ux%u · %dfps", tel.encodeW, tel.encodeH, cfg.clip.fps);
    else std::swprintf(outStr, 48, L"%s · %dfps", cfg.clip.resPreset == 2 ? L"720p" : (cfg.clip.resPreset == 1 ? L"1080p" : L"Native"), cfg.clip.fps);
    std::swprintf(ringStr, 48, L"%s · %.1f MB", tel.diskRingActive ? L"Disk" : L"RAM", tel.ringMegabytes);
    std::swprintf(ramStr, 48, L"%.1f MB WS", tel.processWsMb);

    drawMetricTile(gfx, pal, {mx, ty0, mx + tw, ty0 + th}, L"ENCODER", tel.capturing ? tel.codecLabel : L"Standby", tel.capturing ? pal.statusOk : pal.textSecondary);
    drawMetricTile(gfx, pal, {mx + tw + 10.f, ty0, mr, ty0 + th}, L"OUTPUT", outStr, pal.textPrimary);
    drawMetricTile(gfx, pal, {mx, ty0 + th + 10.f, mx + tw, ty0 + th * 2.f + 10.f}, L"RING BUFFER", ringStr, pal.textPrimary);
    drawMetricTile(gfx, pal, {mx + tw + 10.f, ty0 + th + 10.f, mr, ty0 + th * 2.f + 10.f}, L"MEMORY", ramStr, pal.accent);
}

} // namespace snapback
