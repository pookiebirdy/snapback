// ui.cpp — C++20, Windows Direct2D. Matte obsidian 3-tab rounded shell, 48px top bar, quick-target popover.
#include "ui_tabs.hpp"
#include "window_enum.hpp"

#include <objbase.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace snapback {
namespace {

constexpr float kSpeedTable[4] = {0.5f, 1.0f, 1.5f, 2.0f};
constexpr int kReplayPresets[4] = {15, 30, 60, 300};

D2D1_RECT_F centerTitleRect(D2D1_RECT_F barRc) {
    const float w = barRc.right - barRc.left;
    const float cx = w * 0.5f;
    const float minL = 318.0f;
    const float maxR = std::max(minL + 40.0f, w - 244.0f);
    const float halfW = std::clamp(std::min(cx - minL, maxR - cx), 40.0f, 130.0f);
    return {barRc.left + cx - halfW, barRc.top + 8.0f, barRc.left + cx + halfW, barRc.top + 40.0f};
}

D2D1_RECT_F popoverRectFor(D2D1_RECT_F anchorRc, float winW) {
    constexpr float kPopW = 300.0f;
    constexpr float kPopH = 224.0f;
    const float cx = (anchorRc.left + anchorRc.right) * 0.5f;
    const float left = std::clamp(cx - kPopW * 0.5f, 10.0f, std::max(10.0f, winW - kPopW - 10.0f));
    const float top = anchorRc.bottom + 6.0f;
    return {left, top, left + kPopW, top + kPopH};
}

const ClipRecord* findClipByPath(const ClipLibrary& lib, const std::wstring& path) {
    if (path.empty()) return nullptr;
    for (const auto& rec : lib.items()) {
        if (rec.fullPath == path) return &rec;
    }
    return nullptr;
}

std::wstring activeGameTitle(const AppRuntime& rt, const ClipLibrary& lib, bool& outShowDot, bool& outDotLive, bool& outDotWarn) {
    outShowDot = false;
    outDotLive = false;
    outDotWarn = false;

    if (rt.activeTab == AppTab::Settings) return L"Settings";

    if (rt.engine.capturing) {
        outShowDot = true;
        outDotLive = !rt.engine.pausedOccluded;
        outDotWarn = rt.engine.pausedOccluded;
        const std::wstring g = rt.engine.armedDisplay.empty()
            ? theme::shortGameLabel(rt.engine.armedExe)
            : rt.engine.armedDisplay;
        return L"Armed · " + (g.empty() ? std::wstring(L"Game") : g);
    }

    if (const ClipRecord* rec = findClipByPath(lib, rt.selectedClipPath)) {
        return rec->displayGame.empty() ? theme::shortGameLabel(rec->gameFolder) : rec->displayGame;
    }

    if (rt.engine.armed) {
        outShowDot = true;
        outDotWarn = true;
        const std::wstring g = rt.engine.armedDisplay.empty()
            ? theme::shortGameLabel(rt.engine.armedExe)
            : rt.engine.armedDisplay;
        return L"Armed · " + (g.empty() ? std::wstring(L"Game") : g);
    }

    return L"Snapback";
}

void drawSavedPill(GfxD2D& gfx, const theme::Palette& pal, D2D1_RECT_F rc, float timer) {
    const float fade = std::clamp(timer * 3.0f, 0.0f, 1.0f);
    const Rgba fill = theme::withAlpha(pal.statusOk, 0.16f * fade + 0.04f);
    const Rgba brd = theme::withAlpha(pal.statusOk, 0.48f * fade + 0.12f);
    const Rgba fg = theme::lerpColor(pal.textPrimary, pal.statusOk, 0.85f);
    gfx.drawRoundedRect(rc, theme::kMetrics.ctaRadius, fill, brd, 1.0f);
    const float cy = (rc.top + rc.bottom) * 0.5f;
    gfx.drawIcon(IconKind::Check, {rc.left + 16.0f, cy - 7.0f, rc.left + 30.0f, cy + 7.0f}, fg, 14.0f);
    gfx.drawText(L"Saved!", {rc.left + 34.0f, rc.top, rc.right - 10.0f, rc.bottom}, 2, fg, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void switchTab(AppTab nextTab, AppRuntime& rt, ClipPlayer& player) {
    if (rt.activeTab == nextTab) return;
    const bool leavingToSettings = (nextTab == AppTab::Settings);
    const bool stayingInMedia = (rt.activeTab == AppTab::Library && nextTab == AppTab::Editor) ||
                                (rt.activeTab == AppTab::Editor && nextTab == AppTab::Library);
    rt.activeTab = nextTab;
    rt.targetPopoverOpen = false;
    rt.savePopoverOpen = false;
    rt.capturingHotkey = false;
    rt.confirmDeletePath.clear();
    rt.searchFocused = false;
    rt.tabAnim = 0.0f;
    if (rt.motion.enabled()) {
        rt.motion.tabPane.snap(0.0f);
        rt.motion.tabPane.setTarget(1.0f, 0.16f, anim::Curve::EaseOutStrong, true);
    } else {
        rt.motion.tabPane.snap(1.0f);
    }

    if (leavingToSettings) {
        rt.clipEditorOpen = false;
        if (player.isOpen()) player.setPlaying(false);
    } else if (stayingInMedia) {
        // Preserve active ClipPlayer session verbatim across Library <-> Editor.
        rt.clipEditorOpen = (nextTab == AppTab::Editor);
    } else {
        rt.clipEditorOpen = (nextTab == AppTab::Editor);
    }
}

} // namespace

void openOrSwitchClip(const ClipRecord& rec, AppRuntime& rt, ClipPlayer& player,
                      bool autoPlay, bool resetEditorMix) {
    const bool sameClip = (rt.selectedClipPath == rec.fullPath && player.isOpen() &&
                           player.currentPath() == rec.fullPath);
    rt.selectedClipPath = rec.fullPath;
    rt.confirmDeletePath.clear();

    if (!sameClip) {
        rt.trimInNorm = 0.0f;
        rt.trimOutNorm = 1.0f;
        rt.playerSpeedIdx = 1; // 1.0x in {0.5, 1.0, 1.5, 2.0}
        rt.playerAudioMode = 0;
        rt.shuttleDir = 0;
        rt.lastPlaybackPosSec = 0.0;
        if (resetEditorMix) {
            rt.editorGameGain = 1.0f;
            rt.editorMicGain = 1.0f;
            rt.editorGameMute = false;
            rt.editorMicMute = false;
            rt.editorGameSolo = false;
            rt.editorMicSolo = false;
        }
        player.open(rec.fullPath, 0.0, autoPlay);
        player.setAudioMode(rt.playerAudioMode);
        player.setSpeed(kSpeedTable[std::clamp(rt.playerSpeedIdx, 0, 3)]);
        player.setVolume(rt.playerMuted ? 0.0f : rt.savedVolume);
        player.setMixLevels(rt.editorGameGain, rt.editorMicGain,
                            rt.editorGameMute, rt.editorMicMute,
                            rt.editorGameSolo, rt.editorMicSolo);
    } else {
        player.setPlaying(autoPlay);
    }
}

bool UiController::init(SceneBg& bg, float dpi) {
    scanMicsAsync();
    return gfx_.init(bg.device(), bg.swapChain(), dpi);
}

void UiController::onResize() { gfx_.releaseTarget(); }

void UiController::releaseForTray() {
    thumbStrip_.releaseForTray();
    icons_.releaseGpu();
    waveforms_.clear();
    shutdown();
}

void UiController::shutdown() {
    if (micThread_.joinable()) micThread_.join();
    icons_.releaseGpu();
    thumbStrip_.shutdown();
    waveforms_.shutdown();
    gfx_.shutdown();
}

void UiController::scanMicsAsync() {
    if (micScanning_.exchange(true)) return;
    if (micThread_.joinable()) micThread_.join();
    micThread_ = std::thread([this]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        auto list = enumerateMicDevices();
        {
            std::lock_guard<std::mutex> lk(micMtx_);
            micDevices_ = std::move(list);
        }
        CoUninitialize();
        micScanning_.store(false);
        micReady_.store(true, std::memory_order_relaxed);
    });
}

bool UiController::consumeAsyncReady() {
    const bool i = icons_.consumeReadyFlag();
    const bool m = micReady_.exchange(false, std::memory_order_relaxed);
    const uint64_t wg = waveforms_.generation();
    const bool w = (wg != seenWaveGen_);
    seenWaveGen_ = wg;
    const uint64_t sg = thumbStrip_.generation();
    const bool s = (sg != seenStripGen_);
    seenStripGen_ = sg;
    return i || m || w || s;
}

void UiController::drawTopBar(D2D1_RECT_F barRc, AppSettings& cfg, AppRuntime& rt, ClipEngine& engine,
                              ClipLibrary& lib, ClipPlayer& player, trim::ClipExporter& exporter,
                              const theme::Palette& pal, FrameResult& res) {
    const float winW = barRc.right - barRc.left;
    gfx_.drawRoundedRect(barRc, 0.0f, pal.bgChrome, {0, 0, 0, 0}, 0.0f);

    // Brand signature emblem + 1px hairline divider
    gfx_.drawSnapbackLogo({24.0f, 24.0f}, 9.5f, pal.brandAccent);
    const float divX = gfx_.snapHalfPx(42.0f);
    gfx_.setColor(pal.borderSubtle);
    gfx_.dc()->DrawLine({divX, 14.0f}, {divX, 34.0f}, gfx_.brush(), 1.0f);

    // Left navigation pills (y=8..40, h=32, gap=4px)
    if (widgets_.topNavPill(901, {50.0f, 8.0f, 136.0f, 40.0f}, IconKind::Library, L"Library", rt.activeTab == AppTab::Library)) {
        if (rt.activeTab == AppTab::Library) {
            if (!rt.libraryGridMode) {
                rt.libraryGridMode = true;
                rt.playerFullscreen = false;
                rt.confirmDeletePath.clear();
                if (player.isOpen()) player.setPlaying(false);
            }
        } else {
            switchTab(AppTab::Library, rt, player);
        }
    }
    if (widgets_.topNavPill(902, {140.0f, 8.0f, 216.0f, 40.0f}, IconKind::Editor, L"Editor", rt.activeTab == AppTab::Editor)) {
        if (const ClipRecord* rec = findClipByPath(lib, rt.selectedClipPath)) {
            if (!player.isOpen() || player.currentPath() != rec->fullPath) {
                openOrSwitchClip(*rec, rt, player, false, true);
            }
        } else if (!lib.items().empty()) {
            openOrSwitchClip(lib.items().front(), rt, player, false, true);
        }
        switchTab(AppTab::Editor, rt, player);
    }
    if (widgets_.topNavPill(903, {220.0f, 8.0f, 308.0f, 40.0f}, IconKind::Settings, L"Settings", rt.activeTab == AppTab::Settings)) {
        switchTab(AppTab::Settings, rt, player);
    }

    // Center clickable title pill
    const D2D1_RECT_F titleRc = centerTitleRect(barRc);
    bool showDot = false, dotLive = false, dotWarn = false;
    const std::wstring title = activeGameTitle(rt, lib, showDot, dotLive, dotWarn);
    UiInput* inp = widgets_.input();
    const bool titleHov = inp && widgets_.noModal() && widgets_.hit(titleRc);
    if (titleHov) widgets_.setCursor(CursorKind::Hand);
    if (titleHov && inp && inp->pressed) inp->activeId = 904;
    const bool titleFire = inp && (inp->activeId == 904 && inp->released && titleHov);
    if (titleFire) {
        rt.targetPopoverOpen = !rt.targetPopoverOpen;
        if (rt.targetPopoverOpen) rt.savePopoverOpen = false;
        if (inp->openDropdownId == 100) inp->openDropdownId = 0;
    }

    if (rt.targetPopoverOpen || titleHov) {
        const Rgba pillBg = rt.targetPopoverOpen ? pal.bgActivePill : pal.bgGhostHover;
        const Rgba pillBrd = rt.targetPopoverOpen ? pal.borderDefault : Rgba{0, 0, 0, 0};
        gfx_.drawRoundedRect(titleRc, 9.0f, pillBg, pillBrd, 1.0f);
    }
    const Rgba titleCol = (rt.targetPopoverOpen || titleHov) ? pal.textPrimary : theme::lerpColor(pal.textPrimary, pal.textSecondary, 0.08f);
    if (showDot) {
        const float textApproxW = std::min(titleRc.right - titleRc.left - 34.0f, static_cast<float>(title.size()) * 7.6f);
        const float cx = (titleRc.left + titleRc.right) * 0.5f;
        const float cy = (titleRc.top + titleRc.bottom) * 0.5f;
        const float dotX = cx - textApproxW * 0.5f - 8.0f;
        const Rgba dotCol = dotLive ? pal.statusOk : (dotWarn ? pal.statusWarn : pal.textMuted);
        gfx_.setColor(dotCol);
        gfx_.dc()->FillEllipse(D2D1::Ellipse({dotX, cy}, 3.2f, 3.2f), gfx_.brush());
        gfx_.drawText(title, {dotX + 8.0f, titleRc.top, titleRc.right - 8.0f, titleRc.bottom}, 1, titleCol);
    } else {
        gfx_.drawText(title, titleRc, 1, titleCol, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // Right CTA pill: "Save clip" when viewing/editing a clip (asks to add cut clip to Library);
    // only shows "Save replay" on Library Grid/Settings when a game is actively buffering.
    const D2D1_RECT_F ctaRc{winW - 234.0f, 8.0f, winW - 126.0f, 40.0f};
    const ClipRecord* openRec = findClipByPath(lib, rt.selectedClipPath);
    const bool onActiveClip = (openRec != nullptr) &&
                              (rt.activeTab == AppTab::Editor || (rt.activeTab == AppTab::Library && !rt.libraryGridMode));
    if (!onActiveClip) rt.savePopoverOpen = false;

    if (rt.savedToastTimer > 0.0f) {
        drawSavedPill(gfx_, pal, ctaRc, rt.savedToastTimer);
    } else if (onActiveClip) {
        const bool busy = exporter.isBusy();
        const int pct = std::clamp(static_cast<int>(std::round(exporter.progress() * 100.0f)), 0, 100);
        wchar_t busyBuf[32]{};
        std::swprintf(busyBuf, 32, L"Saving %d%%", pct);
        const std::wstring ctaLabel = busy ? std::wstring(busyBuf) : std::wstring(L"Save clip");
        if (widgets_.button(905, ctaRc, ctaLabel, BtnStyle::WhiteCta, !busy, L"", IconKind::SaveClip)) {
            rt.savePopoverOpen = !rt.savePopoverOpen;
            if (rt.savePopoverOpen) {
                rt.targetPopoverOpen = false;
                if (inp && inp->openDropdownId == 100) inp->openDropdownId = 0;
            }
        }
    } else if (rt.engine.capturing || rt.engine.bufferedSec >= 0.6) {
        if (widgets_.button(905, ctaRc, L"Save replay", BtnStyle::WhiteCta, true, L"", IconKind::SaveClip)) {
            res.clipNowClicked = true;
        }
        gfx_.setColor(rt.engine.pausedOccluded ? pal.statusWarn : pal.statusOk);
        gfx_.dc()->FillEllipse(D2D1::Ellipse({ctaRc.right - 8.0f, ctaRc.top + 8.0f}, 2.6f, 2.6f), gfx_.brush());
    }

    // Right window caption cluster (winW-116..winW)
    if (widgets_.iconButton(910, {winW - 116.0f, 8.0f, winW - 80.0f, 40.0f}, IconKind::Minimize, false, BtnStyle::Ghost, true, 12.0f)) {
        res.trayClicked = true;
    }
    if (widgets_.iconButton(911, {winW - 78.0f, 8.0f, winW - 42.0f, 40.0f},
                            rt.windowMaximized ? IconKind::Restore : IconKind::Maximize, false, BtnStyle::Ghost, true, 12.0f)) {
        res.maxClicked = true;
    }
    if (widgets_.iconButton(912, {winW - 40.0f, 8.0f, winW - 4.0f, 40.0f}, IconKind::Close, false, BtnStyle::Danger, true, 12.0f)) {
        res.closeClicked = true;
    }

    (void)cfg;
    (void)engine;
}

void UiController::drawQuickTargetPopover(D2D1_RECT_F anchorRc, AppSettings& cfg, AppRuntime& rt,
                                          ClipEngine& engine, const theme::Palette& pal, FrameResult& res) {
    const float open01 = rt.motion.stepSpring(rt.motion.popoverFade, rt.targetPopoverOpen ? 1.0f : 0.0f, anim::presets::kDockFade);
    if (open01 <= 0.01f) return;

    UiInput* inp = widgets_.input();
    const float winW = inp ? inp->winW : 1280.0f;
    const D2D1_RECT_F popRc = popoverRectFor(anchorRc, winW);

    // Click-outside dismissal (never steal clicks when the dropdown list inside the popover is open)
    if (rt.targetPopoverOpen && inp && inp->pressed && inp->openDropdownId == 0 &&
        !widgets_.hit(popRc) && !widgets_.hit(anchorRc)) {
        rt.targetPopoverOpen = false;
    }

    const anim::ScopedTransform xform(gfx_.dc(), anim::popoverScaleMatrix(anchorRc, false, open01, 0.96f), open01 < 0.999f);
    gfx_.drawDropShadow(popRc, 12.0f, open01);
    gfx_.drawSurfaceCard(popRc, 12.0f, pal, true);

    const float px = popRc.left + 14.0f;
    const float pr = popRc.right - 14.0f;
    float y = popRc.top + 14.0f;

    // Row 1: status badge + refresh button
    const auto& tel = rt.engine;
    const Rgba dotCol = tel.capturing
        ? (tel.pausedOccluded ? pal.statusWarn : pal.statusOk)
        : (cfg.clip.autoDetectGame ? pal.waveGame : pal.textMuted);
    wchar_t statusBuf[96]{};
    if (tel.pausedOccluded) std::swprintf(statusBuf, 96, L"Paused · occluded");
    else if (tel.capturing) std::swprintf(statusBuf, 96, L"Live · %up%d · %s", tel.encodeH, cfg.clip.fps, tel.codecLabel.c_str());
    else if (cfg.clip.autoDetectGame) std::swprintf(statusBuf, 96, L"Auto-detect armed");
    else std::swprintf(statusBuf, 96, L"Idle · no target");

    const D2D1_RECT_F badgeRc{px, y, pr - 36.0f, y + 26.0f};
    gfx_.drawRoundedRect(badgeRc, 7.0f, pal.bgWell, pal.borderSubtle, 1.0f);
    gfx_.setColor(dotCol);
    gfx_.dc()->FillEllipse(D2D1::Ellipse({badgeRc.left + 11.0f, y + 13.0f}, 3.5f, 3.5f), gfx_.brush());
    gfx_.drawText(statusBuf, {badgeRc.left + 21.0f, y, badgeRc.right - 8.0f, y + 26.0f}, 5,
                  tel.capturing ? pal.textPrimary : pal.textSecondary);
    if (widgets_.iconButton(921, {pr - 28.0f, y, pr, y + 26.0f}, IconKind::Refresh, false, BtnStyle::Secondary, true, 13.0f)) {
        res.refreshWindowsClicked = true;
    }

    // Row 2: active game / window picker with icons + None / Auto
    y += 38.0f;
    gfx_.drawText(L"CAPTURE TARGET", {px, y, pr, y + 14.0f}, 4, pal.textMuted);
    y += 18.0f;

    std::vector<DropItem> items;
    items.reserve(cachedWins_.size() + 2);
    items.push_back({L"None", L"Capture paused", L"OFF", nullptr, 0x5C5C66, false});
    items.push_back({L"Auto", L"Follows active game", L"AUTO", nullptr, 0x5B9DF9, false});

    int activeIdx = cfg.clip.autoDetectGame ? 1 : 0;
    for (size_t i = 0; i < cachedWins_.size(); ++i) {
        const auto& wn = cachedWins_[i];
        DropItem di{};
        di.label = wn.displayName.empty() ? theme::shortGameLabel(wn.exeName) : wn.displayName;
        di.sub = wn.exeName;
        di.badge = wn.likelyGame ? L"GAME" : (wn.pinned ? L"PIN" : L"");
        di.icon = icons_.getForWindow(gfx_.dc(), wn);
        di.brandRgb = wn.brandRgb;
        di.pinned = wn.pinned;
        items.push_back(std::move(di));
        if (!cfg.clip.autoDetectGame && (wn.selected || (tel.armed && tel.armedHwnd == wn.hwndValue))) {
            activeIdx = static_cast<int>(i + 2);
        }
    }

    if (widgets_.iconDropdown(100, {px, y, pr, y + 36.0f}, L"", items, activeIdx)) {
        if (activeIdx == 0) {
            cfg.clip.autoDetectGame = false;
            cfg.clip.onlySelectedWindows = true;
            engine.clearSelections();
        } else if (activeIdx == 1) {
            cfg.clip.autoDetectGame = true;
            cfg.clip.onlySelectedWindows = false;
            engine.clearSelections();
        } else {
            const size_t wIdx = static_cast<size_t>(activeIdx - 2);
            if (wIdx < cachedWins_.size()) {
                cfg.clip.autoDetectGame = false;
                cfg.clip.onlySelectedWindows = true;
                engine.selectOnlyWindow(cachedWins_[wIdx].hwndValue);
            }
        }
        res.configDirty = true;
    }

    // Row 3: 15s / 30s / 60s / 5m replay buffer pills
    y += 48.0f;
    gfx_.drawText(L"REPLAY BUFFER", {px, y, pr, y + 14.0f}, 4, pal.textMuted);
    y += 18.0f;
    int presetIdx = std::clamp(cfg.clip.durationPreset, 0, 3);
    if (cfg.clip.durationPreset == 4) {
        for (int i = 0; i < 4; ++i) {
            if (cfg.clip.durationSec == kReplayPresets[i]) { presetIdx = i; break; }
        }
    }
    if (widgets_.segmented(922, {px, y, pr, y + 30.0f}, {L"15s", L"30s", L"60s", L"5m"}, presetIdx)) {
        cfg.clip.durationPreset = presetIdx;
        cfg.clip.durationSec = kReplayPresets[std::clamp(presetIdx, 0, 3)];
        res.configDirty = true;
    }

    // Row 4: Capture settings link
    y += 40.0f;
    if (widgets_.button(923, {px, y, pr, y + 28.0f}, L"Capture settings →", BtnStyle::Ghost, true)) {
        rt.settingsCategory = 0;
        rt.targetPopoverOpen = false;
        if (inp && inp->openDropdownId == 100) inp->openDropdownId = 0;
        rt.activeTab = AppTab::Settings;
        rt.clipEditorOpen = false;
        rt.tabAnim = 0.0f;
        rt.motion.tabPane.snap(0.0f);
        rt.motion.tabPane.setTarget(1.0f, 0.16f, anim::Curve::EaseOutStrong, rt.motion.enabled());
    }
}

void UiController::drawSaveClipPopover(D2D1_RECT_F anchorRc, AppRuntime& rt, ClipLibrary& lib,
                                       ClipPlayer& player, trim::ClipExporter& exporter, const theme::Palette& pal) {
    const ClipRecord* rec = findClipByPath(lib, rt.selectedClipPath);
    if (!rec) rt.savePopoverOpen = false;
    const float open01 = rt.motion.stepSpring(rt.motion.savePopoverFade, rt.savePopoverOpen ? 1.0f : 0.0f, anim::presets::kDockFade);
    if (open01 <= 0.01f || !rec) return;

    const int audioTracks = std::max(rec->audioTracks, player.audioStreamCount());
    const bool showStems = (audioTracks >= 2);
    const float popW = 246.0f;
    const float popH = showStems ? 174.0f : 142.0f;
    UiInput* inp = widgets_.input();
    const float winW = inp ? inp->winW : 1280.0f;
    const float right = std::clamp(anchorRc.right, popW + 12.0f, winW - 12.0f);
    const D2D1_RECT_F popRc{right - popW, anchorRc.bottom + 8.0f, right, anchorRc.bottom + 8.0f + popH};

    if (rt.savePopoverOpen && inp && inp->pressed && !widgets_.hit(popRc) && !widgets_.hit(anchorRc)) {
        rt.savePopoverOpen = false;
    }

    const anim::ScopedTransform xform(gfx_.dc(), anim::popoverScaleMatrix(anchorRc, false, open01, 0.96f), open01 < 0.999f);
    gfx_.drawDropShadow(popRc, 12.0f, open01);
    gfx_.drawSurfaceCard(popRc, 12.0f, pal, true);

    const double dur = (player.isOpen() && player.currentPath() == rec->fullPath && player.durationSec() > 0.1)
        ? player.durationSec()
        : rec->durationSec;
    const bool trimmed = (rt.trimInNorm > 0.004f || rt.trimOutNorm < 0.996f);
    const double inS = trimmed ? std::clamp(static_cast<double>(rt.trimInNorm) * dur, 0.0, dur) : 0.0;
    const double outS = trimmed ? std::clamp(static_cast<double>(rt.trimOutNorm) * dur, inS, dur) : dur;
    const double spanS = std::max(0.1, outS - inS);

    const bool anySolo = rt.editorGameSolo || rt.editorMicSolo;
    trim::MixSettings mix{};
    mix.gameVol = rt.editorGameGain;
    mix.micVol = rt.editorMicGain;
    mix.gameMute = rt.editorGameMute || (anySolo && !rt.editorGameSolo);
    mix.micMute = rt.editorMicMute || (anySolo && !rt.editorMicSolo);
    mix.preserveStems = rt.preserveStemsOnMix;

    const float px = popRc.left + 14.0f;
    const float pr = popRc.right - 14.0f;
    float y = popRc.top + 12.0f;

    gfx_.drawText(trimmed ? L"Save cut clip to Clips?" : L"Save clip to Clips?",
                  {px, y, pr, y + 18.0f}, 2, pal.textPrimary);
    y += 20.0f;

    wchar_t subBuf[64]{};
    if (trimmed) {
        std::swprintf(subBuf, 64, L"%s – %s  ·  %.1fs",
                      theme::fmtDurationTenth(inS).c_str(),
                      theme::fmtDurationTenth(outS).c_str(), spanS);
    } else {
        std::swprintf(subBuf, 64, L"Full clip  ·  %.1fs", dur);
    }
    gfx_.drawText(subBuf, {px, y, pr, y + 16.0f}, 5, pal.textSecondary);
    y += 26.0f;

    const bool busy = exporter.isBusy();
    if (widgets_.button(930, {px, y, pr, y + 32.0f}, L"Add to Clips", BtnStyle::WhiteCta, !busy, L"", IconKind::Export)) {
        if (exporter.startMixedExport(rec->fullPath, inS, outS, mix, 0.0)) {
            rt.savePopoverOpen = false;
            rt.toast = {L"Saving to Clips...", 2.0f, 2.0f};
            rt.motion.toast.show(2.0f, rt.motion.enabled());
        }
    }
    y += 38.0f;

    if (widgets_.button(931, {px, y, pr, y + 30.0f}, L"Save 10 MB (Discord)", BtnStyle::Secondary, !busy)) {
        if (exporter.startMixedExport(rec->fullPath, inS, outS, mix, 9.2)) {
            rt.savePopoverOpen = false;
            rt.toast = {L"Compressing 10 MB clip...", 2.0f, 2.0f};
            rt.motion.toast.show(2.0f, rt.motion.enabled());
        }
    }
    if (showStems) {
        y += 36.0f;
        if (widgets_.button(932, {px, y, pr, y + 26.0f}, L"Export WAV stems", BtnStyle::Ghost, !busy)) {
            if (exporter.startStems(rec->fullPath, inS, trimmed ? outS : -1.0)) {
                rt.savePopoverOpen = false;
                rt.toast = {L"Exporting WAV stems...", 2.0f, 2.0f};
                rt.motion.toast.show(2.0f, rt.motion.enabled());
            }
        }
    }
}

FrameResult UiController::render(SceneBg& bg, AppSettings& cfg, AppRuntime& rt, UiInput& inp,
                                 bool dblClick, ClipEngine& engine, ClipLibrary& lib, ClipPlayer& player,
                                 trim::ClipExporter& exporter) {
    FrameResult res{};
    if (!gfx_.hasTarget() && !gfx_.bindTarget(bg.swapChain())) {
        res.deviceLost = true;
        return res;
    }

    if (rt.activeTab == AppTab::Settings && !micsRequestedForTab_) {
        scanMicsAsync();
        micsRequestedForTab_ = true;
    } else if (rt.activeTab != AppTab::Settings) {
        micsRequestedForTab_ = false;
    }

    const float sc = gfx_.dpiScale();
    const float w = static_cast<float>(bg.width()) / sc;
    const float h = static_cast<float>(bg.height()) / sc;
    inp.timeSec = static_cast<float>(rt.elapsedSec);
    inp.winW = w;
    inp.winH = h;
    const theme::Palette pal = theme::buildPalette(cfg.style);

    // Poll background clip exporter globally so saves always finish & refresh Library on any tab
    rt.exportingShare = exporter.isBusy();
    {
        std::wstring expMsg, savedPath;
        bool expRefresh = false;
        if (exporter.consumeResult(expMsg, expRefresh, &savedPath)) {
            rt.exportingShare = false;
            rt.toast = {expMsg, 2.6f, 2.6f};
            rt.motion.toast.show(2.6f, rt.motion.enabled());
            if (expRefresh) {
                rt.savedToastTimer = 2.4f;
                res.refreshClipsClicked = true;
                if (!savedPath.empty()) rt.pendingSelectSavedClip = savedPath;
            }
        }
    }

    // Tick spring & bezier motion, meters, peak holds, and saved CTA toast timer
    rt.motion.beginFrame(inp.dt, cfg.style.smoothAnims, anim::osAllowsAnimations());
    if (rt.savedToastTimer > 0.0f) rt.savedToastTimer = std::max(0.0f, rt.savedToastTimer - inp.dt);
    rt.motion.stepMeter(rt.motion.gameMeter, rt.engine.gameAudioPeak);
    rt.motion.stepMeter(rt.motion.micMeter, rt.engine.micAudioPeak);
    const float peakDecay = 0.55f * inp.dt;
    rt.gamePeakHold = (rt.engine.gameAudioPeak >= rt.gamePeakHold) ? rt.engine.gameAudioPeak : std::max(0.0f, rt.gamePeakHold - peakDecay);
    rt.micPeakHold = (rt.engine.micAudioPeak >= rt.micPeakHold) ? rt.engine.micAudioPeak : std::max(0.0f, rt.micPeakHold - peakDecay);

    gfx_.beginDraw();
    if (!gfx_.dc()) {
        res.deviceLost = true;
        return res;
    }

    widgets_.beginFrame(&gfx_, &pal, &cfg.style, &inp, &rt.motion);
    icons_.beginFrame();
    lib.beginUiFrame();

    if (const uint64_t wg = engine.windowsGeneration(); wg != seenWinsGen_) {
        cachedWins_ = engine.windowsSnapshot();
        seenWinsGen_ = wg;
    }

    if (const ClipRecord* activeRec = findClipByPath(lib, rt.selectedClipPath)) {
        thumbStrip_.setActiveClip(activeRec->fullPath, activeRec->durationSec);
    }

    if (rt.playerFullscreen) {
        gfx_.drawRoundedRect({0.0f, 0.0f, w, h}, 0.0f, pal.bgFullscreen, {0, 0, 0, 0}, 0.0f);
        renderClipFullscreen(widgets_, gfx_, pal, {0.0f, 0.0f, w, h}, rt, dblClick, lib, player, thumbStrip_, exporter, res);
    } else {
        const float topH = theme::kMetrics.topBarH;
        const D2D1_RECT_F barRc{0.0f, 0.0f, w, topH};
        gfx_.drawRoundedRect({0.0f, 0.0f, w, h}, 0.0f, pal.bgChrome, {0, 0, 0, 0}, 0.0f);

        const float padX = theme::kMetrics.stagePadX;
        const float padB = theme::kMetrics.stagePadBottom;
        const float fadeDy = (1.0f - rt.motion.tabPane.value) * 6.0f;
        const D2D1_RECT_F pane{padX, topH + fadeDy, w - padX, h - padB + fadeDy};

        // Block click-through into pane while either top-bar popover is open
        const bool savedPressed = inp.pressed;
        const bool savedReleased = inp.released;
        const bool blockPaneClick = rt.targetPopoverOpen || rt.savePopoverOpen;
        const bool paneDbl = blockPaneClick ? false : dblClick;
        if (blockPaneClick) {
            inp.pressed = false;
            inp.released = false;
        }

        if (rt.activeTab == AppTab::Library) {
            renderClipsView(widgets_, gfx_, pal, pane, cfg, rt, paneDbl, lib, player, thumbStrip_, exporter, res);
        } else if (rt.activeTab == AppTab::Editor) {
            renderClipEditorView(widgets_, gfx_, pal, pane, cfg, rt, paneDbl, lib, player, waveforms_, thumbStrip_, exporter, res);
        } else {
            std::vector<MicDevice> mics;
            {
                std::lock_guard<std::mutex> lk(micMtx_);
                mics = micDevices_;
            }
            renderSetupView(widgets_, gfx_, icons_, pal, pane, cfg, rt, engine, cachedWins_, mics,
                            !rt.targetPopoverOpen && inp.openDropdownId == 600, res);
        }

        if (blockPaneClick) {
            inp.pressed = savedPressed;
            inp.released = savedReleased;
        }

        rt.selectedWinDrop = inp.openDropdownId;
        const AppTab tabBeforePop = rt.activeTab;
        drawTopBar(barRc, cfg, rt, engine, lib, player, exporter, pal, res);
        drawQuickTargetPopover(centerTitleRect(barRc), cfg, rt, engine, pal, res);
        drawSaveClipPopover({w - 234.0f, 8.0f, w - 126.0f, 40.0f}, rt, lib, player, exporter, pal);
        if (tabBeforePop != AppTab::Settings && rt.activeTab == AppTab::Settings && player.isOpen()) {
            player.setPlaying(false);
        }

        // Win10 only: stroke 1px outer rounded border (Win11 uses native DWM rounded corners + border color)
        if (!rt.isWin11 && !rt.windowMaximized) {
            gfx_.drawRoundedRect({0.5f, 0.5f, w - 0.5f, h - 0.5f}, theme::kMetrics.windowRadius, {0, 0, 0, 0}, pal.borderDefault, 1.0f);
        }
    }

    widgets_.endPopups();
    widgets_.toast({0.0f, rt.playerFullscreen ? 12.0f : (theme::kMetrics.topBarH + 4.0f), w, h}, rt.toast);
    if (!gfx_.endDraw()) {
        res.deviceLost = true;
    }

    rt.motion.pruneStaleWidgets();
    res.anyAnimating = widgets_.hasActiveAnims() ||
                       rt.motion.needsAnimationFrame(false, exporter.isBusy()) ||
                       rt.savedToastTimer > 0.001f ||
                       rt.tabAnim < 0.999f ||
                       rt.clipPulse > 0.005f;
    return res;
}

} // namespace snapback
