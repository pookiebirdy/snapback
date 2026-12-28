// ui_clips.cpp — C++20, Windows Direct2D. Theater stage player, frosted transport bar, filmstrip drawer, and 16:9 clip grid.
#include "ui_tabs.hpp"
#include "game_catalog.hpp"
#include "window_enum.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <functional>
#include <string>
#include <vector>

namespace snapback {
namespace {

constexpr int kIdDrawerToggle = 410;
constexpr int kIdGridToggle   = 411;
constexpr int kIdQuickEdit    = 412;
constexpr int kIdAudioMode    = 415;
constexpr int kIdPrevClip     = 420;
constexpr int kIdPlayPause    = 421;
constexpr int kIdNextClip     = 422;
constexpr int kIdScrubber     = 425;
constexpr int kIdMuteToggle   = 426;
constexpr int kIdVolumeSlider = 427;
constexpr int kIdFavorite     = 428;
constexpr int kIdFullscreen   = 429;
constexpr int kIdGridFolder   = 301;
constexpr int kIdGridRefresh  = 302;
constexpr int kIdGridSort     = 303;
constexpr int kIdGridMore     = 329;
constexpr int kIdGridFav      = 340;
constexpr int kIdGridResume   = 342;
constexpr int kIdGridClearX   = 343;
constexpr int kIdGridReset    = 344;
constexpr int kIdGridScroll   = 390;

int pathWidgetId(const std::wstring& path, int salt) {
    const size_t h = std::hash<std::wstring>{}(path) ^ (static_cast<size_t>(salt) * 2654435761u);
    return 10000 + static_cast<int>(h & 0x000FFFFFu);
}

std::wstring toLowerWide(const std::wstring& src) {
    std::wstring out;
    out.reserve(src.size());
    for (wchar_t ch : src) out.push_back(static_cast<wchar_t>(std::towlower(ch)));
    return out;
}

bool matchesSearch(const ClipRecord& rec, const std::wstring& lowerQuery) {
    if (lowerQuery.empty()) return true;
    const std::wstring& game = rec.displayGame.empty() ? rec.gameFolder : rec.displayGame;
    return toLowerWide(rec.fileName).find(lowerQuery) != std::wstring::npos ||
           toLowerWide(game).find(lowerQuery) != std::wstring::npos ||
           toLowerWide(rec.dateLabel).find(lowerQuery) != std::wstring::npos;
}

const ClipRecord* findClipByPath(const std::vector<ClipRecord>& items, const std::wstring& path) {
    if (path.empty()) return nullptr;
    for (const auto& r : items) {
        if (r.fullPath == path) return &r;
    }
    return nullptr;
}

int findIndexInFiltered(const std::vector<const ClipRecord*>& list, const std::wstring& path) {
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i]->fullPath == path) return static_cast<int>(i);
    }
    return -1;
}

std::vector<const ClipRecord*> buildFilteredClips(const ClipLibrary& lib, const AppRuntime& rt, uint64_t& outBytes) {
    std::vector<const ClipRecord*> out;
    outBytes = 0;
    const std::wstring lowerQ = toLowerWide(rt.librarySearch);
    const auto& items = lib.items();
    out.reserve(items.size());
    for (const auto& rec : items) {
        const std::wstring& gKey = rec.displayGame.empty() ? rec.gameFolder : rec.displayGame;
        if (rt.activeGameFilter != L"All" && gKey != rt.activeGameFilter) continue;
        if (rt.libraryFavFilter && !lib.isFavorite(rec.fullPath) && !rec.favorite) continue;
        if (!matchesSearch(rec, lowerQ)) continue;
        out.push_back(&rec);
        outBytes += rec.sizeBytes;
    }
    if (rt.clipsSortMode == 1) {
        std::sort(out.begin(), out.end(), [](const ClipRecord* a, const ClipRecord* b) {
            return a->durationSec > b->durationSec;
        });
    } else if (rt.clipsSortMode == 2) {
        std::sort(out.begin(), out.end(), [](const ClipRecord* a, const ClipRecord* b) {
            return a->sizeBytes > b->sizeBytes;
        });
    }
    return out;
}

bool drawFrostedStagePill(GfxD2D& gfx, const theme::Palette& pal, UiWidgets& w, AppRuntime& rt,
                          int id, D2D1_RECT_F rc, IconKind icon, const std::wstring& label,
                          bool active, float alpha) {
    if (alpha <= 0.04f) return false;
    UiInput* inp = w.input();
    const bool hov = w.noModal() && w.hit(rc);
    if (hov) w.setCursor(CursorKind::Hand);
    if (hov && inp->pressed) inp->activeId = id;
    const bool pressedNow = (inp->activeId == id && inp->down && hov);
    const bool fire = (inp->activeId == id && inp->released && hov);

    auto& wm = rt.motion.widget(id);
    const float h = rt.motion.stepSpring(wm.hover, hov ? 1.f : 0.f, anim::presets::kHover);
    const float p = rt.motion.stepSpring(wm.press, pressedNow ? 1.f : 0.f, anim::presets::kPress);

    anim::ScopedTransform xform(gfx.dc(), anim::pressScaleMatrix(rc, p, 0.96f), p > 0.005f);
    gfx.drawRoundedRect(rc, 9.f,
                        theme::withAlpha(pal.bgMediaBar, (0.64f + 0.14f * h) * alpha),
                        theme::withAlpha(pal.borderMediaBar, (0.14f + 0.10f * h) * alpha), 1.0f);
    if (active || h > 0.02f) {
        const Rgba tint = active ? theme::withAlpha(pal.brandAccent, 0.16f * alpha) : Rgba{1.f, 1.f, 1.f, 0.06f * h * alpha};
        const Rgba brd = active ? theme::withAlpha(pal.brandAccent, 0.42f * alpha) : Rgba{0.f, 0.f, 0.f, 0.f};
        gfx.drawRoundedRect(rc, 9.f, tint, brd, active ? 1.0f : 0.f);
    }

    const Rgba fg = theme::withAlpha(theme::lerpColor(pal.textSecondary, pal.textPrimary, std::max(active ? 1.f : 0.72f, h)), alpha);
    const float cy = (rc.top + rc.bottom) * 0.5f;
    if (label.empty()) {
        const float cx = (rc.left + rc.right) * 0.5f;
        gfx.drawIcon(icon, {cx - 8.f, cy - 8.f, cx + 8.f, cy + 8.f}, fg, 15.f);
    } else {
        gfx.drawIcon(icon, {rc.left + 9.f, cy - 7.f, rc.left + 23.f, cy + 7.f}, fg, 13.5f);
        gfx.drawText(label, {rc.left + 27.f, rc.top, rc.right - 9.f, rc.bottom}, 2, fg, DWRITE_TEXT_ALIGNMENT_LEADING);
    }
    return fire;
}

