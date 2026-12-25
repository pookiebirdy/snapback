// widgets.cpp — C++20, Windows Direct2D. Nav rail, segmented pills, zero-lag sliders, scrollbar, NLE timeline.
#include "widgets.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace snapback {

void UiWidgets::beginFrame(GfxD2D* gfx, const theme::Palette* pal, const StyleConfig* style, UiInput* inp) {
    gfx_ = gfx; pal_ = pal; style_ = style; in_ = inp;
    anyAnimMoved_ = false;
    in_->cursor = CursorKind::Arrow;
    popupDropId_ = 0;
}

WidgetAnim& UiWidgets::anim(int id, float initVal) {
    return anims_.try_emplace(id, WidgetAnim{0.f, initVal, 0.f}).first->second;
}

float UiWidgets::step(float cur, float target, float speed) {
    return theme::springStep(cur, target, speed, in_->dt, style_->smoothAnims, &anyAnimMoved_);
}

bool UiWidgets::hit(D2D1_RECT_F rc) const {
    return in_->mx >= rc.left && in_->mx <= rc.right && in_->my >= rc.top && in_->my <= rc.bottom;
}

bool UiWidgets::clicked(D2D1_RECT_F rc) const {
    return in_->pressed && in_->openDropdownId == 0 && hit(rc);
}

