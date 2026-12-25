// ui_clip_editor.cpp — C++20, Windows Direct2D. Pro Studio Clip Editor, async exports, scrim Cinema Fullscreen.
#include "ui_tabs.hpp"
#include "game_catalog.hpp"

#include <algorithm>
#include <cstdio>

namespace snapback {
namespace {

constexpr float kSpeeds[5] = {0.25f, 0.5f, 1.0f, 1.5f, 2.0f};
constexpr const wchar_t* kSpeedLabels[5] = {L"0.25x", L"0.5x", L"1x", L"1.5x", L"2x"};

const ClipRecord* findRec(const ClipLibrary& lib, const std::wstring& path) {
    for (const auto& r : lib.items()) if (r.fullPath == path) return &r;
    return nullptr;
}

void pollExporter(trim::ClipExporter& exporter, AppRuntime& rt, FrameResult& res) {
    rt.exportingShare = exporter.isBusy();
    std::wstring msg; bool refresh = false;
    if (exporter.consumeResult(msg, refresh)) {
        rt.exportingShare = false;
        rt.toast = {msg, 2.5f, 2.5f};
        if (refresh) res.refreshClipsClicked = true;
    }
}

void drawTransportLeft(UiWidgets& w, float& bx, float y, float h, AppRuntime& rt, ClipPlayer& player,
                       const std::vector<float>& peaks, double pos, double dur) {
    if (w.iconButton(351, {bx, y, bx + 36.f, y + h}, player.isPlaying() ? IconKind::Pause : IconKind::Play, player.isPlaying(), BtnStyle::Secondary, player.isOpen())) {
        player.togglePlay();
    }
    bx += 42.f;
    if (w.iconButton(352, {bx, y, bx + 32.f, y + h}, IconKind::Loop, player.isLooping(), BtnStyle::Ghost, player.isOpen())) {
        player.setLoop(!player.isLooping());
    }
    bx += 38.f;
    const int spIdx = std::clamp(rt.playerSpeedIdx, 0, 4);
    if (w.button(353, {bx, y, bx + 50.f, y + h}, kSpeedLabels[spIdx], spIdx != 2 ? BtnStyle::Primary : BtnStyle::Secondary, player.isOpen())) {
        rt.playerSpeedIdx = (spIdx + 1) % 5;
        player.setSpeed(kSpeeds[rt.playerSpeedIdx]);
    }
    bx += 56.f;
    if (w.iconButton(354, {bx, y, bx + 32.f, y + h}, rt.playerMuted ? IconKind::Mute : IconKind::Volume, rt.playerMuted, BtnStyle::Ghost)) {
        rt.playerMuted = !rt.playerMuted;
        player.setVolume(rt.playerMuted ? 0.f : rt.savedVolume);
    }
    bx += 36.f;
    float vol = rt.playerMuted ? 0.f : player.volume();
    if (w.miniSlider(355, {bx, y + 6.f, bx + 72.f, y + h - 6.f}, vol, 0.f, 1.f)) {
        rt.playerMuted = (vol <= 0.01f);
        if (!rt.playerMuted) rt.savedVolume = vol;
        player.setVolume(vol);
    }
    bx += 80.f;
    if (!peaks.empty() && w.button(357, {bx, y, bx + 52.f, y + h}, L"Peak", BtnStyle::Secondary, dur > 0.5)) {
        const float curN = static_cast<float>(pos / std::max(0.1, dur)); float target = peaks.front();
        for (float pk : peaks) if (pk > curN + 0.03f) { target = pk; break; }
        player.seek(target * dur);
    }
}

} // namespace

void renderClipFullscreen(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                          AppRuntime& rt, bool dblClick, ClipLibrary& lib, ClipPlayer& player,
                          trim::ClipExporter& exporter, FrameResult& res) {
    pollExporter(exporter, rt, res);
    gfx.dc()->Clear(D2D1::ColorF(0.008f, 0.009f, 0.013f, 1.0f));
    const D2D1_RECT_F vidRc{0.f, 0.f, pane.right, pane.bottom};
    if (ID2D1Bitmap1* frame = player.tickAndGetBitmap(gfx.dc())) gfx.drawBitmapFit(frame, vidRc, 0.f);

    const float dockW = std::min(760.f, pane.right - 48.f);
    const D2D1_RECT_F dock{pane.right * 0.5f - dockW * 0.5f, pane.bottom - 90.f, pane.right * 0.5f + dockW * 0.5f, pane.bottom - 18.f};
    const D2D1_RECT_F dockCard{dock.left - 16.f, dock.top - 10.f, dock.right + 16.f, dock.bottom + 8.f};
    const bool showDock = !player.isPlaying() || rt.fsIdleSec < 2.2f || w.hit({dockCard.left - 16.f, dockCard.top - 16.f, dockCard.right + 16.f, pane.bottom});
    const bool overDock = showDock && w.hit(dockCard);
    if (w.clicked(vidRc) && !overDock) player.togglePlay();
    if (dblClick && w.hit(vidRc) && !overDock) rt.playerFullscreen = false;
    if (!showDock) return;

    // Bottom dark legibility scrim + crisp opaque studio floating dock
    gfx.drawRoundedRect({0.f, pane.bottom - 126.f, pane.right, pane.bottom}, 0.f, {0.02f, 0.022f, 0.03f, 0.72f}, {0, 0, 0, 0}, 0.f);
    gfx.drawDropShadow(dockCard, 14.f, 0.9f);
    gfx.drawRoundedRect(dockCard, 12.f, {0.068f, 0.076f, 0.102f, 0.95f}, pal.borderStrong, 1.0f);
    gfx.drawTopSheen(dockCard, 12.f, 0.09f);

    const double pos = player.positionSec(), dur = player.durationSec();
    const ClipRecord* rec = findRec(lib, player.currentPath());
    static const std::vector<float> kEmpty;
    const auto& peaks = rec ? rec->momentPeaks : kEmpty;

    double seekSec = 0.0;
    if (w.timelineScrubber(380, {dock.left, dock.top, dock.right - 104.f, dock.top + 22.f}, pos, dur, rt.trimInNorm, rt.trimOutNorm, peaks, seekSec)) player.seek(seekSec);
    gfx.drawText(theme::fmtDurationTenth(pos) + L" / " + theme::fmtDuration(dur), {dock.right - 100.f, dock.top, dock.right, dock.top + 22.f}, 5, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);

    float bx = dock.left;
    const float y = dock.top + 32.f, h = 32.f;
    drawTransportLeft(w, bx, y, h, rt, player, peaks, pos, dur);
    if (player.audioStreamCount() > 1) {
        const wchar_t* modes[3] = {L"Mix", L"Game", L"Mic"};
        if (w.button(386, {bx, y, bx + 54.f, y + h}, modes[player.audioMode() % 3], player.audioMode() != 0 ? BtnStyle::Primary : BtnStyle::Secondary)) {
            rt.playerAudioMode = (player.audioMode() + 1) % 3; player.setAudioMode(rt.playerAudioMode);
        }
    }
    if (w.button(388, {dock.right - 102.f, y, dock.right - 40.f, y + h}, L"Edit", BtnStyle::Secondary)) {
        rt.playerFullscreen = false; rt.clipEditorOpen = true;
    }
    if (w.iconButton(389, {dock.right - 34.f, y, dock.right, y + h}, IconKind::ExitFullscreen, true, BtnStyle::Secondary)) rt.playerFullscreen = false;
}

void renderClipEditorView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                          AppSettings& cfg, AppRuntime& rt, bool dblClick, ClipLibrary& lib, ClipPlayer& player,
                          trim::ClipExporter& exporter, FrameResult& res) {
    (void)cfg;
    pollExporter(exporter, rt, res);

    const ClipRecord* rec = findRec(lib, rt.selectedClipPath);
    const float x = pane.left, r = pane.right, ty = pane.top;

    // 1. Zero-Gap Studio Header
    if (w.button(360, {x, ty, x + 84.f, ty + 30.f}, L"← Library", BtnStyle::Ghost)) {
        rt.clipEditorOpen = false; rt.confirmDeletePath.clear(); player.close(); return;
    }
    const std::wstring gName = rec ? (rec->displayGame.empty() ? rec->gameFolder : rec->displayGame) : L"Clip";
    const Rgba gCol = catalog::rgbToRgba(rec ? rec->brandRgb : 0x60A5FAu, 1.f);
    const float gw = std::clamp(static_cast<float>(gName.size()) * 7.2f + 26.f, 58.f, 148.f);
    gfx.drawRoundedRect({x + 92.f, ty + 3.f, x + 92.f + gw, ty + 27.f}, 7.f, theme::withAlpha(gCol, 0.14f), theme::withAlpha(gCol, 0.45f), 1.0f);
    gfx.setColor(gCol); gfx.dc()->FillEllipse(D2D1::Ellipse({x + 104.f, ty + 15.f}, 3.5f, 3.5f), gfx.brush());
    gfx.drawText(gName, {x + 112.f, ty + 3.f, x + 88.f + gw, ty + 27.f}, 3, pal.textPrimary);

    // Dynamic right-to-left packing eliminates any dead gaps!
    float hrx = r;
    if (w.button(363, {hrx - 92.f, ty, hrx, ty + 30.f}, L"Fullscreen", BtnStyle::Secondary, player.isOpen())) rt.playerFullscreen = true;
    hrx -= 98.f;
    const bool confirmDel = (rt.confirmDeletePath == rt.selectedClipPath);
    if (confirmDel) {
        if (w.button(364, {hrx - 96.f, ty, hrx, ty + 30.f}, L"Delete?", BtnStyle::Danger)) {
            const std::wstring del = rt.selectedClipPath; player.close();
            if (lib.deleteClip(del)) { rt.selectedClipPath.clear(); rt.clipEditorOpen = false; rt.confirmDeletePath.clear(); rt.toast = {L"Clip deleted", 1.8f, 1.8f}; res.refreshClipsClicked = true; }
            return;
        }
        hrx -= 102.f;
    } else {
        if (w.iconButton(362, {hrx - 32.f, ty, hrx, ty + 30.f}, IconKind::Trash, false, BtnStyle::Secondary)) rt.confirmDeletePath = rt.selectedClipPath;
        hrx -= 38.f;
    }
    if (w.iconButton(361, {hrx - 32.f, ty, hrx, ty + 30.f}, IconKind::Folder, false, BtnStyle::Secondary)) res.revealClipPath = rt.selectedClipPath;
    hrx -= 40.f;

    wchar_t spec[160]{};
    if (rec) std::swprintf(spec, 160, L"%s  ·  %up  ·  %s  ·  %s", rec->dateLabel.c_str(), rec->height, theme::fmtBytes(rec->sizeBytes).c_str(), rec->audioTracks > 1 ? L"Game + Mic" : L"1 Track");
    gfx.drawText(spec, {x + 102.f + gw, ty, hrx, ty + 30.f}, 5, pal.textSecondary);

    // 2. Fluid 16:9 Video Stage
    const D2D1_RECT_F stage{x, ty + 38.f, r, pane.bottom - 122.f};
    gfx.drawRoundedRect(stage, 10.f, {0.020f, 0.022f, 0.030f, 1.0f}, pal.borderSubtle, 1.0f);
    if (ID2D1Bitmap1* frame = player.tickAndGetBitmap(gfx.dc())) gfx.drawBitmapFit(frame, stage, 10.f);
    else gfx.drawText(L"Loading clip...", stage, 2, pal.textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);

    if (rt.playerSpeedIdx != 2) {
        const D2D1_RECT_F spPill{stage.right - 56.f, stage.top + 10.f, stage.right - 10.f, stage.top + 30.f};
        gfx.drawRoundedRect(spPill, 6.f, pal.bgElevated, theme::withAlpha(pal.accent, 0.65f), 1.0f);
        gfx.drawText(kSpeedLabels[std::clamp(rt.playerSpeedIdx, 0, 4)], spPill, 6, pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    if (player.isOpen() && !player.isPlaying()) {
        gfx.drawRoundedRect({stage.left + 10.f, stage.bottom - 28.f, stage.left + 294.f, stage.bottom - 8.f}, 6.f, {0.03f, 0.035f, 0.05f, 0.80f}, pal.borderSubtle, 0.8f);
        gfx.drawText(L"Space Play · ←/→ Step · I/O Trim · F Fullscreen", {stage.left + 18.f, stage.bottom - 28.f, stage.left + 290.f, stage.bottom - 8.f}, 6, pal.textSecondary);
    }
    if (w.clicked(stage) && player.isOpen()) { rt.confirmDeletePath.clear(); player.togglePlay(); }
    if (dblClick && w.hit(stage) && player.isOpen()) rt.playerFullscreen = true;

    // 3. Interactive NLE Studio Timeline (with auto-pause during scrub + clickable audio lanes!)
    const double pos = player.positionSec(), dur = player.durationSec();
    static const std::vector<float> kEmpty;
    const auto& peaks = rec ? rec->momentPeaks : kEmpty;
    const float tlY = stage.bottom + 12.f;
    const bool trimmed = (rt.trimInNorm > 0.004f || rt.trimOutNorm < 0.996f);
    const TimelineResult tr = w.studioTimeline(370, {x, tlY, r - 124.f, tlY + 56.f}, pos, dur, rt.trimInNorm, rt.trimOutNorm, peaks, player.audioStreamCount(), player.audioMode());
    if (tr.dragStarted) { rt.wasPlayingBeforeScrub = player.isPlaying(); if (rt.wasPlayingBeforeScrub) player.setPlaying(false); }
    if (tr.trimChanged && dur > 0.5) player.setPreviewRange(rt.trimInNorm * dur, rt.trimOutNorm * dur);
    if (tr.seekChanged) player.seek(tr.seekSec);
    if (tr.dragEnded && rt.wasPlayingBeforeScrub) { player.setPlaying(true); rt.wasPlayingBeforeScrub = false; }
    if (tr.clickedAudioMode >= 0) { rt.playerAudioMode = tr.clickedAudioMode; player.setAudioMode(tr.clickedAudioMode); }

    gfx.drawText(theme::fmtDurationTenth(pos) + L" / " + theme::fmtDuration(dur), {r - 118.f, tlY + 2.f, r, tlY + 20.f}, 5, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
    const std::wstring cutInfo = trimmed && dur > 0.5 ? (L"Keep " + theme::fmtDurationTenth((rt.trimOutNorm - rt.trimInNorm) * dur)) : L"Drag handles to trim";
    gfx.drawText(cutInfo, {r - 118.f, tlY + 22.f, r, tlY + 42.f}, 6, trimmed ? pal.accent : pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);

    // 4. Unified Two-Zone Transport + Async Export Deck
    const float by = pane.bottom - 36.f, bh = 34.f;
    float bx = x;
    drawTransportLeft(w, bx, by, bh, rt, player, peaks, pos, dur);

    const bool busy = exporter.isBusy();
    const auto ak = exporter.activeKind();
    float rx = r;
    auto popRight = [&](int id, float bw, const std::wstring& lbl, BtnStyle st, bool en) {
        rx -= bw; const bool hit = w.button(id, {rx, by, rx + bw, by + bh}, lbl, st, en); rx -= 6.f; return hit;
    };
    const double inS = trimmed ? rt.trimInNorm * dur : 0.0, outS = trimmed ? rt.trimOutNorm * dur : -1.0;
    if (popRight(375, 68.f, ak == trim::ExportKind::Stems ? L"..." : L"Stems", BtnStyle::Secondary, player.isOpen() && !busy)) {
        exporter.startStems(player.currentPath(), inS, outS);
    }
    if (popRight(374, 70.f, ak == trim::ExportKind::Share10Mb ? L"..." : L"10 MB", BtnStyle::Secondary, player.isOpen() && !busy)) {
        exporter.startShare10Mb(player.currentPath(), 9.2, inS, outS);
    }
    if (popRight(373, 92.f, ak == trim::ExportKind::Trim ? L"..." : L"Save Trim", BtnStyle::Primary, player.isOpen() && dur > 0.5 && trimmed && !busy)) {
        exporter.startTrim(player.currentPath(), rt.trimInNorm * dur, rt.trimOutNorm * dur);
    }
    if (trimmed && popRight(372, 58.f, L"Reset", BtnStyle::Ghost, true)) {
        rt.trimInNorm = 0.f; rt.trimOutNorm = 1.f; player.setPreviewRange(0.0, 0.0);
    }
}

} // namespace snapback
