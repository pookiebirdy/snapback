// ui_settings.cpp — C++20, Windows Direct2D. Matte obsidian 2-column settings with live audio meters & category rail.
#include "ui_tabs.hpp"
#include "window_enum.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace snapback {
namespace {

constexpr float kRailW = 196.f;
constexpr float kMaxContentW = 680.f;

void drawSectionHeading(GfxD2D& gfx, const theme::Palette& pal, float x, float r, float& y,
                        const wchar_t* title, const wchar_t* subtitle = nullptr) {
    gfx.drawText(title, {x, y, r, y + 24.f}, 0, pal.textPrimary);
    y += 24.f;
    if (subtitle && subtitle[0] != L'\0') {
        gfx.drawText(subtitle, {x, y, r, y + 18.f}, 3, pal.textSecondary);
        y += 22.f;
    }
    y += 8.f;
}

void drawHairline(GfxD2D& gfx, const theme::Palette& pal, float x, float r, float& y, float padTop = 8.f, float padBot = 10.f) {
    y += padTop;
    const D2D1_RECT_F hr = gfx.snapHairline({x, y, r, y + 1.f});
    gfx.setColor(pal.borderSubtle);
    gfx.dc()->FillRectangle({x, hr.top, r, hr.top + 1.f / gfx.dpiScale()}, gfx.brush());
    y += 1.f + padBot;
}

int storageCapIndex(int gb) {
    if (gb <= 0) return 0;
    if (gb <= 15) return 1;
    if (gb <= 35) return 2;
    if (gb <= 75) return 3;
    return 4;
}

} // namespace

