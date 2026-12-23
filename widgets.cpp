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
    const float prog = (durSec > 0.01) ? std::clamp(static_cast<float>(posSec / durSec), 0.f, 1.f) : 0.f;
    gfx_->drawRoundedRect({rc.left, cy - 2.5f, rc.right, cy + 2.5f}, 2.5f, {0.05f, 0.055f, 0.075f, 0.96f}, pal_->borderOuter, 0.8f);
    const float inX = rc.left + w * std::clamp(trimIn, 0.f, 1.f), outX = rc.left + w * std::clamp(trimOut, 0.f, 1.f);
    gfx_->drawRoundedRect({inX, cy - 2.5f, std::max(inX + 2.f, outX), cy + 2.5f}, 2.f, theme::withAlpha(pal_->accent, 0.28f), {0, 0, 0, 0}, 0.f);
    const float curX = rc.left + w * prog;
    gfx_->drawRoundedRect({rc.left, cy - 2.5f, std::max(rc.left + 2.f, curX), cy + 2.5f}, 2.5f, pal_->accent, {0, 0, 0, 0}, 0.f);
    // Amber GOP-entropy action-peak markers
    gfx_->setColor(pal_->peakAmber);
    for (float pk : momentPeaks) {
        const float px = rc.left + w * std::clamp(pk, 0.f, 1.f);
        gfx_->dc()->DrawLine({px, cy - 8.f}, {px, cy - 3.5f}, gfx_->brush(), 2.0f);
    }
    gfx_->drawRadialGlow({curX, cy}, 7.f, 7.f, pal_->accent, 0.58f);
    gfx_->setColor({0.98f, 0.99f, 1.0f, 1.0f});
    gfx_->dc()->FillEllipse(D2D1::Ellipse({curX, cy}, 5.0f, 5.0f), gfx_->brush());
    gfx_->dc()->DrawLine({inX, cy - 8.f}, {inX, cy + 8.f}, gfx_->brush(), 1.8f);
    gfx_->dc()->DrawLine({outX, cy - 8.f}, {outX, cy + 8.f}, gfx_->brush(), 1.8f);

    const bool hov = (in_->openDropdownId == 0 && hit({rc.left - 4.f, rc.top, rc.right + 4.f, rc.bottom}));
    if (hov && in_->pressed) in_->activeId = id;
    if (in_->activeId == id && in_->down && durSec > 0.01) {
        outSeekSec = std::clamp((in_->mx - rc.left) / w, 0.f, 1.f) * durSec;
        return true;
    }
    return false;
}

} // namespace snapback