bool drawTransportIcon(GfxD2D& gfx, UiWidgets& w, AppRuntime& rt,
                       int id, D2D1_RECT_F rc, IconKind icon, Rgba iconCol,
                       float alpha, float iconSz, bool enabled = true) {
    if (alpha <= 0.04f) return false;
    UiInput* inp = w.input();
    const bool hov = enabled && w.noModal() && w.hit(rc);
    if (hov) w.setCursor(CursorKind::Hand);
    if (hov && inp->pressed) inp->activeId = id;
    const bool pressedNow = (inp->activeId == id && inp->down && hov);
    const bool fire = enabled && (inp->activeId == id && inp->released && hov);

    auto& wm = rt.motion.widget(id);
    const float h = rt.motion.stepSpring(wm.hover, hov ? 1.f : 0.f, anim::presets::kHover);
    const float p = rt.motion.stepSpring(wm.press, pressedNow ? 1.f : 0.f, anim::presets::kPress);

    anim::ScopedTransform xform(gfx.dc(), anim::pressScaleMatrix(rc, p, 0.92f), p > 0.005f);
    if (h > 0.02f) {
        gfx.drawRoundedRect(rc, 7.f, {1.f, 1.f, 1.f, 0.10f * h * alpha}, {0.f, 0.f, 0.f, 0.f}, 0.f);
    }
    const float cx = (rc.left + rc.right) * 0.5f;
    const float cy = (rc.top + rc.bottom) * 0.5f;
    const float hs = iconSz * 0.5f;
    const float dim = enabled ? (0.86f + 0.14f * h) : 0.34f;
    gfx.drawIcon(icon, {cx - hs, cy - hs, cx + hs, cy + hs}, theme::withAlpha(iconCol, alpha * dim), iconSz);
    return fire;
}

bool drawAudioModePill(GfxD2D& gfx, const theme::Palette& pal, UiWidgets& w, AppRuntime& rt,
                       int id, D2D1_RECT_F rc, int mode, float alpha) {
    if (alpha <= 0.04f) return false;
    UiInput* inp = w.input();
    const bool hov = w.noModal() && w.hit(rc);
    if (hov) w.setCursor(CursorKind::Hand);
    if (hov && inp->pressed) inp->activeId = id;
    const bool pressedNow = (inp->activeId == id && inp->down && hov);
    const bool fire = (inp->activeId == id && inp->released && hov);

    auto& wm = rt.motion.widget(id);
    const float h = rt.motion.stepSpring(wm.hover, hov ? 1.f : 0.f, anim::presets::kHover);
    const float p = rt.motion.stepSpring(wm.press, pressedNow ? 1.f : 0.f, anim::presets::kPress);

    const int clampedMode = std::clamp(mode, 0, 2);
    const wchar_t* label = (clampedMode == 1) ? L"Game" : (clampedMode == 2 ? L"Mic" : L"Mix");
    const Rgba tintCol = (clampedMode == 1) ? pal.waveGame : (clampedMode == 2 ? pal.waveMic : pal.brandAccent);

    anim::ScopedTransform xform(gfx.dc(), anim::pressScaleMatrix(rc, p, 0.94f), p > 0.005f);
    gfx.drawRoundedRect(rc, 6.f,
                        theme::withAlpha(tintCol, (0.14f + 0.08f * h) * alpha),
                        theme::withAlpha(tintCol, (0.36f + 0.16f * h) * alpha), 1.0f);
    const Rgba txtCol = theme::withAlpha(theme::lerpColor(tintCol, pal.textPrimary, 0.36f + 0.24f * h), alpha);
    gfx.drawText(label, rc, 6, txtCol, DWRITE_TEXT_ALIGNMENT_CENTER);
    return fire;
}

bool drawCardOverlayIconBtn(GfxD2D& gfx, UiWidgets& w, AppRuntime& rt,
                            int id, D2D1_RECT_F rc, IconKind icon, Rgba iconCol,
                            bool inView, float iconSz = 13.f) {
    UiInput* inp = w.input();
    const bool hov = inView && w.hit(rc);
    if (hov) w.setCursor(CursorKind::Hand);
    if (hov && inp->pressed) inp->activeId = id;
    const bool pressedNow = (inp->activeId == id && inp->down && hov);
    const bool fire = (inp->activeId == id && inp->released && hov);

    auto& wm = rt.motion.widget(id);
    const float sh = rt.motion.stepSpring(wm.hover, hov ? 1.f : 0.f, anim::presets::kHover);
    const float sp = rt.motion.stepSpring(wm.press, pressedNow ? 1.f : 0.f, anim::presets::kPress);

    anim::ScopedTransform xf(gfx.dc(), anim::pressScaleMatrix(rc, sp, 0.92f), sp > 0.005f);
    gfx.drawRoundedRect(rc, 6.f,
                        {0.035f, 0.035f, 0.045f, 0.76f + 0.14f * sh},
                        {1.f, 1.f, 1.f, 0.14f + 0.14f * sh}, 0.8f);
    const float cx = (rc.left + rc.right) * 0.5f;
    const float cy = (rc.top + rc.bottom) * 0.5f;
    const float hs = iconSz * 0.5f;
    gfx.drawIcon(icon, {cx - hs, cy - hs, cx + hs, cy + hs}, iconCol, iconSz);
    return fire;
}

void drawHoverScrubPreview(GfxD2D& gfx, const theme::Palette& pal, ClipLibrary& lib,
                           ClipThumbStrip& thumbStrip, const ClipRecord& rec,
                           const ScrubResult& scrub, D2D1_RECT_F stageRc,
                           D2D1_RECT_F pillRc, double durSec, float barAlpha) {
    if (!scrub.hovering || durSec <= 0.01 || barAlpha <= 0.08f) return;
    constexpr float kPrevW = 160.f;
    constexpr float kPrevH = 90.f;
    constexpr float kPrevR = 8.f;
    const float minX = stageRc.left + 12.f;
    const float maxX = std::max(minX, stageRc.right - 12.f - kPrevW);
    const float px = std::floor(std::clamp(scrub.hoverX - kPrevW * 0.5f, minX, maxX));
    const float py = std::floor(pillRc.top - 12.f - kPrevH);
    if (py < stageRc.top + 8.f) return;

    const D2D1_RECT_F cardRc{px, py, px + kPrevW, py + kPrevH};
    gfx.drawDropShadow(cardRc, kPrevR, 0.90f * barAlpha);
    gfx.drawRoundedRect(cardRc, kPrevR, {0.03f, 0.03f, 0.04f, barAlpha}, {0.f, 0.f, 0.f, 0.f}, 0.f);

    ID2D1Bitmap1* atlas = nullptr;
    D2D1_RECT_F srcRc{};
    if (thumbStrip.getPreviewRect(gfx.dc(), scrub.hoverNorm, atlas, srcRc) && atlas) {
        gfx.drawBitmapSubrect(atlas, cardRc, srcRc, kPrevR);
    } else if (ID2D1Bitmap1* thumb = lib.getOrLoadThumb(gfx.dc(), rec.fullPath)) {
        gfx.drawBitmapCover(thumb, cardRc, kPrevR);
    } else {
        const float cx = (cardRc.left + cardRc.right) * 0.5f;
        const float cy = (cardRc.top + cardRc.bottom) * 0.5f;
        gfx.drawIcon(IconKind::Library, {cx - 12.f, cy - 12.f, cx + 12.f, cy + 12.f}, theme::withAlpha(pal.textMuted, barAlpha), 22.f);
    }

    gfx.drawRoundedRect(cardRc, kPrevR, {0.f, 0.f, 0.f, 0.f}, {1.f, 1.f, 1.f, 0.20f * barAlpha}, 1.0f);

    const std::wstring ts = theme::fmtDurationTenth(static_cast<double>(scrub.hoverNorm) * durSec);
    const float pillW = 54.f;
    const float tcx = (cardRc.left + cardRc.right) * 0.5f;
    const D2D1_RECT_F tRc{tcx - pillW * 0.5f, cardRc.bottom - 22.f, tcx + pillW * 0.5f, cardRc.bottom - 5.f};
    gfx.drawRoundedRect(tRc, 5.f, {0.035f, 0.035f, 0.045f, 0.86f * barAlpha}, {1.f, 1.f, 1.f, 0.14f * barAlpha}, 0.8f);
    gfx.drawText(ts, tRc, 6, theme::withAlpha(pal.textPrimary, barAlpha), DWRITE_TEXT_ALIGNMENT_CENTER);
}

