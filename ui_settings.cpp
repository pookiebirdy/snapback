// ui_settings.cpp — C++20, Windows Direct2D. Setup tab: keybind, codec, buffer, audio, folder.
#include "ui_tabs.hpp"
#include "window_enum.hpp"

#include <algorithm>
#include <cmath>

namespace snapback {
namespace {
D2D1_RECT_F mv(D2D1_RECT_F r, float dx, float dy) { return {r.left + dx, r.top + dy, r.right + dx, r.bottom + dy}; }
} // namespace

void renderSetupView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                     AppSettings& cfg, AppRuntime& rt, const std::vector<MicDevice>& mics, FrameResult& res) {
    const float ta = rt.tabAnim;
    auto snap = [&](float delay, float ox, float oy) { const float k = theme::snapFactor(ta, delay); return std::pair<float, float>{ox * k, oy * k}; };
    auto [cx0, cy0] = snap(0.00f, 0.f, 22.f);
    const D2D1_RECT_F card = mv(pane, cx0, cy0);
    gfx.drawGlassCard(card, cfg.style.cornerRadius, pal, 0.24f);

    const float lx = card.left + 26.f, lw = 386.f;
    float y = card.top + 16.f;
    auto [l0x, l0y] = snap(0.04f, -66.f, -30.f);
    const std::wstring bindLbl = rt.capturingHotkey ? L"Press key or Mouse4/5..." : (L"Hotkey: " + winenum::formatHotkey(cfg.clip.hotkey));
    gfx.drawRoundedRect(mv({lx, y, lx + lw - 102.f, y + 32.f}, l0x, l0y), 7.f, rt.capturingHotkey ? theme::withAlpha(pal.accent, 0.20f) : Rgba{0.024f, 0.028f, 0.038f, 0.92f}, rt.capturingHotkey ? pal.accent : pal.borderOuter, 1.0f);
    gfx.drawText(bindLbl, mv({lx + 10.f, y, lx + lw - 110.f, y + 32.f}, l0x, l0y), 2, rt.capturingHotkey ? pal.accent : pal.textPrimary);
    if (w.button(501, mv({lx + lw - 94.f, y, lx + lw, y + 32.f}, l0x, l0y), rt.capturingHotkey ? L"Cancel" : L"Rebind", rt.capturingHotkey)) rt.capturingHotkey = !rt.capturingHotkey;

    y += 40.f;
    auto [l1x, l1y] = snap(0.08f, -60.f, -14.f);
    gfx.drawText(L"Video Codec", mv({lx, y, lx + lw, y + 15.f}, l1x, l1y), 3, pal.textMuted);
    if (w.segmented(502, mv({lx, y + 17.f, lx + lw, y + 45.f}, l1x, l1y), {L"Auto", L"AV1", L"HEVC", L"H.264"}, cfg.clip.codecPref)) res.settingsDirty = true;

    y += 48.f;
    auto [l2x, l2y] = snap(0.11f, -58.f, 0.f);
    gfx.drawText(L"Quality", mv({lx, y, lx + lw, y + 15.f}, l2x, l2y), 3, pal.textMuted);
    if (w.segmented(503, mv({lx, y + 17.f, lx + lw, y + 45.f}, l2x, l2y), {L"Compact", L"Balanced", L"Crisp"}, cfg.clip.qualityPreset)) res.settingsDirty = true;

    y += 48.f;
    auto [l3x, l3y] = snap(0.14f, -56.f, 8.f);
    int fpsIdx = (cfg.clip.fps == 30) ? 0 : 1;
    gfx.drawText(L"Frame Rate", mv({lx, y, lx + 148.f, y + 15.f}, l3x, l3y), 3, pal.textMuted);
    if (w.segmented(504, mv({lx, y + 17.f, lx + 148.f, y + 45.f}, l3x, l3y), {L"30", L"60"}, fpsIdx)) { cfg.clip.fps = (fpsIdx == 0) ? 30 : 60; res.settingsDirty = true; }
    gfx.drawText(L"Resolution", mv({lx + 158.f, y, lx + lw, y + 15.f}, l3x, l3y), 3, pal.textMuted);
    if (w.segmented(505, mv({lx + 158.f, y + 17.f, lx + lw, y + 45.f}, l3x, l3y), {L"Native", L"1080p", L"720p"}, cfg.clip.resPreset)) res.settingsDirty = true;

    y += 48.f;
    auto [l4x, l4y] = snap(0.17f, -54.f, 14.f);
    float mbps = static_cast<float>(cfg.clip.bitrateMbps);
    if (w.slider(506, mv({lx, y, lx + lw, y + 40.f}, l4x, l4y), L"Bitrate Cap", mbps, 4.f, 50.f, L" Mbps")) { cfg.clip.bitrateMbps = static_cast<int>(std::round(mbps)); res.settingsDirty = true; }

    y += 42.f;
    auto [l5x, l5y] = snap(0.20f, -52.f, 22.f);
    if (w.toggle(507, mv({lx, y, lx + lw, y + 26.f}, l5x, l5y), L"Disk Buffer", L"", cfg.clip.useDiskRing)) res.settingsDirty = true;
    y += 29.f;
    if (w.toggle(508, mv({lx, y, lx + lw, y + 26.f}, l5x, l5y), L"Skip Idle Frames", L"", cfg.clip.adaptiveIdleSkip)) res.settingsDirty = true;
    y += 29.f;
    if (w.toggle(509, mv({lx, y, lx + lw, y + 26.f}, l5x, l5y), L"Focused Window Only", L"", cfg.clip.onlyWhenFocused)) res.settingsDirty = true;
    y += 29.f;
    bool behindWin = !cfg.clip.hideCaptureBorder;
    if (w.toggle(513, mv({lx, y, lx + lw, y + 26.f}, l5x, l5y), L"Capture Behind Windows", L"", behindWin)) { cfg.clip.hideCaptureBorder = !behindWin; res.settingsDirty = true; }
    y += 29.f;
    if (w.toggle(510, mv({lx, y, lx + lw, y + 26.f}, l5x, l5y), L"Run on Startup", L"", cfg.startup.runOnStartup)) res.settingsDirty = true;
    y += 29.f;
    if (w.toggle(511, mv({lx, y, lx + lw, y + 26.f}, l5x, l5y), L"Start in Tray", L"", cfg.startup.startMinimized)) res.settingsDirty = true;
    y += 34.f;
    auto [l6x, l6y] = snap(0.26f, -64.f, 36.f);
    if (w.button(512, mv({lx, y, lx + lw, y + 32.f}, l6x, l6y), L"Reset Defaults", false)) res.resetClicked = true;

    const float rx = card.right - 26.f - lw, rw = lw;
    float ry = card.top + 16.f;
    auto [r0x, r0y] = snap(0.06f, 66.f, -30.f);
    if (w.toggle(520, mv({rx, ry, rx + rw, ry + 28.f}, r0x, r0y), L"Game Audio", L"", cfg.audio.captureGameAudio)) res.settingsDirty = true;
    ry += 34.f;
    float gv = cfg.audio.gameVolume * 100.f;
    if (w.slider(521, mv({rx, ry, rx + rw, ry + 40.f}, r0x, r0y), L"Game Volume", gv, 0.f, 150.f, L"%")) { cfg.audio.gameVolume = gv / 100.f; res.settingsDirty = true; }

    ry += 48.f;
    auto [r1x, r1y] = snap(0.11f, 60.f, -10.f);
    std::vector<std::wstring> micNames; int micIdx = 0, curMicIdx = 0;
    for (size_t i = 0; i < mics.size() && i < 8; ++i) {
        micNames.push_back(mics[i].name);
        if (!cfg.audio.micDeviceId.empty() && mics[i].id == cfg.audio.micDeviceId) curMicIdx = static_cast<int>(i);
    }
    if (micNames.empty()) micNames.push_back(L"Default Microphone");
    static int dropMic = 0, lastMic = 0;
    if (dropMic != lastMic) {
        if (static_cast<size_t>(dropMic) < mics.size()) { cfg.audio.micDeviceId = mics[static_cast<size_t>(dropMic)].id; res.settingsDirty = true; }
        lastMic = dropMic;
    } else if (curMicIdx != lastMic) { dropMic = lastMic = curMicIdx; }
    micIdx = dropMic;
    w.dropdown(522, mv({rx, ry, rx + rw, ry + 46.f}, r1x, r1y), L"Microphone Device", micNames, micIdx);
    dropMic = micIdx;

    ry += 56.f;
    auto [r2x, r2y] = snap(0.16f, 56.f, 10.f);
    if (w.toggle(523, mv({rx, ry, rx + rw, ry + 28.f}, r2x, r2y), L"Record Microphone", L"", cfg.audio.captureMic)) res.settingsDirty = true;
    ry += 34.f;
    float mvF = cfg.audio.micVolume * 100.f;
    if (w.slider(524, mv({rx, ry, rx + rw, ry + 40.f}, r2x, r2y), L"Mic Volume", mvF, 0.f, 200.f, L"%")) { cfg.audio.micVolume = mvF / 100.f; res.settingsDirty = true; }

    ry += 48.f;
    auto [r3x, r3y] = snap(0.21f, 52.f, 20.f);
    if (w.toggle(525, mv({rx, ry, rx + rw, ry + 28.f}, r3x, r3y), L"Separate Audio Tracks", L"", cfg.audio.separateAudioTracks)) res.settingsDirty = true;
    ry += 38.f;
    if (w.slider(529, mv({rx, ry, rx + rw, ry + 40.f}, r3x, r3y), L"Film Grain", cfg.style.staticAmount, 0.f, 1.5f)) res.settingsDirty = true;

    ry += 48.f;
    auto [r4x, r4y] = snap(0.26f, 64.f, 36.f);
    gfx.drawText(L"Clips Folder", mv({rx, ry, rx + rw, ry + 15.f}, r4x, r4y), 3, pal.textMuted);
    ry += 18.f;
    gfx.drawRoundedRect(mv({rx, ry, rx + rw, ry + 28.f}, r4x, r4y), 7.f, {0.02f, 0.022f, 0.03f, 0.85f}, pal.borderOuter, 1.0f);
    gfx.drawText(cfg.clip.outputFolder, mv({rx + 10.f, ry, rx + rw - 10.f, ry + 28.f}, r4x, r4y), 4, pal.textPrimary);
    ry += 35.f;
    if (w.button(526, mv({rx, ry, rx + rw * 0.48f, ry + 30.f}, r4x, r4y), L"Browse...", false)) res.browseFolderClicked = true;
    if (w.button(527, mv({rx + rw * 0.52f, ry, rx + rw, ry + 30.f}, r4x, r4y), L"Open Folder", false)) res.openFolderClicked = true;
    ry += 38.f;
    if (w.toggle(528, mv({rx, ry, rx + rw, ry + 26.f}, r4x, r4y), L"Organize by Game & Date", L"", cfg.clip.organizeByGame)) {
        cfg.clip.organizeByDate = cfg.clip.organizeByGame; res.settingsDirty = true;
    }
    ry += 29.f;
    if (w.toggle(530, mv({rx, ry, rx + rw, ry + 26.f}, r4x, r4y), L"Open Clips in Fullscreen", L"", cfg.clip.openClipsFullscreen)) res.settingsDirty = true;
}

} // namespace snapback