void renderSetupView(UiWidgets& w, GfxD2D& gfx, IconCache& icons, const theme::Palette& pal, D2D1_RECT_F pane,
                     AppSettings& cfg, AppRuntime& rt, ClipEngine& engine,
                     const std::vector<WindowEntry>& wins, const std::vector<MicDevice>& mics,
                     bool dropOpen, FrameResult& res) {
    static float s_measuredContentH[4] = {640.f, 520.f, 380.f, 420.f};

    // Left 196px category rail
    const D2D1_RECT_F railRc{pane.left, pane.top, pane.left + kRailW, pane.bottom};
    gfx.drawRoundedRect(railRc, theme::kMetrics.stageRadius, pal.bgRail, pal.borderSubtle, 1.0f);

    const float rx0 = railRc.left + 10.f;
    const float rx1 = railRc.right - 10.f;
    float ry = railRc.top + 16.f;
    gfx.drawText(L"SETTINGS", {rx0 + 8.f, ry, rx1, ry + 16.f}, 4, pal.textMuted);
    ry += 24.f;

    struct CatDef { IconKind icon; const wchar_t* label; };
    const CatDef cats[4] = {
        {IconKind::RecordDot, L"Capture"},
        {IconKind::Headphones, L"Audio"},
        {IconKind::Folder, L"Clips & Storage"},
        {IconKind::Sliders, L"System"}
    };

    const int activeCat = std::clamp(rt.settingsCategory, 0, 3);
    for (int i = 0; i < 4; ++i) {
        if (w.navRailItem(500 + i, {rx0, ry, rx1, ry + 36.f}, cats[i].icon, cats[i].label, 0, activeCat == i)) {
            if (rt.settingsCategory != i) {
                rt.settingsCategory = i;
                rt.settingsScroll = 0.f;
            }
        }
        ry += 40.f;
    }

    // Bottom live status footer in rail
    const auto& tel = rt.engine;
    const D2D1_RECT_F footRc{railRc.left + 10.f, railRc.bottom - 52.f, railRc.right - 10.f, railRc.bottom - 10.f};
    gfx.drawRoundedRect(footRc, 9.f, pal.bgSurface, pal.borderSubtle, 1.0f);
    const Rgba dotCol = tel.capturing ? pal.statusOk : (tel.pausedOccluded ? pal.statusWarn : pal.textMuted);
    gfx.setColor(dotCol);
    gfx.dc()->FillEllipse(D2D1::Ellipse({footRc.left + 12.f, footRc.top + 15.f}, 3.5f, 3.5f), gfx.brush());

    const std::wstring codecTxt = tel.codecLabel.empty() ? L"Auto" : tel.codecLabel;
    const std::wstring hkTxt = winenum::formatHotkey(cfg.clip.hotkey);
    wchar_t line1[64]{}, line2[64]{};
    std::swprintf(line1, 64, L"%s \u00B7 %s", codecTxt.c_str(), tel.diskRingActive ? L"Disk" : L"RAM");
    std::swprintf(line2, 64, L"%s \u00B7 %.0fs/%ds", hkTxt.c_str(), tel.bufferedSec, cfg.clip.durationSec);
    gfx.drawText(line1, {footRc.left + 21.f, footRc.top + 6.f, footRc.right - 8.f, footRc.top + 22.f}, 6, pal.textPrimary);
    gfx.drawText(line2, {footRc.left + 21.f, footRc.top + 21.f, footRc.right - 8.f, footRc.top + 37.f}, 6, pal.textSecondary);

    // Right scrollable column (centered max-width 680px)
    const D2D1_RECT_F rightPane{railRc.right + 14.f, pane.top, pane.right, pane.bottom};
    gfx.drawRoundedRect(rightPane, theme::kMetrics.stageRadius, pal.bgSurface, pal.borderSubtle, 1.0f);

    const float viewW = std::max(1.f, (rightPane.right - rightPane.left) - 44.f);
    const float viewH = std::max(1.f, (rightPane.bottom - rightPane.top) - 24.f);
    const float colW = std::min(kMaxContentW, viewW);
    const float x = rightPane.left + std::floor(((rightPane.right - rightPane.left) - colW) * 0.5f);
    const float r = x + colW;

    const float estMaxSc = std::max(0.f, s_measuredContentH[activeCat] - viewH);
    rt.settingsScroll = std::clamp(rt.settingsScroll, 0.f, estMaxSc);

    const D2D1_RECT_F clipBox{
        std::floor(rightPane.left + 1.f),
        std::floor(rightPane.top + 1.f),
        std::ceil(rightPane.right - 10.f),
        std::ceil(rightPane.bottom - 1.f)
    };
    gfx.dc()->PushAxisAlignedClip(clipBox, D2D1_ANTIALIAS_MODE_ALIASED);

    const float yStart = rightPane.top + 22.f - rt.settingsScroll;
    float y = yStart;

    if (activeCat == 0) {
        renderCaptureSettingsSection(w, gfx, icons, pal, x, r, y, cfg, rt, engine, wins, dropOpen, res);
    } else if (activeCat == 1) {
        drawSectionHeading(gfx, pal, x, r, y, L"Audio", L"Game audio, microphone device, and volume levels.");

        if (w.toggle(520, {x, y, r, y + 40.f}, L"Capture Game Audio", L"Record game sound in every clip", cfg.audio.captureGameAudio)) {
            res.configDirty = true;
        }
        y += 46.f;
        float gv = cfg.audio.gameVolume * 100.f;
        if (w.slider(521, {x, y, r, y + 42.f}, L"Game Volume", gv, 0.f, 150.f, L"%", cfg.audio.captureGameAudio)) {
            cfg.audio.gameVolume = gv / 100.f;
            res.configDirty = true;
        }
        y += 48.f;
        w.peakMeterBar({x, y, r, y + 18.f}, L"GAME", rt.motion.gameMeter.value, rt.gamePeakHold, pal.waveGame, cfg.audio.captureGameAudio);
        y += 24.f;
        if (w.toggle(522, {x, y, r, y + 40.f}, L"Game Audio Only", L"Mute Discord and browsers from your game track", cfg.audio.processLoopbackOnly, cfg.audio.captureGameAudio)) {
            res.configDirty = true;
        }
        y += 42.f;

        drawHairline(gfx, pal, x, r, y);

        if (w.toggle(523, {x, y, r, y + 40.f}, L"Record Microphone", L"Capture your voice alongside gameplay", cfg.audio.captureMic)) {
            res.configDirty = true;
        }
        y += 48.f;

        std::vector<std::wstring> micNames;
        micNames.reserve(std::max<size_t>(1, mics.size()));
        int micIdx = 0;
        for (size_t i = 0; i < mics.size() && i < 12; ++i) {
            if (i == 0 && mics[i].id.empty() && mics[i].name.find(L"Default") == std::wstring::npos) {
                micNames.push_back(L"Default (" + mics[i].name + L")");
            } else {
                micNames.push_back(mics[i].name);
            }
            if (!cfg.audio.micDeviceId.empty() && mics[i].id == cfg.audio.micDeviceId) {
                micIdx = static_cast<int>(i);
            }
        }
        if (micNames.empty()) micNames.push_back(L"Default (System Microphone)");
        if (w.dropdown(524, {x, y, r, y + 52.f}, L"Microphone Device", micNames, micIdx) && static_cast<size_t>(micIdx) < mics.size()) {
            cfg.audio.micDeviceId = mics[static_cast<size_t>(micIdx)].id;
            res.configDirty = true;
        }
        y += 60.f;

        float mv = cfg.audio.micVolume * 100.f;
        if (w.slider(525, {x, y, r, y + 42.f}, L"Mic Volume", mv, 0.f, 250.f, L"%", cfg.audio.captureMic)) {
            cfg.audio.micVolume = mv / 100.f;
            res.configDirty = true;
        }
        y += 48.f;
        w.peakMeterBar({x, y, r, y + 18.f}, L"MIC", rt.motion.micMeter.value, rt.micPeakHold, pal.waveMic, cfg.audio.captureMic);
        y += 24.f;

        drawHairline(gfx, pal, x, r, y);

        if (w.toggle(526, {x, y, r, y + 42.f}, L"Separate Audio Tracks", L"Keep Game and Mic separate so you can adjust them in Editor", cfg.audio.separateAudioTracks, cfg.audio.captureMic)) {
            res.configDirty = true;
        }
        y += 44.f;
    } else if (activeCat == 2) {
        drawSectionHeading(gfx, pal, x, r, y, L"Clips & Storage", L"Output directory, folder hierarchy, disk limits, and playback defaults.");

        gfx.drawText(L"Output Folder", {x, y, r, y + 16.f}, 4, pal.textSecondary);
        y += 22.f;
        const D2D1_RECT_F pathWell{x, y, r - 186.f, y + 36.f};
        gfx.drawRoundedRect(pathWell, theme::kMetrics.controlRadius, pal.bgWell, pal.borderSubtle, 1.0f);
        gfx.drawText(cfg.clip.outputFolder, {pathWell.left + 12.f, pathWell.top, pathWell.right - 12.f, pathWell.bottom}, 5, pal.textPrimary);
        if (w.button(530, {r - 178.f, y, r - 98.f, y + 36.f}, L"Browse", BtnStyle::Secondary)) {
            res.browseFolderClicked = true;
        }
        if (w.button(531, {r - 92.f, y, r, y + 36.f}, L"Open Folder", BtnStyle::Secondary)) {
            res.openFolderClicked = true;
        }
        y += 46.f;

        drawHairline(gfx, pal, x, r, y);

        bool org = cfg.clip.organizeByGame;
        if (w.toggle(532, {x, y, r, y + 40.f}, L"Organize by Game & Date", L"Automatically group saved replays into game and date subfolders", org)) {
            cfg.clip.organizeByGame = org;
            cfg.clip.organizeByDate = org;
            res.configDirty = true;
        }
        y += 48.f;

        gfx.drawText(L"Storage Cap", {x, y, r, y + 16.f}, 4, pal.textSecondary);
        y += 22.f;
        int capIdx = storageCapIndex(cfg.clip.maxStorageGb);
        if (w.segmented(533, {x, y, r, y + 32.f}, {L"Unlimited", L"10 GB", L"25 GB", L"50 GB", L"100 GB"}, capIdx)) {
            constexpr int kCaps[5] = {0, 10, 25, 50, 100};
            cfg.clip.maxStorageGb = kCaps[std::clamp(capIdx, 0, 4)];
            res.configDirty = true;
        }
        y += 42.f;

        drawHairline(gfx, pal, x, r, y);

        if (w.toggle(534, {x, y, r, y + 40.f}, L"Open Clips in Fullscreen", L"Enter cinema theater immediately when clicking a clip in Library", cfg.clip.openClipsFullscreen)) {
            res.configDirty = true;
        }
        y += 44.f;
        if (w.toggle(535, {x, y, r, y + 40.f}, L"Clip Saved Chime", L"Play a subtle confirmation tone after a replay is written to disk", cfg.audio.clipChime)) {
            res.configDirty = true;
        }
        y += 44.f;
    } else {
        drawSectionHeading(gfx, pal, x, r, y, L"System", L"Startup, tray behavior, and appearance.");

        if (w.toggle(540, {x, y, r, y + 40.f}, L"Boot up with Windows", L"Launch Snapback automatically when you sign in", cfg.startup.runOnStartup)) {
            res.startupDirty = true;
            res.configDirty = true;
        }
        y += 44.f;
        if (w.toggle(541, {x, y, r, y + 40.f}, L"Start in Tray", L"Start quietly in the background without opening the window", cfg.startup.startMinimized)) {
            res.startupDirty = true;
            res.configDirty = true;
        }
        y += 44.f;
        if (w.toggle(543, {x, y, r, y + 40.f}, L"Keep Running in Tray", L"Stay running in the tray when you close the window", cfg.startup.closeToTray)) {
            cfg.startup.minimizeToTray = false;
            res.startupDirty = true;
            res.configDirty = true;
        }
        y += 42.f;

        drawHairline(gfx, pal, x, r, y);

        gfx.drawText(L"Accent Color", {x, y, x + 130.f, y + 30.f}, 2, pal.textPrimary);
        if (w.colorSwatches(544, {x + 140.f, y + 2.f, r, y + 28.f}, cfg.style.accentIdx, cfg.style.useCustomAccent)) {
            res.configDirty = true;
        }
        y += 40.f;
        if (w.toggle(545, {x, y, r, y + 40.f}, L"Smooth Motion", L"Enable smooth transitions and animations", cfg.style.smoothAnims)) {
            res.configDirty = true;
        }
        y += 42.f;

        drawHairline(gfx, pal, x, r, y);

        static bool sConfirmReset = false;
        gfx.drawText(L"Reset All Settings", {x, y, r - 170.f, y + 20.f}, 2, pal.textPrimary);
        gfx.drawText(sConfirmReset ? L"Click confirm to restore factory defaults." : L"Restore default capture, audio, and hotkey values.",
                     {x, y + 20.f, r - 170.f, y + 36.f}, 3, sConfirmReset ? pal.statusWarn : pal.textSecondary);
        if (w.button(546, {r - 158.f, y + 2.f, r, y + 36.f},
                     sConfirmReset ? L"Confirm Reset" : L"Reset Settings",
                     sConfirmReset ? BtnStyle::Danger : BtnStyle::Secondary)) {
            if (sConfirmReset) {
                sConfirmReset = false;
                res.resetClicked = true;
            } else {
                sConfirmReset = true;
            }
        }
        if (sConfirmReset && w.input() && w.input()->pressed && !w.hit({r - 158.f, y + 2.f, r, y + 36.f})) {
            sConfirmReset = false;
        }
        y += 46.f;
    }

    const float measuredH = (y - yStart) + 34.f;
    s_measuredContentH[activeCat] = measuredH;

    gfx.dc()->PopAxisAlignedClip();
    w.scrollbar(590, {rightPane.right - 7.f, rightPane.top + 8.f, rightPane.right - 1.f, rightPane.bottom - 8.f},
                measuredH, viewH, rt.settingsScroll);
}

} // namespace snapback