void drawFilmstripDrawer(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal,
                         D2D1_RECT_F drawerRc, float slide01, bool dblClick,
                         ClipLibrary& lib, AppRuntime& rt, ClipPlayer& player,
                         const std::vector<const ClipRecord*>& filtered) {
    if (slide01 <= 0.005f) return;
    const float shiftY = (1.f - slide01) * 18.f;
    const D2D1_RECT_F rc{drawerRc.left, drawerRc.top + shiftY, drawerRc.right, drawerRc.bottom + shiftY};
    gfx.dc()->PushAxisAlignedClip(drawerRc, D2D1_ANTIALIAS_MODE_ALIASED);

    gfx.drawSurfaceCard(rc, 12.f, pal, false);

    // Compact game filter header inside drawer
    const float hy = rc.top + 7.f;
    float fx = rc.left + 10.f;
    const float maxFx = rc.right - 96.f;
    const auto& games = lib.games();
    for (size_t i = 0; i < games.size() && i < 12; ++i) {
        const std::wstring& lbl = games[i];
        const float pw = std::clamp(static_cast<float>(lbl.size()) * 6.5f + 20.f, 40.f, 120.f);
        if (fx + pw > maxFx && i > 0) break;
        const bool active = (rt.activeGameFilter == lbl);
        const D2D1_RECT_F pr{fx, hy, fx + pw, hy + 20.f};
        const bool hov = w.noModal() && w.hit(pr);
        if (hov) w.setCursor(CursorKind::Hand);
        gfx.drawRoundedRect(pr, 6.f, active ? pal.bgActivePill : (hov ? pal.bgGhostHover : Rgba{0, 0, 0, 0}),
                            active ? pal.borderStrong : Rgba{0, 0, 0, 0}, active ? 1.0f : 0.f);
        gfx.drawText(lbl, pr, 6, active ? pal.textPrimary : (hov ? pal.textPrimary : pal.textSecondary), DWRITE_TEXT_ALIGNMENT_CENTER);
        if (w.clicked(pr)) {
            rt.activeGameFilter = lbl;
            rt.drawerScroll = 0.f;
        }
        fx += pw + 5.f;
    }

    if (fx + 40.f < maxFx) {
        const D2D1_RECT_F fr{fx, hy, fx + 30.f, hy + 20.f};
        const bool hov = w.noModal() && w.hit(fr);
        if (hov) w.setCursor(CursorKind::Hand);
        gfx.drawRoundedRect(fr, 6.f, rt.libraryFavFilter ? theme::withAlpha(pal.peakAmber, 0.16f) : (hov ? pal.bgGhostHover : Rgba{0, 0, 0, 0}),
                            rt.libraryFavFilter ? theme::withAlpha(pal.peakAmber, 0.45f) : Rgba{0, 0, 0, 0}, 1.0f);
        gfx.drawIcon(rt.libraryFavFilter ? IconKind::StarFilled : IconKind::StarOutline,
                     {fr.left + 8.f, fr.top + 3.f, fr.right - 8.f, fr.bottom - 3.f},
                     rt.libraryFavFilter ? pal.peakAmber : pal.textSecondary, 12.f);
        if (w.clicked(fr)) {
            rt.libraryFavFilter = !rt.libraryFavFilter;
            rt.drawerScroll = 0.f;
        }
    }

    wchar_t cntBuf[32]{};
    std::swprintf(cntBuf, 32, L"%zu clip%s", filtered.size(), filtered.size() == 1 ? L"" : L"s");
    gfx.drawText(cntBuf, {rc.right - 86.f, hy, rc.right - 12.f, hy + 20.f}, 6, pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);

    // Horizontal scrollable 16:9 filmstrip cards
    constexpr float kCardW = 148.f;
    constexpr float kCardH = 83.f;
    constexpr float kGap = 10.f;
    const D2D1_RECT_F stripRc{rc.left + 10.f, rc.top + 33.f, rc.right - 10.f, rc.top + 33.f + kCardH};
    const float viewW = std::max(1.f, stripRc.right - stripRc.left);
    const float contentW = filtered.empty() ? 0.f : (static_cast<float>(filtered.size()) * kCardW + static_cast<float>(filtered.size() - 1) * kGap);
    const float maxSc = std::max(0.f, contentW - viewW);

    UiInput* inp = w.input();
    if (w.noModal() && w.hit(rc) && std::abs(inp->wheelDelta) > 0.01f) {
        rt.drawerScroll -= inp->wheelDelta * 0.85f;
        inp->wheelDelta = 0.f;
    }
    rt.drawerScroll = std::clamp(rt.drawerScroll, 0.f, maxSc);

    gfx.dc()->PushAxisAlignedClip(stripRc, D2D1_ANTIALIAS_MODE_ALIASED);
    for (size_t i = 0; i < filtered.size(); ++i) {
        const ClipRecord* c = filtered[i];
        const float cx = stripRc.left + static_cast<float>(i) * (kCardW + kGap) - rt.drawerScroll;
        if (cx + kCardW < stripRc.left - 2.f || cx > stripRc.right + 2.f) continue;

        const D2D1_RECT_F cRc{cx, stripRc.top, cx + kCardW, stripRc.top + kCardH};
        const bool isActive = (c->fullPath == rt.selectedClipPath);
        const bool hov = w.noModal() && w.hit(stripRc) && w.hit(cRc);
        if (hov) w.setCursor(CursorKind::Hand);

        gfx.drawRoundedRect(cRc, 8.f, pal.bgWell, {0.f, 0.f, 0.f, 0.f}, 0.f);
        if (ID2D1Bitmap1* th = lib.getOrLoadThumb(gfx.dc(), c->fullPath)) {
            gfx.drawBitmapCover(th, cRc, 8.f);
        } else {
            const float mx = (cRc.left + cRc.right) * 0.5f;
            const float my = (cRc.top + cRc.bottom) * 0.5f;
            gfx.drawIcon(IconKind::Library, {mx - 11.f, my - 11.f, mx + 11.f, my + 11.f}, pal.textMuted, 18.f);
        }

        if (lib.isFavorite(c->fullPath) || c->favorite) {
            const D2D1_RECT_F sBg{cRc.left + 5.f, cRc.top + 5.f, cRc.left + 23.f, cRc.top + 23.f};
            gfx.drawRoundedRect(sBg, 5.f, {0.04f, 0.04f, 0.05f, 0.78f}, {1.f, 1.f, 1.f, 0.12f}, 0.8f);
            gfx.drawIcon(IconKind::StarFilled, {sBg.left + 3.f, sBg.top + 3.f, sBg.right - 3.f, sBg.bottom - 3.f}, pal.peakAmber, 11.f);
        }

        const D2D1_RECT_F dPill{cRc.right - 42.f, cRc.bottom - 20.f, cRc.right - 5.f, cRc.bottom - 5.f};
        gfx.drawRoundedRect(dPill, 4.5f, {0.035f, 0.035f, 0.045f, 0.84f}, {1.f, 1.f, 1.f, 0.12f}, 0.8f);
        gfx.drawText(theme::fmtDuration(c->durationSec), dPill, 6, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);

        const Rgba ring = isActive ? pal.brandAccent : (hov ? pal.borderStrong : pal.borderSubtle);
        gfx.drawRoundedRect(cRc, 8.f, {0.f, 0.f, 0.f, 0.f}, ring, isActive ? 1.5f : 1.0f);

        if (hov) {
            if (dblClick) {
                openOrSwitchClip(*c, rt, player, false, false);
                rt.lastPlaybackPosSec = player.positionSec();
                rt.activeTab = AppTab::Editor;
                rt.clipEditorOpen = true;
            } else if (w.clicked(cRc)) {
                openOrSwitchClip(*c, rt, player, true, true);
                rt.fsIdleSec = 0.f;
            }
        }
    }
    gfx.dc()->PopAxisAlignedClip();

    if (maxSc > 1.f) {
        const float barTrackW = stripRc.right - stripRc.left;
        const float thumbW = std::max(32.f, barTrackW * (viewW / contentW));
        const float travel = std::max(1.f, barTrackW - thumbW);
        const float tx = stripRc.left + travel * (rt.drawerScroll / maxSc);
        gfx.drawRoundedRect({tx, rc.bottom - 5.f, tx + thumbW, rc.bottom - 2.f}, 1.5f, {1.f, 1.f, 1.f, 0.24f}, {0, 0, 0, 0}, 0.f);
    }

    gfx.dc()->PopAxisAlignedClip();
}