bool UiWidgets::navRailItem(int id, D2D1_RECT_F rc, IconKind icon, const std::wstring& label, int badgeCount, bool selected, bool compact) {
    auto& a = anim(id, selected ? 1.f : 0.f);
    const bool hov = noModal() && hit(rc);
    if (hov) in_->cursor = CursorKind::Hand;
    if (hov && in_->pressed) in_->activeId = id;
    const bool isPress = (in_->activeId == id && in_->down && hov);
    const bool fire = (in_->activeId == id && in_->released && hov);

    a.hover = step(a.hover, hov ? 1.f : 0.f, 24.f);
    a.value = step(a.value, selected ? 1.f : 0.f, 22.f);
    a.press = step(a.press, isPress ? 1.f : 0.f, 40.f);

    const Rgba bg = theme::lerpColor({0, 0, 0, 0}, selected ? pal_->bgControlHover : Rgba{1.f, 1.f, 1.f, 0.055f}, std::max(a.value, a.hover));
    const Rgba brd = selected ? pal_->borderDefault : Rgba{0, 0, 0, 0};
    gfx_->drawRoundedRect(rc, 7.f, bg, brd, 1.0f);
    if (a.value > 0.05f) {
        const float cy = (rc.top + rc.bottom) * 0.5f, hh = 9.f * a.value;
        gfx_->drawRoundedRect({rc.left + 2.f, cy - hh, rc.left + 4.8f, cy + hh}, 1.5f, pal_->accent, {0, 0, 0, 0}, 0.f);
    }

    const float cy = (rc.top + rc.bottom) * 0.5f;
    const float ix = compact ? (rc.left + rc.right) * 0.5f : (rc.left + 22.f);
    const Rgba fg = theme::lerpColor(pal_->textSecondary, pal_->textPrimary, std::max(a.value, a.hover));
    gfx_->drawIcon(icon, {ix - 9.f, cy - 9.f, ix + 9.f, cy + 9.f}, selected ? pal_->accent : fg);
    if (!compact) {
        gfx_->drawText(label, {rc.left + 40.f, rc.top, rc.right - (badgeCount > 0 ? 38.f : 10.f), rc.bottom}, 2, fg);
        if (badgeCount > 0) {
            const D2D1_RECT_F br{rc.right - 34.f, cy - 9.f, rc.right - 8.f, cy + 9.f};
            gfx_->drawRoundedRect(br, 6.f, selected ? theme::withAlpha(pal_->accent, 0.22f) : pal_->bgWell,
                                  selected ? theme::withAlpha(pal_->accent, 0.45f) : pal_->borderSubtle, 1.0f);
            gfx_->drawText(std::to_wstring(badgeCount), br, 6, selected ? pal_->textPrimary : pal_->textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }
    return fire;
}

bool UiWidgets::segmented(int id, D2D1_RECT_F rc, const std::vector<std::wstring>& labels, int& activeIdx) {
    if (labels.empty()) return false;
    bool changed = false;
    gfx_->drawRoundedRect(rc, 7.f, pal_->bgWell, pal_->borderSubtle, 1.0f);
    const float segW = (rc.right - rc.left - 4.f) / static_cast<float>(labels.size());
    auto& a = anim(id, static_cast<float>(activeIdx));
    a.value = step(a.value, static_cast<float>(activeIdx), 28.f);

    const float ax = rc.left + 2.f + a.value * segW;
    const D2D1_RECT_F thumb{ax, rc.top + 2.f, ax + segW, rc.bottom - 2.f};
    gfx_->drawRoundedRect(thumb, 5.f, pal_->bgControlHover, pal_->borderDefault, 1.0f);
    gfx_->drawTopSheen(thumb, 5.f, 0.09f);

    for (int i = 0; i < static_cast<int>(labels.size()); ++i) {
        const D2D1_RECT_F sr{rc.left + 2.f + i * segW, rc.top + 2.f, rc.left + 2.f + (i + 1) * segW, rc.bottom - 2.f};
        const bool sel = (i == activeIdx), sh = noModal() && hit(sr);
        const int sid = id * 16 + i + 1;
        if (sh) in_->cursor = CursorKind::Hand;
        if (sh && in_->pressed) in_->activeId = sid;
        if (!sel && sh) gfx_->drawRoundedRect(sr, 5.f, {1.f, 1.f, 1.f, 0.045f}, {0, 0, 0, 0}, 0.f);
        gfx_->drawText(labels[static_cast<size_t>(i)], sr, 2, sel ? pal_->textPrimary : (sh ? pal_->textPrimary : pal_->textSecondary), DWRITE_TEXT_ALIGNMENT_CENTER);
        if (sh && in_->released && in_->activeId == sid && !sel) { activeIdx = i; changed = true; }
    }
    return changed;
}

bool UiWidgets::colorSwatches(int id, D2D1_RECT_F rc, int& activeIdx, bool& useCustom) {
    bool changed = false;
    const float cy = (rc.top + rc.bottom) * 0.5f;
    const float spacing = 30.f;
    for (int i = 0; i < static_cast<int>(theme::kAccents.size()); ++i) {
        const float cx = rc.left + 12.f + i * spacing;
        const bool sel = (!useCustom && activeIdx == i);
        const Rgba col = theme::kAccents[static_cast<size_t>(i)].color;
        const D2D1_RECT_F box{cx - 11.f, cy - 11.f, cx + 11.f, cy + 11.f};
        const bool hov = noModal() && hit(box);
        const int sid = id * 16 + i + 1;
        if (hov) in_->cursor = CursorKind::Hand;
        if (hov && in_->pressed) in_->activeId = sid;
        if (sel || hov) {
            gfx_->setColor(sel ? pal_->textPrimary : pal_->borderStrong);
            gfx_->dc()->DrawEllipse(D2D1::Ellipse({cx, cy}, 10.5f, 10.5f), gfx_->brush(), sel ? 1.6f : 1.0f);
        }
        gfx_->setColor(col);
        gfx_->dc()->FillEllipse(D2D1::Ellipse({cx, cy}, 7.5f, 7.5f), gfx_->brush());
        if (hov && in_->released && in_->activeId == sid) { activeIdx = i; useCustom = false; changed = true; }
    }
    return changed;
}

bool UiWidgets::slider(int id, D2D1_RECT_F rc, const std::wstring& label, float& val, float minV, float maxV,
                       const wchar_t* unitSuffix, bool enabled) {
    bool changed = false;
    const float alpha = enabled ? 1.f : 0.42f;
    gfx_->drawText(label, {rc.left, rc.top, rc.right - 78.f, rc.top + 18.f}, 3, theme::withAlpha(pal_->textSecondary, alpha));
    wchar_t buf[32]{};
    std::swprintf(buf, 32, (maxV - minV <= 2.5f) ? L"%.2f%s" : L"%.0f%s", val, unitSuffix ? unitSuffix : L"");
    const bool dragging = (in_->activeId == id && in_->down);
    const D2D1_RECT_F pill{rc.right - 72.f, rc.top, rc.right, rc.top + 18.f};
    gfx_->drawRoundedRect(pill, 5.f, pal_->bgWell, dragging ? theme::withAlpha(pal_->accent, 0.7f) : pal_->borderSubtle, 1.0f);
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
    auto& a = anim(id, 0.f);
    a.hover = step(a.hover, (hov || dragging) ? 1.f : 0.f, 24.f);
    const float kx = lx + span * norm;

    gfx_->drawRoundedRect({lx, ty - 2.f, rx, ty + 2.f}, 2.f, pal_->bgWell, pal_->borderSubtle, 1.0f);
    if (kx > lx + 1.f) gfx_->drawRoundedRect({lx, ty - 2.f, kx, ty + 2.f}, 2.f, theme::withAlpha(pal_->accent, alpha), {0, 0, 0, 0}, 0.f);
    const float kr = 6.0f + 1.2f * a.hover;
    if (a.hover > 0.05f) {
        gfx_->setColor(theme::withAlpha(pal_->accent, 0.22f * a.hover));
        gfx_->dc()->FillEllipse(D2D1::Ellipse({kx, ty}, kr + 4.f, kr + 4.f), gfx_->brush());
    }
    gfx_->setColor(theme::withAlpha(pal_->textPrimary, alpha));
    gfx_->dc()->FillEllipse(D2D1::Ellipse({kx, ty}, kr, kr), gfx_->brush());
    gfx_->setColor(pal_->bgBase);
    gfx_->dc()->DrawEllipse(D2D1::Ellipse({kx, ty}, kr, kr), gfx_->brush(), 1.3f);
    return changed;
}

bool UiWidgets::miniSlider(int id, D2D1_RECT_F rc, float& val, float minV, float maxV) {
    bool changed = false;
    const float lx = rc.left + 5.f, rx = rc.right - 5.f, span = std::max(1.f, rx - lx), cy = (rc.top + rc.bottom) * 0.5f;
    const bool hov = noModal() && hit({rc.left - 4.f, rc.top - 4.f, rc.right + 4.f, rc.bottom + 4.f});
    const bool drag = (in_->activeId == id && in_->down);
    if (hov || drag) in_->cursor = CursorKind::SizeWE;
    if (hov && in_->pressed) in_->activeId = id;
    if ((in_->activeId == id && in_->down) || (hov && in_->pressed)) {
        const float n = std::clamp((in_->mx - lx) / span, 0.f, 1.f);
        const float nv = minV + n * (maxV - minV);
        if (std::abs(nv - val) > 1e-3f) { val = nv; changed = true; }
    }
    const float n = std::clamp((val - minV) / std::max(1e-4f, maxV - minV), 0.f, 1.f);
    const float kx = lx + span * n;
    gfx_->drawRoundedRect({lx, cy - 2.f, rx, cy + 2.f}, 2.f, pal_->bgWell, pal_->borderSubtle, 1.0f);
    if (kx > lx + 1.f) gfx_->drawRoundedRect({lx, cy - 2.f, kx, cy + 2.f}, 2.f, pal_->accent, {0, 0, 0, 0}, 0.f);
    const float kr = (hov || drag) ? 5.2f : 4.2f;
    gfx_->setColor(pal_->textPrimary);
    gfx_->dc()->FillEllipse(D2D1::Ellipse({kx, cy}, kr, kr), gfx_->brush());
    return changed;
}

bool UiWidgets::scrollbar(int id, D2D1_RECT_F trackRc, float contentH, float viewH, float& scrollY) {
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
    const float a = (in_->activeId == id) ? 0.52f : (hov ? 0.36f : 0.20f);
    gfx_->drawRoundedRect(thumb, 3.f, {1.f, 1.f, 1.f, a}, {0, 0, 0, 0}, 0.f);
    return changed;
}

bool UiWidgets::timelineScrubber(int id, D2D1_RECT_F rc, double posSec, double durSec, float trimIn, float trimOut,
                                 const std::vector<float>& momentPeaks, double& outSeekSec) {
    const float w = std::max(1.f, rc.right - rc.left), cy = (rc.top + rc.bottom) * 0.5f;
    const bool hov = noModal() && hit({rc.left - 6.f, rc.top - 4.f, rc.right + 6.f, rc.bottom + 4.f});
    if (hov || in_->activeId == id) in_->cursor = CursorKind::SizeWE;
    if (hov && in_->pressed) in_->activeId = id;
    const bool dragging = (in_->activeId == id && in_->down);
    const float hoverNorm = std::clamp((in_->mx - rc.left) / w, 0.f, 1.f);

    static float lastTime = -1.f;
    const bool emitEdge = (durSec > 0.01) && ((hov && in_->pressed) || (in_->activeId == id && in_->released));
    bool dragSeek = false;
    if (dragging && durSec > 0.01 && (in_->timeSec - lastTime >= 0.045f || in_->timeSec < lastTime)) { dragSeek = true; lastTime = in_->timeSec; }
    if (emitEdge) lastTime = in_->timeSec;

    auto& a = anim(id, 0.f);
    a.hover = step(a.hover, (hov || dragging) ? 1.f : 0.f, 24.f);
    const float hh = 2.0f + 1.0f * a.hover;
    const float prog = dragging ? hoverNorm : ((durSec > 0.01) ? std::clamp(static_cast<float>(posSec / durSec), 0.f, 1.f) : 0.f);
    const float curX = rc.left + w * prog;
    gfx_->drawRoundedRect({rc.left, cy - hh, rc.right, cy + hh}, hh, pal_->bgWell, pal_->borderSubtle, 0.8f);
    if (hov && !dragging && durSec > 0.01) {
        gfx_->drawRoundedRect({rc.left, cy - hh, std::max(rc.left + 2.f, rc.left + w * hoverNorm), cy + hh}, hh, {1.f, 1.f, 1.f, 0.14f}, {0, 0, 0, 0}, 0.f);
    }
    const bool hasTrim = (trimIn > 0.005f || trimOut < 0.995f);
    const float inX = rc.left + w * std::clamp(trimIn, 0.f, 1.f), outX = rc.left + w * std::clamp(trimOut, 0.f, 1.f);
    if (hasTrim) gfx_->drawRoundedRect({inX, cy - hh, std::max(inX + 2.f, outX), cy + hh}, hh, theme::withAlpha(pal_->accent, 0.36f), {0, 0, 0, 0}, 0.f);
    gfx_->drawRoundedRect({rc.left, cy - hh, std::max(rc.left + 2.f, curX), cy + hh}, hh, pal_->accent, {0, 0, 0, 0}, 0.f);
    gfx_->setColor(pal_->peakAmber);
    for (float pk : momentPeaks) { const float px = rc.left + w * std::clamp(pk, 0.f, 1.f); gfx_->dc()->DrawLine({px, cy - 8.f}, {px, cy - 4.f}, gfx_->brush(), 2.0f); }
    const float kr = 4.8f + 1.5f * a.hover;
    gfx_->setColor(pal_->textPrimary);
    gfx_->dc()->FillEllipse(D2D1::Ellipse({curX, cy}, kr, kr), gfx_->brush());
    if ((hov || dragging) && durSec > 0.01) {
        const float tx = std::clamp(rc.left + w * hoverNorm, rc.left + 26.f, rc.right - 26.f);
        const D2D1_RECT_F tip{tx - 26.f, rc.top - 24.f, tx + 26.f, rc.top - 5.f};
        gfx_->drawRoundedRect(tip, 5.f, pal_->bgElevated, pal_->borderStrong, 1.0f);
        gfx_->drawText(theme::fmtDurationTenth(hoverNorm * durSec), tip, 6, pal_->textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    if (emitEdge || dragSeek) { outSeekSec = hoverNorm * durSec; return true; }
    return false;
}

TimelineResult UiWidgets::studioTimeline(int id, D2D1_RECT_F rc, double posSec, double durSec,
                                         float& trimIn, float& trimOut, const std::vector<float>& momentPeaks,
                                         int audioTracks, int audioMode) {
    TimelineResult out{};
    const float w = std::max(1.f, rc.right - rc.left);
    const D2D1_RECT_F lane{rc.left, rc.top, rc.right, rc.top + 32.f};
    const float inX = lane.left + w * std::clamp(trimIn, 0.f, 1.f);
    const float outX = lane.left + w * std::clamp(trimOut, 0.f, 1.f);
    const float hoverNorm = std::clamp((in_->mx - lane.left) / w, 0.f, 1.f);
    const int idIn = id + 1, idOut = id + 2;

    const bool hovIn = noModal() && durSec > 0.5 && hit({inX - 9.f, lane.top - 2.f, inX + 7.f, lane.bottom + 2.f});
    const bool hovOut = noModal() && durSec > 0.5 && hit({outX - 7.f, lane.top - 2.f, outX + 9.f, lane.bottom + 2.f});
    const bool hovLane = noModal() && hit({lane.left - 4.f, lane.top - 2.f, lane.right + 4.f, lane.bottom + 2.f});
    if (hovIn || hovOut || hovLane || in_->activeId == id || in_->activeId == idIn || in_->activeId == idOut) in_->cursor = CursorKind::SizeWE;

    if (in_->pressed && durSec > 0.05) {
        if (hovIn && (!hovOut || std::abs(in_->mx - inX) <= std::abs(in_->mx - outX))) { in_->activeId = idIn; out.dragStarted = true; }
        else if (hovOut) { in_->activeId = idOut; out.dragStarted = true; }
        else if (hovLane) { in_->activeId = id; out.dragStarted = true; }
    }

    static float lastTime = -1.f;
    const bool dragIn = (in_->activeId == idIn && in_->down);
    const bool dragOut = (in_->activeId == idOut && in_->down);
    const bool dragPlay = (in_->activeId == id && in_->down);
    const bool timeTick = (in_->timeSec - lastTime >= 0.045f || in_->timeSec < lastTime);
    const float minSpan = (durSec > 0.5) ? std::max(0.015f, static_cast<float>(0.35 / durSec)) : 0.04f;

    if (dragIn && durSec > 0.5) {
        const float ni = std::clamp(hoverNorm, 0.f, std::max(0.f, trimOut - minSpan));
        if (std::abs(ni - trimIn) > 1e-4f) { trimIn = ni; out.trimChanged = true; }
        if (timeTick) { out.seekChanged = true; out.seekSec = ni * durSec; lastTime = in_->timeSec; }
    } else if (dragOut && durSec > 0.5) {
        const float no = std::clamp(hoverNorm, std::min(1.f, trimIn + minSpan), 1.f);
        if (std::abs(no - trimOut) > 1e-4f) { trimOut = no; out.trimChanged = true; }
        if (timeTick) { out.seekChanged = true; out.seekSec = no * durSec; lastTime = in_->timeSec; }
    } else if (durSec > 0.01) {
        if ((hovLane && in_->pressed && in_->activeId == id) || (in_->activeId == id && in_->released)) {
            out.seekChanged = true; out.seekSec = hoverNorm * durSec; lastTime = in_->timeSec;
        } else if (dragPlay && timeTick) {
            out.seekChanged = true; out.seekSec = hoverNorm * durSec; lastTime = in_->timeSec;
        }
    }
    if (in_->released && (in_->activeId == id || in_->activeId == idIn || in_->activeId == idOut)) {
        out.dragEnded = true;
        if (durSec > 0.5 && (in_->activeId == idIn || in_->activeId == idOut)) {
            out.seekChanged = true; out.seekSec = ((in_->activeId == idIn) ? trimIn : trimOut) * durSec;
        }
    }

    // Track base + subtle ruler ticks + darkened out-of-trim curtains
    gfx_->drawRoundedRect(lane, 7.f, pal_->bgWell, pal_->borderDefault, 1.0f);
    gfx_->setColor({1.f, 1.f, 1.f, 0.08f});
    for (int t = 1; t < 20; ++t) {
        const float tx = lane.left + w * (t / 20.f);
        gfx_->dc()->DrawLine({tx, lane.top + 2.f}, {tx, lane.top + (t % 5 == 0 ? 8.f : 5.f)}, gfx_->brush(), 1.0f);
    }

    const float curInX = lane.left + w * std::clamp(trimIn, 0.f, 1.f);
    const float curOutX = lane.left + w * std::clamp(trimOut, 0.f, 1.f);
    const bool trimmed = (trimIn > 0.004f || trimOut < 0.996f);
    if (curInX > lane.left + 2.f) gfx_->drawRoundedRect({lane.left + 1.f, lane.top + 1.f, curInX, lane.bottom - 1.f}, 6.f, {0.01f, 0.012f, 0.018f, 0.72f}, {0, 0, 0, 0}, 0.f);
    if (curOutX < lane.right - 2.f) gfx_->drawRoundedRect({curOutX, lane.top + 1.f, lane.right - 1.f, lane.bottom - 1.f}, 6.f, {0.01f, 0.012f, 0.018f, 0.72f}, {0, 0, 0, 0}, 0.f);

    const float prog = dragPlay ? hoverNorm : ((durSec > 0.01) ? std::clamp(static_cast<float>(posSec / durSec), 0.f, 1.f) : 0.f);
    const float curX = lane.left + w * prog;
    gfx_->drawRoundedRect({curInX, lane.top + 2.f, std::max(curInX + 4.f, curOutX), lane.bottom - 2.f}, 5.f,
                          theme::withAlpha(pal_->accent, trimmed ? 0.22f : 0.12f),
                          theme::withAlpha(pal_->accent, trimmed ? 0.78f : 0.34f), 1.0f);
    if (curX > curInX + 2.f) {
        gfx_->drawRoundedRect({curInX + 1.f, lane.top + 3.f, std::min(curOutX - 1.f, curX), lane.bottom - 3.f}, 4.f,
                              theme::withAlpha(pal_->accent, 0.34f), {0, 0, 0, 0}, 0.f);
    }

    gfx_->setColor(pal_->peakAmber);
    for (float pk : momentPeaks) {
        const float px = lane.left + w * std::clamp(pk, 0.f, 1.f);
        gfx_->dc()->DrawLine({px, lane.top + 3.f}, {px, lane.top + 11.f}, gfx_->brush(), 2.2f);
    }

    auto drawHandle = [&](float hx, bool active) {
        const Rgba col = active ? pal_->textPrimary : pal_->accent;
        gfx_->drawRoundedRect({hx - 5.f, lane.top - 1.f, hx + 5.f, lane.bottom + 1.f}, 3.5f, col, pal_->bgBase, 1.0f);
        gfx_->setColor(pal_->bgBase);
        gfx_->dc()->DrawLine({hx - 1.3f, lane.top + 8.f}, {hx - 1.3f, lane.bottom - 8.f}, gfx_->brush(), 1.1f);
        gfx_->dc()->DrawLine({hx + 1.3f, lane.top + 8.f}, {hx + 1.3f, lane.bottom - 8.f}, gfx_->brush(), 1.1f);
    };
    drawHandle(curInX, hovIn || dragIn);
    drawHandle(curOutX, hovOut || dragOut);

    gfx_->setColor(pal_->textPrimary);
    gfx_->dc()->DrawLine({curX, lane.top - 2.f}, {curX, lane.bottom + 2.f}, gfx_->brush(), 2.0f);
    gfx_->dc()->FillEllipse(D2D1::Ellipse({curX, lane.top - 1.f}, 4.0f, 4.0f), gfx_->brush());

    if ((hovLane || dragIn || dragOut || dragPlay) && durSec > 0.05) {
        const float tipN = dragIn ? trimIn : (dragOut ? trimOut : hoverNorm);
        const float tx = std::clamp(lane.left + w * tipN, lane.left + 28.f, lane.right - 28.f);
        const D2D1_RECT_F tip{tx - 28.f, lane.top - 24.f, tx + 28.f, lane.top - 5.f};
        gfx_->drawRoundedRect(tip, 5.f, pal_->bgElevated, pal_->borderStrong, 1.0f);
        gfx_->drawText(theme::fmtDurationTenth(tipN * durSec), tip, 6, pal_->textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // Interactive Audio Track Lanes below video trim bar
    const float ay = lane.bottom + 6.f;
    if (audioTracks > 1) {
        const float half = (w - 6.f) * 0.5f;
        const D2D1_RECT_F gRc{lane.left, ay, lane.left + half, ay + 18.f};
        const D2D1_RECT_F mRc{lane.left + half + 6.f, ay, lane.right, ay + 18.f};
        const bool gOn = (audioMode == 0 || audioMode == 1), mOn = (audioMode == 0 || audioMode == 2);
        const bool hG = noModal() && hit(gRc), hM = noModal() && hit(mRc);
        if (hG || hM) in_->cursor = CursorKind::Hand;
        if (hG && in_->pressed) in_->activeId = id + 3;
        if (hM && in_->pressed) in_->activeId = id + 4;
        if (hG && in_->released && in_->activeId == id + 3) out.clickedAudioMode = (audioMode == 1) ? 0 : 1;
        if (hM && in_->released && in_->activeId == id + 4) out.clickedAudioMode = (audioMode == 2) ? 0 : 2;

        gfx_->drawRoundedRect(gRc, 5.f, gOn ? theme::withAlpha(pal_->accent, hG ? 0.28f : 0.18f) : pal_->bgWell,
                              gOn ? theme::withAlpha(pal_->accent, 0.55f) : pal_->borderSubtle, 1.0f);
        gfx_->drawText(gOn ? L"GAME AUDIO  ·  ON" : L"GAME AUDIO  ·  MUTED", gRc, 6, gOn ? pal_->textPrimary : pal_->textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        gfx_->drawRoundedRect(mRc, 5.f, mOn ? theme::withAlpha(pal_->statusOk, hM ? 0.26f : 0.16f) : pal_->bgWell,
                              mOn ? theme::withAlpha(pal_->statusOk, 0.52f) : pal_->borderSubtle, 1.0f);
        gfx_->drawText(mOn ? L"MIC TRACK  ·  ON" : L"MIC TRACK  ·  MUTED", mRc, 6, mOn ? pal_->textPrimary : pal_->textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else if (audioTracks == 1) {
        gfx_->drawRoundedRect({lane.left, ay, lane.right, ay + 18.f}, 5.f, pal_->bgWell, pal_->borderSubtle, 1.0f);
        gfx_->drawText(L"STEREO AUDIO  ·  AAC 48 kHz", {lane.left, ay, lane.right, ay + 18.f}, 6, pal_->textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    return out;
}

} // namespace snapback
