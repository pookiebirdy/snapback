// ui_capture.cpp — C++20, Windows Direct2D. Compact live capture card, hotkey rebind, encoding & behavior settings.
#include "ui_tabs.hpp"
#include "game_catalog.hpp"
#include "window_enum.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace snapback {
namespace {

void drawHairline(GfxD2D& gfx, const theme::Palette& pal, float x, float r, float& y, float padTop = 8.f, float padBot = 10.f) {
    y += padTop;
    const D2D1_RECT_F hr = gfx.snapHairline({x, y, r, y + 1.f});
    gfx.setColor(pal.borderSubtle);
    gfx.dc()->FillRectangle({x, hr.top, r, hr.top + 1.f / gfx.dpiScale()}, gfx.brush());
    y += 1.f + padBot;
}

} // namespace

void renderCaptureSettingsSection(UiWidgets& w, GfxD2D& gfx, IconCache& icons, const theme::Palette& pal,
                                  float x, float r, float& y, AppSettings& cfg, AppRuntime& rt,
                                  ClipEngine& engine, const std::vector<WindowEntry>& wins,
                                  bool dropOpen, FrameResult& res) {
    const auto& tel = rt.engine;

    gfx.drawText(L"Capture", {x, y, r, y + 24.f}, 0, pal.textPrimary);
    y += 24.f;
    gfx.drawText(L"Target window selection, instant replay length, and hardware encoding.",
                 {x, y, r, y + 18.f}, 3, pal.textSecondary);
    y += 30.f;

    // 1. Compact Live Capture Card
    const D2D1_RECT_F cardRc{x, y, r, y + 126.f};
    gfx.drawRoundedRect(cardRc, theme::kMetrics.cardRadius, pal.bgWell, pal.borderSubtle, 1.0f);
    const float cx = cardRc.left + 16.f;
    const float cr = cardRc.right - 16.f;
    float cy = cardRc.top + 12.f;

    // Header row: status dot + LIVE/IDLE + codec chip
    const Rgba stCol = tel.capturing ? pal.statusOk : (tel.pausedOccluded ? pal.statusWarn : (cfg.clip.autoDetectGame ? pal.accent : pal.textMuted));
    const wchar_t* stTxt = tel.capturing ? L"ARMED \u00B7 LIVE" : (tel.pausedOccluded ? L"PAUSED" : (cfg.clip.autoDetectGame ? L"AUTO-ARMED" : L"IDLE"));
    gfx.setColor(stCol);
    gfx.dc()->FillEllipse(D2D1::Ellipse({cx + 4.f, cy + 8.f}, 3.5f, 3.5f), gfx.brush());
    gfx.drawText(stTxt, {cx + 14.f, cy, cx + 160.f, cy + 16.f}, 4, stCol);

    const std::wstring codecChip = (tel.codecLabel.empty() ? L"Auto" : tel.codecLabel);
    if (codecChip != L"Auto") {
        const float chipW = std::clamp(static_cast<float>(codecChip.size()) * 6.8f + 18.f, 64.f, 170.f);
        const D2D1_RECT_F chipRc{cr - chipW, cy - 1.f, cr, cy + 18.f};
        gfx.drawRoundedRect(chipRc, 6.f, pal.bgActivePill, pal.borderDefault, 1.0f);
        gfx.drawText(codecChip, chipRc, 6, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // Armed Game iconDropdown + Pin + Refresh
    cy += 24.f;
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
    items.push_back({L"None (Idle)", L"Pause capture until you pick a window", L"", nullptr, 0x475569, false});
    if (autoDetectedWin) {
        const std::wstring aname = autoDetectedWin->displayName.empty() ? theme::shortGameLabel(autoDetectedWin->exeName) : autoDetectedWin->displayName;
        ID2D1Bitmap1* aico = icons.getForWindow(gfx.dc(), *autoDetectedWin);
        items.push_back({aname, L"Auto-detected \u00B7 " + autoDetectedWin->exeName, L"AUTO", aico, autoDetectedWin->brandRgb, autoDetectedWin->pinned});
    } else {
        items.push_back({L"Auto \u2014 Known Games", L"Automatically targets detected games & emulators", L"AUTO", nullptr, 0x5B9DF9, false});
    }
    for (size_t i = 0; i < maxWins; ++i) {
        const auto& wn = wins[i];
        ID2D1Bitmap1* ico = (dropOpen || static_cast<int>(i + 2) == currentIdx) ? icons.getForWindow(gfx.dc(), wn) : nullptr;
        const std::wstring name = wn.displayName.empty() ? theme::shortGameLabel(wn.exeName) : wn.displayName;
        std::wstring sub = (wn.title == name) ? wn.exeName : wn.title;
        if (sub.size() > 42) sub = sub.substr(0, 42) + L"...";
        std::wstring badge = wn.pinned ? L"PIN" : catalog::categoryTag(wn.category);
        items.push_back({name, sub, badge, ico, wn.brandRgb, wn.pinned});
    }

    int dropIdx = currentIdx;
    if (w.iconDropdown(600, {cx, cy, cr - 118.f, cy + 36.f}, L"", items, dropIdx)) {
        if (dropIdx <= 0) {
            cfg.clip.autoDetectGame = false;
            engine.selectOnlyWindow(0);
            res.configDirty = true;
        } else if (dropIdx == 1) {
            cfg.clip.autoDetectGame = true;
            engine.selectOnlyWindow(0);
            res.configDirty = true;
        } else if (static_cast<size_t>(dropIdx - 2) < maxWins) {
            cfg.clip.autoDetectGame = false;
            engine.selectOnlyWindow(wins[static_cast<size_t>(dropIdx - 2)].hwndValue);
            res.configDirty = true;
        }
    }

    const WindowEntry* pinTarget = (currentIdx >= 2 && static_cast<size_t>(currentIdx - 2) < maxWins)
        ? &wins[static_cast<size_t>(currentIdx - 2)] : autoDetectedWin;
    const bool canPin = (pinTarget != nullptr);
    const bool isPinned = canPin && pinTarget->pinned;
    if (w.button(601, {cr - 110.f, cy, cr - 42.f, cy + 36.f}, isPinned ? L"Pinned" : L"Pin",
                 isPinned ? BtnStyle::Primary : BtnStyle::Secondary, canPin)) {
        engine.toggleExePinned(pinTarget->exeName, cfg);
        res.configDirty = true;
    }
    if (w.iconButton(602, {cr - 36.f, cy, cr, cy + 36.f}, IconKind::Refresh, false, BtnStyle::Secondary)) {
        res.refreshWindowsClicked = true;
    }

    // Resolution / FPS / RAM readout + slim replay buffer progress bar
    cy += 46.f;
    wchar_t metrics[96]{}, bufTxt[48]{};
    if (tel.encodeW > 0) {
        std::swprintf(metrics, 96, L"%ux%u \u00B7 %dfps \u00B7 %.0f MB RAM \u00B7 %s %.1f MB",
                      tel.encodeW, tel.encodeH, cfg.clip.fps, tel.processWsMb,
                      tel.diskRingActive ? L"Disk" : L"Ring", tel.ringMegabytes);
    } else {
        const wchar_t* resNm = (cfg.clip.resPreset == 2) ? L"720p" : (cfg.clip.resPreset == 1 ? L"1080p" : L"Native");
        std::swprintf(metrics, 96, L"%s \u00B7 %dfps \u00B7 %.0f MB RAM", resNm, cfg.clip.fps, tel.processWsMb);
    }
    std::swprintf(bufTxt, 48, L"%.0fs / %ds buffered", tel.bufferedSec, cfg.clip.durationSec);
    gfx.drawText(metrics, {cx, cy, cr - 130.f, cy + 16.f}, 5, pal.textSecondary);
    gfx.drawText(bufTxt, {cr - 136.f, cy, cr, cy + 16.f}, 5, tel.capturing ? pal.statusOk : pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);

    cy += 20.f;
    const float fillRatio = (cfg.clip.durationSec > 0)
        ? std::clamp(static_cast<float>(tel.bufferedSec / cfg.clip.durationSec), 0.f, 1.f) : 0.f;
    gfx.drawRoundedRect({cx, cy, cr, cy + 5.f}, 2.5f, pal.bgChrome, pal.borderSubtle, 0.9f);
    if (fillRatio > 0.005f) {
        gfx.drawRoundedRect({cx, cy, cx + std::max(4.f, (cr - cx) * fillRatio), cy + 5.f},
                            2.5f, tel.capturing ? pal.statusOk : pal.accent, {0.f, 0.f, 0.f, 0.f}, 0.f);
    }

    y = cardRc.bottom + 18.f;

    // 2. Save Clip Hotkey
    gfx.drawText(L"Save Clip Hotkey", {x, y, x + 220.f, y + 34.f}, 2, pal.textPrimary);
    const std::wstring hkStr = rt.capturingHotkey ? L"Press key..." : winenum::formatHotkey(cfg.clip.hotkey);
    const float capW = rt.capturingHotkey ? 156.f : std::clamp(static_cast<float>(hkStr.size()) * 8.5f + 24.f, 74.f, 156.f);
    const D2D1_RECT_F capRc{r - 92.f - capW, y + 2.f, r - 92.f, y + 32.f};
    if (rt.capturingHotkey) {
        gfx.drawRoundedRect(capRc, 7.f, theme::withAlpha(pal.accent, 0.14f), pal.accent, 1.0f);
        gfx.drawText(hkStr, capRc, 5, pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        gfx.drawKeycap(capRc, hkStr, pal);
    }
    if (w.button(603, {r - 84.f, y + 1.f, r, y + 33.f}, rt.capturingHotkey ? L"Cancel" : L"Rebind",
                 rt.capturingHotkey ? BtnStyle::Primary : BtnStyle::Secondary)) {
        rt.capturingHotkey = !rt.capturingHotkey;
    }
    y += 40.f;

    drawHairline(gfx, pal, x, r, y);

    // 3. Replay Length
    const double estMb = (static_cast<double>(cfg.clip.bitrateMbps) * cfg.clip.durationSec) / 8.0;
    wchar_t estBuf[64]{};
    std::swprintf(estBuf, 64, L"~%.0f MB %s", estMb, cfg.clip.useDiskRing ? L"on disk" : L"in RAM");
    gfx.drawText(L"Replay Length", {x, y, r - 150.f, y + 16.f}, 4, pal.textSecondary);
    gfx.drawText(estBuf, {r - 150.f, y, r, y + 16.f}, 5, pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
    y += 22.f;

    const int prevPre = cfg.clip.durationPreset;
    if (w.segmented(604, {x, y, r, y + 32.f}, {L"15s", L"30s", L"60s", L"5m", L"Custom"}, cfg.clip.durationPreset) &&
        cfg.clip.durationPreset != prevPre) {
        constexpr int kPresetSecs[4] = {15, 30, 60, 300};
        if (cfg.clip.durationPreset < 4) cfg.clip.durationSec = kPresetSecs[cfg.clip.durationPreset];
        res.configDirty = true;
    }
    y += 42.f;

    if (cfg.clip.durationPreset == 4) {
        float durF = static_cast<float>(cfg.clip.durationSec);
        const float maxDur = cfg.clip.useDiskRing ? 1200.f : 180.f;
        if (w.slider(605, {x, y, r, y + 42.f}, L"Custom Duration", durF, 5.f, maxDur, L"s")) {
            cfg.clip.durationSec = static_cast<int>(std::round(durF));
            res.configDirty = true;
        }
        y += 46.f;
    }

    drawHairline(gfx, pal, x, r, y);

    // 4. Video Encoding
    gfx.drawText(L"VIDEO ENCODING", {x, y, r, y + 16.f}, 4, pal.textMuted);
    y += 24.f;

    gfx.drawText(L"Codec", {x, y, r, y + 16.f}, 4, pal.textSecondary);
    if (w.segmented(606, {x, y + 22.f, r, y + 54.f}, {L"Auto", L"AV1", L"HEVC", L"H.264"}, cfg.clip.codecPref)) {
        res.configDirty = true;
    }
    y += 64.f;

    gfx.drawText(L"Quality", {x, y, r, y + 16.f}, 4, pal.textSecondary);
    if (w.segmented(607, {x, y + 22.f, r, y + 54.f}, {L"Compact", L"Balanced", L"Crisp"}, cfg.clip.qualityPreset)) {
        res.configDirty = true;
    }
    y += 64.f;

    const float resW = std::floor((r - x - 12.f) * 0.62f);
    gfx.drawText(L"Resolution", {x, y, x + resW, y + 16.f}, 4, pal.textSecondary);
    if (w.segmented(608, {x, y + 22.f, x + resW, y + 54.f}, {L"Native", L"1080p", L"720p"}, cfg.clip.resPreset)) {
        res.configDirty = true;
    }
    int fpsIdx = (cfg.clip.fps == 30) ? 0 : 1;
    gfx.drawText(L"FPS", {x + resW + 12.f, y, r, y + 16.f}, 4, pal.textSecondary);
    if (w.segmented(609, {x + resW + 12.f, y + 22.f, r, y + 54.f}, {L"30", L"60"}, fpsIdx)) {
        cfg.clip.fps = (fpsIdx == 0) ? 30 : 60;
        res.configDirty = true;
    }
    y += 64.f;

    float mbps = static_cast<float>(cfg.clip.bitrateMbps);
    if (w.slider(610, {x, y, r, y + 42.f}, L"Bitrate Cap", mbps, 6.f, 60.f, L" Mbps")) {
        cfg.clip.bitrateMbps = static_cast<int>(std::round(mbps));
        res.configDirty = true;
    }
    y += 46.f;

    drawHairline(gfx, pal, x, r, y);

    // 5. Capture Behavior Toggles
    gfx.drawText(L"CAPTURE BEHAVIOR", {x, y, r, y + 16.f}, 4, pal.textMuted);
    y += 22.f;

    if (w.toggle(611, {x, y, r, y + 40.f}, L"Disk Replay Buffer", L"Store long replay rings on disk to keep memory usage low", cfg.clip.useDiskRing)) {
        res.configDirty = true;
    }
    y += 42.f;
    if (w.toggle(612, {x, y, r, y + 40.f}, L"Selected Windows Only", L"Ignore desktop and unselected background apps", cfg.clip.onlySelectedWindows)) {
        res.configDirty = true;
    }
    y += 42.f;
    if (w.toggle(613, {x, y, r, y + 40.f}, L"Focused Window Only", L"Pause recording when you alt-tab out of the armed window", cfg.clip.onlyWhenFocused)) {
        res.configDirty = true;
    }
    y += 42.f;
    bool behindWin = !cfg.clip.hideCaptureBorder;
    if (w.toggle(614, {x, y, r, y + 40.f}, L"Capture Behind Windows", L"Disable capture border suppression for layered overlays", behindWin)) {
        cfg.clip.hideCaptureBorder = !behindWin;
        res.configDirty = true;
    }
    y += 42.f;
    if (w.toggle(615, {x, y, r, y + 40.f}, L"Capture Mouse Cursor", L"Include the pointer inside saved gameplay replays", cfg.clip.captureCursor)) {
        res.configDirty = true;
    }
    y += 42.f;
    if (w.toggle(616, {x, y, r, y + 40.f}, L"Skip Idle Frames", L"Throttle frame capture on completely static menus", cfg.clip.adaptiveIdleSkip)) {
        res.configDirty = true;
    }
    y += 44.f;
}

} // namespace snapback