void renderTheaterStage(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                        AppRuntime& rt, bool dblClick, ClipLibrary& lib, ClipPlayer& player,
                        ClipThumbStrip& thumbStrip, const std::vector<const ClipRecord*>& filtered) {
    const auto& allItems = lib.items();
    const ClipRecord* rec = findClipByPath(allItems, rt.selectedClipPath);
    if (!rec) {
        rec = &allItems[0];
        openOrSwitchClip(*rec, rt, player, false, true);
    } else if (player.currentPath() != rec->fullPath) {
        openOrSwitchClip(*rec, rt, player, false, true);
    }
    thumbStrip.setActiveClip(rec->fullPath, rec->durationSec);
    rt.lastPlaybackPosSec = player.positionSec();

    // Animated bottom filmstrip drawer height
    constexpr float kDrawerH = 124.f;
    constexpr float kDrawerGap = 8.f;
    const float drawerSlide = std::clamp(
        rt.motion.stepSpring(rt.motion.drawerSlide, rt.libraryDrawerOpen ? 1.f : 0.f, anim::presets::kDrawerSlide),
        0.f, 1.f);
    const float drawerSpace = (kDrawerH + kDrawerGap) * drawerSlide;

    // Generous matte obsidian outer padding (10px L/R/B, 2px top)
    constexpr float kPadX = 10.f;
    constexpr float kPadTop = 2.f;
    constexpr float kPadBot = 10.f;
    const D2D1_RECT_F stageRc{
        pane.left + kPadX,
        pane.top + kPadTop,
        pane.right - kPadX,
        std::max(pane.top + 180.f, pane.bottom - kPadBot - drawerSpace)
    };
    const float stageW = std::max(120.f, stageRc.right - stageRc.left);

    // Track pointer motion for smooth idle fade during playback
    UiInput* inp = w.input();
    const float dx = std::abs(inp->mx - rt.lastMouseX);
    const float dy = std::abs(inp->my - rt.lastMouseY);
    if (dx > 1.5f || dy > 1.5f || inp->pressed || std::abs(inp->wheelDelta) > 0.01f) {
        rt.fsIdleSec = 0.f;
    } else if (player.isPlaying()) {
        rt.fsIdleSec += inp->dt;
    }
    rt.lastMouseX = inp->mx;
    rt.lastMouseY = inp->my;

    // Video frame (fallback to clip thumbnail on cold paused open)
    lib.beginUiFrame();
    const Rgba wellFill{0.020f, 0.020f, 0.024f, 1.0f};
    ID2D1Bitmap1* frame = player.tickAndGetBitmap(gfx.dc());
    if (!frame) frame = lib.getOrLoadThumb(gfx.dc(), rec->fullPath);
    if (frame) {
        const D2D1_SIZE_F bs = frame->GetSize();
        const float vidAspect = (bs.height > 1.f) ? (bs.width / bs.height) : 1.777f;
        const float stgAspect = (stageRc.bottom > stageRc.top + 1.f) ? ((stageRc.right - stageRc.left) / (stageRc.bottom - stageRc.top)) : 1.777f;
        if (std::abs(vidAspect - stgAspect) / std::max(0.1f, vidAspect) < 0.14f) {
            gfx.drawBitmapCover(frame, stageRc, 14.f);
        } else {
            gfx.drawBitmapFit(frame, stageRc, 14.f, wellFill);
        }
    } else {
        gfx.drawRoundedRect(stageRc, 14.f, wellFill, {0.f, 0.f, 0.f, 0.f}, 0.f);
        const float cx = (stageRc.left + stageRc.right) * 0.5f;
        const float cy = (stageRc.top + stageRc.bottom) * 0.5f;
        gfx.drawIcon(IconKind::Library, {cx - 22.f, cy - 22.f, cx + 22.f, cy + 22.f}, pal.textMuted, 36.f);
    }
    gfx.drawRoundedRect(stageRc, 14.f, {0.f, 0.f, 0.f, 0.f}, pal.borderSubtle, 1.0f);

    // Compute transport pill & always-visible top-left stage pills geometry
    const float pillW = std::min(stageW - 24.f, std::clamp(stageW - 48.f, 540.f, 920.f));
    constexpr float kPillH = 46.f;
    const float pillX = std::floor((stageRc.left + stageRc.right - pillW) * 0.5f);
    const float basePillY = std::floor(stageRc.bottom - 18.f - kPillH);
    const D2D1_RECT_F basePillRc{pillX, basePillY, pillX + pillW, basePillY + kPillH};

    wchar_t clipsLbl[40]{};
    std::swprintf(clipsLbl, 40, L"Clips (%zu)", allItems.size());
    const float clipsPillW = std::clamp(static_cast<float>(std::wcslen(clipsLbl)) * 6.8f + 42.f, 88.f, 134.f);
    const float topY = stageRc.top + 12.f;
    const D2D1_RECT_F rLibPill{stageRc.left + 12.f, topY, stageRc.left + 12.f + 88.f, topY + 30.f};
    const D2D1_RECT_F rClipsPill{rLibPill.right + 6.f, topY, rLibPill.right + 6.f + clipsPillW, topY + 30.f};
    const D2D1_RECT_F rEditPill{rClipsPill.right + 6.f, topY, rClipsPill.right + 74.f, topY + 30.f};
    const D2D1_RECT_F topStripBounds{rLibPill.left - 6.f, rLibPill.top - 6.f, rEditPill.right + 6.f, rEditPill.bottom + 6.f};

    const bool scrubbingNow = player.isScrubbing() ||
                              ((inp->activeId == kIdScrubber || inp->activeId == kIdVolumeSlider) && inp->down);
    const bool overHud = w.hit(basePillRc) || w.hit(topStripBounds);
    const bool showBar = !player.isPlaying() || scrubbingNow || rt.libraryDrawerOpen || overHud || (rt.fsIdleSec < 2.2f);
    const float alpha = std::clamp(
        rt.motion.stepSpring(rt.motion.transportFade, showBar ? 1.f : 0.f, anim::presets::kDockFade),
        0.f, 1.f);
    const float dockOffsetY = rt.motion.stepSpring(rt.motion.transportY, showBar ? 0.f : 10.f, anim::presets::kDockY);

    const D2D1_RECT_F pillRc{pillX, std::floor(basePillY + dockOffsetY), pillX + pillW, std::floor(basePillY + dockOffsetY + kPillH)};

    // Always-visible top-left translucent navigation pills (fade smoothly with transport alpha)
    bool overlayAction = false;
    if (drawFrostedStagePill(gfx, pal, w, rt, kIdGridToggle, rLibPill, IconKind::Back, L"Library", false, alpha)) {
        player.setPlaying(false);
        rt.libraryGridMode = true;
        rt.libraryDrawerOpen = false;
        rt.clipsScroll = 0.f;
        rt.fsIdleSec = 0.f;
        overlayAction = true;
    }
    if (drawFrostedStagePill(gfx, pal, w, rt, kIdDrawerToggle, rClipsPill, IconKind::ViewShelf, clipsLbl, rt.libraryDrawerOpen, alpha)) {
        rt.libraryDrawerOpen = !rt.libraryDrawerOpen;
        rt.fsIdleSec = 0.f;
        overlayAction = true;
    }
    if (drawFrostedStagePill(gfx, pal, w, rt, kIdQuickEdit, rEditPill, IconKind::Editor, L"Edit", false, alpha)) {
        rt.lastPlaybackPosSec = player.positionSec();
        rt.activeTab = AppTab::Editor;
        rt.clipEditorOpen = true;
        overlayAction = true;
    }

    // Floating Frosted Transport Pill
    ScrubResult scrub{};
    const double dur = (player.durationSec() > 0.01) ? player.durationSec() : rec->durationSec;
    const double curPos = player.positionSec();
    const int audioTracks = std::max(rec->audioTracks, player.audioStreamCount());

    if (alpha > 0.03f) {
        gfx.drawDropShadow(pillRc, 11.f, 0.72f * alpha);
        gfx.drawFrostedBar(pillRc, 11.f, pal, alpha);

        const float cy = (pillRc.top + pillRc.bottom) * 0.5f;
        const float bTop = cy - 14.f;
        const float bBot = cy + 14.f;

        // Build prev/next navigation sequence
        std::vector<const ClipRecord*> navList;
        int curIdx = findIndexInFiltered(filtered, rec->fullPath);
        if (curIdx >= 0 && filtered.size() > 1) {
            navList = filtered;
        } else {
            navList.reserve(allItems.size());
            for (const auto& item : allItems) navList.push_back(&item);
            curIdx = findIndexInFiltered(navList, rec->fullPath);
        }
        const bool canStep = (navList.size() > 1 && curIdx >= 0);

        float lx = pillRc.left + 10.f;
        const D2D1_RECT_F rPrev{lx, bTop, lx + 28.f, bBot};
        lx += 30.f;
        const D2D1_RECT_F rPlay{lx, bTop, lx + 30.f, bBot};
        lx += 32.f;
        const D2D1_RECT_F rNext{lx, bTop, lx + 28.f, bBot};
        lx += 36.f;
        const D2D1_RECT_F rCurTime{lx, bTop, lx + 40.f, bBot};
        lx += 48.f;

        float rx = pillRc.right - 10.f;
        const D2D1_RECT_F rFs{rx - 28.f, bTop, rx, bBot};
        rx -= 30.f;
        const D2D1_RECT_F rFav{rx - 28.f, bTop, rx, bBot};
        rx -= 36.f;
        const D2D1_RECT_F rVolSlider{rx - 70.f, cy - 12.f, rx, cy + 12.f};
        rx -= 74.f;
        const D2D1_RECT_F rMute{rx - 28.f, bTop, rx, bBot};
        rx -= 34.f;

        D2D1_RECT_F rAudioMode{};
        const bool showAudioMixPill = (audioTracks >= 2);
        if (showAudioMixPill) {
            rAudioMode = {rx - 50.f, cy - 12.f, rx, cy + 12.f};
            rx -= 58.f;
        } else {
            rx -= 2.f;
        }

        const D2D1_RECT_F rTotTime{rx - 40.f, bTop, rx, bBot};
        rx -= 48.f;

        const D2D1_RECT_F rScrub{lx, cy - 13.f, std::max(lx + 40.f, rx), cy + 13.f};

        if (drawTransportIcon(gfx, w, rt, kIdPrevClip, rPrev, IconKind::SkipBack, pal.textPrimary, alpha, 15.f, true)) {
            if (canStep) {
                const bool keepPlay = player.isPlaying();
                const size_t nextI = (static_cast<size_t>(curIdx) + navList.size() - 1) % navList.size();
                openOrSwitchClip(*navList[nextI], rt, player, keepPlay, true);
                thumbStrip.setActiveClip(navList[nextI]->fullPath, navList[nextI]->durationSec);
            } else {
                player.seek(0.0);
            }
            rt.fsIdleSec = 0.f;
            overlayAction = true;
        }
        if (drawTransportIcon(gfx, w, rt, kIdPlayPause, rPlay, player.isPlaying() ? IconKind::Pause : IconKind::Play, pal.textPrimary, alpha, 16.f, true)) {
            player.togglePlay();
            rt.fsIdleSec = 0.f;
            overlayAction = true;
        }
        if (drawTransportIcon(gfx, w, rt, kIdNextClip, rNext, IconKind::SkipForward, pal.textPrimary, alpha, 15.f, canStep)) {
            const bool keepPlay = player.isPlaying();
            const size_t nextI = (static_cast<size_t>(curIdx) + 1) % navList.size();
            openOrSwitchClip(*navList[nextI], rt, player, keepPlay, true);
            thumbStrip.setActiveClip(navList[nextI]->fullPath, navList[nextI]->durationSec);
            rt.fsIdleSec = 0.f;
            overlayAction = true;
        }

        gfx.drawText(theme::fmtDuration(curPos), rCurTime, 5, theme::withAlpha(pal.textPrimary, alpha), DWRITE_TEXT_ALIGNMENT_CENTER);

        scrub = w.mediaScrubber(kIdScrubber, rScrub, curPos, dur, rec->momentPeaks, alpha);
        if (scrub.dragStarted) {
            player.beginScrub();
            rt.fsIdleSec = 0.f;
            overlayAction = true;
        }
        if (scrub.seekChanged) {
            if (player.isScrubbing()) player.scrubTo(scrub.seekSec);
            else player.seek(scrub.seekSec);
            rt.lastPlaybackPosSec = scrub.seekSec;
            rt.fsIdleSec = 0.f;
            overlayAction = true;
        }
        if (scrub.dragEnded) {
            player.endScrub(scrub.seekSec);
            rt.lastPlaybackPosSec = scrub.seekSec;
            rt.fsIdleSec = 0.f;
            overlayAction = true;
        }

        gfx.drawText(theme::fmtDuration(dur), rTotTime, 5, theme::withAlpha(pal.textSecondary, alpha), DWRITE_TEXT_ALIGNMENT_CENTER);

        if (showAudioMixPill) {
            if (drawAudioModePill(gfx, pal, w, rt, kIdAudioMode, rAudioMode, rt.playerAudioMode, alpha)) {
                const int nextMode = (std::clamp(rt.playerAudioMode, 0, 2) + 1) % 3;
                rt.playerAudioMode = nextMode;
                player.setAudioMode(nextMode);
                rt.editorGameSolo = false;
                rt.editorMicSolo = false;
                rt.editorGameMute = (nextMode == 2);
                rt.editorMicMute = (nextMode == 1);
                rt.fsIdleSec = 0.f;
                overlayAction = true;
            }
        }

        float vol = rt.playerMuted ? 0.f : rt.savedVolume;
        const IconKind volIcon = (rt.playerMuted || vol <= 0.01f) ? IconKind::VolumeMute
                               : (vol < 0.50f ? IconKind::VolumeLow : IconKind::VolumeHigh);
        if (drawTransportIcon(gfx, w, rt, kIdMuteToggle, rMute, volIcon, pal.textPrimary, alpha, 16.f, true)) {
            rt.playerMuted = !rt.playerMuted;
            player.setVolume(rt.playerMuted ? 0.f : rt.savedVolume);
            rt.fsIdleSec = 0.f;
            overlayAction = true;
        }
        if (w.miniSlider(kIdVolumeSlider, rVolSlider, vol, 0.f, 1.f, true)) {
            rt.savedVolume = std::clamp(vol, 0.f, 1.f);
            rt.playerMuted = (rt.savedVolume <= 0.005f);
            player.setVolume(rt.playerMuted ? 0.f : rt.savedVolume);
            rt.fsIdleSec = 0.f;
            overlayAction = true;
        }

        const bool isFav = lib.isFavorite(rec->fullPath) || rec->favorite;
        if (drawTransportIcon(gfx, w, rt, kIdFavorite, rFav, isFav ? IconKind::StarFilled : IconKind::StarOutline,
                              isFav ? pal.peakAmber : pal.textPrimary, alpha, 15.5f, true)) {
            const bool nowFav = lib.toggleFavorite(rec->fullPath);
            rt.toast = {nowFav ? L"Added to favorites" : L"Removed from favorites", 1.5f, 1.5f};
            rt.fsIdleSec = 0.f;
            overlayAction = true;
        }
        if (drawTransportIcon(gfx, w, rt, kIdFullscreen, rFs, IconKind::FullscreenEnter, pal.textPrimary, alpha, 15.5f, true)) {
            rt.playerFullscreen = true;
            rt.fsIdleSec = 0.f;
            overlayAction = true;
        }
    }

    // Live hover filmstrip thumbnail preview card above scrubber
    drawHoverScrubPreview(gfx, pal, lib, thumbStrip, *rec, scrub, stageRc, pillRc, dur, alpha);

    // Video stage click -> Play/Pause; double-click -> Fullscreen
    const bool overInteractiveHud = (alpha > 0.04f) && (w.hit(pillRc) || w.hit(topStripBounds));
    if (!overlayAction && w.noModal() && w.hit(stageRc) && !overInteractiveHud && inp->activeId == 0) {
        if (dblClick) {
            rt.playerFullscreen = true;
            rt.fsIdleSec = 0.f;
        } else if (w.clicked(stageRc)) {
            player.togglePlay();
            rt.fsIdleSec = 0.f;
        }
    }

    // Animated Bottom Filmstrip Clip Drawer
    if (drawerSlide > 0.005f) {
        const D2D1_RECT_F drawerRc{stageRc.left, stageRc.bottom + kDrawerGap, stageRc.right, pane.bottom - kPadBot};
        drawFilmstripDrawer(w, gfx, pal, drawerRc, drawerSlide, dblClick, lib, rt, player, filtered);
    }
}

