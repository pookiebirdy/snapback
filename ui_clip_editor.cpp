// ui_clip_editor.cpp — C++20, Windows Direct2D. Redesigned Studio Clip Editor and auto-hiding Cinema Fullscreen.
#include "ui_tabs.hpp"
#include "game_catalog.hpp"
#include "mf_trim.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <thread>

namespace snapback {
namespace {

std::atomic<int> gShareState{0}; // 0=idle, 1=running, 2=ok, 3=fail
constexpr float kSpeeds[5] = {0.25f, 0.5f, 1.0f, 1.5f, 2.0f};
constexpr const wchar_t* kSpeedLabels[5] = {L"0.25x", L"0.5x", L"1x", L"1.5x", L"2x"};
D2D1_RECT_F mv(D2D1_RECT_F r, float dx, float dy) { return {r.left + dx, r.top + dy, r.right + dx, r.bottom + dy}; }

const ClipRecord* findRec(const ClipLibrary& lib, const std::wstring& path) {
    for (const auto& r : lib.items()) if (r.fullPath == path) return &r;
    return nullptr;
}

void syncShareNotice(AppRuntime& rt, FrameResult& res) {
    if (const int st = gShareState.load(); st == 2 || st == 3) {
        gShareState.store(0); rt.exportingShare = false;
        rt.toast = {st == 2 ? L"Saved 10 MB clip" : L"10 MB export failed", 2.6f, 2.6f};
        if (st == 2) res.refreshClipsClicked = true;
    }
}

void drawTransportLeft(UiWidgets& w, float& bx, float y, float h,
                       AppRuntime& rt, ClipPlayer& player, const std::vector<float>& peaks, double pos, double dur) {
    if (w.iconButton(351, {bx, y, bx + 34.f, y + h}, player.isPlaying() ? IconKind::Pause : IconKind::Play, player.isPlaying())) player.togglePlay();
    bx += 40.f;
    if (w.iconButton(352, {bx, y, bx + 32.f, y + h}, IconKind::Loop, player.isLooping())) player.setLoop(!player.isLooping());
    bx += 38.f;
    const int spIdx = std::clamp(rt.playerSpeedIdx, 0, 4);
    if (w.button(353, {bx, y, bx + 48.f, y + h}, kSpeedLabels[spIdx], spIdx != 2, player.isOpen())) {
        rt.playerSpeedIdx = (spIdx + 1) % 5;
        player.setSpeed(kSpeeds[rt.playerSpeedIdx]);
    }
    bx += 54.f;
    if (w.iconButton(354, {bx, y, bx + 30.f, y + h}, rt.playerMuted ? IconKind::Mute : IconKind::Volume, rt.playerMuted)) {
        rt.playerMuted = !rt.playerMuted;
        player.setVolume(rt.playerMuted ? 0.f : rt.savedVolume);
    }
    bx += 34.f;
    float vol = rt.playerMuted ? 0.f : player.volume();
    if (w.miniSlider(355, {bx, y + 6.f, bx + 64.f, y + h - 6.f}, vol, 0.f, 1.f)) {
        rt.playerMuted = (vol <= 0.01f);
        if (!rt.playerMuted) rt.savedVolume = vol;
        player.setVolume(vol);
    }
    bx += 72.f;
    if (player.audioStreamCount() > 1) {
        const wchar_t* modes[3] = {L"Mix", L"Game", L"Mic"};
        if (w.button(356, {bx, y, bx + 52.f, y + h}, modes[player.audioMode() % 3], player.audioMode() != 0, true)) {
            rt.playerAudioMode = (player.audioMode() + 1) % 3;
            player.setAudioMode(rt.playerAudioMode);
        }
        bx += 58.f;
    }
    if (!peaks.empty() && w.button(357, {bx, y, bx + 48.f, y + h}, L"Peak", false, dur > 0.5)) {
        const float curN = static_cast<float>(pos / std::max(0.1, dur)); float target = peaks.front();
        for (float pk : peaks) if (pk > curN + 0.03f) { target = pk; break; }
        player.seek(target * dur);
    }
}

} // namespace

void renderClipFullscreen(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                          AppRuntime& rt, bool dblClick, ClipLibrary& lib, ClipPlayer& player, FrameResult& res) {
    syncShareNotice(rt, res);
    gfx.drawRoundedRect(pane, 0.f, {0.008f, 0.009f, 0.013f, 0.99f}, {0, 0, 0, 0}, 0.f);
    const D2D1_RECT_F vidRc{0.f, 0.f, pane.right, pane.bottom};
    if (ID2D1Bitmap1* frame = player.tickAndGetBitmap(gfx.dc())) gfx.drawBitmapFit(frame, vidRc, 0.f);

    const float dockW = std::min(740.f, pane.right - 48.f);
    const D2D1_RECT_F dock{pane.right * 0.5f - dockW * 0.5f, pane.bottom - 88.f, pane.right * 0.5f + dockW * 0.5f, pane.bottom - 16.f};
    const bool showDock = !player.isPlaying() || rt.fsIdleSec < 2.2f || w.hit({dock.left - 24.f, dock.top - 24.f, dock.right + 24.f, pane.bottom});
    if (w.clicked(vidRc) && (!showDock || !w.hit(dock))) player.togglePlay();
    if (dblClick && w.hit(vidRc)) rt.playerFullscreen = false;
    if (!showDock) return;

    const double pos = player.positionSec(), dur = player.durationSec();
    const ClipRecord* rec = findRec(lib, player.currentPath());
    static const std::vector<float> kEmpty;
    const auto& peaks = rec ? rec->momentPeaks : kEmpty;

    gfx.drawGlassCard({dock.left - 16.f, dock.top - 10.f, dock.right + 16.f, dock.bottom + 8.f}, 16.f, pal, 0.36f);
    double seekSec = 0.0;
    if (w.timelineScrubber(380, {dock.left, dock.top, dock.right - 92.f, dock.top + 22.f}, pos, dur, rt.trimInNorm, rt.trimOutNorm, peaks, seekSec)) player.seek(seekSec);
    gfx.drawText(theme::fmtDuration(pos) + L" / " + theme::fmtDuration(dur), {dock.right - 90.f, dock.top, dock.right, dock.top + 22.f}, 4, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);

    float bx = dock.left;
    const float y = dock.top + 32.f, h = 32.f;
    drawTransportLeft(w, bx, y, h, rt, player, peaks, pos, dur);
    if (w.button(388, {dock.right - 96.f, y, dock.right - 40.f, y + h}, L"Edit", false, true)) {
        rt.playerFullscreen = false; rt.clipEditorOpen = true;
    }
    if (w.iconButton(389, {dock.right - 34.f, y, dock.right, y + h}, IconKind::ExitFullscreen, true)) rt.playerFullscreen = false;
}

void renderClipEditorView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                          AppSettings& cfg, AppRuntime& rt, bool dblClick, ClipLibrary& lib, ClipPlayer& player, FrameResult& res) {
    syncShareNotice(rt, res);
    const float ta = rt.tabAnim;
    auto snap = [&](float d, float ox, float oy) { const float k = theme::snapFactor(ta, d); return std::pair<float, float>{ox * k, oy * k}; };
    auto [cx0, cy0] = snap(0.00f, 0.f, 20.f);
    const D2D1_RECT_F card = mv(pane, cx0, cy0);
    gfx.drawGlassCard(card, cfg.style.cornerRadius, pal, 0.26f);

    const ClipRecord* rec = findRec(lib, rt.selectedClipPath);
    const float x = card.left + 16.f, r = card.right - 16.f, ty = card.top + 12.f;

    // Top studio header: Back to gallery + game badge + filename/specs + quick actions
    if (w.iconButton(360, {x, ty, x + 32.f, ty + 28.f}, IconKind::Back, false)) {
        rt.clipEditorOpen = false; rt.confirmDeletePath.clear(); player.close(); return;
    }
    const std::wstring gName = rec ? rec->gameFolder : L"Clip";
    const auto gInfo = catalog::lookupByLabel(gName);
    const Rgba gCol = catalog::rgbToRgba(gInfo.brandRgb, 1.f);
    const float gw = std::clamp(static_cast<float>(gInfo.displayName.size()) * 7.6f + 28.f, 64.f, 150.f);
    gfx.drawRoundedRect({x + 40.f, ty + 2.f, x + 40.f + gw, ty + 26.f}, 12.f, theme::withAlpha(gCol, 0.16f), theme::withAlpha(gCol, 0.45f), 0.9f);
    gfx.setColor(gCol); gfx.dc()->FillEllipse(D2D1::Ellipse({x + 52.f, ty + 14.f}, 3.6f, 3.6f), gfx.brush());
    gfx.drawText(gInfo.displayName, {x + 60.f, ty + 2.f, x + 36.f + gw, ty + 26.f}, 3, pal.textPrimary);

    wchar_t spec[160]{};
    if (rec) std::swprintf(spec, 160, L"%s  ·  %up  ·  %s  ·  %s", rec->dateLabel.c_str(), rec->height, theme::fmtBytes(rec->sizeBytes).c_str(), rec->audioTracks > 1 ? L"Game + Mic" : L"1 Track");
    gfx.drawText(spec, {x + 48.f + gw, ty, r - 216.f, ty + 28.f}, 4, pal.textMuted);

    if (w.iconButton(361, {r - 208.f, ty, r - 176.f, ty + 28.f}, IconKind::Folder, false)) res.revealClipPath = rt.selectedClipPath;
    const bool confirmDel = (rt.confirmDeletePath == rt.selectedClipPath);
    if (confirmDel) {
        if (w.button(362, {r - 170.f, ty, r - 98.f, ty + 28.f}, L"Delete?", true, true)) {
            const std::wstring del = rt.selectedClipPath; player.close();
            if (lib.deleteClip(del)) { rt.selectedClipPath.clear(); rt.clipEditorOpen = false; rt.confirmDeletePath.clear(); rt.toast = {L"Clip deleted", 1.8f, 1.8f}; res.refreshClipsClicked = true; }
            return;
        }
    } else if (w.iconButton(362, {r - 170.f, ty, r - 138.f, ty + 28.f}, IconKind::Trash, false)) {
        rt.confirmDeletePath = rt.selectedClipPath;
    }
    if (w.button(363, {r - 92.f, ty, r, ty + 28.f}, L"Fullscreen", false, player.isOpen())) rt.playerFullscreen = true;

    // Large centered 16:9 Studio Stage
    const D2D1_RECT_F stage{x, ty + 36.f, r, card.bottom - 118.f};
    gfx.drawRoundedRect(stage, 10.f, {0.010f, 0.012f, 0.017f, 0.96f}, {1, 1, 1, 0.11f}, 1.0f);
    if (ID2D1Bitmap1* frame = player.tickAndGetBitmap(gfx.dc())) gfx.drawBitmapFit(frame, stage, 10.f);
    else gfx.drawText(L"Loading clip...", stage, 2, pal.textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (rt.playerSpeedIdx != 2) {
        const D2D1_RECT_F spPill{stage.right - 56.f, stage.top + 10.f, stage.right - 10.f, stage.top + 30.f};
        gfx.drawRoundedRect(spPill, 6.f, {0.03f, 0.04f, 0.07f, 0.86f}, theme::withAlpha(pal.accent, 0.65f), 0.9f);
        gfx.drawText(kSpeedLabels[std::clamp(rt.playerSpeedIdx, 0, 4)], spPill, 4, pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    if (w.clicked(stage) && player.isOpen()) { rt.confirmDeletePath.clear(); player.togglePlay(); }
    if (dblClick && w.hit(stage) && player.isOpen()) rt.playerFullscreen = true;

    // Studio Timeline with draggable In/Out handles & dual audio lane strip
    const double pos = player.positionSec(), dur = player.durationSec();
    static const std::vector<float> kEmpty;
    const auto& peaks = rec ? rec->momentPeaks : kEmpty;
    const float tlY = stage.bottom + 10.f;
    const bool trimmed = (rt.trimInNorm > 0.004f || rt.trimOutNorm < 0.996f);
    const TimelineResult tr = w.studioTimeline(370, {x, tlY, r - 118.f, tlY + 46.f}, pos, dur, rt.trimInNorm, rt.trimOutNorm, peaks, player.audioStreamCount(), player.audioMode());
    if (tr.trimChanged && dur > 0.5) player.setPreviewRange(rt.trimInNorm * dur, rt.trimOutNorm * dur);
    if (tr.seekChanged) player.seek(tr.seekSec);

    gfx.drawText(theme::fmtDuration(pos) + L" / " + theme::fmtDuration(dur), {r - 112.f, tlY + 1.f, r, tlY + 18.f}, 4, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
    const std::wstring cutInfo = trimmed && dur > 0.5 ? (L"Cut " + theme::fmtDuration((rt.trimOutNorm - rt.trimInNorm) * dur)) : L"Drag [ ] to trim";
    gfx.drawText(cutInfo, {r - 112.f, tlY + 21.f, r, tlY + 40.f}, 4, trimmed ? pal.accent : pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);

    // Bottom Transport + Export Studio Deck
    const float by = card.bottom - 44.f, bh = 32.f;
    float bx = x;
    drawTransportLeft(w, bx, by, bh, rt, player, peaks, pos, dur);

    float rx = r;
    auto popRight = [&](int id, float bw, const std::wstring& lbl, bool prim, bool en) {
        rx -= bw; const bool hit = w.button(id, {rx, by, rx + bw, by + bh}, lbl, prim, en); rx -= 6.f; return hit;
    };
    if (popRight(375, 58.f, L"Stems", false, player.isOpen())) {
        const int n = trim::exportAudioStemsWav(player.currentPath());
        rt.toast = {n > 0 ? (L"Exported " + std::to_wstring(n) + L" WAV stems") : L"No audio stream", 2.2f, 2.2f};
    }
    if (popRight(374, 62.f, rt.exportingShare ? L"..." : L"10 MB", false, player.isOpen() && !rt.exportingShare)) {
        rt.exportingShare = true; gShareState.store(1);
        const std::filesystem::path src(player.currentPath());
        const double inS = trimmed ? rt.trimInNorm * dur : 0.0, outS = trimmed ? rt.trimOutNorm * dur : -1.0;
        std::thread([s = src.wstring(), d = (src.parent_path() / (src.stem().wstring() + L"_10mb.mp4")).wstring(), inS, outS]() {
            gShareState.store(trim::exportTargetSizeMp4(s, d, 9.2, inS, outS) ? 2 : 3);
        }).detach();
    }
    if (popRight(373, 76.f, L"Save Trim", true, player.isOpen() && dur > 0.5 && trimmed)) {
        const std::filesystem::path src(player.currentPath());
        const bool ok = trim::trimMp4Clip(src.wstring(), (src.parent_path() / (src.stem().wstring() + L"_trim.mp4")).wstring(), rt.trimInNorm * dur, rt.trimOutNorm * dur);
        rt.toast = {ok ? L"Lossless trim saved" : L"Trim failed", 2.2f, 2.2f};
        if (ok) res.refreshClipsClicked = true;
    }
    if (trimmed && popRight(372, 52.f, L"Reset", false, true)) {
        rt.trimInNorm = 0.f; rt.trimOutNorm = 1.f; player.setPreviewRange(0.0, 0.0);
    }
}

} // namespace snapback
