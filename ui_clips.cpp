// ui_clips.cpp — C++20, Windows Direct2D. Clips tab: 16:9 player, fullscreen, peaks, trim, 10 MB export.
#include "ui_tabs.hpp"
#include "mf_trim.hpp"
#include "window_enum.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <thread>

namespace snapback {
namespace {

std::atomic<int> gShareState{0}; // 0=idle, 1=running, 2=ok, 3=fail
D2D1_RECT_F mv(D2D1_RECT_F r, float dx, float dy) { return {r.left + dx, r.top + dy, r.right + dx, r.bottom + dy}; }

const ClipRecord* findClipRec(const ClipLibrary& lib, const std::wstring& path) {
    for (const auto& r : lib.items()) if (r.fullPath == path) return &r;
    return nullptr;
}

void drawPlayerControls(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F rc,
                        AppRuntime& rt, ClipLibrary& lib, ClipPlayer& player, FrameResult& res, bool fs) {
    const double pos = player.positionSec(), dur = player.durationSec();
    const ClipRecord* selRec = findClipRec(lib, player.currentPath());
    static const std::vector<float> kNoPeaks;
    const std::vector<float>& peaks = selRec ? selRec->momentPeaks : kNoPeaks;
    double seekSec = 0.0;
    if (w.timelineScrubber(330, {rc.left, rc.top, rc.right - 84.f, rc.top + 22.f}, pos, dur, rt.trimInNorm, rt.trimOutNorm, peaks, seekSec)) player.seek(seekSec);
    gfx.drawText(theme::fmtDuration(pos) + L" / " + theme::fmtDuration(dur), {rc.right - 82.f, rc.top, rc.right, rc.top + 22.f}, 4, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);

    const float y = rc.top + 29.f, h = 30.f; float bx = rc.left;
    auto pushBtn = [&](int id, float bw, const std::wstring& lbl, bool prim, bool en = true) {
        const bool hit = w.button(id, {bx, y, bx + bw, y + h}, lbl, prim, en); bx += bw + 6.f; return hit;
    };
    if (pushBtn(331, 62.f, player.isPlaying() ? L"Pause" : L"Play", player.isPlaying(), player.isOpen())) player.togglePlay();
    if (pushBtn(332, 50.f, player.isLooping() ? L"Loop" : L"Once", player.isLooping(), player.isOpen())) player.setLoop(!player.isLooping());
    if (!fs) {
        if (pushBtn(333, 36.f, L"In", false, dur > 0.5) && dur > 0.5) rt.trimInNorm = std::clamp(static_cast<float>(pos / dur), 0.f, std::max(0.f, rt.trimOutNorm - 0.04f));
        if (pushBtn(334, 40.f, L"Out", false, dur > 0.5) && dur > 0.5) rt.trimOutNorm = std::clamp(static_cast<float>(pos / dur), std::min(1.f, rt.trimInNorm + 0.04f), 1.f);
        if (pushBtn(335, 50.f, L"Trim", true, player.isOpen() && dur > 0.5)) {
            const std::filesystem::path src(player.currentPath());
            const bool ok = trim::trimMp4Clip(src.wstring(), (src.parent_path() / (src.stem().wstring() + L"_trim.mp4")).wstring(), rt.trimInNorm * dur, rt.trimOutNorm * dur);
            rt.toast = {ok ? L"Lossless trim saved" : L"Trim failed", 2.2f, 2.2f};
            if (ok) res.refreshClipsClicked = true;
        }
        if (const int st = gShareState.load(); st == 2 || st == 3) {
            gShareState.store(0); rt.exportingShare = false;
            rt.toast = {st == 2 ? L"Saved 10 MB MP4" : L"10 MB export failed", 2.6f, 2.6f};
            if (st == 2) res.refreshClipsClicked = true;
        }
        if (pushBtn(340, 56.f, rt.exportingShare ? L"..." : L"10 MB", false, player.isOpen() && !rt.exportingShare)) {
            rt.exportingShare = true; gShareState.store(1); const std::filesystem::path src(player.currentPath());
            std::thread([s = src.wstring(), d = (src.parent_path() / (src.stem().wstring() + L"_10mb.mp4")).wstring()]() { gShareState.store(trim::exportTargetSizeMp4(s, d, 9.2) ? 2 : 3); }).detach();
        }
    }
    if (pushBtn(337, 54.f, L"Stems", false, player.isOpen())) {
        const int n = trim::exportAudioStemsWav(player.currentPath());
        rt.toast = {n > 0 ? (L"Exported " + std::to_wstring(n) + L" WAV stems") : L"No audio stream", 2.2f, 2.2f};
    }
    const bool multiAud = player.audioStreamCount() > 1;
    const wchar_t* modes[3] = {L"Mix", L"Game", L"Mic"};
    if (multiAud) {
        if (pushBtn(338, 54.f, modes[player.audioMode() % 3], false, true)) {
            const int nm = (player.audioMode() + 1) % 3; rt.playerAudioMode = nm; player.setAudioMode(nm);
        }
    } else if (player.isOpen()) {
        gfx.drawRoundedRect({bx, y + 4.f, bx + 34.f, y + h - 4.f}, 6.f, {1.f, 1.f, 1.f, 0.05f}, {1.f, 1.f, 1.f, 0.09f}, 0.8f);
        gfx.drawText(L"1T", {bx, y + 4.f, bx + 34.f, y + h - 4.f}, 4, pal.textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        bx += 40.f;
    }
    if (!peaks.empty() && pushBtn(341, 46.f, L"Peak", false, dur > 0.5)) {
        const float curN = static_cast<float>(pos / std::max(0.1, dur)); float target = peaks.front();
        for (float pk : peaks) if (pk > curN + 0.03f) { target = pk; break; }
        player.seek(target * dur);
    }
    if (!fs && w.iconButton(336, {rc.right - 68.f, y, rc.right - 36.f, y + h}, IconKind::Trash, false) && !rt.selectedClipPath.empty()) {
        const std::wstring del = rt.selectedClipPath; player.close();
        if (lib.deleteClip(del)) { rt.selectedClipPath.clear(); rt.toast = {L"Clip deleted", 1.8f, 1.8f}; res.refreshClipsClicked = true; }
    }
    if (w.iconButton(339, {rc.right - 32.f, y, rc.right, y + h}, fs ? IconKind::ExitFullscreen : IconKind::Fullscreen, fs)) {
        if (fs || player.isOpen()) rt.playerFullscreen = !rt.playerFullscreen;
    }
}

} // namespace

void renderClipsView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                     AppSettings& cfg, AppRuntime& rt, bool dblClick, ClipLibrary& lib, ClipPlayer& player, FrameResult& res) {
    if (rt.playerFullscreen) {
        gfx.drawRoundedRect(pane, 0.f, {0.01f, 0.01f, 0.015f, 0.98f}, {0, 0, 0, 0}, 0.f);
        const D2D1_RECT_F vidRc{0.f, 0.f, pane.right, pane.bottom - 86.f};
        if (ID2D1Bitmap1* frame = player.tickAndGetBitmap(gfx.dc())) gfx.drawBitmapFit(frame, vidRc, 0.f);
        if (w.clicked(vidRc)) player.togglePlay();
        if (dblClick && w.hit(vidRc)) rt.playerFullscreen = false;
        const D2D1_RECT_F dock{pane.right * 0.5f - 310.f, pane.bottom - 74.f, pane.right * 0.5f + 310.f, pane.bottom - 14.f};
        gfx.drawGlassCard({dock.left - 18.f, dock.top - 12.f, dock.right + 18.f, dock.bottom + 10.f}, 16.f, pal, 0.34f);
        drawPlayerControls(w, gfx, pal, dock, rt, lib, player, res, true);
        return;
    }
    const float ta = rt.tabAnim;
    auto snap = [&](float delay, float ox, float oy) { const float k = theme::snapFactor(ta, delay); return std::pair<float, float>{ox * k, oy * k}; };
    auto [cx0, cy0] = snap(0.00f, 0.f, 24.f);
    const D2D1_RECT_F card = mv(pane, cx0, cy0);
    gfx.drawGlassCard(card, cfg.style.cornerRadius, pal, 0.24f);

    const float x = card.left + 16.f, r = card.right - 16.f, gy = card.top + 14.f;
    auto [fx1, fy1] = snap(0.05f, -56.f, -32.f); float gx = x; const auto& games = lib.games();
    for (size_t i = 0; i < games.size() && i < 4; ++i) {
        const std::wstring lbl = (i == 0) ? games[0] : theme::shortGameLabel(games[i]);
        const float pw = std::clamp(static_cast<float>(lbl.size()) * 8.0f + 26.f, 52.f, 130.f);
        if (gx + pw > r - 202.f) break;
        if (w.button(310 + static_cast<int>(i), mv({gx, gy, gx + pw, gy + 28.f}, fx1, fy1), lbl, rt.activeGameFilter == games[i])) { rt.activeGameFilter = games[i]; rt.clipsScroll = 0.f; }
        gx += pw + 7.f;
    }
    auto [fx2, fy2] = snap(0.08f, 56.f, -32.f);
    if (w.button(301, mv({r - 190.f, gy, r - 98.f, gy + 28.f}, fx2, fy2), L"Folder", false)) res.openFolderClicked = true;
    if (w.button(302, mv({r - 90.f, gy, r, gy + 28.f}, fx2, fy2), L"Refresh", false)) res.refreshClipsClicked = true;

    std::vector<const ClipRecord*> filtered;
    for (const auto& rec : lib.items()) if (rt.activeGameFilter == L"All" || rec.gameFolder == rt.activeGameFilter) filtered.push_back(&rec);
    auto [lx0, ly0] = snap(0.11f, -74.f, 20.f);
    const D2D1_RECT_F lRc = mv({x, gy + 40.f, x + 236.f, card.bottom - 14.f}, lx0, ly0);
    const float maxSc = std::max(0.f, static_cast<float>(filtered.size()) * 64.f - (lRc.bottom - lRc.top));
    rt.clipsScroll = std::clamp(rt.clipsScroll, 0.f, maxSc);
    lib.beginUiFrame();
    gfx.dc()->PushAxisAlignedClip(lRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    for (size_t i = 0; i < filtered.size(); ++i) {
        const auto* rec = filtered[i]; const float ry = lRc.top + i * 64.f - rt.clipsScroll;
        if (ry + 56.f < lRc.top || ry > lRc.bottom) continue;
        const D2D1_RECT_F row{lRc.left, ry, lRc.right, ry + 56.f}; const bool sel = (rt.selectedClipPath == rec->fullPath), hov = w.hit(row);
        gfx.drawRoundedRect(row, 8.f, sel ? Rgba{0.14f, 0.24f, 0.44f, 0.56f} : Rgba{0.032f, 0.038f, 0.052f, 0.70f}, sel ? theme::withAlpha(pal.accent, 0.78f) : (hov ? Rgba{1, 1, 1, 0.24f} : pal.borderOuter), 1.0f);
        if (ID2D1Bitmap1* th = lib.getOrLoadThumb(gfx.dc(), rec->fullPath)) gfx.drawBitmapFit(th, {row.left + 4.f, row.top + 4.f, row.left + 88.f, row.bottom - 4.f}, 5.f);
        gfx.drawText(theme::shortGameLabel(rec->gameFolder), {row.left + 94.f, row.top + 7.f, row.right - 34.f, row.top + 26.f}, 2, pal.textPrimary);
        gfx.drawText(rec->audioTracks > 1 ? L"2T" : L"1T", {row.right - 32.f, row.top + 7.f, row.right - 6.f, row.top + 24.f}, 4, rec->audioTracks > 1 ? pal.accent : pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
        gfx.drawText(theme::fmtDuration(rec->durationSec) + L" · " + theme::fmtBytes(rec->sizeBytes), {row.left + 94.f, row.top + 28.f, row.right - 6.f, row.bottom - 6.f}, 4, pal.textMuted);
        if (w.hit(lRc) && w.clicked(row)) { rt.selectedClipPath = rec->fullPath; rt.trimInNorm = 0.f; rt.trimOutNorm = 1.f; player.open(rec->fullPath); }
    }
    gfx.dc()->PopAxisAlignedClip();

    auto [vx0, vy0] = snap(0.14f, 70.f, -28.f);
    const float vx = x + 252.f;
    const D2D1_RECT_F videoRc = mv({vx, gy + 40.f, r, gy + 362.f}, vx0, vy0);
    gfx.drawRoundedRect(videoRc, 9.f, {0.012f, 0.014f, 0.020f, 0.94f}, {1, 1, 1, 0.12f}, 1.0f);
    if (ID2D1Bitmap1* frame = player.tickAndGetBitmap(gfx.dc())) gfx.drawBitmapFit(frame, videoRc, 9.f);
    else gfx.drawText(filtered.empty() ? (L"No clips yet — press " + winenum::formatHotkey(cfg.clip.hotkey) + L" in game") : L"Click a clip to watch", videoRc, 2, pal.textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (w.clicked(videoRc) && player.isOpen()) player.togglePlay();
    if (dblClick && w.hit(videoRc) && player.isOpen()) rt.playerFullscreen = true;

    auto [px0, py0] = snap(0.20f, 52.f, 40.f);
    drawPlayerControls(w, gfx, pal, mv({vx, gy + 371.f, r, gy + 434.f}, px0, py0), rt, lib, player, res, false);
    gfx.drawText(rt.selectedClipPath.empty() ? L"" : std::filesystem::path(rt.selectedClipPath).filename().wstring(), mv({vx, gy + 441.f, r, card.bottom - 8.f}, px0, py0), 4, pal.textMuted);
}
} // namespace snapback
