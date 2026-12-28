// widgets.cpp — C++20, Windows Direct2D. Matte obsidian nav, sliders, frosted media scrubber, multi-track waveform editor.
#include "widgets.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace snapback {
namespace {

float estTextWidth(const std::wstring& s, float avgCharW) {
    float w = 0.0f;
    for (wchar_t ch : s) {
        if (ch == L'i' || ch == L'l' || ch == L'!' || ch == L'.' || ch == L':' || ch == L' ') w += avgCharW * 0.52f;
        else if (ch == L'm' || ch == L'w' || ch == L'M' || ch == L'W') w += avgCharW * 1.28f;
        else w += avgCharW;
    }
    return w;
}

float chooseRulerStepSec(double durSec, float laneW) {
    static constexpr float kSteps[] = {0.5f, 1.0f, 2.0f, 5.0f, 10.0f, 15.0f, 30.0f, 60.0f, 120.0f, 300.0f};
    if (durSec <= 0.01 || laneW <= 1.0f) return 5.0f;
    for (float st : kSteps) {
        if ((st / static_cast<float>(durSec)) * laneW >= 64.0f) return st;
    }
    return 600.0f;
}

float stepMotionSpring(anim::UiMotion* motion, anim::SpringFloat& sf, float target,
                       const anim::SpringSpec& sp, bool* outMoved) {
    (void)outMoved;
    return motion->stepSpring(sf, target, sp);
}

void drawTrimBracket(GfxD2D* gfx, float hx, float topY, float botY, float halfW, bool isLeft, bool active, Rgba bgBase) {
    const D2D1_RECT_F body{hx - halfW, topY, hx + halfW, botY};
    const Rgba fill = active ? Rgba{1.0f, 1.0f, 1.0f, 1.0f} : Rgba{0.945f, 0.945f, 0.960f, 0.96f};
    gfx->drawRoundedRect(body, 2.5f, fill, theme::withAlpha(bgBase, 0.75f), 0.9f);
    const float capLen = 6.0f;
    gfx->setColor(fill);
    const D2D1_RECT_F topCap{
        isLeft ? hx : hx - capLen, topY,
        isLeft ? hx + capLen : hx, topY + 2.5f
    };
    const D2D1_RECT_F botCap{
        isLeft ? hx : hx - capLen, botY - 2.5f,
        isLeft ? hx + capLen : hx, botY
    };
    gfx->dc()->FillRectangle(topCap, gfx->brush());
    gfx->dc()->FillRectangle(botCap, gfx->brush());
    const float cy = (topY + botY) * 0.5f;
    const float gripH = std::min(12.0f, (botY - topY) * 0.24f);
    gfx->setColor(theme::withAlpha(bgBase, active ? 0.80f : 0.55f));
    gfx->dc()->DrawLine({hx, cy - gripH}, {hx, cy + gripH}, gfx->brush(), 1.15f);
}

void drawWaveformTrackBars(GfxD2D* gfx, const WaveformTrack& track, D2D1_RECT_F well,
                           float gain, bool audible, float trimIn, float trimOut,
                           Rgba trackCol, Rgba mutedCol, Rgba clipCol) {
    const float wellW = std::max(1.0f, well.right - well.left - 4.0f);
    const float wellH = std::max(4.0f, well.bottom - well.top - 6.0f);
    const float cy = (well.top + well.bottom) * 0.5f;
    const float maxHalf = wellH * 0.5f;
    const float startX = well.left + 2.0f;

    constexpr float kStride = 3.0f;
    constexpr float kBarW = 2.0f;
    const int numBars = std::clamp(static_cast<int>(std::floor(wellW / kStride)), 16, static_cast<int>(WaveformTrack::kBins));
    const float actualStride = wellW / static_cast<float>(numBars);
    const int totalBins = static_cast<int>(WaveformTrack::kBins);

    for (int i = 0; i < numBars; ++i) {
        const float u0 = static_cast<float>(i) / static_cast<float>(numBars);
        const float u1 = static_cast<float>(i + 1) / static_cast<float>(numBars);
        const float uMid = 0.5f * (u0 + u1);
        const int b0 = std::clamp(static_cast<int>(std::floor(u0 * totalBins)), 0, totalBins - 1);
        const int b1 = std::clamp(static_cast<int>(std::ceil(u1 * totalBins)), b0 + 1, totalBins);

        float pk = 0.0f;
        float rmsSum = 0.0f;
        for (int b = b0; b < b1; ++b) {
            const size_t idx = static_cast<size_t>(b);
            if (track.peak[idx] > pk) pk = track.peak[idx];
            rmsSum += track.rms[idx];
        }
        const float rms = rmsSum / static_cast<float>(std::max(1, b1 - b0));
        const float scaledPk = pk * gain;
        const float scaledRms = rms * gain;
        const bool inTrim = (uMid >= trimIn && uMid <= trimOut);
        const bool clipping = audible && (scaledPk > 1.0f);

        const float pkH = std::clamp(scaledPk, 0.0f, 1.0f) * maxHalf;
        const float rmsH = std::clamp(scaledRms, 0.0f, 1.0f) * maxHalf;
        const float drawPkH = std::max(1.0f, pkH);
        const float bx = gfx->snapPx(startX + static_cast<float>(i) * actualStride);
        const D2D1_RECT_F pkRc{bx, cy - drawPkH, bx + kBarW, cy + drawPkH};

        const float dimMul = inTrim ? 1.0f : 0.28f;
        const Rgba baseCol = audible ? trackCol : mutedCol;

        gfx->setColor(theme::withAlpha(baseCol, (audible ? 0.38f : 0.34f) * dimMul));
        gfx->dc()->FillRectangle(pkRc, gfx->brush());

        if (rmsH > 0.75f) {
            const D2D1_RECT_F rmsRc{bx, cy - rmsH, bx + kBarW, cy + rmsH};
            gfx->setColor(theme::withAlpha(baseCol, (audible ? 0.90f : 0.62f) * dimMul));
            gfx->dc()->FillRectangle(rmsRc, gfx->brush());
        }

        if (clipping) {
            const float tipH = std::min(2.6f, drawPkH);
            gfx->setColor(theme::withAlpha(clipCol, inTrim ? 0.95f : 0.38f));
            gfx->dc()->FillRectangle({bx, cy - drawPkH, bx + kBarW, cy - drawPkH + tipH}, gfx->brush());
            gfx->dc()->FillRectangle({bx, cy + drawPkH - tipH, bx + kBarW, cy + drawPkH}, gfx->brush());
        }
    }
}

void drawLoadingBars(GfxD2D* gfx, D2D1_RECT_F well, float timeSec, Rgba baseCol) {
    const float wellW = std::max(1.0f, well.right - well.left - 8.0f);
    const float cy = (well.top + well.bottom) * 0.5f;
    const float startX = well.left + 4.0f;
    const int bars = std::clamp(static_cast<int>(wellW / 5.0f), 12, 160);
    const float stride = wellW / static_cast<float>(bars);
    const float phase = std::fmod(std::max(0.0f, timeSec) * 0.75f, 1.0f);

    for (int i = 0; i < bars; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(bars);
        const float dist = std::abs(u - phase);
        const float wave = std::exp(-dist * dist * 42.0f);
        const float hh = 2.0f + 4.0f * (0.25f + 0.75f * wave) * (0.6f + 0.4f * std::sin(u * 31.4f));
        const float bx = gfx->snapPx(startX + static_cast<float>(i) * stride);
        gfx->setColor(theme::withAlpha(baseCol, 0.14f + 0.24f * wave));
        gfx->dc()->FillRectangle({bx, cy - hh, bx + 2.0f, cy + hh}, gfx->brush());
    }
}

} // namespace

void UiWidgets::beginFrame(GfxD2D* gfx, const theme::Palette* pal, const StyleConfig* style,
                           UiInput* inp, anim::UiMotion* motion) {
    gfx_ = gfx;
    pal_ = pal;
    style_ = style;
    in_ = inp;
    motion_ = motion;
    anyAnimMoved_ = false;
    if (in_) in_->cursor = CursorKind::Arrow;
    popupDropId_ = 0;
}

WidgetAnim& UiWidgets::anim(int id, float initVal) {
    return anims_.try_emplace(id, WidgetAnim{0.f, initVal, 0.f, 0.f}).first->second;
}

float UiWidgets::step(float cur, float target, float speed) {
    if (!in_ || !style_) return target;
    return theme::springStep(cur, target, speed, in_->dt, style_->smoothAnims, &anyAnimMoved_);
}

bool UiWidgets::hit(D2D1_RECT_F rc) const {
    if (!in_) return false;
    return in_->mx >= rc.left && in_->mx <= rc.right && in_->my >= rc.top && in_->my <= rc.bottom;
}

bool UiWidgets::clicked(D2D1_RECT_F rc) const {
    return in_ && in_->pressed && in_->openDropdownId == 0 && hit(rc);
}

