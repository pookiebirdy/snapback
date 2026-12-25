// ui_clips.cpp — C++20, Windows Direct2D. Responsive 16:9 Clip Library, zero-alloc catalog tags, async thumbs.
#include "ui_tabs.hpp"
#include "game_catalog.hpp"
#include "window_enum.hpp"

#include <algorithm>
#include <cstdio>
#include <functional>

namespace snapback {
namespace {

int pathWidgetId(const std::wstring& path, int salt) {
    return 10000 + static_cast<int>((std::hash<std::wstring>{}(path) ^ static_cast<size_t>(salt * 2654435761u)) & 0xFFFFF);
}

void openClip(const ClipRecord& rec, AppRuntime& rt, ClipPlayer& player, bool goFullscreen) {
    rt.selectedClipPath = rec.fullPath;
    rt.confirmDeletePath.clear();
    rt.trimInNorm = 0.f; rt.trimOutNorm = 1.f;
    rt.playerSpeedIdx = 2; rt.playerAudioMode = 0;
    rt.clipEditorOpen = true; rt.playerFullscreen = goFullscreen; rt.fsIdleSec = 0.f;
    player.open(rec.fullPath);
    player.setAudioMode(0);
    player.setSpeed(1.0f);
    player.setVolume(rt.playerMuted ? 0.f : rt.savedVolume);
}

} // namespace

void renderClipsView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                     AppSettings& cfg, AppRuntime& rt, bool dblClick, ClipLibrary& lib, ClipPlayer& player,
                     trim::ClipExporter& exporter, FrameResult& res) {
    if (rt.playerFullscreen) {
        renderClipFullscreen(w, gfx, pal, pane, rt, dblClick, lib, player, exporter, res);
        return;
    }
    if (rt.clipEditorOpen && !rt.selectedClipPath.empty()) {
        renderClipEditorView(w, gfx, pal, pane, cfg, rt, dblClick, lib, player, exporter, res);
        return;
    }

    const float x = pane.left, r = pane.right, gy = pane.top;

    // 1. Sticky Toolbar: Deduplicated Game filter pills (+ More overflow) | Sort, Auto FS, Folder, Refresh
    const auto& games = lib.games();
    float gx = x;
    const float maxFilterX = r - 246.f;
    std::vector<std::wstring> overflowGames;
    for (size_t i = 0; i < games.size(); ++i) {
        const std::wstring& lbl = games[i];
        const float pw = std::clamp(static_cast<float>(lbl.size()) * 7.4f + 24.f, 48.f, 136.f);
        if (gx + pw > maxFilterX - 78.f && i > 0) { overflowGames.push_back(games[i]); continue; }
        const bool active = (rt.activeGameFilter == games[i]);
        if (w.button(310 + static_cast<int>(i), {gx, gy, gx + pw, gy + 30.f}, lbl,
                     active ? BtnStyle::Primary : BtnStyle::Ghost)) {
            rt.activeGameFilter = games[i]; rt.clipsScroll = 0.f; rt.confirmDeletePath.clear();
        }
        gx += pw + 6.f;
    }
    if (!overflowGames.empty()) {
        std::vector<std::wstring> oLabels = {L"More..."};
        int oIdx = 0;
        for (size_t i = 0; i < overflowGames.size(); ++i) {
            oLabels.push_back(overflowGames[i]);
            if (rt.activeGameFilter == overflowGames[i]) oIdx = static_cast<int>(i + 1);
        }
        if (w.dropdown(329, {gx, gy, std::min(maxFilterX, gx + 106.f), gy + 30.f}, L"", oLabels, oIdx) && oIdx > 0) {
            rt.activeGameFilter = overflowGames[static_cast<size_t>(oIdx - 1)];
            rt.clipsScroll = 0.f; rt.confirmDeletePath.clear();
        }
    }

    const wchar_t* sortLbls[3] = {L"Newest", L"Longest", L"Largest"};
    if (w.button(303, {r - 238.f, gy, r - 166.f, gy + 30.f}, sortLbls[rt.clipsSortMode % 3], BtnStyle::Secondary)) {
        rt.clipsSortMode = (rt.clipsSortMode + 1) % 3;
    }
    if (w.button(304, {r - 160.f, gy, r - 80.f, gy + 30.f}, L"Auto FS",
                 cfg.clip.openClipsFullscreen ? BtnStyle::Primary : BtnStyle::Secondary)) {
        cfg.clip.openClipsFullscreen = !cfg.clip.openClipsFullscreen; res.configDirty = true;
    }
    if (w.iconButton(301, {r - 74.f, gy, r - 40.f, gy + 30.f}, IconKind::Folder, false, BtnStyle::Secondary)) res.openFolderClicked = true;
    if (w.iconButton(302, {r - 34.f, gy, r, gy + 30.f}, IconKind::Refresh, false, BtnStyle::Secondary)) res.refreshClipsClicked = true;

    // 2. Filtered & Sorted Clip List
    std::vector<const ClipRecord*> filtered;
    uint64_t totalBytes = 0;
    filtered.reserve(lib.items().size());
    for (const auto& rec : lib.items()) {
        const std::wstring& gKey = rec.displayGame.empty() ? rec.gameFolder : rec.displayGame;
        if (rt.activeGameFilter == L"All" || gKey == rt.activeGameFilter) {
            filtered.push_back(&rec); totalBytes += rec.sizeBytes;
        }
    }
    if (rt.clipsSortMode == 1) std::sort(filtered.begin(), filtered.end(), [](const ClipRecord* a, const ClipRecord* b) { return a->durationSec > b->durationSec; });
    else if (rt.clipsSortMode == 2) std::sort(filtered.begin(), filtered.end(), [](const ClipRecord* a, const ClipRecord* b) { return a->sizeBytes > b->sizeBytes; });

    const D2D1_RECT_F gridRc{x, gy + 42.f, r, pane.bottom - 24.f};
    if (filtered.empty()) {
        gfx.drawSurfaceCard(gridRc, 12.f, pal);
        const float cx = (gridRc.left + gridRc.right) * 0.5f, cy = (gridRc.top + gridRc.bottom) * 0.5f;
        gfx.drawSnapbackLogo({cx, cy - 28.f}, 20.f, pal.accent);
        gfx.drawText(L"No clips saved yet", {gridRc.left, cy + 4.f, gridRc.right, cy + 28.f}, 1, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
        gfx.drawText(L"Pick a game in Capture and press " + winenum::formatHotkey(cfg.clip.hotkey) + L" to save your replay.",
                     {gridRc.left, cy + 30.f, gridRc.right, cy + 52.f}, 3, pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }

    // 3. Responsive 16:9 Visual Card Grid
    const float viewW = (gridRc.right - gridRc.left) - 12.f;
    const float viewH = std::max(1.f, gridRc.bottom - gridRc.top);
    constexpr float kGap = 14.f;
    const int cols = std::clamp(static_cast<int>((viewW + kGap) / 256.f), 2, 5);
    const float cardW = std::floor((viewW - kGap * (cols - 1)) / cols);
    const float thumbH = std::floor((cardW - 8.f) * 9.f / 16.f);
    const float cardH = thumbH + 54.f;
    const int rows = static_cast<int>((filtered.size() + cols - 1) / cols);
    const float contentH = rows * (cardH + kGap);
    const float maxSc = std::max(0.f, contentH - viewH);
    rt.clipsScroll = std::clamp(rt.clipsScroll, 0.f, maxSc);

    lib.beginUiFrame();
    const D2D1_RECT_F clipBox{std::floor(gridRc.left), std::floor(gridRc.top), std::ceil(gridRc.right - 10.f), std::ceil(gridRc.bottom)};
    gfx.dc()->PushAxisAlignedClip(clipBox, D2D1_ANTIALIAS_MODE_ALIASED);

    for (size_t i = 0; i < filtered.size(); ++i) {
        const auto* rec = filtered[i];
        const int col = static_cast<int>(i % cols), row = static_cast<int>(i / cols);
        const float cx = gridRc.left + col * (cardW + kGap);
        const float cy = gridRc.top + row * (cardH + kGap) - rt.clipsScroll;
        if (cy + cardH < gridRc.top || cy > gridRc.bottom) continue;

        const D2D1_RECT_F cRc{cx, cy, cx + cardW, cy + cardH};
        const D2D1_RECT_F thRc{cx + 4.f, cy + 4.f, cx + cardW - 4.f, cy + 4.f + thumbH};
        const bool inView = w.noModal() && w.hit(clipBox);
        const bool hov = inView && w.hit(cRc);
        const bool armedDel = (rt.confirmDeletePath == rec->fullPath);
        if (hov) w.setCursor(CursorKind::Hand);

        gfx.drawRoundedRect(cRc, 10.f, hov ? pal.bgElevated : pal.bgSurface,
                            armedDel ? pal.statusDanger : (hov ? pal.borderStrong : pal.borderSubtle), 1.0f);
        gfx.drawTopSheen(cRc, 10.f, hov ? 0.10f : 0.045f);
        gfx.drawRoundedRect(thRc, 7.f, pal.bgWell, {0, 0, 0, 0}, 0.f);
        if (ID2D1Bitmap1* th = lib.getOrLoadThumb(gfx.dc(), rec->fullPath)) {
            gfx.drawBitmapCover(th, thRc, 7.f);
        } else {
            const float tx = (thRc.left + thRc.right) * 0.5f, ty = (thRc.top + thRc.bottom) * 0.5f;
            gfx.drawIcon(IconKind::Film, {tx - 14.f, ty - 14.f, tx + 14.f, ty + 14.f}, pal.textMuted);
        }

        // Pre-resolved game badge (0 allocations!)
        const std::wstring& gName = rec->displayGame.empty() ? rec->gameFolder : rec->displayGame;
        const Rgba gCol = catalog::rgbToRgba(rec->brandRgb, 1.f);
        const float tagW = std::clamp(static_cast<float>(gName.size()) * 6.6f + 22.f, 48.f, cardW - 76.f);
        gfx.drawRoundedRect({thRc.left + 6.f, thRc.top + 6.f, thRc.left + 6.f + tagW, thRc.top + 24.f}, 6.f,
                            {0.04f, 0.045f, 0.06f, 0.84f}, theme::withAlpha(gCol, 0.50f), 1.0f);
        gfx.setColor(gCol); gfx.dc()->FillEllipse(D2D1::Ellipse({thRc.left + 14.f, thRc.top + 15.f}, 3.f, 3.f), gfx.brush());
        gfx.drawText(gName, {thRc.left + 21.f, thRc.top + 6.f, thRc.left + 3.f + tagW, thRc.top + 24.f}, 6, pal.textPrimary);

        const D2D1_RECT_F durPill{thRc.right - 48.f, thRc.bottom - 22.f, thRc.right - 6.f, thRc.bottom - 5.f};
        gfx.drawRoundedRect(durPill, 5.f, {0.035f, 0.04f, 0.055f, 0.88f}, {1, 1, 1, 0.14f}, 0.8f);
        gfx.drawText(theme::fmtDuration(rec->durationSec), durPill, 6, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);

        if (rec->audioTracks > 1) {
            const D2D1_RECT_F tPill{thRc.left + 6.f, thRc.bottom - 22.f, thRc.left + 32.f, thRc.bottom - 5.f};
            gfx.drawRoundedRect(tPill, 5.f, theme::withAlpha(pal.accent, 0.28f), theme::withAlpha(pal.accent, 0.65f), 0.9f);
            gfx.drawText(rec->audioTracks >= 3 ? L"3T" : L"2T", tPill, 6, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        bool handledSub = false;
        if (hov || armedDel) {
            if (hov) {
                const float pcx = (thRc.left + thRc.right) * 0.5f, pcy = (thRc.top + thRc.bottom) * 0.5f;
                gfx.drawRoundedRect({pcx - 18.f, pcy - 18.f, pcx + 18.f, pcy + 18.f}, 18.f, {0.04f, 0.045f, 0.06f, 0.78f}, {1, 1, 1, 0.28f}, 1.0f);
                gfx.drawIcon(IconKind::Play, {pcx - 9.f, pcy - 9.f, pcx + 11.f, pcy + 9.f}, pal.textPrimary);
            }
            const D2D1_RECT_F fsBtn{thRc.right - 30.f, thRc.top + 6.f, thRc.right - 6.f, thRc.top + 30.f};
            if (hov && w.iconButton(pathWidgetId(rec->fullPath, 1), fsBtn, IconKind::Fullscreen, false, BtnStyle::Secondary)) {
                openClip(*rec, rt, player, true); handledSub = true;
            }
            const D2D1_RECT_F delBtn{thRc.right - 58.f, thRc.top + 6.f, thRc.right - 34.f, thRc.top + 30.f};
            if (w.iconButton(pathWidgetId(rec->fullPath, 2), delBtn, armedDel ? IconKind::Check : IconKind::Trash, armedDel,
                             armedDel ? BtnStyle::Danger : BtnStyle::Secondary)) {
                handledSub = true;
                if (armedDel) {
                    if (player.currentPath() == rec->fullPath) player.close();
                    if (rt.selectedClipPath == rec->fullPath) rt.selectedClipPath.clear();
                    if (lib.deleteClip(rec->fullPath)) { rt.confirmDeletePath.clear(); rt.toast = {L"Clip deleted", 1.8f, 1.8f}; res.refreshClipsClicked = true; }
                } else { rt.confirmDeletePath = rec->fullPath; rt.toast = {L"Click red check to confirm delete", 2.0f, 2.0f}; }
            }
        }
        if (!handledSub && hov && w.clicked(cRc)) openClip(*rec, rt, player, cfg.clip.openClipsFullscreen);

        // Card footer
        const float fy = thRc.bottom + 6.f;
        const std::wstring meta = rec->height > 0 ? (rec->dateLabel + L" · " + std::to_wstring(rec->height) + L"p") : rec->dateLabel;
        gfx.drawText(meta, {cx + 8.f, fy, cx + cardW - 66.f, fy + 18.f}, 3, pal.textPrimary);
        gfx.drawText(theme::fmtBytes(rec->sizeBytes), {cx + cardW - 66.f, fy, cx + cardW - 8.f, fy + 18.f}, 5, pal.textSecondary, DWRITE_TEXT_ALIGNMENT_TRAILING);
        gfx.drawText(rec->fileName, {cx + 8.f, fy + 20.f, cx + cardW - 8.f, fy + 38.f}, 4, pal.textMuted);
    }
    gfx.dc()->PopAxisAlignedClip();

    w.scrollbar(390, {gridRc.right - 7.f, gridRc.top, gridRc.right - 1.f, gridRc.bottom}, contentH, viewH, rt.clipsScroll);

    wchar_t foot[128]{};
    std::swprintf(foot, 128, L"%zu clip%s  ·  %s  ·  Click card to edit, corner icon for fullscreen",
                  filtered.size(), filtered.size() == 1 ? L"" : L"s", theme::fmtBytes(totalBytes).c_str());
    gfx.drawText(foot, {x, pane.bottom - 18.f, r, pane.bottom}, 4, pal.textMuted);
}

} // namespace snapback