void renderGridView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                    AppSettings& cfg, AppRuntime& rt, bool dblClick, ClipLibrary& lib,
                    ClipPlayer& player, const std::vector<const ClipRecord*>& filtered,
                    uint64_t totalBytes, FrameResult& res) {
    const float x = pane.left + 10.f;
    const float r = pane.right - 10.f;
    const float gy = pane.top + 6.f;
    const bool hasAnyClips = !lib.items().empty();
    const bool hasLoadedClip = !rt.selectedClipPath.empty() && findClipByPath(lib.items(), rt.selectedClipPath) != nullptr;

    // Clean right-aligned toolbar geometry
    float rx = r;
    if (hasLoadedClip) {
        const D2D1_RECT_F rResumeBtn{rx - 102.f, gy, rx, gy + 30.f};
        if (w.button(kIdGridResume, rResumeBtn, L"Resume", BtnStyle::Secondary, true, L"", IconKind::Play)) {
            rt.libraryGridMode = false;
            rt.fsIdleSec = 0.f;
        }
        rx -= 108.f;
    }
    if (w.iconButton(kIdGridRefresh, {rx - 30.f, gy, rx, gy + 30.f}, IconKind::Refresh, false, BtnStyle::Secondary)) {
        res.refreshClipsClicked = true;
    }
    rx -= 36.f;
    if (w.iconButton(kIdGridFolder, {rx - 30.f, gy, rx, gy + 30.f}, IconKind::Folder, false, BtnStyle::Secondary)) {
        res.openFolderClicked = true;
    }
    rx -= 36.f;
    const wchar_t* sortLbls[3] = {L"Newest", L"Longest", L"Largest"};
    if (w.button(kIdGridSort, {rx - 72.f, gy, rx, gy + 30.f}, sortLbls[rt.clipsSortMode % 3], BtnStyle::Secondary)) {
        rt.clipsSortMode = (rt.clipsSortMode + 1) % 3;
    }
    rx -= 78.f;

    // Search box (click to focus, supports rt.librarySearch)
    const D2D1_RECT_F searchRc{rx - 170.f, gy, rx, gy + 30.f};
    const bool sHov = w.noModal() && w.hit(searchRc);
    if (sHov) w.setCursor(CursorKind::IBeam);
    gfx.drawRoundedRect(searchRc, 8.f, pal.bgWell,
                        rt.searchFocused ? pal.borderStrong : (sHov ? pal.borderDefault : pal.borderSubtle), 1.0f);
    gfx.drawIcon(IconKind::Search, {searchRc.left + 9.f, gy + 8.f, searchRc.left + 23.f, gy + 22.f},
                 rt.searchFocused ? pal.textPrimary : pal.textMuted, 13.f);
    const float searchTextRight = rt.librarySearch.empty() ? (searchRc.right - 8.f) : (searchRc.right - 26.f);
    const std::wstring sDisplay = rt.librarySearch.empty() ? L"Search clips..." : (rt.searchFocused ? (rt.librarySearch + L"|") : rt.librarySearch);
    gfx.drawText(sDisplay, {searchRc.left + 28.f, gy, searchTextRight, gy + 30.f}, 3,
                 rt.librarySearch.empty() ? pal.textMuted : pal.textPrimary);
    bool clickedClear = false;
    if (!rt.librarySearch.empty()) {
        const D2D1_RECT_F clrRc{searchRc.right - 24.f, gy + 4.f, searchRc.right - 4.f, gy + 26.f};
        if (w.iconButton(kIdGridClearX, clrRc, IconKind::Close, false, BtnStyle::Ghost, true, 10.f)) {
            rt.librarySearch.clear();
            rt.clipsScroll = 0.f;
            clickedClear = true;
        }
    }
    if (!clickedClear && w.input()->pressed && w.noModal()) {
        rt.searchFocused = w.hit(searchRc);
    }

    // Left-aligned filter pills: All, ★ Favorites, Game filters (+ More overflow)
    const float maxFilterX = searchRc.left - 12.f;
    float gx = x;
    const bool allActive = (rt.activeGameFilter == L"All");
    if (w.button(310, {gx, gy, gx + 46.f, gy + 30.f}, L"All", allActive ? BtnStyle::Primary : BtnStyle::Ghost)) {
        rt.activeGameFilter = L"All";
        rt.clipsScroll = 0.f;
        rt.confirmDeletePath.clear();
    }
    gx += 52.f;

    if (w.button(kIdGridFav, {gx, gy, gx + 92.f, gy + 30.f}, L"Favorites",
                 rt.libraryFavFilter ? BtnStyle::Primary : BtnStyle::Ghost, true, L"",
                 rt.libraryFavFilter ? IconKind::StarFilled : IconKind::StarOutline)) {
        rt.libraryFavFilter = !rt.libraryFavFilter;
        rt.clipsScroll = 0.f;
    }
    gx += 98.f;

    const auto& games = lib.games();
    std::vector<std::wstring> overflowGames;
    for (size_t i = 0; i < games.size(); ++i) {
        if (games[i] == L"All") continue;
        const std::wstring& lbl = games[i];
        const float pw = std::clamp(static_cast<float>(lbl.size()) * 7.2f + 22.f, 48.f, 132.f);
        if (gx + pw > maxFilterX - 88.f) {
            overflowGames.push_back(lbl);
            continue;
        }
        const bool active = (rt.activeGameFilter == lbl);
        if (w.button(311 + static_cast<int>(i), {gx, gy, gx + pw, gy + 30.f}, lbl, active ? BtnStyle::Primary : BtnStyle::Ghost)) {
            rt.activeGameFilter = lbl;
            rt.clipsScroll = 0.f;
            rt.confirmDeletePath.clear();
        }
        gx += pw + 6.f;
    }
    if (!overflowGames.empty() && gx + 70.f <= maxFilterX) {
        std::vector<std::wstring> oLabels = {L"More..."};
        int oIdx = 0;
        for (size_t i = 0; i < overflowGames.size(); ++i) {
            oLabels.push_back(overflowGames[i]);
            if (rt.activeGameFilter == overflowGames[i]) oIdx = static_cast<int>(i + 1);
        }
        if (w.dropdown(kIdGridMore, {gx, gy, std::min(maxFilterX, gx + 104.f), gy + 30.f}, L"", oLabels, oIdx) && oIdx > 0) {
            rt.activeGameFilter = overflowGames[static_cast<size_t>(oIdx - 1)];
            rt.clipsScroll = 0.f;
            rt.confirmDeletePath.clear();
        }
    }

    // Empty state
    const D2D1_RECT_F gridRc{x, gy + 42.f, r, pane.bottom - 28.f};
    if (filtered.empty()) {
        gfx.drawRoundedRect(gridRc, 14.f, pal.bgSurface, pal.borderSubtle, 1.0f);
        const float cx = (gridRc.left + gridRc.right) * 0.5f;
        const float cy = (gridRc.top + gridRc.bottom) * 0.5f;
        if (!hasAnyClips) {
            gfx.drawSnapbackLogo({cx, cy - 30.f}, 18.f, pal.textPrimary);
            gfx.drawText(L"No clips yet", {gridRc.left, cy + 4.f, gridRc.right, cy + 28.f}, 1, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
            gfx.drawText(L"Press " + winenum::formatHotkey(cfg.clip.hotkey) + L" in any game to save your first clip",
                         {gridRc.left, cy + 30.f, gridRc.right, cy + 52.f}, 3, pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
            gfx.drawText(L"No matching clips", {gridRc.left, cy - 18.f, gridRc.right, cy + 6.f}, 1, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
            if (w.button(kIdGridReset, {cx - 58.f, cy + 16.f, cx + 58.f, cy + 46.f}, L"Clear filters", BtnStyle::Secondary)) {
                rt.activeGameFilter = L"All";
                rt.libraryFavFilter = false;
                rt.librarySearch.clear();
                rt.clipsScroll = 0.f;
            }
        }
        return;
    }

    // Responsive 16:9 Card Grid (3–8 columns)
    const float viewW = std::max(1.f, (gridRc.right - gridRc.left) - 12.f);
    const float viewH = std::max(1.f, gridRc.bottom - gridRc.top);
    constexpr float kGap = 14.f;
    const int cols = std::clamp(static_cast<int>((viewW + kGap) / 228.f), 3, 8);
    const float cardW = std::floor((viewW - kGap * static_cast<float>(cols - 1)) / static_cast<float>(cols));
    const float thumbH = std::floor(cardW * 9.f / 16.f);
    const float cardH = thumbH + 40.f;
    const int rows = static_cast<int>((filtered.size() + static_cast<size_t>(cols) - 1) / static_cast<size_t>(cols));
    const float contentH = static_cast<float>(rows) * (cardH + kGap);
    const float maxSc = std::max(0.f, contentH - viewH);

    UiInput* inp = w.input();
    if (w.noModal() && w.hit(gridRc) && std::abs(inp->wheelDelta) > 0.01f) {
        rt.clipsScroll -= inp->wheelDelta * 0.75f;
        inp->wheelDelta = 0.f;
    }
    rt.clipsScroll = std::clamp(rt.clipsScroll, 0.f, maxSc);

    lib.beginUiFrame();
    const D2D1_RECT_F clipBox{std::floor(gridRc.left), std::floor(gridRc.top), std::ceil(gridRc.right - 10.f), std::ceil(gridRc.bottom)};
    gfx.dc()->PushAxisAlignedClip(clipBox, D2D1_ANTIALIAS_MODE_ALIASED);

    for (size_t i = 0; i < filtered.size(); ++i) {
        const ClipRecord* rec = filtered[i];
        const int col = static_cast<int>(i % static_cast<size_t>(cols));
        const int row = static_cast<int>(i / static_cast<size_t>(cols));
        const float cx = gridRc.left + static_cast<float>(col) * (cardW + kGap);
        const float cy = gridRc.top + static_cast<float>(row) * (cardH + kGap) - rt.clipsScroll;
        if (cy + cardH < gridRc.top - 2.f || cy > gridRc.bottom + 2.f) continue;

        const D2D1_RECT_F cRc{cx, cy, cx + cardW, cy + cardH};
        const D2D1_RECT_F thRc{cx, cy, cx + cardW, cy + thumbH};
        const bool inView = w.noModal() && w.hit(clipBox);
        const bool hov = inView && w.hit(cRc);
        const bool armedDel = (rt.confirmDeletePath == rec->fullPath);
        const bool isFav = lib.isFavorite(rec->fullPath) || rec->favorite;
        const bool isSelected = (rec->fullPath == rt.selectedClipPath);
        if (hov) w.setCursor(CursorKind::Hand);

        gfx.drawRoundedRect(thRc, 10.f, pal.bgWell, {0.f, 0.f, 0.f, 0.f}, 0.f);
        if (ID2D1Bitmap1* th = lib.getOrLoadThumb(gfx.dc(), rec->fullPath)) {
            gfx.drawBitmapCover(th, thRc, 10.f);
        } else {
            const float tx = (thRc.left + thRc.right) * 0.5f;
            const float ty = (thRc.top + thRc.bottom) * 0.5f;
            gfx.drawIcon(IconKind::Library, {tx - 13.f, ty - 13.f, tx + 13.f, ty + 13.f}, pal.textMuted, 22.f);
        }

        const Rgba thBorder = armedDel ? pal.statusDanger
                            : (isSelected ? pal.brandAccent : (hov ? pal.borderStrong : pal.borderSubtle));
        gfx.drawRoundedRect(thRc, 10.f, {0.f, 0.f, 0.f, 0.f}, thBorder, (armedDel || isSelected) ? 1.5f : 1.0f);

        // Minimal duration badge & optional multi-track badge
        const D2D1_RECT_F durPill{thRc.right - 46.f, thRc.bottom - 22.f, thRc.right - 6.f, thRc.bottom - 5.f};
        gfx.drawRoundedRect(durPill, 5.f, {0.035f, 0.035f, 0.045f, 0.86f}, {1.f, 1.f, 1.f, 0.14f}, 0.8f);
        gfx.drawText(theme::fmtDuration(rec->durationSec), durPill, 6, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);

        if (rec->audioTracks > 1) {
            const D2D1_RECT_F tPill{thRc.left + 6.f, thRc.bottom - 22.f, thRc.left + 32.f, thRc.bottom - 5.f};
            gfx.drawRoundedRect(tPill, 5.f, {0.035f, 0.035f, 0.045f, 0.86f}, {1.f, 1.f, 1.f, 0.16f}, 0.8f);
            gfx.drawText(rec->audioTracks >= 3 ? L"3T" : L"2T", tPill, 6, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        const D2D1_RECT_F starBtn{thRc.left + 6.f, thRc.top + 6.f, thRc.left + 30.f, thRc.top + 30.f};
        const D2D1_RECT_F editBtn{thRc.right - 58.f, thRc.top + 6.f, thRc.right - 34.f, thRc.top + 30.f};
        const D2D1_RECT_F delBtn{thRc.right - 30.f, thRc.top + 6.f, thRc.right - 6.f, thRc.top + 30.f};
        const bool showStar = hov || isFav;
        const bool showEdit = hov;
        const bool showDel = hov || armedDel;
        const bool overSubBtn = inView && ((showStar && w.hit(starBtn)) || (showEdit && w.hit(editBtn)) || (showDel && w.hit(delBtn)));

        bool handledSub = false;
        if (hov) {
            const float pcx = (thRc.left + thRc.right) * 0.5f;
            const float pcy = (thRc.top + thRc.bottom) * 0.5f;
            gfx.drawRoundedRect({pcx - 18.f, pcy - 18.f, pcx + 18.f, pcy + 18.f}, 18.f,
                                {0.04f, 0.04f, 0.05f, 0.72f}, {1.f, 1.f, 1.f, 0.24f}, 1.0f);
            gfx.drawIcon(IconKind::Play, {pcx - 7.f, pcy - 8.f, pcx + 9.f, pcy + 8.f}, pal.textPrimary, 14.f);
        }

        if (showStar) {
            if (drawCardOverlayIconBtn(gfx, w, rt, pathWidgetId(rec->fullPath, 3), starBtn,
                                       isFav ? IconKind::StarFilled : IconKind::StarOutline,
                                       isFav ? pal.peakAmber : pal.textPrimary, inView, 13.f)) {
                lib.toggleFavorite(rec->fullPath);
                handledSub = true;
            }
        }

        if (showEdit) {
            if (drawCardOverlayIconBtn(gfx, w, rt, pathWidgetId(rec->fullPath, 4), editBtn,
                                       IconKind::Editor, pal.textPrimary, inView, 12.5f)) {
                openOrSwitchClip(*rec, rt, player, false, true);
                rt.lastPlaybackPosSec = player.positionSec();
                rt.libraryGridMode = false;
                rt.activeTab = AppTab::Editor;
                rt.clipEditorOpen = true;
                handledSub = true;
            }
        }

        if (showDel) {
            if (inView && w.iconButton(pathWidgetId(rec->fullPath, 2), delBtn, armedDel ? IconKind::Check : IconKind::Trash,
                                       armedDel, armedDel ? BtnStyle::Danger : BtnStyle::Secondary, true, 13.f)) {
                handledSub = true;
                if (armedDel) {
                    if (player.currentPath() == rec->fullPath) player.close();
                    if (rt.selectedClipPath == rec->fullPath) rt.selectedClipPath.clear();
                    if (lib.deleteClip(rec->fullPath)) {
                        rt.confirmDeletePath.clear();
                        rt.toast = {L"Clip deleted", 1.8f, 1.8f};
                        rt.motion.toast.show(1.8f, rt.motion.enabled());
                        res.refreshClipsClicked = true;
                    }
                } else {
                    rt.confirmDeletePath = rec->fullPath;
                    rt.toast = {L"Click check again to delete", 2.0f, 2.0f};
                    rt.motion.toast.show(2.0f, rt.motion.enabled());
                }
            } else if (!inView) {
                w.iconButton(pathWidgetId(rec->fullPath, 2), delBtn, armedDel ? IconKind::Check : IconKind::Trash,
                             armedDel, armedDel ? BtnStyle::Danger : BtnStyle::Secondary, false, 13.f);
            }
        }

        if (!handledSub && !overSubBtn && hov && inp->activeId == 0) {
            if (dblClick) {
                openOrSwitchClip(*rec, rt, player, false, true);
                rt.lastPlaybackPosSec = player.positionSec();
                rt.libraryGridMode = false;
                rt.activeTab = AppTab::Editor;
                rt.clipEditorOpen = true;
            } else if (w.clicked(cRc)) {
                openOrSwitchClip(*rec, rt, player, true, true);
                rt.libraryGridMode = false;
                if (cfg.clip.openClipsFullscreen) rt.playerFullscreen = true;
                rt.fsIdleSec = 0.f;
            }
        }

        // Clean minimal metadata footer below thumbnail
        const float fy = thRc.bottom + 6.f;
        const std::wstring& gName = rec->displayGame.empty() ? rec->gameFolder : rec->displayGame;
        const Rgba gCol = catalog::rgbToRgba(rec->brandRgb, 0.90f);
        gfx.setColor(gCol);
        gfx.dc()->FillEllipse(D2D1::Ellipse({cx + 5.f, fy + 8.f}, 2.6f, 2.6f), gfx.brush());
        gfx.drawText(gName, {cx + 12.f, fy, cx + cardW - 60.f, fy + 16.f}, 3, pal.textPrimary);
        gfx.drawText(theme::fmtBytes(rec->sizeBytes), {cx + cardW - 58.f, fy, cx + cardW, fy + 16.f}, 5, pal.textSecondary, DWRITE_TEXT_ALIGNMENT_TRAILING);
        const std::wstring sub = rec->height > 0 ? (rec->dateLabel + L"  ·  " + std::to_wstring(rec->height) + L"p") : rec->dateLabel;
        gfx.drawText(sub, {cx, fy + 17.f, cx + cardW, fy + 33.f}, 4, pal.textMuted);
    }
    gfx.dc()->PopAxisAlignedClip();

    w.scrollbar(kIdGridScroll, {gridRc.right - 7.f, gridRc.top, gridRc.right - 1.f, gridRc.bottom}, contentH, viewH, rt.clipsScroll);

    wchar_t foot[128]{};
    std::swprintf(foot, 128, L"%zu clip%s  ·  %s",
                  filtered.size(), filtered.size() == 1 ? L"" : L"s", theme::fmtBytes(totalBytes).c_str());
    gfx.drawText(foot, {x, pane.bottom - 20.f, r, pane.bottom - 4.f}, 4, pal.textMuted);
}

} // namespace

void renderClipsView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                     AppSettings& cfg, AppRuntime& rt, bool dblClick, ClipLibrary& lib,
                     ClipPlayer& player, ClipThumbStrip& thumbStrip, trim::ClipExporter& exporter,
                     FrameResult& res) {
    if (rt.playerFullscreen) {
        renderClipFullscreen(w, gfx, pal, pane, rt, dblClick, lib, player, thumbStrip, exporter, res);
        return;
    }

    uint64_t totalBytes = 0;
    const std::vector<const ClipRecord*> filtered = buildFilteredClips(lib, rt, totalBytes);

    if (rt.libraryGridMode || lib.items().empty()) {
        renderGridView(w, gfx, pal, pane, cfg, rt, dblClick, lib, player, filtered, totalBytes, res);
        return;
    }

    renderTheaterStage(w, gfx, pal, pane, rt, dblClick, lib, player, thumbStrip, filtered);
}

} // namespace snapback
