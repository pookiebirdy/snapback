// ui_clips.cpp — C++20, Windows Direct2D. Redesigned 3-column Clips Gallery + Fullscreen/Editor router.
#include "ui_tabs.hpp"
#include "game_catalog.hpp"
#include "window_enum.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>

namespace snapback {
namespace {

D2D1_RECT_F mv(D2D1_RECT_F r, float dx, float dy) { return {r.left + dx, r.top + dy, r.right + dx, r.bottom + dy}; }

void openClip(const ClipRecord& rec, AppRuntime& rt, ClipPlayer& player, bool goFullscreen) {
    rt.selectedClipPath = rec.fullPath;
    rt.confirmDeletePath.clear();
    rt.trimInNorm = 0.f;
    rt.trimOutNorm = 1.f;
    rt.playerSpeedIdx = 2;
    rt.playerAudioMode = 0;
    rt.clipEditorOpen = true;
    rt.playerFullscreen = goFullscreen;
    rt.fsIdleSec = 0.f;
    player.open(rec.fullPath);
    player.setSpeed(1.0f);
    player.setVolume(rt.playerMuted ? 0.f : rt.savedVolume);
}

} // namespace

void renderClipsView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                     AppSettings& cfg, AppRuntime& rt, bool dblClick, ClipLibrary& lib, ClipPlayer& player, FrameResult& res) {
    if (rt.playerFullscreen) {
        renderClipFullscreen(w, gfx, pal, pane, rt, dblClick, lib, player, res);
        return;
    }
    if (rt.clipEditorOpen && !rt.selectedClipPath.empty()) {
        renderClipEditorView(w, gfx, pal, pane, cfg, rt, dblClick, lib, player, res);
        return;
    }

    const float ta = rt.tabAnim;
    auto snap = [&](float d, float ox, float oy) { const float k = theme::snapFactor(ta, d); return std::pair<float, float>{ox * k, oy * k}; };
    auto [cx0, cy0] = snap(0.00f, 0.f, 22.f);
    const D2D1_RECT_F card = mv(pane, cx0, cy0);
    gfx.drawGlassCard(card, cfg.style.cornerRadius, pal, 0.24f);

    const float x = card.left + 16.f, r = card.right - 16.f, gy = card.top + 14.f;
    auto [fx1, fy1] = snap(0.05f, -52.f, -26.f);
    float gx = x;
    const auto& games = lib.games();
    for (size_t i = 0; i < games.size() && i < 6; ++i) {
        const std::wstring lbl = (i == 0) ? games[0] : catalog::lookupByLabel(games[i]).displayName;
        const float pw = std::clamp(static_cast<float>(lbl.size()) * 7.6f + 26.f, 52.f, 134.f);
        if (gx + pw > r - 310.f) break;
        if (w.button(310 + static_cast<int>(i), mv({gx, gy, gx + pw, gy + 28.f}, fx1, fy1), lbl, rt.activeGameFilter == games[i])) {
            rt.activeGameFilter = games[i]; rt.clipsScroll = 0.f; rt.confirmDeletePath.clear();
        }
        gx += pw + 6.f;
    }

    auto [fx2, fy2] = snap(0.08f, 52.f, -26.f);
    const wchar_t* sortLbls[3] = {L"Newest", L"Longest", L"Largest"};
    if (w.button(303, mv({r - 302.f, gy, r - 234.f, gy + 28.f}, fx2, fy2), sortLbls[rt.clipsSortMode % 3], false)) {
        rt.clipsSortMode = (rt.clipsSortMode + 1) % 3;
    }
    if (w.button(304, mv({r - 228.f, gy, r - 146.f, gy + 28.f}, fx2, fy2), L"Open FS", cfg.clip.openClipsFullscreen)) {
        cfg.clip.openClipsFullscreen = !cfg.clip.openClipsFullscreen; res.settingsDirty = true;
    }
    if (w.button(301, mv({r - 140.f, gy, r - 74.f, gy + 28.f}, fx2, fy2), L"Folder", false)) res.openFolderClicked = true;
    if (w.button(302, mv({r - 68.f, gy, r, gy + 28.f}, fx2, fy2), L"Refresh", false)) res.refreshClipsClicked = true;

    std::vector<const ClipRecord*> filtered;
    uint64_t totalBytes = 0;
    for (const auto& rec : lib.items()) {
        if (rt.activeGameFilter == L"All" || rec.gameFolder == rt.activeGameFilter) {
            filtered.push_back(&rec); totalBytes += rec.sizeBytes;
        }
    }
    if (rt.clipsSortMode == 1) std::sort(filtered.begin(), filtered.end(), [](const ClipRecord* a, const ClipRecord* b) { return a->durationSec > b->durationSec; });
    else if (rt.clipsSortMode == 2) std::sort(filtered.begin(), filtered.end(), [](const ClipRecord* a, const ClipRecord* b) { return a->sizeBytes > b->sizeBytes; });

    auto [gx0, gy0] = snap(0.11f, 0.f, 24.f);
    const D2D1_RECT_F gridRc = mv({x, gy + 40.f, r, card.bottom - 26.f}, gx0, gy0);

    if (filtered.empty()) {
        gfx.drawRoundedRect(gridRc, 12.f, {0.016f, 0.019f, 0.028f, 0.60f}, {1, 1, 1, 0.08f}, 1.0f);
        const float cx = (gridRc.left + gridRc.right) * 0.5f, cy = (gridRc.top + gridRc.bottom) * 0.5f;
        gfx.drawSnapbackLogo({cx, cy - 26.f}, 20.f, pal.accent);
        gfx.drawText(L"No clips yet", {gridRc.left, cy + 4.f, gridRc.right, cy + 28.f}, 1, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
        gfx.drawText(L"Pick a game in Clip and press " + winenum::formatHotkey(cfg.clip.hotkey) + L" to save a replay.", {gridRc.left, cy + 28.f, gridRc.right, cy + 50.f}, 3, pal.textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }

    constexpr int kCols = 3;
    constexpr float kGap = 14.f, kCardH = 186.f;
    const float gridW = (gridRc.right - gridRc.left) - 8.f;
    const float cardW = (gridW - kGap * (kCols - 1)) / kCols;
    const int rows = static_cast<int>((filtered.size() + kCols - 1) / kCols);
    const float contentH = rows * (kCardH + kGap);
    const float maxSc = std::max(0.f, contentH - (gridRc.bottom - gridRc.top));
    rt.clipsScroll = std::clamp(rt.clipsScroll, 0.f, maxSc);

    lib.beginUiFrame();
    gfx.dc()->PushAxisAlignedClip(gridRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    for (size_t i = 0; i < filtered.size(); ++i) {
        const auto* rec = filtered[i];
        const int col = static_cast<int>(i % kCols), row = static_cast<int>(i / kCols);
        const float cx = gridRc.left + col * (cardW + kGap);
        const float cy = gridRc.top + row * (kCardH + kGap) - rt.clipsScroll;
        if (cy + kCardH < gridRc.top || cy > gridRc.bottom) continue;

        const D2D1_RECT_F cRc{cx, cy, cx + cardW, cy + kCardH};
        const D2D1_RECT_F thRc{cx + 5.f, cy + 5.f, cx + cardW - 5.f, cy + 138.f};
        const bool hov = w.hit(gridRc) && w.hit(cRc);
        const bool sel = (rt.selectedClipPath == rec->fullPath);
        gfx.drawRoundedRect(cRc, 11.f, hov ? Rgba{0.055f, 0.068f, 0.098f, 0.88f} : Rgba{0.026f, 0.030f, 0.044f, 0.78f},
                            sel ? theme::withAlpha(pal.accent, 0.85f) : (hov ? theme::withAlpha(pal.accent, 0.52f) : pal.borderOuter), 1.0f);
        gfx.drawRoundedRect(thRc, 8.f, {0.012f, 0.014f, 0.020f, 0.95f}, {0, 0, 0, 0}, 0.f);
        if (ID2D1Bitmap1* th = lib.getOrLoadThumb(gfx.dc(), rec->fullPath)) gfx.drawBitmapFit(th, thRc, 8.f);

        // Game tag top-left + Duration bottom-right
        const auto gInfo = catalog::lookupByLabel(rec->gameFolder);
        const Rgba gCol = catalog::rgbToRgba(gInfo.brandRgb, 1.f);
        const float tagW = std::clamp(static_cast<float>(gInfo.displayName.size()) * 6.8f + 22.f, 48.f, 128.f);
        gfx.drawRoundedRect({thRc.left + 6.f, thRc.top + 6.f, thRc.left + 6.f + tagW, thRc.top + 24.f}, 9.f, {0.02f, 0.024f, 0.036f, 0.84f}, theme::withAlpha(gCol, 0.45f), 0.8f);
        gfx.setColor(gCol); gfx.dc()->FillEllipse(D2D1::Ellipse({thRc.left + 14.f, thRc.top + 15.f}, 3.f, 3.f), gfx.brush());
        gfx.drawText(gInfo.displayName, {thRc.left + 21.f, thRc.top + 6.f, thRc.left + 4.f + tagW, thRc.top + 24.f}, 4, pal.textPrimary);

        const D2D1_RECT_F durPill{thRc.right - 44.f, thRc.bottom - 22.f, thRc.right - 6.f, thRc.bottom - 5.f};
        gfx.drawRoundedRect(durPill, 5.f, {0.015f, 0.018f, 0.026f, 0.86f}, {1, 1, 1, 0.14f}, 0.7f);
        gfx.drawText(theme::fmtDuration(rec->durationSec), durPill, 4, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);

        if (rec->audioTracks > 1) {
            const D2D1_RECT_F tPill{thRc.left + 6.f, thRc.bottom - 22.f, thRc.left + 32.f, thRc.bottom - 5.f};
            gfx.drawRoundedRect(tPill, 5.f, theme::withAlpha(pal.accent, 0.24f), theme::withAlpha(pal.accent, 0.55f), 0.8f);
            gfx.drawText(L"2T", tPill, 4, pal.accent, DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        // Hover quick actions: 1-click Fullscreen & safe Delete
        bool handledSub = false;
        if (hov) {
            const D2D1_RECT_F fsBtn{thRc.right - 30.f, thRc.top + 6.f, thRc.right - 6.f, thRc.top + 30.f};
            const D2D1_RECT_F delBtn{thRc.right - 58.f, thRc.top + 6.f, thRc.right - 34.f, thRc.top + 30.f};
            if (w.iconButton(4000 + static_cast<int>(i) * 2, fsBtn, IconKind::Fullscreen, false)) { openClip(*rec, rt, player, true); handledSub = true; }
            const bool armedDel = (rt.confirmDeletePath == rec->fullPath);
            if (w.iconButton(4001 + static_cast<int>(i) * 2, delBtn, armedDel ? IconKind::Check : IconKind::Trash, armedDel)) {
                handledSub = true;
                if (armedDel) {
                    if (player.currentPath() == rec->fullPath) player.close();
                    if (lib.deleteClip(rec->fullPath)) { rt.confirmDeletePath.clear(); rt.toast = {L"Clip deleted", 1.8f, 1.8f}; res.refreshClipsClicked = true; }
                } else { rt.confirmDeletePath = rec->fullPath; rt.toast = {L"Click check again to delete", 1.8f, 1.8f}; }
            }
        }
        if (!handledSub && hov && w.clicked(cRc)) openClip(*rec, rt, player, cfg.clip.openClipsFullscreen);

        // Card footer: title + date/res/size
        gfx.drawText(rec->dateLabel + L"  ·  " + std::to_wstring(rec->height) + L"p", {cx + 8.f, cy + 144.f, cx + cardW - 68.f, cy + 163.f}, 3, pal.textPrimary);
        gfx.drawText(theme::fmtBytes(rec->sizeBytes), {cx + cardW - 68.f, cy + 144.f, cx + cardW - 8.f, cy + 163.f}, 4, pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
        gfx.drawText(rec->fileName, {cx + 8.f, cy + 164.f, cx + cardW - 8.f, cy + 181.f}, 4, theme::withAlpha(pal.textMuted, 0.78f));
    }
    gfx.dc()->PopAxisAlignedClip();

    if (maxSc > 1.f) {
        const float trackH = gridRc.bottom - gridRc.top;
        const float thumbH = std::max(28.f, trackH * (trackH / contentH));
        const float thumbY = gridRc.top + (trackH - thumbH) * (rt.clipsScroll / maxSc);
        gfx.drawRoundedRect({gridRc.right - 4.5f, thumbY, gridRc.right - 1.f, thumbY + thumbH}, 2.f, {1, 1, 1, 0.24f}, {0, 0, 0, 0}, 0.f);
    }

    wchar_t foot[128]{};
    std::swprintf(foot, 128, L"%zu clip%s  ·  %s  ·  Click to edit, icon for fullscreen",
                  filtered.size(), filtered.size() == 1 ? L"" : L"s", theme::fmtBytes(totalBytes).c_str());
    gfx.drawText(foot, {x, card.bottom - 22.f, r, card.bottom - 5.f}, 4, pal.textMuted);
}

} // namespace snapback
