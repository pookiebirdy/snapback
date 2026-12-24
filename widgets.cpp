// widgets.cpp — C++20, Windows Direct2D/D3D11. Segmented pills, hairline sliders, peak-tick timeline scrubber.
#include "widgets.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace snapback {

void UiWidgets::beginFrame(SceneBg* bg, GfxD2D* gfx, const theme::Palette* pal, const StyleConfig* style, UiInput* inp) {
    bg_ = bg; gfx_ = gfx; pal_ = pal; style_ = style; in_ = inp;
    topGlyphs_.clear(); topLabels_.clear();
    popupDropId_ = 0; popupDropVal_ = nullptr;
    if (!in_->down && in_->released) in_->activeId = 0;
}

WidgetAnim& UiWidgets::anim(int id, float initVal) {
    return anims_.try_emplace(id, WidgetAnim{0.f, initVal, 0.f}).first->second;
}

bool UiWidgets::hit(D2D1_RECT_F rc) const {
    return in_->mx >= rc.left && in_->mx <= rc.right && in_->my >= rc.top && in_->my <= rc.bottom;
}

bool UiWidgets::clicked(D2D1_RECT_F rc) const {
    return in_->pressed && in_->openDropdownId == 0 && in_->openPickerId == 0 && hit(rc);
}

