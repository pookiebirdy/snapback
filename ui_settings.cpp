// ui_settings.cpp — C++20, Windows Direct2D. Scrollable 4-card Studio Settings with safe mic picker & accent swatches.
#include "ui_tabs.hpp"
#include "window_enum.hpp"

#include <algorithm>
#include <cmath>

namespace snapback {

void renderSetupView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                     AppSettings& cfg, AppRuntime& rt, const std::vector<MicDevice>& mics, FrameResult& res) {
    const float viewW = (pane.right - pane.left) - 12.f;
    const float viewH = std::max(1.f, pane.bottom - pane.top);
    const bool twoCol = (viewW >= 700.f);
    const float colW = twoCol ? std::floor((viewW - 14.f) * 0.5f) : viewW;

    const float c1H = 260.f, c2H = 266.f, c3H = 348.f, c4H = 310.f;
    const float contentH = twoCol ? (std::max(c1H + 14.f + c2H, c3H + 14.f + c4H) + 8.f)
                                  : (c1H + c2H + c3H + c4H + 48.f);
    const float maxSc = std::max(0.f, contentH - viewH);
    rt.settingsScroll = std::clamp(rt.settingsScroll, 0.f, maxSc);

    const D2D1_RECT_F clipBox{std::floor(pane.left), std::floor(pane.top), std::ceil(pane.right - 10.f), std::ceil(pane.bottom)};
    gfx.dc()->PushAxisAlignedClip(clipBox, D2D1_ANTIALIAS_MODE_ALIASED);

    const float lx0 = pane.left, rx0 = twoCol ? (pane.left + colW + 14.f) : pane.left;
    const float yBase = pane.top - rt.settingsScroll;

    // --- CARD 1: CAPTURE & HOTKEY ---
    const D2D1_RECT_F c1{lx0, yBase, lx0 + colW, yBase + c1H};
    gfx.drawSurfaceCard(c1, 10.f, pal);
    float x = c1.left + 16.f, r = c1.right - 16.f, y = c1.top + 14.f;
    gfx.drawText(L"CAPTURE & HOTKEY", {x, y, r, y + 15.f}, 4, pal.textMuted);
    y += 22.f;
    const std::wstring bindLbl = rt.capturingHotkey ? L"Press key or Mouse4/5..." : (L"Save Clip:  " + winenum::formatHotkey(cfg.clip.hotkey));
    gfx.drawRoundedRect({x, y, r - 92.f, y + 34.f}, 7.f, rt.capturingHotkey ? theme::withAlpha(pal.accent, 0.16f) : pal.bgWell,
                        rt.capturingHotkey ? pal.accent : pal.borderDefault, 1.0f);
    gfx.drawText(bindLbl, {x + 10.f, y, r - 98.f, y + 34.f}, 2, rt.capturingHotkey ? pal.accent : pal.textPrimary);
    if (w.button(501, {r - 84.f, y, r, y + 34.f}, rt.capturingHotkey ? L"Cancel" : L"Rebind",
                 rt.capturingHotkey ? BtnStyle::Primary : BtnStyle::Secondary)) rt.capturingHotkey = !rt.capturingHotkey;

    y += 44.f;
    if (w.toggle(507, {x, y, r, y + 30.f}, L"Disk Replay Buffer", L"", cfg.clip.useDiskRing)) res.configDirty = true;
    y += 34.f;
    if (w.toggle(508, {x, y, r, y + 30.f}, L"Skip Idle Frames", L"", cfg.clip.adaptiveIdleSkip)) res.configDirty = true;
    y += 34.f;
    if (w.toggle(509, {x, y, r, y + 30.f}, L"Focused Window Only", L"", cfg.clip.onlyWhenFocused)) res.configDirty = true;
    y += 34.f;
    bool behindWin = !cfg.clip.hideCaptureBorder;
    if (w.toggle(513, {x, y, r, y + 30.f}, L"Capture Behind Windows", L"", behindWin)) { cfg.clip.hideCaptureBorder = !behindWin; res.configDirty = true; }
    y += 34.f;
    if (w.toggle(514, {x, y, r, y + 30.f}, L"Capture Mouse Cursor", L"", cfg.clip.captureCursor)) res.configDirty = true;

    // --- CARD 2: VIDEO ENCODING ---
    const D2D1_RECT_F c2{lx0, c1.bottom + 14.f, lx0 + colW, c1.bottom + 14.f + c2H};
    gfx.drawSurfaceCard(c2, 10.f, pal);
    x = c2.left + 16.f; r = c2.right - 16.f; y = c2.top + 14.f;
    gfx.drawText(L"VIDEO ENCODING", {x, y, r, y + 15.f}, 4, pal.textMuted);
    y += 22.f;
    gfx.drawText(L"Codec", {x, y, r, y + 15.f}, 4, pal.textSecondary);
    if (w.segmented(502, {x, y + 18.f, r, y + 48.f}, {L"Auto", L"AV1", L"HEVC", L"H.264"}, cfg.clip.codecPref)) res.configDirty = true;
    y += 58.f;
    gfx.drawText(L"Quality Preset", {x, y, r, y + 15.f}, 4, pal.textSecondary);
    if (w.segmented(503, {x, y + 18.f, r, y + 48.f}, {L"Compact", L"Balanced", L"Crisp"}, cfg.clip.qualityPreset)) res.configDirty = true;
    y += 58.f;
    const float splitW = (r - x - 10.f) * 0.38f;
    int fpsIdx = (cfg.clip.fps == 30) ? 0 : 1;
    gfx.drawText(L"FPS", {x, y, x + splitW, y + 15.f}, 4, pal.textSecondary);
    if (w.segmented(504, {x, y + 18.f, x + splitW, y + 48.f}, {L"30", L"60"}, fpsIdx)) { cfg.clip.fps = (fpsIdx == 0) ? 30 : 60; res.configDirty = true; }
    gfx.drawText(L"Resolution", {x + splitW + 10.f, y, r, y + 15.f}, 4, pal.textSecondary);
    if (w.segmented(505, {x + splitW + 10.f, y + 18.f, r, y + 48.f}, {L"Native", L"1080p", L"720p"}, cfg.clip.resPreset)) res.configDirty = true;
    y += 58.f;
    float mbps = static_cast<float>(cfg.clip.bitrateMbps);
    if (w.slider(506, {x, y, r, y + 42.f}, L"Bitrate Cap", mbps, 6.f, 60.f, L" Mbps")) { cfg.clip.bitrateMbps = static_cast<int>(std::round(mbps)); res.configDirty = true; }

    // --- CARD 3: AUDIO MIXING ---
    const float c3Top = twoCol ? yBase : (c2.bottom + 14.f);
    const D2D1_RECT_F c3{rx0, c3Top, rx0 + colW, c3Top + c3H};
    gfx.drawSurfaceCard(c3, 10.f, pal);
    x = c3.left + 16.f; r = c3.right - 16.f; y = c3.top + 14.f;
    gfx.drawText(L"AUDIO MIXING", {x, y, r, y + 15.f}, 4, pal.textMuted);
    y += 22.f;
    if (w.toggle(520, {x, y, r, y + 30.f}, L"Capture Game Audio", L"", cfg.audio.captureGameAudio)) res.configDirty = true;
    y += 34.f;
    float gv = cfg.audio.gameVolume * 100.f;
    if (w.slider(521, {x, y, r, y + 42.f}, L"Game Volume", gv, 0.f, 150.f, L"%", cfg.audio.captureGameAudio)) { cfg.audio.gameVolume = gv / 100.f; res.configDirty = true; }
    y += 46.f;
    gfx.drawRoundedRect({x, y, r, y + 4.f}, 2.f, pal.bgWell, {0, 0, 0, 0}, 0.f);
    if (rt.engine.gameAudioPeak > 0.01f) gfx.drawRoundedRect({x, y, x + (r - x) * std::clamp(rt.engine.gameAudioPeak, 0.f, 1.f), y + 4.f}, 2.f, pal.statusOk, {0, 0, 0, 0}, 0.f);
    y += 10.f;
    if (w.toggle(529, {x, y, r, y + 28.f}, L"Isolate Game Process Only", L"", cfg.audio.processLoopbackOnly, cfg.audio.captureGameAudio)) res.configDirty = true;
    y += 34.f;

    std::vector<std::wstring> micNames; int micIdx = 0;
    for (size_t i = 0; i < mics.size() && i < 10; ++i) {
        micNames.push_back(mics[i].name);
        if (!cfg.audio.micDeviceId.empty() && mics[i].id == cfg.audio.micDeviceId) micIdx = static_cast<int>(i);
    }
    if (micNames.empty()) micNames.push_back(L"Default Microphone");
    if (w.dropdown(522, {x, y, r, y + 50.f}, L"Microphone Device", micNames, micIdx) && static_cast<size_t>(micIdx) < mics.size()) {
        cfg.audio.micDeviceId = mics[static_cast<size_t>(micIdx)].id;
        res.configDirty = true;
    }
    y += 58.f;
    if (w.toggle(523, {x, y, r, y + 30.f}, L"Record Microphone", L"", cfg.audio.captureMic)) res.configDirty = true;
    y += 34.f;
    float mvF = cfg.audio.micVolume * 100.f;
    if (w.slider(524, {x, y, r, y + 42.f}, L"Mic Volume", mvF, 0.f, 250.f, L"%", cfg.audio.captureMic)) { cfg.audio.micVolume = mvF / 100.f; res.configDirty = true; }
    y += 46.f;
    gfx.drawRoundedRect({x, y, r, y + 4.f}, 2.f, pal.bgWell, {0, 0, 0, 0}, 0.f);
    if (rt.engine.micAudioPeak > 0.01f) gfx.drawRoundedRect({x, y, x + (r - x) * std::clamp(rt.engine.micAudioPeak, 0.f, 1.f), y + 4.f}, 2.f, pal.accent, {0, 0, 0, 0}, 0.f);
    y += 10.f;
    if (w.toggle(525, {x, y, r, y + 30.f}, L"Separate Audio Tracks", L"", cfg.audio.separateAudioTracks, cfg.audio.captureMic)) res.configDirty = true;

    // --- CARD 4: STORAGE, SYSTEM & APPEARANCE ---
    const D2D1_RECT_F c4{rx0, c3.bottom + 14.f, rx0 + colW, c3.bottom + 14.f + c4H};
    gfx.drawSurfaceCard(c4, 10.f, pal);
    x = c4.left + 16.f; r = c4.right - 16.f; y = c4.top + 14.f;
    gfx.drawText(L"STORAGE, SYSTEM & THEME", {x, y, r, y + 15.f}, 4, pal.textMuted);
    y += 22.f;
    gfx.drawRoundedRect({x, y, r, y + 30.f}, 7.f, pal.bgWell, pal.borderSubtle, 1.0f);
    gfx.drawText(cfg.clip.outputFolder, {x + 10.f, y, r - 10.f, y + 30.f}, 5, pal.textPrimary);
    y += 36.f;
    const float halfW = (r - x - 8.f) * 0.5f;
    if (w.button(526, {x, y, x + halfW, y + 30.f}, L"Browse...", BtnStyle::Secondary)) res.browseFolderClicked = true;
    if (w.button(527, {x + halfW + 8.f, y, r, y + 30.f}, L"Open Folder", BtnStyle::Secondary)) res.openFolderClicked = true;
    y += 38.f;
    if (w.toggle(528, {x, y, r, y + 28.f}, L"Organize by Game & Date", L"", cfg.clip.organizeByGame)) { cfg.clip.organizeByDate = cfg.clip.organizeByGame; res.configDirty = true; }
    y += 30.f;
    if (w.toggle(530, {x, y, r, y + 28.f}, L"Open Clips in Fullscreen", L"", cfg.clip.openClipsFullscreen)) res.configDirty = true;
    y += 30.f;
    if (w.toggle(531, {x, y, r, y + 28.f}, L"Clip Saved Chime", L"", cfg.audio.clipChime)) res.configDirty = true;
    y += 30.f;
    if (w.toggle(510, {x, y, r, y + 28.f}, L"Boot up with Windows", L"", cfg.startup.runOnStartup)) res.startupDirty = true;
    y += 30.f;
    if (w.toggle(511, {x, y, r, y + 28.f}, L"Start Minimized in Tray", L"", cfg.startup.startMinimized)) res.startupDirty = true;
    y += 34.f;

    gfx.drawText(L"Accent", {x, y, x + 56.f, y + 26.f}, 3, pal.textSecondary);
    if (w.colorSwatches(532, {x + 60.f, y, r - 104.f, y + 26.f}, cfg.style.accentIdx, cfg.style.useCustomAccent)) res.configDirty = true;
    if (w.button(512, {r - 96.f, y - 2.f, r, y + 28.f}, L"Reset All", BtnStyle::Danger)) res.resetClicked = true;

    gfx.dc()->PopAxisAlignedClip();
    w.scrollbar(590, {pane.right - 7.f, pane.top, pane.right - 1.f, pane.bottom}, contentH, viewH, rt.settingsScroll);
}

} // namespace snapback