bool UiWidgets::navRailItem(int id, D2D1_RECT_F rc, IconKind icon, const std::wstring& label,
                            int badgeCount, bool selected, bool compact) {
    if (!gfx_ || !gfx_->dc() || !pal_ || !in_) return false;
    const bool hov = noModal() && hit(rc);
    if (hov) in_->cursor = CursorKind::Hand;
    if (hov && in_->pressed) in_->activeId = id;
    const bool isPress = (in_->activeId == id && in_->down && hov);
    const bool fire = (in_->activeId == id && in_->released && hov);

    float hv = 0.f, val = 0.f, pr = 0.f;
    if (motion_) {
        auto& wm = motion_->widget(id, selected ? 1.f : 0.f);
        hv = stepMotionSpring(motion_, wm.hover, hov ? 1.f : 0.f, anim::presets::kHover, &anyAnimMoved_);
        val = stepMotionSpring(motion_, wm.value, selected ? 1.f : 0.f, anim::presets::kTabIndex, &anyAnimMoved_);
        pr = stepMotionSpring(motion_, wm.press, isPress ? 1.f : 0.f, anim::presets::kPress, &anyAnimMoved_);
    } else {
        auto& a = anim(id, selected ? 1.f : 0.f);
        hv = a.hover = step(a.hover, hov ? 1.f : 0.f, 26.f);
        val = a.value = step(a.value, selected ? 1.f : 0.f, 24.f);
        pr = a.press = step(a.press, isPress ? 1.f : 0.f, 44.f);
    }

    const anim::ScopedTransform xform(gfx_->dc(), anim::pressScaleMatrix(rc, pr, 0.97f), pr > 0.004f);

    const Rgba bgSel = theme::lerpColor({0, 0, 0, 0}, pal_->bgActivePill, val);
    const Rgba bgHov = selected ? bgSel : theme::lerpColor({0, 0, 0, 0}, pal_->bgGhostHover, hv);
    const Rgba bg = (val > 0.01f) ? theme::lerpColor(bgHov, pal_->bgActivePill, val) : bgHov;
    const Rgba brd = theme::withAlpha(pal_->borderDefault, val);
    gfx_->drawRoundedRect(rc, 8.0f, bg, brd, 1.0f);

    const float cy = (rc.top + rc.bottom) * 0.5f;
    if (val > 0.05f) {
        const float hh = 6.5f * val;
        gfx_->drawRoundedRect({rc.left + 4.5f, cy - hh, rc.left + 6.7f, cy + hh}, 1.1f,
                              theme::withAlpha(pal_->textPrimary, val), {0, 0, 0, 0}, 0.f);
    }

    const float ix = compact ? (rc.left + rc.right) * 0.5f : (rc.left + 21.f);
    const Rgba fg = theme::lerpColor(pal_->textSecondary, pal_->textPrimary, std::max(val, hv));
    gfx_->drawIcon(icon, {ix - 8.f, cy - 8.f, ix + 8.f, cy + 8.f}, fg, 15.0f);

    if (!compact) {
        gfx_->drawText(label, {rc.left + 38.f, rc.top, rc.right - (badgeCount > 0 ? 38.f : 10.f), rc.bottom}, 2, fg);
        if (badgeCount > 0) {
            const D2D1_RECT_F br{rc.right - 34.f, cy - 8.5f, rc.right - 8.f, cy + 8.5f};
            gfx_->drawRoundedRect(br, 5.f, selected ? pal_->bgWell : pal_->bgSurface, pal_->borderSubtle, 1.0f);
            gfx_->drawText(std::to_wstring(badgeCount), br, 6, selected ? pal_->textPrimary : pal_->textSecondary,
                           DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }
    return fire;
}

bool UiWidgets::topNavPill(int id, D2D1_RECT_F rc, IconKind icon, const std::wstring& label, bool selected) {
    if (!gfx_ || !gfx_->dc() || !pal_ || !in_) return false;
    const bool hov = noModal() && hit(rc);
    if (hov) in_->cursor = CursorKind::Hand;
    if (hov && in_->pressed) in_->activeId = id;
    const bool isPress = (in_->activeId == id && in_->down && hov);
    const bool fire = (in_->activeId == id && in_->released && hov);

    float hv = 0.f, selT = 0.f, pr = 0.f;
    if (motion_) {
        auto& wm = motion_->widget(id, selected ? 1.f : 0.f);
        hv = stepMotionSpring(motion_, wm.hover, hov ? 1.f : 0.f, anim::presets::kHover, &anyAnimMoved_);
        selT = stepMotionSpring(motion_, wm.value, selected ? 1.f : 0.f, anim::presets::kTabIndex, &anyAnimMoved_);
        pr = stepMotionSpring(motion_, wm.press, isPress ? 1.f : 0.f, anim::presets::kPress, &anyAnimMoved_);
    } else {
        auto& a = anim(id, selected ? 1.f : 0.f);
        hv = a.hover = step(a.hover, hov ? 1.f : 0.f, 28.f);
        selT = a.value = step(a.value, selected ? 1.f : 0.f, 26.f);
        pr = a.press = step(a.press, isPress ? 1.f : 0.f, 48.f);
    }

    const anim::ScopedTransform xform(gfx_->dc(), anim::pressScaleMatrix(rc, pr, 0.97f), pr > 0.004f);

    const float rad = theme::kMetrics.navTabRadius;
    const Rgba hovBg = theme::lerpColor({0, 0, 0, 0}, pal_->bgGhostHover, hv);
    const Rgba fill = theme::lerpColor(hovBg, pal_->bgActivePill, selT);
    const Rgba brd = theme::withAlpha(pal_->borderDefault, selT);
    if (fill.a > 0.003f || brd.a > 0.003f) {
        gfx_->drawRoundedRect(rc, rad, fill, brd, 1.0f);
    }
    if (selT > 0.05f) {
        const float cx = (rc.left + rc.right) * 0.5f;
        const float halfW = 8.0f * selT;
        const float barBottom = gfx_->snapPx(rc.bottom - 3.0f);
        const D2D1_RECT_F indRc{cx - halfW, barBottom - 2.0f, cx + halfW, barBottom};
        gfx_->drawRoundedRect(indRc, 1.0f, theme::withAlpha(pal_->brandAccent, selT), {0, 0, 0, 0}, 0.f);
    }

    const Rgba fg = theme::lerpColor(pal_->textSecondary, pal_->textPrimary, std::max(selT, hv));
    const float cy = (rc.top + rc.bottom) * 0.5f;
    const bool hasIcon = (icon != IconKind::Count);
    if (hasIcon) {
        const float iconW = 15.0f;
        const float gap = 6.5f;
        const float txtW = estTextWidth(label, 6.7f);
        const float totalW = iconW + gap + txtW;
        const float startX = std::max(rc.left + 10.f, (rc.left + rc.right - totalW) * 0.5f);
        gfx_->drawIcon(icon, {startX, cy - 8.f, startX + iconW, cy + 8.f}, fg, 15.0f);
        gfx_->drawText(label, {startX + iconW + gap, rc.top, rc.right - 8.f, rc.bottom}, 2, fg);
    } else {
        gfx_->drawText(label, {rc.left + 8.f, rc.top, rc.right - 8.f, rc.bottom}, 2, fg, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    return fire;
}

bool UiWidgets::segmented(int id, D2D1_RECT_F rc, const std::vector<std::wstring>& labels, int& activeIdx) {
    if (!gfx_ || !gfx_->dc() || !pal_ || !in_ || labels.empty()) return false;
    bool changed = false;
    gfx_->drawRoundedRect(rc, 8.0f, pal_->bgWell, pal_->borderSubtle, 1.0f);

    const int count = static_cast<int>(labels.size());
    activeIdx = std::clamp(activeIdx, 0, count - 1);
    const float segW = (rc.right - rc.left - 4.0f) / static_cast<float>(count);

    float idxAnim = static_cast<float>(activeIdx);
    if (motion_) {
        auto& wm = motion_->widget(id, static_cast<float>(activeIdx));
        idxAnim = stepMotionSpring(motion_, wm.value, static_cast<float>(activeIdx), anim::presets::kTabIndex, &anyAnimMoved_);
    } else {
        auto& a = anim(id, static_cast<float>(activeIdx));
        idxAnim = a.value = step(a.value, static_cast<float>(activeIdx), 28.f);
    }

    const float ax = rc.left + 2.0f + idxAnim * segW;
    const D2D1_RECT_F thumb{ax, rc.top + 2.0f, ax + segW, rc.bottom - 2.0f};
    gfx_->drawRoundedRect(thumb, 6.0f, pal_->bgActivePill, pal_->borderDefault, 1.0f);

    for (int i = 0; i < count; ++i) {
        const D2D1_RECT_F sr{rc.left + 2.0f + i * segW, rc.top + 2.0f, rc.left + 2.0f + (i + 1) * segW, rc.bottom - 2.0f};
        const bool sel = (i == activeIdx);
        const bool sh = noModal() && hit(sr);
        const int sid = id * 16 + i + 1;
        if (sh) in_->cursor = CursorKind::Hand;
        if (sh && in_->pressed) in_->activeId = sid;
        if (!sel && sh) gfx_->drawRoundedRect(sr, 6.0f, pal_->bgGhostHover, {0, 0, 0, 0}, 0.f);
        const Rgba fg = (sel || sh) ? pal_->textPrimary : pal_->textSecondary;
        gfx_->drawText(labels[static_cast<size_t>(i)], sr, 2, fg, DWRITE_TEXT_ALIGNMENT_CENTER);
        if (sh && in_->released && in_->activeId == sid && !sel) {
            activeIdx = i;
            changed = true;
        }
    }
    return changed;
}

bool UiWidgets::colorSwatches(int id, D2D1_RECT_F rc, int& activeIdx, bool& useCustom) {
    if (!gfx_ || !gfx_->dc() || !pal_ || !in_) return false;
    bool changed = false;
    const float cy = (rc.top + rc.bottom) * 0.5f;
    const float spacing = 30.0f;
    for (int i = 0; i < static_cast<int>(theme::kAccents.size()); ++i) {
        const float cx = rc.left + 12.0f + static_cast<float>(i) * spacing;
        const bool sel = (!useCustom && activeIdx == i);
        const Rgba col = theme::kAccents[static_cast<size_t>(i)].color;
        const D2D1_RECT_F box{cx - 11.0f, cy - 11.0f, cx + 11.0f, cy + 11.0f};
        const bool hov = noModal() && hit(box);
        const int sid = id * 16 + i + 1;
        if (hov) in_->cursor = CursorKind::Hand;
        if (hov && in_->pressed) in_->activeId = sid;
        if (sel || hov) {
            gfx_->setColor(sel ? pal_->textPrimary : pal_->borderStrong);
            gfx_->dc()->DrawEllipse(D2D1::Ellipse({cx, cy}, 10.5f, 10.5f), gfx_->brush(), sel ? 1.5f : 1.0f);
        }
        gfx_->setColor(col);
        gfx_->dc()->FillEllipse(D2D1::Ellipse({cx, cy}, 7.2f, 7.2f), gfx_->brush());
        if (hov && in_->released && in_->activeId == sid) {
            activeIdx = i;
            useCustom = false;
            changed = true;
        }
    }
    return changed;
}

bool UiWidgets::slider(int id, D2D1_RECT_F rc, const std::wstring& label, float& val, float minV, float maxV,
                       const wchar_t* unitSuffix, bool enabled) {
    if (!gfx_ || !gfx_->dc() || !pal_ || !in_) return false;
    bool changed = false;
    const float alpha = enabled ? 1.0f : 0.42f;
    gfx_->drawText(label, {rc.left, rc.top, rc.right - 78.f, rc.top + 18.f}, 3, theme::withAlpha(pal_->textSecondary, alpha));

    wchar_t buf[32]{};
    std::swprintf(buf, 32, (maxV - minV <= 2.5f) ? L"%.2f%s" : L"%.0f%s", val, unitSuffix ? unitSuffix : L"");
    const bool dragging = (in_->activeId == id && in_->down);
    const D2D1_RECT_F pill{rc.right - 72.f, rc.top, rc.right, rc.top + 18.f};
    gfx_->drawRoundedRect(pill, 5.f, pal_->bgWell, dragging ? pal_->borderStrong : pal_->borderSubtle, 1.0f);
    gfx_->drawText(buf, pill, 5, theme::withAlpha(pal_->textPrimary, alpha), DWRITE_TEXT_ALIGNMENT_CENTER);

    const float ty = rc.top + 31.f, lx = rc.left + 7.f, rx = rc.right - 7.f, span = std::max(1.f, rx - lx);
    const bool hov = enabled && noModal() && hit({rc.left - 4.f, ty - 10.f, rc.right + 4.f, ty + 10.f});
    if (hov || dragging) in_->cursor = CursorKind::SizeWE;
    if (hov && in_->pressed) in_->activeId = id;
    if (enabled && ((in_->activeId == id && in_->down) || (hov && in_->pressed))) {
        const float n = std::clamp((in_->mx - lx) / span, 0.f, 1.f);
        const float nv = minV + n * (maxV - minV);
        if (std::abs(nv - val) > 1e-4f) { val = nv; changed = true; }
    }

    const float norm = std::clamp((val - minV) / std::max(1e-4f, maxV - minV), 0.f, 1.f);
    float kr = 5.5f;
    if (motion_) {
        auto& wm = motion_->widget(id, 0.f, 5.5f);
        kr = stepMotionSpring(motion_, wm.radius, (hov || dragging) ? 7.0f : 5.5f, anim::presets::kThumbRadius, &anyAnimMoved_);
    } else {
        auto& a = anim(id, 0.f);
        a.hover = step(a.hover, (hov || dragging) ? 1.f : 0.f, 26.f);
        kr = 5.5f + 1.5f * a.hover;
    }

    const float kx = lx + span * norm;
    gfx_->drawRoundedRect({lx, ty - 2.f, rx, ty + 2.f}, 2.f, pal_->bgWell, pal_->borderSubtle, 1.0f);
    if (kx > lx + 1.f) {
        gfx_->drawRoundedRect({lx, ty - 2.f, kx, ty + 2.f}, 2.f, theme::withAlpha(pal_->accent, alpha), {0, 0, 0, 0}, 0.f);
    }
    gfx_->setColor(theme::withAlpha(pal_->textPrimary, alpha));
    gfx_->dc()->FillEllipse(D2D1::Ellipse({kx, ty}, kr, kr), gfx_->brush());
    gfx_->setColor(theme::withAlpha(pal_->bgBase, alpha));
    gfx_->dc()->DrawEllipse(D2D1::Ellipse({kx, ty}, kr, kr), gfx_->brush(), 1.2f);
    return changed;
}

bool UiWidgets::miniSlider(int id, D2D1_RECT_F rc, float& val, float minV, float maxV, bool whiteStyle) {
    if (!gfx_ || !gfx_->dc() || !pal_ || !in_) return false;
    bool changed = false;
    const float lx = rc.left + 5.f, rx = rc.right - 5.f, span = std::max(1.f, rx - lx), cy = (rc.top + rc.bottom) * 0.5f;
    const bool hov = noModal() && hit({rc.left - 4.f, rc.top - 4.f, rc.right + 4.f, rc.bottom + 4.f});
    const bool drag = (in_->activeId == id && in_->down);
    if (hov || drag) in_->cursor = CursorKind::SizeWE;
    if (hov && in_->pressed) in_->activeId = id;
    if ((in_->activeId == id && in_->down) || (hov && in_->pressed)) {
        const float n = std::clamp((in_->mx - lx) / span, 0.f, 1.f);
        const float nv = minV + n * (maxV - minV);
        if (std::abs(nv - val) > 1e-4f) { val = nv; changed = true; }
    }

    const float n = std::clamp((val - minV) / std::max(1e-4f, maxV - minV), 0.f, 1.f);
    const float restR = whiteStyle ? 5.0f : 4.5f;
    const float hotR = whiteStyle ? 6.2f : 5.8f;
    float kr = restR;
    if (motion_) {
        auto& wm = motion_->widget(id, 0.f, restR);
        kr = stepMotionSpring(motion_, wm.radius, (hov || drag) ? hotR : restR, anim::presets::kThumbRadius, &anyAnimMoved_);
    } else {
        auto& a = anim(id, 0.f);
        a.hover = step(a.hover, (hov || drag) ? 1.f : 0.f, 28.f);
        kr = restR + (hotR - restR) * a.hover;
    }

    const float kx = lx + span * n;
    const float hh = 1.75f;
    if (whiteStyle) {
        gfx_->drawRoundedRect({lx, cy - hh, rx, cy + hh}, hh, pal_->scrubTrack, {0, 0, 0, 0}, 0.f);
        if (kx > lx + 0.5f) {
            gfx_->drawRoundedRect({lx, cy - hh, kx, cy + hh}, hh, pal_->scrubFill, {0, 0, 0, 0}, 0.f);
        }
        gfx_->setColor(pal_->scrubKnob);
        gfx_->dc()->FillEllipse(D2D1::Ellipse({kx, cy}, kr, kr), gfx_->brush());
    } else {
        gfx_->drawRoundedRect({lx, cy - hh, rx, cy + hh}, hh, pal_->bgChrome, pal_->borderSubtle, 0.9f);
        if (kx > lx + 0.5f) {
            gfx_->drawRoundedRect({lx, cy - hh, kx, cy + hh}, hh, pal_->accent, {0, 0, 0, 0}, 0.f);
        }
        gfx_->setColor(pal_->textPrimary);
        gfx_->dc()->FillEllipse(D2D1::Ellipse({kx, cy}, kr, kr), gfx_->brush());
    }
    return changed;
}

bool UiWidgets::scrollbar(int id, D2D1_RECT_F trackRc, float contentH, float viewH, float& scrollY) {
    if (!gfx_ || !gfx_->dc() || !pal_ || !in_) return false;
    const float maxSc = std::max(0.f, contentH - viewH);
    if (maxSc <= 1.f) { scrollY = 0.f; return false; }
    scrollY = std::clamp(scrollY, 0.f, maxSc);
    const float trackH = std::max(1.f, trackRc.bottom - trackRc.top);
    const float thumbH = std::max(28.f, trackH * (viewH / contentH));
    const float travel = std::max(1.f, trackH - thumbH);
    const float thumbY = trackRc.top + travel * (scrollY / maxSc);
    const D2D1_RECT_F thumb{trackRc.left + 1.f, thumbY, trackRc.right - 1.f, thumbY + thumbH};

    const bool hov = noModal() && hit({trackRc.left - 3.f, trackRc.top, trackRc.right + 3.f, trackRc.bottom});
    if (hov || in_->activeId == id) in_->cursor = CursorKind::Hand;
    if (hov && in_->pressed) in_->activeId = id;
    bool changed = false;
    if (in_->activeId == id && in_->down) {
        const float norm = std::clamp((in_->my - trackRc.top - thumbH * 0.5f) / travel, 0.f, 1.f);
        const float ns = norm * maxSc;
        if (std::abs(ns - scrollY) > 0.5f) { scrollY = ns; changed = true; }
    }
    const float a = (in_->activeId == id) ? 0.68f : (hov ? 0.48f : 0.30f);
    gfx_->drawRoundedRect(thumb, 3.f, {1.f, 1.f, 1.f, a}, {0, 0, 0, 0}, 0.f);
    return changed;
}

ScrubResult UiWidgets::mediaScrubber(int id, D2D1_RECT_F rc, double posSec, double durSec,
                                     const std::vector<float>& momentPeaks, float alpha) {
    ScrubResult res{};
    if (!gfx_ || !gfx_->dc() || !pal_ || !in_ || alpha <= 0.004f) return res;

    const float w = std::max(1.f, rc.right - rc.left);
    const float cy = (rc.top + rc.bottom) * 0.5f;
    const bool hov = noModal() && hit({rc.left - 6.f, rc.top - 5.f, rc.right + 6.f, rc.bottom + 5.f});
    const bool isActive = (in_->activeId == id);
    if (hov || isActive) in_->cursor = CursorKind::SizeWE;

    const float hoverNorm = std::clamp((in_->mx - rc.left) / w, 0.f, 1.f);
    res.hovering = hov || (isActive && in_->down);
    res.hoverNorm = hoverNorm;
    res.hoverX = rc.left + w * hoverNorm;

    if (hov && in_->pressed) {
        in_->activeId = id;
        res.dragStarted = true;
        if (durSec > 0.01) {
            res.seekChanged = true;
            res.seekSec = static_cast<double>(hoverNorm) * durSec;
        }
    } else if (isActive && in_->down && durSec > 0.01) {
        res.seekChanged = true;
        res.seekSec = static_cast<double>(hoverNorm) * durSec;
    }
    if (isActive && in_->released) {
        res.dragEnded = true;
        if (durSec > 0.01) {
            res.seekChanged = true;
            res.seekSec = static_cast<double>(hoverNorm) * durSec;
        }
    }

    const bool dragging = (in_->activeId == id && in_->down);
    float hv = 0.f;
    float knobR = 5.5f;
    if (motion_) {
        auto& wm = motion_->widget(id, 0.f, 5.5f);
        hv = stepMotionSpring(motion_, wm.hover, (hov || dragging) ? 1.f : 0.f, anim::presets::kHover, &anyAnimMoved_);
        knobR = stepMotionSpring(motion_, wm.radius, (hov || dragging) ? 7.0f : 5.5f, anim::presets::kThumbRadius, &anyAnimMoved_);
    } else {
        auto& a = anim(id, 0.f);
        hv = a.hover = step(a.hover, (hov || dragging) ? 1.f : 0.f, 28.f);
        knobR = 5.5f + 1.5f * hv;
    }

    const float hh = 1.75f + 0.75f * hv; // 3.5px rest -> 5.0px hover/drag
    const float prog = dragging
        ? hoverNorm
        : ((durSec > 0.01) ? std::clamp(static_cast<float>(posSec / durSec), 0.f, 1.f) : 0.f);
    const float curX = rc.left + w * prog;

    // Base track
    gfx_->drawRoundedRect({rc.left, cy - hh, rc.right, cy + hh}, hh,
                          theme::withAlpha(pal_->scrubTrack, pal_->scrubTrack.a * alpha), {0, 0, 0, 0}, 0.f);

    // Hover preview fill
    if (hov && !dragging && durSec > 0.01 && hoverNorm > prog) {
        gfx_->drawRoundedRect({rc.left, cy - hh, rc.left + w * hoverNorm, cy + hh}, hh,
                              theme::withAlpha(pal_->scrubHover, pal_->scrubHover.a * alpha), {0, 0, 0, 0}, 0.f);
    }

    // Played scrubber fill blended subtly from Snapback brand accent toward crisp white
    if (curX > rc.left + 0.5f) {
        const Rgba playedFill = theme::lerpColor(pal_->scrubFill, pal_->brandAccent, 0.28f);
        gfx_->drawRoundedRect({rc.left, cy - hh, curX, cy + hh}, hh,
                              theme::withAlpha(playedFill, alpha), {0, 0, 0, 0}, 0.f);
    }

    // Subtle moment peak markers integrated on track
    if (!momentPeaks.empty() && (res.hovering || dragging)) {
        gfx_->setColor(theme::withAlpha(pal_->peakAmber, 0.72f * alpha));
        for (float pk : momentPeaks) {
            const float px = rc.left + w * std::clamp(pk, 0.f, 1.f);
            gfx_->dc()->FillEllipse(D2D1::Ellipse({px, cy}, 1.6f, 1.6f), gfx_->brush());
        }
    }

    // White circular spring thumb with subtle brand accent outer ring on hover/drag
    if (hv > 0.02f) {
        gfx_->setColor(theme::withAlpha(pal_->brandAccent, 0.42f * hv * alpha));
        gfx_->dc()->DrawEllipse(D2D1::Ellipse({curX, cy}, knobR + 2.0f, knobR + 2.0f), gfx_->brush(), 1.5f);
    }
    gfx_->setColor(theme::withAlpha(pal_->scrubKnob, alpha));
    gfx_->dc()->FillEllipse(D2D1::Ellipse({curX, cy}, knobR, knobR), gfx_->brush());
    gfx_->setColor(Rgba{0.f, 0.f, 0.f, 0.22f * alpha});
    gfx_->dc()->DrawEllipse(D2D1::Ellipse({curX, cy}, knobR, knobR), gfx_->brush(), 0.8f);

    return res;
}

bool UiWidgets::timelineScrubber(int id, D2D1_RECT_F rc, double posSec, double durSec, float trimIn, float trimOut,
                                 const std::vector<float>& momentPeaks, double& outSeekSec) {
    if (!gfx_ || !gfx_->dc() || !pal_ || !in_) return false;
    const float w = std::max(1.f, rc.right - rc.left), cy = (rc.top + rc.bottom) * 0.5f;
    const bool hov = noModal() && hit({rc.left - 6.f, rc.top - 4.f, rc.right + 6.f, rc.bottom + 4.f});
    if (hov || in_->activeId == id) in_->cursor = CursorKind::SizeWE;
    if (hov && in_->pressed) in_->activeId = id;
    const bool dragging = (in_->activeId == id && in_->down);
    const float hoverNorm = std::clamp((in_->mx - rc.left) / w, 0.f, 1.f);

    const bool emitEdge = (durSec > 0.01) && ((hov && in_->pressed) || (in_->activeId == id && in_->released));
    const bool dragSeek = dragging && durSec > 0.01;
    if (emitEdge || dragSeek) lastSeekTime_ = in_->timeSec;

    auto& a = anim(id, 0.f);
    a.hover = step(a.hover, (hov || dragging) ? 1.f : 0.f, 26.f);
    const float hh = 1.75f + 0.75f * a.hover;
    const float prog = dragging ? hoverNorm : ((durSec > 0.01) ? std::clamp(static_cast<float>(posSec / durSec), 0.f, 1.f) : 0.f);
    const float curX = rc.left + w * prog;

    gfx_->drawRoundedRect({rc.left, cy - hh, rc.right, cy + hh}, hh, pal_->bgWell, pal_->borderSubtle, 0.8f);
    if (hov && !dragging && durSec > 0.01) {
        gfx_->drawRoundedRect({rc.left, cy - hh, std::max(rc.left + 2.f, rc.left + w * hoverNorm), cy + hh},
                              hh, pal_->scrubHover, {0, 0, 0, 0}, 0.f);
    }
    const bool hasTrim = (trimIn > 0.005f || trimOut < 0.995f);
    const float inX = rc.left + w * std::clamp(trimIn, 0.f, 1.f);
    const float outX = rc.left + w * std::clamp(trimOut, 0.f, 1.f);
    if (hasTrim) {
        gfx_->drawRoundedRect({inX, cy - hh, std::max(inX + 2.f, outX), cy + hh},
                              hh, theme::withAlpha(pal_->accent, 0.35f), {0, 0, 0, 0}, 0.f);
    }
    if (curX > rc.left + 0.5f) {
        gfx_->drawRoundedRect({rc.left, cy - hh, curX, cy + hh}, hh, pal_->scrubFill, {0, 0, 0, 0}, 0.f);
    }
    gfx_->setColor(pal_->peakAmber);
    for (float pk : momentPeaks) {
        const float px = rc.left + w * std::clamp(pk, 0.f, 1.f);
        gfx_->dc()->DrawLine({px, cy - 8.f}, {px, cy - 4.f}, gfx_->brush(), 1.8f);
    }
    const float kr = 5.0f + 1.5f * a.hover;
    gfx_->setColor(pal_->scrubKnob);
    gfx_->dc()->FillEllipse(D2D1::Ellipse({curX, cy}, kr, kr), gfx_->brush());
    if ((hov || dragging) && durSec > 0.01) {
        const float tx = std::clamp(rc.left + w * hoverNorm, rc.left + 26.f, rc.right - 26.f);
        const D2D1_RECT_F tip{tx - 26.f, rc.top - 24.f, tx + 26.f, rc.top - 5.f};
        gfx_->drawRoundedRect(tip, 5.f, pal_->bgElevated, pal_->borderDefault, 1.0f);
        gfx_->drawText(theme::fmtDurationTenth(hoverNorm * durSec), tip, 6, pal_->textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    if (emitEdge || dragSeek) { outSeekSec = static_cast<double>(hoverNorm) * durSec; return true; }
    return false;
}

TimelineResult UiWidgets::studioTimeline(int id, D2D1_RECT_F rc, double posSec, double durSec,
                                         float& trimIn, float& trimOut, const std::vector<float>& momentPeaks,
                                         int audioTracks, int audioMode) {
    TimelineResult out{};
    if (!gfx_ || !gfx_->dc() || !pal_ || !in_) return out;

    const float w = std::max(1.f, rc.right - rc.left);
    const D2D1_RECT_F lane{rc.left, rc.top, rc.right, rc.top + 32.f};
    const float inX = lane.left + w * std::clamp(trimIn, 0.f, 1.f);
    const float outX = lane.left + w * std::clamp(trimOut, 0.f, 1.f);
    const float hoverNorm = std::clamp((in_->mx - lane.left) / w, 0.f, 1.f);
    const int idIn = id + 1, idOut = id + 2;

    const bool hovIn = noModal() && durSec > 0.5 && hit({inX - 9.f, lane.top - 2.f, inX + 7.f, lane.bottom + 2.f});
    const bool hovOut = noModal() && durSec > 0.5 && hit({outX - 7.f, lane.top - 2.f, outX + 9.f, lane.bottom + 2.f});
    const bool hovLane = noModal() && hit({lane.left - 4.f, lane.top - 2.f, lane.right + 4.f, lane.bottom + 2.f});
    if (hovIn || hovOut || hovLane || in_->activeId == id || in_->activeId == idIn || in_->activeId == idOut) {
        in_->cursor = CursorKind::SizeWE;
    }

    if (in_->pressed && durSec > 0.05) {
        if (hovIn && (!hovOut || std::abs(in_->mx - inX) <= std::abs(in_->mx - outX))) { in_->activeId = idIn; out.dragStarted = true; }
        else if (hovOut) { in_->activeId = idOut; out.dragStarted = true; }
        else if (hovLane) { in_->activeId = id; out.dragStarted = true; }
    }

    const bool dragIn = (in_->activeId == idIn && in_->down);
    const bool dragOut = (in_->activeId == idOut && in_->down);
    const bool dragPlay = (in_->activeId == id && in_->down);
    const float minSpan = (durSec > 0.5) ? std::max(0.015f, static_cast<float>(0.35 / durSec)) : 0.04f;

    if (dragIn && durSec > 0.5) {
        const float ni = std::clamp(hoverNorm, 0.f, std::max(0.f, trimOut - minSpan));
        if (std::abs(ni - trimIn) > 1e-4f) { trimIn = ni; out.trimChanged = true; }
        out.seekChanged = true; out.seekSec = static_cast<double>(ni) * durSec;
    } else if (dragOut && durSec > 0.5) {
        const float no = std::clamp(hoverNorm, std::min(1.f, trimIn + minSpan), 1.f);
        if (std::abs(no - trimOut) > 1e-4f) { trimOut = no; out.trimChanged = true; }
        out.seekChanged = true; out.seekSec = static_cast<double>(no) * durSec;
    } else if (durSec > 0.01) {
        if ((hovLane && in_->pressed && in_->activeId == id) || (in_->activeId == id && in_->released) || dragPlay) {
            out.seekChanged = true; out.seekSec = static_cast<double>(hoverNorm) * durSec;
        }
    }
    if (in_->released && (in_->activeId == id || in_->activeId == idIn || in_->activeId == idOut)) {
        out.dragEnded = true;
        if (durSec > 0.5 && (in_->activeId == idIn || in_->activeId == idOut)) {
            out.seekChanged = true;
            out.seekSec = static_cast<double>((in_->activeId == idIn) ? trimIn : trimOut) * durSec;
        }
    }

    gfx_->drawRoundedRect(lane, 8.f, pal_->bgChrome, pal_->borderDefault, 1.0f);
    gfx_->setColor({1.f, 1.f, 1.f, 0.07f});
    for (int t = 1; t < 20; ++t) {
        const float tx = lane.left + w * (static_cast<float>(t) / 20.f);
        gfx_->dc()->DrawLine({tx, lane.top + 2.f}, {tx, lane.top + (t % 5 == 0 ? 8.f : 5.f)}, gfx_->brush(), 1.0f);
    }

    const float curInX = lane.left + w * std::clamp(trimIn, 0.f, 1.f);
    const float curOutX = lane.left + w * std::clamp(trimOut, 0.f, 1.f);
    const bool trimmed = (trimIn > 0.004f || trimOut < 0.996f);
    if (curInX > lane.left + 2.f) gfx_->drawRoundedRect({lane.left + 1.f, lane.top + 1.f, curInX, lane.bottom - 1.f}, 6.f, pal_->trimCurtain, {0, 0, 0, 0}, 0.f);
    if (curOutX < lane.right - 2.f) gfx_->drawRoundedRect({curOutX, lane.top + 1.f, lane.right - 1.f, lane.bottom - 1.f}, 6.f, pal_->trimCurtain, {0, 0, 0, 0}, 0.f);

    const float prog = dragPlay ? hoverNorm : ((durSec > 0.01) ? std::clamp(static_cast<float>(posSec / durSec), 0.f, 1.f) : 0.f);
    const float curX = lane.left + w * prog;
    gfx_->drawRoundedRect({curInX, lane.top + 2.f, std::max(curInX + 4.f, curOutX), lane.bottom - 2.f}, 5.f,
                          {1.f, 1.f, 1.f, trimmed ? 0.08f : 0.04f},
                          {1.f, 1.f, 1.f, trimmed ? 0.45f : 0.16f}, 1.0f);
    if (curX > curInX + 2.f) {
        gfx_->drawRoundedRect({curInX + 1.f, lane.top + 3.f, std::min(curOutX - 1.f, curX), lane.bottom - 3.f}, 4.f,
                              {1.f, 1.f, 1.f, 0.12f}, {0, 0, 0, 0}, 0.f);
    }

    gfx_->setColor(pal_->peakAmber);
    for (float pk : momentPeaks) {
        const float px = lane.left + w * std::clamp(pk, 0.f, 1.f);
        gfx_->dc()->DrawLine({px, lane.top + 3.f}, {px, lane.top + 11.f}, gfx_->brush(), 2.0f);
    }

    drawTrimBracket(gfx_, curInX, lane.top - 1.f, lane.bottom + 1.f, (hovIn || dragIn) ? 5.0f : 3.8f, true, hovIn || dragIn, pal_->bgBase);
    drawTrimBracket(gfx_, curOutX, lane.top - 1.f, lane.bottom + 1.f, (hovOut || dragOut) ? 5.0f : 3.8f, false, hovOut || dragOut, pal_->bgBase);

    gfx_->setColor(pal_->scrubKnob);
    gfx_->dc()->DrawLine({curX, lane.top - 2.f}, {curX, lane.bottom + 2.f}, gfx_->brush(), 1.8f);
    gfx_->dc()->FillEllipse(D2D1::Ellipse({curX, lane.top - 1.f}, 3.8f, 3.8f), gfx_->brush());

    const float ay = lane.bottom + 6.f;
    if (audioTracks > 1) {
        const float half = (w - 6.f) * 0.5f;
        const D2D1_RECT_F gRc{lane.left, ay, lane.left + half, ay + 20.f};
        const D2D1_RECT_F mRc{lane.left + half + 6.f, ay, lane.right, ay + 20.f};
        const bool gOn = (audioMode == 0 || audioMode == 1), mOn = (audioMode == 0 || audioMode == 2);
        const bool hG = noModal() && hit(gRc), hM = noModal() && hit(mRc);
        if (hG || hM) in_->cursor = CursorKind::Hand;
        if (hG && in_->pressed) in_->activeId = id + 3;
        if (hM && in_->pressed) in_->activeId = id + 4;
        if (hG && in_->released && in_->activeId == id + 3) out.clickedAudioMode = (audioMode == 1) ? 0 : 1;
        if (hM && in_->released && in_->activeId == id + 4) out.clickedAudioMode = (audioMode == 2) ? 0 : 2;

        gfx_->drawRoundedRect(gRc, 6.f, gOn ? pal_->waveGameFill : pal_->bgWell, gOn ? pal_->waveGameBorder : pal_->borderSubtle, 1.0f);
        gfx_->drawText(gOn ? L"Game · On" : L"Game · Muted", gRc, 6, gOn ? pal_->textPrimary : pal_->textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        gfx_->drawRoundedRect(mRc, 6.f, mOn ? pal_->waveMicFill : pal_->bgWell, mOn ? pal_->waveMicBorder : pal_->borderSubtle, 1.0f);
        gfx_->drawText(mOn ? L"Mic · On" : L"Mic · Muted", mRc, 6, mOn ? pal_->textPrimary : pal_->textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else if (audioTracks == 1) {
        gfx_->drawRoundedRect({lane.left, ay, lane.right, ay + 20.f}, 6.f, pal_->bgWell, pal_->borderSubtle, 1.0f);
        gfx_->drawText(L"Stereo Audio · AAC 48 kHz", {lane.left, ay, lane.right, ay + 20.f}, 6, pal_->textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    return out;
}

TimelineResult UiWidgets::multiTrackWaveformTimeline(int id, D2D1_RECT_F rc, double posSec, double durSec,
                                                     float& trimIn, float& trimOut, const std::vector<float>& momentPeaks,
                                                     const ClipWaveform* wf, int audioTracks, EditorMixState& mix) {
    TimelineResult out{};
    if (!gfx_ || !gfx_->dc() || !pal_ || !in_) return out;

    const bool dual = (audioTracks > 1);
    const int numLanes = dual ? 2 : 1;
    const float kRailW = 168.0f;
    const float kRulerH = 28.0f;
    const float railR = std::min(rc.right - 60.f, rc.left + kRailW);
    const float rulerB = rc.top + kRulerH;
    const float laneL = railR + 12.0f;
    const float laneR = rc.right - 12.0f;
    const float laneW = std::max(1.0f, laneR - laneL);

    // Outer matte card
    gfx_->drawRoundedRect(rc, 10.0f, pal_->bgSurface, pal_->borderSubtle, 1.0f);

    // Dividers for ruler bottom & header rail right
    const float divY = gfx_->snapHalfPx(rulerB);
    const float divX = gfx_->snapHalfPx(railR);
    gfx_->setColor(pal_->borderSubtle);
    gfx_->dc()->DrawLine({rc.left + 1.f, divY}, {rc.right - 1.f, divY}, gfx_->brush(), 1.0f);
    gfx_->dc()->DrawLine({divX, rc.top + 1.f}, {divX, rc.bottom - 1.f}, gfx_->brush(), 1.0f);

    // Trim state & kept duration readout in top-left ruler cell
    trimIn = std::clamp(trimIn, 0.f, 1.f);
    trimOut = std::clamp(trimOut, 0.f, 1.f);
    if (trimOut < trimIn) std::swap(trimIn, trimOut);
    const bool isTrimmed = (trimIn > 0.004f || trimOut < 0.996f);
    const double keepSec = std::max(0.0, static_cast<double>(trimOut - trimIn) * durSec);
    const std::wstring keepTxt = isTrimmed
        ? (L"Keep " + theme::fmtDurationTenth(keepSec))
        : (L"Full · " + (durSec < 10.0 ? theme::fmtDurationTenth(durSec) : theme::fmtDuration(durSec)));

    const int idPlay = id;
    const int idIn = id + 1;
    const int idOut = id + 2;
    const int idReset = id + 3;

    const float resetReserve = isTrimmed ? 50.f : 10.f;
    gfx_->drawText(keepTxt, {rc.left + 10.f, rc.top, railR - resetReserve, rulerB}, 5,
                   isTrimmed ? pal_->textPrimary : pal_->textSecondary);

    if (isTrimmed) {
        const D2D1_RECT_F rstRc{railR - 48.f, rc.top + 5.f, railR - 8.f, rulerB - 5.f};
        const bool hovRst = noModal() && hit(rstRc);
        if (hovRst) in_->cursor = CursorKind::Hand;
        if (hovRst && in_->pressed) in_->activeId = idReset;
        if (hovRst && in_->released && in_->activeId == idReset) {
            trimIn = 0.0f;
            trimOut = 1.0f;
            out.trimChanged = true;
            out.resetTrimClicked = true;
        }
        gfx_->drawRoundedRect(rstRc, 5.f, hovRst ? pal_->bgControlHover : pal_->bgWell,
                              hovRst ? pal_->borderStrong : pal_->borderSubtle, 1.0f);
        gfx_->drawText(L"Reset", rstRc, 6, hovRst ? pal_->textPrimary : pal_->textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // Time ruler ticks & adaptive labels
    if (durSec > 0.01) {
        const float majorStep = chooseRulerStepSec(durSec, laneW);
        const float minorStep = majorStep * 0.25f;
        const int maxMinor = std::min(600, static_cast<int>(std::floor(durSec / minorStep)) + 1);
        for (int m = 0; m <= maxMinor; ++m) {
            const float tSec = static_cast<float>(m) * minorStep;
            if (tSec > static_cast<float>(durSec) + 0.001f) break;
            const float tx = gfx_->snapHalfPx(laneL + laneW * (tSec / static_cast<float>(durSec)));
            const bool isMajor = (m % 4 == 0);
            gfx_->setColor(isMajor ? pal_->borderStrong : pal_->borderSubtle);
            gfx_->dc()->DrawLine({tx, rulerB - (isMajor ? 7.f : 4.f)}, {tx, rulerB - 0.5f}, gfx_->brush(), 1.0f);
            if (isMajor && tx < laneR - 22.f) {
                const std::wstring lbl = (majorStep < 1.0f) ? theme::fmtDurationTenth(tSec) : theme::fmtDuration(tSec);
                gfx_->drawText(lbl, {tx + 3.f, rc.top + 1.f, tx + 48.f, rulerB - 10.f}, 6, pal_->textMuted);
            }
        }
    }

    // Moment peak amber ticks along ruler baseline
    if (!momentPeaks.empty()) {
        gfx_->setColor(pal_->peakAmber);
        for (float pk : momentPeaks) {
            const float px = gfx_->snapHalfPx(laneL + laneW * std::clamp(pk, 0.f, 1.f));
            gfx_->dc()->DrawLine({px, rulerB - 7.f}, {px, rulerB}, gfx_->brush(), 2.0f);
        }
    }

    // Compute lane geometry
    const float bodyTop = rulerB + 6.0f;
    const float bodyBot = rc.bottom - 6.0f;
    const float laneGap = dual ? 6.0f : 0.0f;
    const float laneH = std::max(28.0f, ((bodyBot - bodyTop) - laneGap * static_cast<float>(numLanes - 1)) / static_cast<float>(numLanes));

    // Handle pointer interaction for playhead & trim handles BEFORE drawing so frames stay 1:1
    const float curInXPre = laneL + laneW * std::clamp(trimIn, 0.f, 1.f);
    const float curOutXPre = laneL + laneW * std::clamp(trimOut, 0.f, 1.f);
    const float posNorm = (durSec > 0.01) ? std::clamp(static_cast<float>(posSec / durSec), 0.f, 1.f) : 0.f;
    const float hoverNorm = std::clamp((in_->mx - laneL) / laneW, 0.f, 1.f);

    const bool hovIn = noModal() && durSec > 0.5 && hit({curInXPre - 8.f, rulerB - 4.f, curInXPre + 7.f, bodyBot + 4.f});
    const bool hovOut = noModal() && durSec > 0.5 && hit({curOutXPre - 7.f, rulerB - 4.f, curOutXPre + 8.f, bodyBot + 4.f});
    const bool hovTimeline = noModal() && hit({laneL - 4.f, rc.top, laneR + 4.f, bodyBot + 2.f});

    if (in_->pressed && durSec > 0.05 && noModal()) {
        if (hovIn && (!hovOut || std::abs(in_->mx - curInXPre) <= std::abs(in_->mx - curOutXPre))) {
            in_->activeId = idIn;
            out.dragStarted = true;
        } else if (hovOut) {
            in_->activeId = idOut;
            out.dragStarted = true;
        } else if (hovTimeline) {
            in_->activeId = idPlay;
            out.dragStarted = true;
            out.seekChanged = true;
            out.seekSec = static_cast<double>(hoverNorm) * durSec;
        }
    }

    const bool dragIn = (in_->activeId == idIn && in_->down);
    const bool dragOut = (in_->activeId == idOut && in_->down);
    const bool dragPlay = (in_->activeId == idPlay && in_->down);
    const float minSpan = (durSec > 0.5) ? std::max(0.015f, static_cast<float>(0.35 / durSec)) : 0.04f;
    float snapGuideX = -1.0f;

    if (dragIn && durSec > 0.5) {
        float candX = laneL + laneW * hoverNorm;
        const float edgeSnap = 5.0f;
        const float playSnap = 6.0f;
        const float playX = laneL + laneW * posNorm;
        if (std::abs(candX - laneL) <= edgeSnap) { candX = laneL; snapGuideX = laneL; }
        else if (std::abs(candX - playX) <= playSnap) { candX = playX; snapGuideX = playX; }
        const float ni = std::clamp((candX - laneL) / laneW, 0.f, std::max(0.f, trimOut - minSpan));
        if (std::abs(ni - trimIn) > 1e-4f) { trimIn = ni; out.trimChanged = true; }
        out.seekChanged = true;
        out.seekSec = static_cast<double>(ni) * durSec;
    } else if (dragOut && durSec > 0.5) {
        float candX = laneL + laneW * hoverNorm;
        const float edgeSnap = 5.0f;
        const float playSnap = 6.0f;
        const float playX = laneL + laneW * posNorm;
        if (std::abs(candX - laneR) <= edgeSnap) { candX = laneR; snapGuideX = laneR; }
        else if (std::abs(candX - playX) <= playSnap) { candX = playX; snapGuideX = playX; }
        const float no = std::clamp((candX - laneL) / laneW, std::min(1.f, trimIn + minSpan), 1.f);
        if (std::abs(no - trimOut) > 1e-4f) { trimOut = no; out.trimChanged = true; }
        out.seekChanged = true;
        out.seekSec = static_cast<double>(no) * durSec;
    } else if (dragPlay && durSec > 0.01) {
        out.seekChanged = true;
        out.seekSec = static_cast<double>(hoverNorm) * durSec;
    }

    if (in_->released && (in_->activeId == idPlay || in_->activeId == idIn || in_->activeId == idOut)) {
        out.dragEnded = true;
        if (in_->activeId == idPlay && durSec > 0.01) {
            out.seekChanged = true;
            out.seekSec = static_cast<double>(hoverNorm) * durSec;
        } else if (durSec > 0.5 && (in_->activeId == idIn || in_->activeId == idOut)) {
            out.seekChanged = true;
            out.seekSec = static_cast<double>((in_->activeId == idIn) ? trimIn : trimOut) * durSec;
        }
    }

    if (hovIn || hovOut || dragIn || dragOut || hovTimeline || dragPlay) {
        in_->cursor = CursorKind::SizeWE;
    }

    // Track lane headers + waveform wells
    for (int laneIdx = 0; laneIdx < numLanes; ++laneIdx) {
        const bool isMic = (dual && laneIdx == 1);
        const float ly0 = bodyTop + static_cast<float>(laneIdx) * (laneH + laneGap);
        const float ly1 = ly0 + laneH;
        const D2D1_RECT_F hdrRc{rc.left + 1.f, ly0, railR - 1.f, ly1};
        const D2D1_RECT_F wellRc{laneL, ly0, laneR, ly1};

        float& gain = isMic ? mix.micGain : mix.gameGain;
        bool& mute = isMic ? mix.micMute : mix.gameMute;
        bool& solo = isMic ? mix.micSolo : mix.gameSolo;
        const float maxGain = isMic ? 2.5f : 2.0f;
        const bool audible = dual
            ? (isMic ? (!mix.micMute && (!mix.gameSolo || mix.micSolo))
                     : (!mix.gameMute && (!mix.micSolo || mix.gameSolo)))
            : !mix.gameMute;
        const float rawPeak = isMic ? mix.playMicPeak : mix.playGamePeak;
        const Rgba trkCol = isMic ? pal_->waveMic : pal_->waveGame;
        const int baseId = id + (laneIdx == 0 ? 4 : 7);

        // Live playback peak accent along header left edge
        const float dispPeak = audible ? std::clamp(rawPeak * gain, 0.f, 1.f) : 0.f;
        if (dispPeak > 0.02f) {
            const float barMaxH = laneH - 8.0f;
            const float ph = std::max(4.0f, barMaxH * dispPeak);
            const Rgba pkCol = (dispPeak > 0.96f) ? pal_->statusDanger : trkCol;
            gfx_->drawRoundedRect({rc.left + 3.f, ly1 - 4.f - ph, rc.left + 5.8f, ly1 - 4.f}, 1.4f,
                                  theme::withAlpha(pkCol, 0.35f + 0.65f * dispPeak), {0, 0, 0, 0}, 0.f);
        }

        // Header Row 1 & Row 2 grouped tightly around lane vertical midpoint
        const float laneMidY = (ly0 + ly1) * 0.5f;
        const float r1Cy = laneMidY - std::min(13.0f, laneH * 0.22f);
        const IconKind ico = isMic ? IconKind::Mic : IconKind::Headphones;
        gfx_->drawIcon(ico, {hdrRc.left + 10.f, r1Cy - 8.f, hdrRc.left + 26.f, r1Cy + 8.f},
                       audible ? trkCol : pal_->textMuted, 15.0f);

        const wchar_t* trkName = dual ? (isMic ? L"Mic" : L"Game") : L"Audio";
        const float btnsLeft = hdrRc.right - (dual ? 56.f : 31.f);
        gfx_->drawText(trkName, {hdrRc.left + 30.f, r1Cy - 9.f, btnsLeft - 4.f, r1Cy + 9.f}, 2,
                       audible ? pal_->textPrimary : pal_->textMuted);

        // Mute [M] pill
        const D2D1_RECT_F mRc{dual ? (hdrRc.right - 54.f) : (hdrRc.right - 29.f), r1Cy - 9.5f,
                              dual ? (hdrRc.right - 32.f) : (hdrRc.right - 7.f), r1Cy + 9.5f};
        const bool hovM = noModal() && hit(mRc);
        if (hovM) in_->cursor = CursorKind::Hand;
        if (hovM && in_->pressed) in_->activeId = baseId;
        if (hovM && in_->released && in_->activeId == baseId) { mute = !mute; out.mixChanged = true; }
        gfx_->drawRoundedRect(mRc, 5.f,
                              mute ? theme::withAlpha(pal_->statusDanger, 0.22f) : (hovM ? pal_->bgControlHover : pal_->bgWell),
                              mute ? theme::withAlpha(pal_->statusDanger, 0.65f) : pal_->borderSubtle, 1.0f);
        gfx_->drawText(L"M", mRc, 6, mute ? pal_->statusDanger : (hovM ? pal_->textPrimary : pal_->textSecondary),
                       DWRITE_TEXT_ALIGNMENT_CENTER);

        // Solo [S] pill (dual-track only)
        if (dual) {
            const D2D1_RECT_F sRc{hdrRc.right - 29.f, r1Cy - 9.5f, hdrRc.right - 7.f, r1Cy + 9.5f};
            const bool hovS = noModal() && hit(sRc);
            if (hovS) in_->cursor = CursorKind::Hand;
            if (hovS && in_->pressed) in_->activeId = baseId + 1;
            if (hovS && in_->released && in_->activeId == baseId + 1) { solo = !solo; out.mixChanged = true; }
            gfx_->drawRoundedRect(sRc, 5.f,
                                  solo ? theme::withAlpha(pal_->statusWarn, 0.22f) : (hovS ? pal_->bgControlHover : pal_->bgWell),
                                  solo ? theme::withAlpha(pal_->statusWarn, 0.65f) : pal_->borderSubtle, 1.0f);
            gfx_->drawText(L"S", sRc, 6, solo ? pal_->statusWarn : (hovS ? pal_->textPrimary : pal_->textSecondary),
                           DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        // Header Row 2: inline Gain slider (with 100% unity notch, dbl-click reset) + mono % readout
        const float r2Cy = laneMidY + std::min(13.0f, laneH * 0.22f);
        const float gLeft = hdrRc.left + 14.f;
        const float gRight = hdrRc.right - 48.f;
        const float gSpan = std::max(1.f, gRight - gLeft);
        const int gId = baseId + 2;

        const bool hovG = noModal() && hit({gLeft - 4.f, r2Cy - 9.f, gRight + 4.f, r2Cy + 9.f});
        const bool dragG = (in_->activeId == gId && in_->down);
        if (hovG || dragG) in_->cursor = CursorKind::SizeWE;
        if (hovG && in_->dblClick) {
            gain = 1.0f;
            out.mixChanged = true;
            in_->activeId = 0;
        } else if (hovG && in_->pressed) {
            in_->activeId = gId;
        }
        if ((in_->activeId == gId && in_->down) || (hovG && in_->pressed && !in_->dblClick)) {
            const float n = std::clamp((in_->mx - gLeft) / gSpan, 0.f, 1.f);
            float ng = n * maxGain;
            if (std::abs(ng - 1.0f) < 0.03f) ng = 1.0f; // Gentle magnetic unity snap
            if (std::abs(ng - gain) > 1e-3f) { gain = ng; out.mixChanged = true; }
        }

        // Track + 100% unity notch
        const float unityX = gfx_->snapHalfPx(gLeft + gSpan * (1.0f / maxGain));
        gfx_->drawRoundedRect({gLeft, r2Cy - 1.5f, gRight, r2Cy + 1.5f}, 1.5f, pal_->bgChrome, pal_->borderSubtle, 0.8f);
        gfx_->setColor({1.f, 1.f, 1.f, 0.30f});
        gfx_->dc()->DrawLine({unityX, r2Cy - 4.5f}, {unityX, r2Cy + 4.5f}, gfx_->brush(), 1.0f);

        const float gNorm = std::clamp(gain / maxGain, 0.f, 1.f);
        const float gKnobX = gLeft + gSpan * gNorm;
        const Rgba gFill = audible ? trkCol : pal_->waveMuted;
        if (gKnobX > gLeft + 0.5f) {
            gfx_->drawRoundedRect({gLeft, r2Cy - 1.5f, gKnobX, r2Cy + 1.5f}, 1.5f, gFill, {0, 0, 0, 0}, 0.f);
        }
        const float gKr = (hovG || dragG) ? 5.2f : 4.2f;
        gfx_->setColor(audible ? pal_->textPrimary : pal_->textSecondary);
        gfx_->dc()->FillEllipse(D2D1::Ellipse({gKnobX, r2Cy}, gKr, gKr), gfx_->brush());

        wchar_t pctBuf[16]{};
        std::swprintf(pctBuf, 16, L"%d%%", static_cast<int>(std::round(gain * 100.f)));
        gfx_->drawText(pctBuf, {gRight + 4.f, r2Cy - 9.f, hdrRc.right - 7.f, r2Cy + 9.f}, 6,
                       audible ? pal_->textSecondary : pal_->textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);

        // Right waveform well
        gfx_->drawRoundedRect(wellRc, 6.f, pal_->bgChrome, pal_->borderSubtle, 1.0f);
        const float midY = gfx_->snapHalfPx((wellRc.top + wellRc.bottom) * 0.5f);
        gfx_->setColor({1.f, 1.f, 1.f, 0.055f});
        gfx_->dc()->DrawLine({wellRc.left + 3.f, midY}, {wellRc.right - 3.f, midY}, gfx_->brush(), 1.0f);

        if (audioTracks <= 0) {
            gfx_->drawText(L"No audio track", wellRc, 6, pal_->textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else if (!wf || !wf->valid) {
            drawLoadingBars(gfx_, wellRc, in_->timeSec, trkCol);
            gfx_->drawText(L"Analyzing waveform…", wellRc, 6, theme::withAlpha(pal_->textSecondary, 0.85f), DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
            const WaveformTrack& src = dual
                ? (isMic ? wf->mic : wf->game)
                : (wf->mix.present ? wf->mix : wf->game);
            if (!src.present) {
                gfx_->drawText(isMic ? L"No mic track" : L"Silent track", wellRc, 6, pal_->textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
            } else {
                drawWaveformTrackBars(gfx_, src, wellRc, gain, audible, trimIn, trimOut,
                                      trkCol, pal_->waveMuted, pal_->statusDanger);
            }
        }
    }

    // Dimmed trim curtains across full waveform body
    const float curInX = laneL + laneW * std::clamp(trimIn, 0.f, 1.f);
    const float curOutX = laneL + laneW * std::clamp(trimOut, 0.f, 1.f);
    if (curInX > laneL + 1.f) {
        gfx_->drawRoundedRect({laneL, bodyTop, curInX, bodyBot}, 4.f, pal_->trimCurtain, {0, 0, 0, 0}, 0.f);
    }
    if (curOutX < laneR - 1.f) {
        gfx_->drawRoundedRect({curOutX, bodyTop, laneR, bodyBot}, 4.f, pal_->trimCurtain, {0, 0, 0, 0}, 0.f);
    }
    if (isTrimmed) {
        gfx_->drawRoundedRect({curInX, bodyTop, std::max(curInX + 2.f, curOutX), bodyBot}, 4.f,
                              {0, 0, 0, 0}, {1.f, 1.f, 1.f, 0.24f}, 1.0f);
    }

    // Subtle snap alignment line when snapping to edge or playhead
    if (snapGuideX >= laneL - 0.5f) {
        const float sx = gfx_->snapHalfPx(snapGuideX);
        gfx_->setColor({1.f, 1.f, 1.f, 0.55f});
        gfx_->dc()->DrawLine({sx, rc.top + 2.f}, {sx, bodyBot}, gfx_->brush(), 1.0f);
    }

    // Draggable white In/Out trim brackets (spring half-width)
    float inHW = 3.5f, outHW = 3.5f;
    if (motion_) {
        auto& wmIn = motion_->widget(idIn, 0.f, 3.5f);
        auto& wmOut = motion_->widget(idOut, 0.f, 3.5f);
        inHW = stepMotionSpring(motion_, wmIn.radius, (hovIn || dragIn) ? 5.2f : 3.5f, anim::presets::kThumbRadius, &anyAnimMoved_);
        outHW = stepMotionSpring(motion_, wmOut.radius, (hovOut || dragOut) ? 5.2f : 3.5f, anim::presets::kThumbRadius, &anyAnimMoved_);
    } else {
        inHW = (hovIn || dragIn) ? 5.2f : 3.5f;
        outHW = (hovOut || dragOut) ? 5.2f : 3.5f;
    }
    drawTrimBracket(gfx_, curInX, bodyTop - 1.f, bodyBot + 1.f, inHW, true, hovIn || dragIn, pal_->bgChrome);
    drawTrimBracket(gfx_, curOutX, bodyTop - 1.f, bodyBot + 1.f, outHW, false, hovOut || dragOut, pal_->bgChrome);

    // Continuous full-height crisp white playhead needle + ruler-baseline cap (zero label overlap!)
    const float playNormDisp = dragPlay ? hoverNorm : (dragIn ? trimIn : (dragOut ? trimOut : posNorm));
    const float playX = gfx_->snapHalfPx(laneL + laneW * std::clamp(playNormDisp, 0.f, 1.f));
    gfx_->setColor({0.f, 0.f, 0.f, 0.45f});
    gfx_->dc()->DrawLine({playX, rulerB - 3.f}, {playX, rc.bottom - 2.f}, gfx_->brush(), 3.0f);
    gfx_->setColor(pal_->scrubKnob);
    gfx_->dc()->DrawLine({playX, rulerB - 3.f}, {playX, rc.bottom - 2.f}, gfx_->brush(), 1.5f);
    gfx_->drawRoundedRect({playX - 4.5f, rulerB - 8.5f, playX + 4.5f, rulerB - 0.5f}, 2.5f,
                          pal_->scrubKnob, {0.f, 0.f, 0.f, 0.35f}, 0.8f);

    // Live floating timecode readout when dragging playhead or trim bracket
    if ((dragPlay || dragIn || dragOut) && durSec > 0.05) {
        const double tipSec = static_cast<double>(playNormDisp) * durSec;
        const float tx = std::clamp(playX, laneL + 28.f, laneR - 28.f);
        const D2D1_RECT_F tip{tx - 28.f, rc.top - 22.f, tx + 28.f, rc.top - 3.f};
        gfx_->drawRoundedRect(tip, 5.f, pal_->bgElevated, pal_->borderDefault, 1.0f);
        gfx_->drawText(theme::fmtDurationCenti(tipSec), tip, 6, pal_->textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    return out;
}

} // namespace snapback
