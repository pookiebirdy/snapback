// ui_clip_editor.cpp — C++20, Windows Direct2D. Matte obsidian multi-track clip editor & cinema fullscreen player.
#include "ui_tabs.hpp"
#include "game_catalog.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace snapback {
namespace {

constexpr float kSpeeds[4] = {0.5f, 1.0f, 1.5f, 2.0f};
constexpr const wchar_t* kSpeedLabels[4] = {L"0.5\u00D7", L"1\u00D7", L"1.5\u00D7", L"2\u00D7"};

const ClipRecord* findRec(const ClipLibrary& lib, const std::wstring& path) {
    for (const auto& r : lib.items()) {
        if (r.fullPath == path) return &r;
    }
    return nullptr;
}

void pollExporter(trim::ClipExporter& exporter, AppRuntime& rt, FrameResult& res) {
    rt.exportingShare = exporter.isBusy();
    std::wstring msg;
    bool refresh = false;
    if (exporter.consumeResult(msg, refresh)) {
        rt.exportingShare = false;
        rt.toast = {msg, 2.5f, 2.5f};
        rt.motion.toast.show(2.5f, rt.motion.enabled());
        if (refresh) res.refreshClipsClicked = true;
    }
}

void drawScrubPreview(GfxD2D& gfx, const theme::Palette& pal, ClipThumbStrip& thumbStrip,
                      float hoverX, float anchorTopY, float clampLeft, float clampRight,
                      float hoverNorm, double seekSec) {
    ID2D1Bitmap1* atlas = nullptr;
    D2D1_RECT_F srcRc{};
    if (!thumbStrip.getPreviewRect(gfx.dc(), hoverNorm, atlas, srcRc) || !atlas) return;

    constexpr float kPW = 152.f;
    constexpr float kPH = 86.f;
    constexpr float kPad = 4.f;
    constexpr float kLblH = 18.f;
    const float cardW = kPW + kPad * 2.f;
    const float cardH = kPH + kPad * 2.f + kLblH;
    const float left = std::clamp(hoverX - cardW * 0.5f, clampLeft, std::max(clampLeft, clampRight - cardW));
    const float top = std::max(8.f, anchorTopY - cardH - 10.f);
    const D2D1_RECT_F cardRc{left, top, left + cardW, top + cardH};
    const D2D1_RECT_F imgRc{left + kPad, top + kPad, left + kPad + kPW, top + kPad + kPH};

    gfx.drawDropShadow(cardRc, 10.f, 0.72f);
    gfx.drawRoundedRect(cardRc, 10.f, {0.060f, 0.060f, 0.075f, 0.94f}, pal.borderMediaBar, 1.0f);
    gfx.drawBitmapSubrect(atlas, imgRc, srcRc, 6.f);
    gfx.drawText(theme::fmtDurationTenth(seekSec),
                 {left + kPad, imgRc.bottom + 1.f, left + cardW - kPad, cardRc.bottom - 2.f},
                 5, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
}

std::wstring formatExportProgress(const trim::ClipExporter& exporter) {
    const int pct = std::clamp(static_cast<int>(std::round(exporter.progress() * 100.f)), 0, 100);
    wchar_t buf[48]{};
    switch (exporter.activeKind()) {
        case trim::ExportKind::MixedExport: std::swprintf(buf, 48, L"Exporting %d%%...", pct); break;
        case trim::ExportKind::Share10Mb:   std::swprintf(buf, 48, L"10 MB %d%%...", pct); break;
        case trim::ExportKind::Trim:        std::swprintf(buf, 48, L"Trimming..."); break;
        case trim::ExportKind::Stems:       std::swprintf(buf, 48, L"Stems..."); break;
        case trim::ExportKind::None:        break;
    }
    return buf;
}

trim::MixSettings buildMixSettings(const AppRuntime& rt) {
    const bool effGameMute = rt.editorGameMute || (rt.editorMicSolo && !rt.editorGameSolo);
    const bool effMicMute  = rt.editorMicMute  || (rt.editorGameSolo && !rt.editorMicSolo);
    trim::MixSettings mix{};
    mix.gameVol = rt.editorGameGain;
    mix.micVol = rt.editorMicGain;
    mix.gameMute = effGameMute;
    mix.micMute = effMicMute;
    mix.preserveStems = rt.preserveStemsOnMix;
    return mix;
}

} // namespace

void renderClipFullscreen(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                          AppRuntime& rt, bool dblClick, ClipLibrary& lib, ClipPlayer& player,
                          ClipThumbStrip& thumbStrip, trim::ClipExporter& exporter, FrameResult& res) {
    pollExporter(exporter, rt, res);

    gfx.dc()->Clear(D2D1::ColorF(pal.bgFullscreen.r, pal.bgFullscreen.g, pal.bgFullscreen.b, 1.0f));
    const D2D1_RECT_F vidRc{pane.left, pane.top, pane.right, pane.bottom};
    const float pw = std::max(1.f, pane.right - pane.left);

    const ClipRecord* rec = findRec(lib, player.currentPath());
    if (rec) thumbStrip.setActiveClip(rec->fullPath, rec->durationSec);

    if (ID2D1Bitmap1* frame = player.tickAndGetBitmap(gfx.dc())) {
        gfx.drawBitmapFit(frame, vidRc, 0.f, pal.bgFullscreen);
    }

    const float barH = theme::kMetrics.barH;
    const float barR = theme::kMetrics.barRadius;
    const float barW = std::clamp(pw - 56.f, 440.f, 920.f);
    const float cx = (pane.left + pane.right) * 0.5f;
    const D2D1_RECT_F barBase{
        cx - barW * 0.5f,
        pane.bottom - theme::kMetrics.barBottomInset - barH,
        cx + barW * 0.5f,
        pane.bottom - theme::kMetrics.barBottomInset
    };

    UiInput* inp = w.input();
    const bool draggingPill = (inp != nullptr) && (inp->activeId == 380 || inp->activeId == 385);
    const bool overZone = w.hit({barBase.left - 24.f, barBase.top - 48.f, barBase.right + 24.f, pane.bottom});
    const bool wantShow = !player.isPlaying() || rt.fsIdleSec < 2.2f || overZone || draggingPill;

    const float fade = rt.motion.stepSpring(rt.motion.transportFade, wantShow ? 1.0f : 0.0f, anim::presets::kDockFade);
    const float offY = rt.motion.stepSpring(rt.motion.transportY, wantShow ? 0.0f : 10.0f, anim::presets::kDockY);
    if (fade > 0.01f && fade < 0.99f) res.anyAnimating = true;

    const D2D1_RECT_F barRc{barBase.left, barBase.top + offY, barBase.right, barBase.bottom + offY};
    const bool overBar = (fade > 0.08f) && w.hit(barRc);

    if (dblClick && w.hit(vidRc) && !overBar) {
        rt.playerFullscreen = false;
        return;
    }
    if (w.clicked(vidRc) && !overBar && player.isOpen()) {
        player.togglePlay();
    }
    if (fade <= 0.02f) return;

    gfx.drawFrostedBar(barRc, barR, pal, fade);

    const double pos = player.positionSec();
    const double dur = player.durationSec();
    static const std::vector<float> kEmptyPeaks;
    const auto& peaks = rec ? rec->momentPeaks : kEmptyPeaks;

    const float midY = (barRc.top + barRc.bottom) * 0.5f;
    const float bTop = midY - 16.f;
    const float bBot = midY + 16.f;
    const Rgba txtCol = theme::withAlpha(pal.textPrimary, fade);
    const Rgba secCol = theme::withAlpha(pal.textSecondary, fade);

    // Left controls: |<  ▶  >|  0:05
    float lx = barRc.left + 12.f;
    if (w.iconButton(381, {lx, bTop, lx + 28.f, bBot}, IconKind::SkipBack, false, BtnStyle::Ghost, player.isOpen(), 15.f)) {
        player.seek(0.0);
    }
    lx += 30.f;
    if (w.iconButton(382, {lx, bTop, lx + 32.f, bBot}, player.isPlaying() ? IconKind::Pause : IconKind::Play, false, BtnStyle::Ghost, player.isOpen(), 16.f)) {
        player.togglePlay();
    }
    lx += 34.f;
    if (w.iconButton(383, {lx, bTop, lx + 28.f, bBot}, IconKind::SkipForward, false, BtnStyle::Ghost, player.isOpen(), 15.f)) {
        player.seek(dur);
    }
    lx += 34.f;
    gfx.drawText(theme::fmtDuration(pos), {lx, bTop, lx + 42.f, bBot}, 5, txtCol, DWRITE_TEXT_ALIGNMENT_LEADING);
    lx += 48.f;

    // Right controls: 0:14  [Mix|Game|Mic]  🔊  [==o=]  ☆  ⛶
    float rx = barRc.right - 12.f;
    if (w.iconButton(387, {rx - 28.f, bTop, rx, bBot}, IconKind::FullscreenExit, false, BtnStyle::Ghost, true, 15.f)) {
        rt.playerFullscreen = false;
        return;
    }
    rx -= 32.f;
    const bool isFav = rec ? (rec->favorite || lib.isFavorite(rec->fullPath)) : false;
    if (w.iconButton(388, {rx - 28.f, bTop, rx, bBot}, isFav ? IconKind::StarFilled : IconKind::StarOutline, isFav, BtnStyle::Ghost, rec != nullptr, 15.f) && rec) {
        lib.toggleFavorite(rec->fullPath);
        res.refreshClipsClicked = true;
    }
    rx -= 36.f;
    float vol = rt.playerMuted ? 0.f : player.volume();
    if (w.miniSlider(385, {rx - 66.f, midY - 12.f, rx, midY + 12.f}, vol, 0.f, 1.f, true)) {
        rt.playerMuted = (vol <= 0.01f);
        if (!rt.playerMuted) rt.savedVolume = vol;
        player.setVolume(vol);
    }
    rx -= 72.f;
    const IconKind volIcon = (rt.playerMuted || vol <= 0.01f) ? IconKind::VolumeMute
                           : (vol < 0.5f) ? IconKind::VolumeLow : IconKind::VolumeHigh;
    if (w.iconButton(384, {rx - 28.f, bTop, rx, bBot}, volIcon, false, BtnStyle::Ghost, true, 15.f)) {
        rt.playerMuted = !rt.playerMuted;
        player.setVolume(rt.playerMuted ? 0.f : rt.savedVolume);
    }
    rx -= 34.f;
    const int audioTracks = rec ? std::max(rec->audioTracks, player.audioStreamCount()) : player.audioStreamCount();
    if (audioTracks >= 2 && (rx - lx) > 170.f) {
        const int curMode = std::clamp(player.audioMode(), 0, 2);
        const wchar_t* modeLbl = (curMode == 1) ? L"Game" : ((curMode == 2) ? L"Mic" : L"Mix");
        const Rgba dotCol = (curMode == 1) ? pal.waveGame : ((curMode == 2) ? pal.waveMic : pal.textPrimary);
        const D2D1_RECT_F trkRc{rx - 58.f, midY - 12.f, rx, midY + 12.f};
        const bool hovTrk = w.noModal() && w.hit(trkRc);
        if (hovTrk) w.setCursor(CursorKind::Hand);
        if (inp && hovTrk && inp->pressed) inp->activeId = 386;
        if (inp && inp->activeId == 386 && inp->released && hovTrk) {
            const int nextMode = (curMode + 1) % 3;
            rt.playerAudioMode = nextMode;
            player.setAudioMode(nextMode);
            rt.fsIdleSec = 0.f;
        }
        gfx.drawRoundedRect(trkRc, 6.f,
                            theme::withAlpha(hovTrk ? pal.bgControlHover : pal.bgWell, 0.72f * fade),
                            theme::withAlpha(hovTrk ? pal.borderStrong : pal.borderMediaBar, 0.65f * fade), 1.0f);
        gfx.setColor(theme::withAlpha(dotCol, fade));
        gfx.dc()->FillEllipse(D2D1::Ellipse({trkRc.left + 10.5f, midY}, 3.0f, 3.0f), gfx.brush());
        gfx.drawText(modeLbl, {trkRc.left + 16.f, trkRc.top, trkRc.right - 5.f, trkRc.bottom}, 6,
                     theme::withAlpha(pal.textPrimary, fade), DWRITE_TEXT_ALIGNMENT_CENTER);
        rx -= 66.f;
    }
    gfx.drawText(theme::fmtDuration(dur), {rx - 42.f, bTop, rx, bBot}, 5, secCol, DWRITE_TEXT_ALIGNMENT_TRAILING);
    rx -= 48.f;

    // Center scrubber bar + hover filmstrip preview
    if (rx - lx > 60.f) {
        const D2D1_RECT_F scrubRc{lx, midY - 13.f, rx, midY + 13.f};
        const ScrubResult sr = w.mediaScrubber(380, scrubRc, pos, dur, peaks, fade);
        if (sr.dragStarted) player.beginScrub();
        if (sr.seekChanged) {
            if (inp && inp->activeId == 380) player.scrubTo(sr.seekSec);
            else player.seek(sr.seekSec);
        }
        if (sr.dragEnded) player.endScrub(sr.seekSec);
        if (sr.hovering && dur > 0.1 && fade > 0.5f) {
            drawScrubPreview(gfx, pal, thumbStrip, sr.hoverX, barRc.top, barRc.left, barRc.right, sr.hoverNorm, static_cast<double>(sr.hoverNorm) * dur);
        }
    }
}

void renderClipEditorView(UiWidgets& w, GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F pane,
                          AppSettings& cfg, AppRuntime& rt, bool dblClick, ClipLibrary& lib,
                          ClipPlayer& player, AudioWaveformCache& waveforms, ClipThumbStrip& thumbStrip,
                          trim::ClipExporter& exporter, FrameResult& res) {
    (void)cfg;
    pollExporter(exporter, rt, res);

    // Auto-select newest clip if none selected yet
    const ClipRecord* rec = rt.selectedClipPath.empty() ? nullptr : findRec(lib, rt.selectedClipPath);
    if (!rec && !lib.items().empty()) {
        const ClipRecord& first = lib.items().front();
        openOrSwitchClip(first, rt, player, false, true);
        rec = &first;
    }

    if (!rec) {
        gfx.drawSurfaceCard(pane, theme::kMetrics.stageRadius, pal);
        const float cx = (pane.left + pane.right) * 0.5f;
        const float cy = (pane.top + pane.bottom) * 0.5f;
        gfx.drawIcon(IconKind::Editor, {cx - 20.f, cy - 42.f, cx + 20.f, cy - 2.f}, pal.textMuted, 32.f);
        gfx.drawText(L"Select a clip from Library to open the editor",
                     {pane.left + 24.f, cy + 8.f, pane.right - 24.f, cy + 32.f},
                     1, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
        gfx.drawText(L"Trim, scrub frame-by-frame, and mix Game + Mic stems here.",
                     {pane.left + 24.f, cy + 32.f, pane.right - 24.f, cy + 54.f},
                     3, pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
        if (w.button(342, {cx - 66.f, cy + 68.f, cx + 66.f, cy + 100.f}, L"Open Library", BtnStyle::Secondary)) {
            rt.activeTab = AppTab::Library;
        }
        return;
    }

    // Keep player synced to active clip without resetting playback when already open
    if (player.currentPath() != rec->fullPath) {
        openOrSwitchClip(*rec, rt, player, false, true);
    }

    // Ensure Editor playback always plays both Game + Mic at exact slider/M/S positions
    {
        static std::wstring sEditorSyncedPath;
        static float sSyncedGame = -1.f, sSyncedMic = -1.f;
        static uint8_t sSyncedFlags = 0xFFu;
        const float gEff = (rt.editorGameSolo || rt.editorMicSolo)
            ? ((rt.editorGameSolo && !rt.editorGameMute) ? rt.editorGameGain : 0.0f)
            : (rt.editorGameMute ? 0.0f : rt.editorGameGain);
        const float mEff = (rt.editorGameSolo || rt.editorMicSolo)
            ? ((rt.editorMicSolo && !rt.editorMicMute) ? rt.editorMicGain : 0.0f)
            : (rt.editorMicMute ? 0.0f : rt.editorMicGain);
        const bool isDefaultMix = !rt.editorGameMute && !rt.editorMicMute && !rt.editorGameSolo && !rt.editorMicSolo &&
                                  std::abs(gEff - 1.0f) < 0.005f && std::abs(mEff - 1.0f) < 0.005f;
        const int expectedMode = isDefaultMix ? 0 : ((gEff > 0.001f && mEff <= 0.001f) ? 1 : ((mEff > 0.001f && gEff <= 0.001f) ? 2 : 0));
        const uint8_t mixFlags = static_cast<uint8_t>(
            (rt.editorGameMute ? 1u : 0u) | (rt.editorMicMute ? 2u : 0u) |
            (rt.editorGameSolo ? 4u : 0u) | (rt.editorMicSolo ? 8u : 0u));
        if (sEditorSyncedPath != rec->fullPath ||
            sSyncedGame != rt.editorGameGain || sSyncedMic != rt.editorMicGain ||
            sSyncedFlags != mixFlags || player.audioMode() != expectedMode) {
            player.setMixLevels(rt.editorGameGain, rt.editorMicGain,
                                rt.editorGameMute, rt.editorMicMute,
                                rt.editorGameSolo, rt.editorMicSolo);
            sEditorSyncedPath = rec->fullPath;
            sSyncedGame = rt.editorGameGain;
            sSyncedMic = rt.editorMicGain;
            sSyncedFlags = mixFlags;
        }
    }

    // Request non-blocking waveform peaks & scrub filmstrip
    waveforms.request(rec->fullPath, rec->sizeBytes, rec->mtimeEpoch);
    thumbStrip.setActiveClip(rec->fullPath, rec->durationSec);

    const double pos = player.positionSec();
    const double dur = std::max(player.durationSec(), rec->durationSec);
    const int audioTracks = std::max(rec->audioTracks, player.audioStreamCount());
    const bool trimmed = (rt.trimInNorm > 0.004f || rt.trimOutNorm < 0.996f);
    const double inS = trimmed ? rt.trimInNorm * dur : 0.0;
    const double outS = trimmed ? rt.trimOutNorm * dur : dur;
    const double frameStep = 1.0 / std::max(1.0, static_cast<double>(player.clipFps()));

    // Proportional layout: ~64% stage / 38px toolbar / ~30% multi-track timeline
    constexpr float kToolH = 38.f;
    constexpr float kGap = 10.f;
    const float availH = std::max(280.f, (pane.bottom - pane.top) - kToolH - kGap * 2.f);
    const float tlH = std::clamp(std::floor(availH * 0.30f), 162.f, 198.f);
    const float stageH = std::max(160.f, availH - tlH);

    // 1. Video Stage (14px rounded + subtle 1px border)
    const D2D1_RECT_F stageRc{pane.left, pane.top, pane.right, pane.top + stageH};
    const Rgba stageWell = pal.bgRail;
    gfx.drawRoundedRect(stageRc, theme::kMetrics.stageRadius, stageWell, pal.borderSubtle, 1.0f);
    D2D1_RECT_F vidFitRc = stageRc;
    if (ID2D1Bitmap1* frame = player.tickAndGetBitmap(gfx.dc())) {
        const D2D1_SIZE_F bs = frame->GetSize();
        if (bs.width > 1.f && bs.height > 1.f) {
            const float sw = stageRc.right - stageRc.left, sh = stageRc.bottom - stageRc.top;
            const float sc = std::min(sw / bs.width, sh / bs.height);
            const float dw = bs.width * sc, dh = bs.height * sc;
            const float ox = stageRc.left + (sw - dw) * 0.5f, oy = stageRc.top + (sh - dh) * 0.5f;
            vidFitRc = {ox, oy, ox + dw, oy + dh};
        }
        gfx.drawBitmapFit(frame, stageRc, theme::kMetrics.stageRadius, stageWell);
    } else {
        gfx.drawText(L"Loading clip...", stageRc, 2, pal.textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    gfx.drawRoundedRect(stageRc, theme::kMetrics.stageRadius, {0.f, 0.f, 0.f, 0.f}, pal.borderSubtle, 1.0f);

    // Top-left subtle game pill
    const std::wstring& gName = rec->displayGame.empty() ? rec->gameFolder : rec->displayGame;
    const Rgba gCol = catalog::rgbToRgba(rec->brandRgb, 1.0f);
    const float gw = std::clamp(static_cast<float>(gName.size()) * 6.8f + 26.f, 64.f, 180.f);
    const D2D1_RECT_F gamePill{stageRc.left + 12.f, stageRc.top + 12.f, stageRc.left + 12.f + gw, stageRc.top + 38.f};
    gfx.drawRoundedRect(gamePill, 8.f, {0.047f, 0.047f, 0.059f, 0.78f}, pal.borderMediaBar, 1.0f);
    gfx.setColor(gCol);
    gfx.dc()->FillEllipse(D2D1::Ellipse({gamePill.left + 12.f, (gamePill.top + gamePill.bottom) * 0.5f}, 3.5f, 3.5f), gfx.brush());
    gfx.drawText(gName, {gamePill.left + 21.f, gamePill.top, gamePill.right - 8.f, gamePill.bottom}, 6, pal.textPrimary);

    // Top-right floating glass status pill: 0:30.0 · Game + Mic · [⛶]
    const wchar_t* trkLabel = (audioTracks >= 2) ? L"Game + Mic" : (audioTracks == 1 ? L"1 Track" : L"No Audio");
    const std::wstring statusTxt = theme::fmtDurationTenth(dur) + L"  \u00B7  " + trkLabel;
    const float statusTxtW = std::clamp(static_cast<float>(statusTxt.size()) * 6.6f + 16.f, 108.f, 210.f);
    const D2D1_RECT_F pillRc{stageRc.right - 12.f - statusTxtW - 34.f, stageRc.top + 12.f, stageRc.right - 12.f, stageRc.top + 38.f};
    gfx.drawRoundedRect(pillRc, 8.f, {0.047f, 0.047f, 0.059f, 0.78f}, pal.borderMediaBar, 1.0f);
    gfx.drawText(statusTxt, {pillRc.left + 10.f, pillRc.top, pillRc.right - 32.f, pillRc.bottom}, 5, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_LEADING);
    const D2D1_RECT_F fsBtnRc{pillRc.right - 28.f, pillRc.top + 1.f, pillRc.right - 2.f, pillRc.bottom - 1.f};
    if (w.iconButton(341, fsBtnRc, IconKind::FullscreenEnter, false, BtnStyle::Ghost, player.isOpen(), 13.f)) {
        rt.playerFullscreen = true;
        rt.fsIdleSec = 0.f;
    }

    // Bottom 26px hover scrub bar inside fitted video bounds (only visible on hover/drag!)
    const UiInput* inp = w.input();
    const D2D1_RECT_F scrubHitZone{vidFitRc.left + 8.f, stageRc.bottom - 38.f, vidFitRc.right - 8.f, stageRc.bottom};
    const D2D1_RECT_F scrubRc{vidFitRc.left + 14.f, stageRc.bottom - 26.f, vidFitRc.right - 14.f, stageRc.bottom - 4.f};
    const bool scrubActive = (inp != nullptr) && (inp->activeId == 340);
    const bool scrubHover = scrubActive || (w.noModal() && w.hit(scrubHitZone));
    if (scrubHover) {
        gfx.drawRoundedRect({vidFitRc.left + 4.f, stageRc.bottom - 32.f, vidFitRc.right - 4.f, stageRc.bottom - 4.f},
                            8.f, {0.03f, 0.03f, 0.04f, 0.68f}, {0.f, 0.f, 0.f, 0.f}, 0.f);
        const ScrubResult sr = w.mediaScrubber(340, scrubRc, pos, dur, rec->momentPeaks, 1.0f);
        if (sr.dragStarted) player.beginScrub();
        if (sr.seekChanged) {
            if (inp && inp->activeId == 340) player.scrubTo(sr.seekSec);
            else player.seek(sr.seekSec);
        }
        if (sr.dragEnded) player.endScrub(sr.seekSec);
        if (sr.hovering && dur > 0.1) {
            drawScrubPreview(gfx, pal, thumbStrip, sr.hoverX, scrubRc.top, vidFitRc.left + 10.f, vidFitRc.right - 10.f, sr.hoverNorm, static_cast<double>(sr.hoverNorm) * dur);
        }
    }

    const bool overStageOverlay = w.hit(pillRc) || w.hit(gamePill) || w.hit(scrubRc);
    if (dblClick && w.hit(stageRc) && !overStageOverlay && player.isOpen()) {
        rt.playerFullscreen = true;
        rt.fsIdleSec = 0.f;
    } else if (w.clicked(stageRc) && !overStageOverlay && player.isOpen()) {
        player.togglePlay();
    }

    // 2. Sleek 38px Editor Toolbar
    const D2D1_RECT_F toolRc{pane.left, stageRc.bottom + kGap, pane.right, stageRc.bottom + kGap + kToolH};
    gfx.drawRoundedRect(toolRc, 10.f, pal.bgRail, pal.borderSubtle, 1.0f);
    const float by = toolRc.top + 5.f;
    const float bh = 28.f;
    const bool compactTool = (toolRc.right - toolRc.left) < 1040.f;

    float lx = toolRc.left + 6.f;
    if (w.iconButton(350, {lx, by, lx + 28.f, by + bh}, IconKind::SkipBack, false, BtnStyle::Ghost, player.isOpen(), 13.f)) {
        player.seek(trimmed ? inS : 0.0);
    }
    lx += 30.f;
    if (w.iconButton(351, {lx, by, lx + 28.f, by + bh}, IconKind::StepBack, false, BtnStyle::Ghost, player.isOpen(), 13.f)) {
        player.stepBy(-frameStep);
    }
    lx += 30.f;
    if (w.iconButton(352, {lx, by, lx + 32.f, by + bh}, player.isPlaying() ? IconKind::Pause : IconKind::Play,
                     player.isPlaying(), BtnStyle::Secondary, player.isOpen(), 14.f)) {
        player.togglePlay();
    }
    lx += 34.f;
    if (w.iconButton(353, {lx, by, lx + 28.f, by + bh}, IconKind::StepForward, false, BtnStyle::Ghost, player.isOpen(), 13.f)) {
        player.stepBy(frameStep);
    }
    lx += 30.f;
    if (w.iconButton(354, {lx, by, lx + 28.f, by + bh}, IconKind::SkipForward, false, BtnStyle::Ghost, player.isOpen(), 13.f)) {
        player.seek(trimmed ? outS : dur);
    }
    lx += 34.f;

    // Divider
    gfx.drawRoundedRect({lx, by + 5.f, lx + 1.f, by + bh - 5.f}, 0.5f, pal.borderSubtle, {0.f, 0.f, 0.f, 0.f}, 0.f);
    lx += 10.f;

    const std::wstring tc = theme::fmtDurationCenti(pos) + L" / " + theme::fmtDurationCenti(dur);
    gfx.drawText(tc, {lx, by, lx + 116.f, by + bh}, 5, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_LEADING);
    lx += 120.f;

    // Divider
    gfx.drawRoundedRect({lx, by + 5.f, lx + 1.f, by + bh - 5.f}, 0.5f, pal.borderSubtle, {0.f, 0.f, 0.f, 0.f}, 0.f);
    lx += 10.f;

    int spIdx = std::clamp(rt.playerSpeedIdx, 0, 3);
    const float speedW = compactTool ? 136.f : 162.f;
    if (w.segmented(356, {lx, by, lx + speedW, by + bh},
                    {kSpeedLabels[0], kSpeedLabels[1], kSpeedLabels[2], kSpeedLabels[3]}, spIdx)) {
        rt.playerSpeedIdx = spIdx;
        player.setSpeed(kSpeeds[spIdx]);
    }
    lx += speedW + 8.f;

    if (compactTool) {
        if (w.iconButton(357, {lx, by, lx + 28.f, by + bh}, IconKind::Loop, player.isLooping(),
                         player.isLooping() ? BtnStyle::Secondary : BtnStyle::Ghost, player.isOpen(), 14.f)) {
            player.setLoop(!player.isLooping());
        }
        lx += 34.f;
    } else {
        if (w.button(357, {lx, by, lx + 82.f, by + bh}, L"Loop",
                     player.isLooping() ? BtnStyle::Secondary : BtnStyle::Ghost, player.isOpen(), L"", IconKind::Loop)) {
            player.setLoop(!player.isLooping());
        }
        lx += 88.f;
    }

    // Right actions: [Status Badge] [Reset] [Quick Trim] [Stems] [10 MB]
    // Top-right primary white CTA ("Save edit" in ui.cpp) saves the edited clip.
    const bool busy = exporter.isBusy();
    const trim::MixSettings mixSettings = buildMixSettings(rt);
    const std::wstring progText = busy ? formatExportProgress(exporter) : L"";
    const double expOutS = trimmed ? outS : -1.0;

    float rx = toolRc.right - 6.f;
    constexpr float kShareW = 64.f;
    if (w.button(364, {rx - kShareW, by, rx, by + bh}, L"10 MB", BtnStyle::Secondary, player.isOpen() && !busy)) {
        exporter.startShare10Mb(rec->fullPath, 9.2, inS, expOutS, mixSettings);
    }
    rx -= kShareW + 6.f;

    constexpr float kStemsW = 58.f;
    if (w.button(363, {rx - kStemsW, by, rx, by + bh}, L"Stems", BtnStyle::Secondary, player.isOpen() && !busy)) {
        exporter.startStems(rec->fullPath, inS, expOutS);
    }
    rx -= kStemsW + 6.f;

    const float trimW = compactTool ? 76.f : 86.f;
    if (w.button(362, {rx - trimW, by, rx, by + bh}, compactTool ? L"Trim" : L"Quick Trim",
                 BtnStyle::Secondary, player.isOpen() && dur > 0.5 && trimmed && !busy)) {
        exporter.startTrim(rec->fullPath, inS, outS);
    }
    rx -= trimW + 6.f;

    if (trimmed && rx - lx > 60.f) {
        if (w.button(361, {rx - 52.f, by, rx, by + bh}, L"Reset", BtnStyle::Ghost, true)) {
            rt.trimInNorm = 0.0f;
            rt.trimOutNorm = 1.0f;
            player.setPreviewRange(0.0, 0.0);
        }
        rx -= 58.f;
    }

    if (busy && !progText.empty()) {
        const float badgeW = std::clamp(static_cast<float>(progText.size()) * 6.8f + 28.f, 88.f, 148.f);
        if (rx - lx > badgeW + 6.f) {
            const D2D1_RECT_F badgeRc{rx - badgeW, by + 2.f, rx, by + bh - 2.f};
            gfx.drawRoundedRect(badgeRc, 6.f, pal.bgWell, pal.borderDefault, 1.0f);
            gfx.setColor(pal.brandAccent);
            gfx.dc()->FillEllipse(D2D1::Ellipse({badgeRc.left + 10.f, (badgeRc.top + badgeRc.bottom) * 0.5f}, 3.0f, 3.0f), gfx.brush());
            gfx.drawText(progText, {badgeRc.left + 18.f, badgeRc.top, badgeRc.right - 8.f, badgeRc.bottom}, 5,
                         pal.textPrimary, DWRITE_TEXT_ALIGNMENT_LEADING);
        }
    }

    // 3. Multi-Track Waveform Timeline & Live Mixer
    const D2D1_RECT_F tlRc{pane.left, toolRc.bottom + kGap, pane.right, pane.bottom};
    ClipWaveform wf{};
    const bool hasWf = waveforms.tryGet(rec->fullPath, wf, rec->sizeBytes, rec->mtimeEpoch);

    EditorMixState mix{};
    mix.gameGain = rt.editorGameGain;
    mix.micGain = rt.editorMicGain;
    mix.gameMute = rt.editorGameMute;
    mix.micMute = rt.editorMicMute;
    mix.gameSolo = rt.editorGameSolo;
    mix.micSolo = rt.editorMicSolo;
    mix.playGamePeak = player.playGamePeak();
    mix.playMicPeak = player.playMicPeak();

    const TimelineResult tr = w.multiTrackWaveformTimeline(
        370, tlRc, pos, dur, rt.trimInNorm, rt.trimOutNorm,
        rec->momentPeaks, hasWf ? &wf : nullptr, audioTracks, mix);

    if (tr.dragStarted) player.beginScrub();
    if (tr.seekChanged) {
        if (player.isScrubbing()) player.scrubTo(tr.seekSec);
        else player.seek(tr.seekSec);
    }
    if (tr.dragEnded) player.endScrub(tr.seekSec);
    if (tr.trimChanged && dur > 0.1) {
        player.setPreviewRange(rt.trimInNorm * dur, rt.trimOutNorm * dur);
    }
    if (tr.resetTrimClicked) {
        rt.trimInNorm = 0.0f;
        rt.trimOutNorm = 1.0f;
        player.setPreviewRange(0.0, 0.0);
    }
    if (tr.mixChanged) {
        rt.editorGameGain = mix.gameGain;
        rt.editorMicGain = mix.micGain;
        rt.editorGameMute = mix.gameMute;
        rt.editorMicMute = mix.micMute;
        rt.editorGameSolo = mix.gameSolo;
        rt.editorMicSolo = mix.micSolo;
        player.setMixLevels(rt.editorGameGain, rt.editorMicGain,
                            rt.editorGameMute, rt.editorMicMute,
                            rt.editorGameSolo, rt.editorMicSolo);
    }
}

} // namespace snapback