bool UiWidgets::navItem(int id, D2D1_RECT_F rc, IconKind icon, const std::wstring& label, int badgeCount, bool selected) {
    auto& a = anim(id, selected ? 1.f : 0.f);
    const bool hov = (in_->openDropdownId == 0 && hit(rc));
    a.hover = theme::springStep(a.hover, hov ? 1.f : 0.f, 16.f, in_->dt, style_->smoothAnims);
    a.value = theme::springStep(a.value, selected ? 1.f : 0.f, 14.f, in_->dt, style_->smoothAnims);
    const float h = rc.bottom - rc.top, cy = (rc.top + rc.bottom) * 0.5f, cx = rc.left + h * 0.5f, rr = h * 0.5f - 5.5f;
    gfx_->drawRoundedRect(rc, 9.f, theme::lerpColor({0.024f, 0.026f, 0.036f, 0.72f}, {0.055f, 0.062f, 0.088f, 0.96f}, std::max(a.value, a.hover * 0.7f)),
                          theme::lerpColor({1.f, 1.f, 1.f, 0.08f}, theme::withAlpha(pal_->accent, 0.48f), std::max(a.value, a.hover)), 1.0f);
    bg_->queueSdf({{cx - rr, cy - rr, cx + rr, cy + rr}, {1.0f, std::clamp(a.value + a.hover * 0.55f, 0.f, 1.f), a.hover, in_->timeSec},
                   {pal_->accent.r, pal_->accent.g, pal_->accent.b, style_->bloomIntensity},
                   {static_cast<float>(bg_->width()), static_cast<float>(bg_->height()), 1.0f, 0.0f}});
    topGlyphs_.push_back({icon, {cx - 9.f, cy - 9.f, cx + 9.f, cy + 9.f}, theme::lerpColor(pal_->textMuted, {1, 1, 1, 1}, std::max(a.value, a.hover))});
    gfx_->drawText(label, {cx + h * 0.5f + 2.f, rc.top, rc.right - 34.f, rc.bottom}, 1, theme::lerpColor(pal_->textMuted, pal_->textPrimary, std::max(a.value, a.hover * 0.75f)));
    if (badgeCount > 0) {
        const D2D1_RECT_F br{rc.right - 30.f, cy - 9.f, rc.right - 8.f, cy + 9.f};
        gfx_->drawRoundedRect(br, 9.f, theme::withAlpha(pal_->accent, 0.22f), theme::withAlpha(pal_->accent, 0.35f), 0.9f);
        gfx_->drawText(std::to_wstring(badgeCount), br, 4, pal_->textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    return hov && in_->pressed;
}

bool UiWidgets::segmented(int id, D2D1_RECT_F rc, const std::vector<std::wstring>& labels, int& activeIdx) {
    if (labels.empty()) return false;
    bool changed = false;
    const float rad = (rc.bottom - rc.top) * 0.5f;
    gfx_->drawRoundedRect(rc, rad, {0.022f, 0.024f, 0.034f, 0.94f}, pal_->borderOuter, 1.0f);
    const float segW = (rc.right - rc.left - 6.f) / static_cast<float>(labels.size());
    auto& a = anim(id, static_cast<float>(activeIdx));
    a.value = theme::springStep(a.value, static_cast<float>(activeIdx), 18.f, in_->dt, style_->smoothAnims);
    const float ax = rc.left + 3.f + a.value * segW;
    gfx_->drawRoundedRect({ax, rc.top + 3.f, ax + segW, rc.bottom - 3.f}, rad - 2.f,
                          {0.075f, 0.088f, 0.125f, 0.98f}, theme::withAlpha(pal_->accent, 0.62f), 1.0f);
    for (int i = 0; i < static_cast<int>(labels.size()); ++i) {
        const D2D1_RECT_F sr{rc.left + 3.f + i * segW, rc.top + 2.f, rc.left + 3.f + (i + 1) * segW, rc.bottom - 2.f};
        const bool sel = (i == activeIdx), sh = (in_->openDropdownId == 0 && in_->openPickerId == 0 && hit(sr));
        gfx_->drawText(labels[static_cast<size_t>(i)], sr, 3, sel || sh ? pal_->textPrimary : pal_->textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        if (sh && in_->pressed && !sel) { activeIdx = i; changed = true; }
    }
    return changed;
}

bool UiWidgets::colorOrbs(int id, D2D1_RECT_F rc, int& activeIdx, bool& useCustom) {
    bool changed = false;
    const float step = (rc.right - rc.left) / static_cast<float>(theme::kAccents.size()), cy = rc.top + 14.f;
    for (int i = 0; i < static_cast<int>(theme::kAccents.size()); ++i) {
        const float cx = rc.left + step * (i + 0.5f);
        const bool sel = (!useCustom && activeIdx == i);
        const Rgba col = theme::kAccents[static_cast<size_t>(i)].color;
        const D2D1_RECT_F pill{cx - 17.f, cy - 7.5f, cx + 17.f, cy + 7.5f};
        const bool hov = (in_->openDropdownId == 0 && hit({pill.left - 3.f, pill.top - 4.f, pill.right + 3.f, pill.bottom + 4.f}));
        auto& a = anim(id * 20 + i, hov ? 1.f : 0.f);
        a.hover = theme::springStep(a.hover, hov ? 1.f : 0.f, 18.f, in_->dt, style_->smoothAnims);
        bg_->queueSdf({{pill.left, pill.top, pill.right, pill.bottom}, {4.0f, sel ? 1.f : 0.f, a.hover, in_->timeSec},
                       {col.r, col.g, col.b, style_->bloomIntensity},
                       {static_cast<float>(bg_->width()), static_cast<float>(bg_->height()), 1.0f, 0.0f}});
        if (sel) gfx_->drawRoundedRect({pill.left - 2.f, pill.top - 2.f, pill.right + 2.f, pill.bottom + 2.f}, 9.f, {0, 0, 0, 0}, {0.94f, 0.97f, 1.f, 0.85f}, 1.0f);
        if (hov && in_->pressed) { activeIdx = i; useCustom = false; changed = true; }
    }
    return changed;
}

bool UiWidgets::slider(int id, D2D1_RECT_F rc, const std::wstring& label, float& val, float minV, float maxV, const wchar_t* unitSuffix) {
    bool changed = false;
    gfx_->drawText(label, {rc.left, rc.top, rc.right - 72.f, rc.top + 17.f}, 2, pal_->textPrimary);
    wchar_t buf[32]{};
    std::swprintf(buf, 32, (maxV - minV <= 2.5f) ? L"%.2f%s" : L"%.0f%s", val, unitSuffix ? unitSuffix : L"");
    gfx_->drawText(buf, {rc.right - 72.f, rc.top, rc.right, rc.top + 17.f}, 4, {0.84f, 0.91f, 1.0f, 1.0f}, DWRITE_TEXT_ALIGNMENT_TRAILING);

    const float ty = rc.top + 27.f;
    const bool hov = (in_->openDropdownId == 0 && in_->openPickerId == 0 && hit({rc.left - 6.f, ty - 10.f, rc.right + 6.f, ty + 12.f}));
    if (hov && in_->pressed) in_->activeId = id;
    if (in_->activeId == id && in_->down) {
        const float norm = std::clamp((in_->mx - rc.left) / std::max(1.f, rc.right - rc.left), 0.f, 1.f);
        const float nv = minV + norm * (maxV - minV);
        if (std::abs(nv - val) > 1e-4f) { val = nv; changed = true; }
    }
    const float norm = std::clamp((val - minV) / std::max(1e-4f, maxV - minV), 0.f, 1.f);
    auto& a = anim(id, norm);
    a.value = theme::springStep(a.value, norm, 24.f, in_->dt, style_->smoothAnims);
    a.hover = theme::springStep(a.hover, hov ? 1.f : 0.f, 16.f, in_->dt, style_->smoothAnims);
    bg_->queueSdf({{rc.left, ty - 8.f, rc.right, ty + 8.f}, {3.0f, a.value, a.hover, in_->timeSec},
                   {pal_->accent.r, pal_->accent.g, pal_->accent.b, style_->bloomIntensity},
                   {static_cast<float>(bg_->width()), static_cast<float>(bg_->height()), 1.0f, 0.0f}});
    return changed;
}

bool UiWidgets::timelineScrubber(int id, D2D1_RECT_F rc, double posSec, double durSec, float trimIn, float trimOut,
                                 const std::vector<float>& momentPeaks, double& outSeekSec) {
    const float w = std::max(1.f, rc.right - rc.left), cy = (rc.top + rc.bottom) * 0.5f;
    const bool hov = (in_->openDropdownId == 0 && hit({rc.left - 6.f, rc.top - 4.f, rc.right + 6.f, rc.bottom + 4.f}));
    if (hov && in_->pressed) in_->activeId = id;
    const bool dragging = (in_->activeId == id && in_->down);
    const float hoverNorm = std::clamp((in_->mx - rc.left) / w, 0.f, 1.f);
    const bool emitSeek = (durSec > 0.01) && ((hov && in_->pressed) || (in_->activeId == id && in_->released));
    static float lastDragSent = -1.f;
    bool dragSeek = false;
    if (dragging && durSec > 0.01 && std::abs(hoverNorm - lastDragSent) > 0.04f) { dragSeek = true; lastDragSent = hoverNorm; }
    if (emitSeek) lastDragSent = hoverNorm;

    auto& a = anim(id, 0.f);
    a.hover = theme::springStep(a.hover, (hov || dragging) ? 1.f : 0.f, 20.f, in_->dt, style_->smoothAnims);
    const float trackHalf = 1.9f + 1.1f * a.hover;
    const float prog = dragging ? hoverNorm : ((durSec > 0.01) ? std::clamp(static_cast<float>(posSec / durSec), 0.f, 1.f) : 0.f);
    const float curX = rc.left + w * prog;
    gfx_->drawRoundedRect({rc.left, cy - trackHalf, rc.right, cy + trackHalf}, trackHalf, {0.10f, 0.12f, 0.17f, 0.88f}, {1.f, 1.f, 1.f, 0.07f}, 0.6f);
    if (hov && !dragging && durSec > 0.01) {
        const float hx = rc.left + w * hoverNorm;
        gfx_->drawRoundedRect({rc.left, cy - trackHalf, std::max(rc.left + 2.f, hx), cy + trackHalf}, trackHalf, {1.f, 1.f, 1.f, 0.16f}, {0, 0, 0, 0}, 0.f);
    }
    const bool hasTrim = (trimIn > 0.005f || trimOut < 0.995f);
    const float inX = rc.left + w * std::clamp(trimIn, 0.f, 1.f), outX = rc.left + w * std::clamp(trimOut, 0.f, 1.f);
    if (hasTrim) gfx_->drawRoundedRect({inX, cy - trackHalf, std::max(inX + 2.f, outX), cy + trackHalf}, trackHalf, theme::withAlpha(pal_->accent, 0.34f), {0, 0, 0, 0}, 0.f);
    gfx_->drawRoundedRect({rc.left, cy - trackHalf, std::max(rc.left + 2.f, curX), cy + trackHalf}, trackHalf, pal_->accent, {0, 0, 0, 0}, 0.f);
    gfx_->setColor(pal_->peakAmber);
    for (float pk : momentPeaks) { const float px = rc.left + w * std::clamp(pk, 0.f, 1.f); gfx_->dc()->DrawLine({px, cy - 8.f}, {px, cy - 4.f}, gfx_->brush(), 2.0f); }
    const float knobR = 4.6f + 1.8f * a.hover;
    if (a.hover > 0.05f) gfx_->drawRadialGlow({curX, cy}, 10.f + 4.f * a.hover, 10.f + 4.f * a.hover, pal_->accent, 0.55f * a.hover);
    gfx_->setColor({0.98f, 0.99f, 1.0f, 1.0f});
    gfx_->dc()->FillEllipse(D2D1::Ellipse({curX, cy}, knobR, knobR), gfx_->brush());
    if (hasTrim) {
        gfx_->setColor(theme::withAlpha(pal_->accent, 0.95f));
        gfx_->drawRoundedRect({inX - 1.5f, cy - 7.5f, inX + 1.5f, cy + 7.5f}, 1.5f, pal_->accent, {1, 1, 1, 0.6f}, 0.6f);
        gfx_->drawRoundedRect({outX - 1.5f, cy - 7.5f, outX + 1.5f, cy + 7.5f}, 1.5f, pal_->accent, {1, 1, 1, 0.6f}, 0.6f);
    }
    if ((hov || dragging) && durSec > 0.01) {
        const float tx = std::clamp(rc.left + w * hoverNorm, rc.left + 22.f, rc.right - 22.f);
        const D2D1_RECT_F tip{tx - 24.f, rc.top - 24.f, tx + 24.f, rc.top - 4.f};
        gfx_->drawRoundedRect(tip, 6.f, {0.04f, 0.05f, 0.08f, 0.94f}, theme::withAlpha(pal_->accent, 0.45f), 0.9f);
        gfx_->drawText(theme::fmtDuration(hoverNorm * durSec), tip, 4, pal_->textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    if (emitSeek || dragSeek) { outSeekSec = hoverNorm * durSec; return true; }
    return false;
}

TimelineResult UiWidgets::studioTimeline(int id, D2D1_RECT_F rc, double posSec, double durSec,
                                         float& trimIn, float& trimOut, const std::vector<float>& momentPeaks,
                                         int audioTracks, int audioMode) {
    TimelineResult out{};
    const float w = std::max(1.f, rc.right - rc.left);
    const D2D1_RECT_F lane{rc.left, rc.top, rc.right, rc.top + 28.f};
    const float inX = lane.left + w * std::clamp(trimIn, 0.f, 1.f);
    const float outX = lane.left + w * std::clamp(trimOut, 0.f, 1.f);
    const float hoverNorm = std::clamp((in_->mx - lane.left) / w, 0.f, 1.f);
    const int idIn = id + 1, idOut = id + 2;

    const bool hovIn = (in_->openDropdownId == 0 && durSec > 0.5 && hit({inX - 8.f, lane.top - 2.f, inX + 8.f, lane.bottom + 2.f}));
    const bool hovOut = (in_->openDropdownId == 0 && durSec > 0.5 && hit({outX - 8.f, lane.top - 2.f, outX + 8.f, lane.bottom + 2.f}));
    const bool hovLane = (in_->openDropdownId == 0 && hit({lane.left - 6.f, lane.top - 3.f, lane.right + 6.f, lane.bottom + 3.f}));

    if (in_->pressed && durSec > 0.05) {
        if (hovIn && (!hovOut || std::abs(in_->mx - inX) <= std::abs(in_->mx - outX))) in_->activeId = idIn;
        else if (hovOut) in_->activeId = idOut;
        else if (hovLane) in_->activeId = id;
    }

    static float lastSent = -1.f;
    const bool dragIn = (in_->activeId == idIn && in_->down);
    const bool dragOut = (in_->activeId == idOut && in_->down);
    const bool dragPlay = (in_->activeId == id && in_->down);
    const float minSpan = (durSec > 0.5) ? std::max(0.02f, static_cast<float>(0.35 / durSec)) : 0.04f;

    if (dragIn && durSec > 0.5) {
        const float ni = std::clamp(hoverNorm, 0.f, std::max(0.f, trimOut - minSpan));
        if (std::abs(ni - trimIn) > 1e-4f) { trimIn = ni; out.trimChanged = true; }
        if (std::abs(ni - lastSent) > 0.025f) { out.seekChanged = true; out.seekSec = ni * durSec; lastSent = ni; }
    } else if (dragOut && durSec > 0.5) {
        const float no = std::clamp(hoverNorm, std::min(1.f, trimIn + minSpan), 1.f);
        if (std::abs(no - trimOut) > 1e-4f) { trimOut = no; out.trimChanged = true; }
        if (std::abs(no - lastSent) > 0.025f) { out.seekChanged = true; out.seekSec = no * durSec; lastSent = no; }
    } else if (durSec > 0.01) {
        if ((hovLane && in_->pressed && in_->activeId == id) || (in_->activeId == id && in_->released)) {
            out.seekChanged = true; out.seekSec = hoverNorm * durSec; lastSent = hoverNorm;
        } else if (dragPlay && std::abs(hoverNorm - lastSent) > 0.03f) {
            out.seekChanged = true; out.seekSec = hoverNorm * durSec; lastSent = hoverNorm;
        }
    }
    if (in_->released && (in_->activeId == idIn || in_->activeId == idOut) && durSec > 0.5) {
        out.seekChanged = true; out.seekSec = ((in_->activeId == idIn) ? trimIn : trimOut) * durSec;
    }

    // Track base + out-of-trim shading + active kept clip bar
    gfx_->drawRoundedRect(lane, 7.f, {0.030f, 0.034f, 0.048f, 0.94f}, {1, 1, 1, 0.09f}, 1.0f);
    const float curInX = lane.left + w * std::clamp(trimIn, 0.f, 1.f);
    const float curOutX = lane.left + w * std::clamp(trimOut, 0.f, 1.f);
    const bool trimmed = (trimIn > 0.004f || trimOut < 0.996f);
    if (curInX > lane.left + 2.f) gfx_->drawRoundedRect({lane.left + 1.f, lane.top + 1.f, curInX, lane.bottom - 1.f}, 6.f, {0.01f, 0.012f, 0.018f, 0.68f}, {0, 0, 0, 0}, 0.f);
    if (curOutX < lane.right - 2.f) gfx_->drawRoundedRect({curOutX, lane.top + 1.f, lane.right - 1.f, lane.bottom - 1.f}, 6.f, {0.01f, 0.012f, 0.018f, 0.68f}, {0, 0, 0, 0}, 0.f);

    const float prog = dragPlay ? hoverNorm : ((durSec > 0.01) ? std::clamp(static_cast<float>(posSec / durSec), 0.f, 1.f) : 0.f);
    const float curX = lane.left + w * prog;
    gfx_->drawRoundedRect({curInX, lane.top + 2.f, std::max(curInX + 4.f, curOutX), lane.bottom - 2.f}, 5.f,
                          theme::withAlpha(pal_->accent, trimmed ? 0.22f : 0.13f),
                          theme::withAlpha(pal_->accent, trimmed ? 0.72f : 0.30f), 1.0f);
    if (curX > curInX + 2.f) {
        gfx_->drawRoundedRect({curInX + 1.f, lane.top + 3.f, std::min(curOutX - 1.f, curX), lane.bottom - 3.f}, 4.f,
                              theme::withAlpha(pal_->accent, 0.34f), {0, 0, 0, 0}, 0.f);
    }

    // Action-peak ticks along upper lane edge
    gfx_->setColor(pal_->peakAmber);
    for (float pk : momentPeaks) {
        const float px = lane.left + w * std::clamp(pk, 0.f, 1.f);
        gfx_->dc()->DrawLine({px, lane.top + 3.f}, {px, lane.top + 10.f}, gfx_->brush(), 2.2f);
    }

    // Left (In) & Right (Out) draggable trim bracket handles
    auto drawHandle = [&](float hx, bool active) {
        const Rgba col = active ? Rgba{1.f, 1.f, 1.f, 1.f} : pal_->accent;
        gfx_->drawRoundedRect({hx - 4.5f, lane.top - 1.f, hx + 4.5f, lane.bottom + 1.f}, 3.5f, col, {0.02f, 0.03f, 0.05f, 0.85f}, 0.8f);
        gfx_->setColor({0.04f, 0.06f, 0.10f, 0.90f});
        gfx_->dc()->DrawLine({hx, lane.top + 7.f}, {hx, lane.bottom - 7.f}, gfx_->brush(), 1.4f);
    };
    drawHandle(curInX, hovIn || dragIn);
    drawHandle(curOutX, hovOut || dragOut);

    // Playhead needle & pill cap
    gfx_->setColor({0.98f, 0.99f, 1.f, 0.98f});
    gfx_->dc()->DrawLine({curX, lane.top - 2.f}, {curX, lane.bottom + 2.f}, gfx_->brush(), 2.0f);
    gfx_->dc()->FillEllipse(D2D1::Ellipse({curX, lane.top - 1.f}, 4.2f, 4.2f), gfx_->brush());

    // Hover or drag timecode tooltip
    if ((hovLane || dragIn || dragOut || dragPlay) && durSec > 0.05) {
        const float tipN = dragIn ? trimIn : (dragOut ? trimOut : hoverNorm);
        const float tx = std::clamp(lane.left + w * tipN, lane.left + 26.f, lane.right - 26.f);
        const D2D1_RECT_F tip{tx - 26.f, lane.top - 24.f, tx + 26.f, lane.top - 5.f};
        gfx_->drawRoundedRect(tip, 6.f, {0.04f, 0.05f, 0.08f, 0.96f}, theme::withAlpha(pal_->accent, 0.55f), 0.9f);
        gfx_->drawText(theme::fmtDuration(tipN * durSec), tip, 4, pal_->textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // Audio track indicator strip under the video trim lane
    const float ay = lane.bottom + 5.f;
    if (audioTracks > 1) {
        const float half = (w - 6.f) * 0.5f;
        const bool gOn = (audioMode == 0 || audioMode == 1), mOn = (audioMode == 0 || audioMode == 2);
        gfx_->drawRoundedRect({lane.left, ay, lane.left + half, ay + 12.f}, 4.f,
                              gOn ? theme::withAlpha(pal_->accent, 0.22f) : Rgba{1, 1, 1, 0.04f},
                              gOn ? theme::withAlpha(pal_->accent, 0.50f) : Rgba{1, 1, 1, 0.08f}, 0.8f);
        gfx_->drawText(L"GAME TRACK", {lane.left, ay, lane.left + half, ay + 12.f}, 4, gOn ? pal_->textPrimary : pal_->textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        gfx_->drawRoundedRect({lane.left + half + 6.f, ay, lane.right, ay + 12.f}, 4.f,
                              mOn ? theme::withAlpha(pal_->statusOk, 0.20f) : Rgba{1, 1, 1, 0.04f},
                              mOn ? theme::withAlpha(pal_->statusOk, 0.48f) : Rgba{1, 1, 1, 0.08f}, 0.8f);
        gfx_->drawText(L"MIC TRACK", {lane.left + half + 6.f, ay, lane.right, ay + 12.f}, 4, mOn ? pal_->textPrimary : pal_->textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else if (audioTracks == 1) {
        gfx_->drawRoundedRect({lane.left, ay, lane.right, ay + 12.f}, 4.f, {1, 1, 1, 0.045f}, {1, 1, 1, 0.08f}, 0.8f);
        gfx_->drawText(L"AUDIO TRACK  ·  STEREO AAC", {lane.left, ay, lane.right, ay + 12.f}, 4, pal_->textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    return out;
}

} // namespace snapback
