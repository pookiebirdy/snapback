// widgets_extra.cpp — C++20, Windows Direct2D/D3D11. Toggles, icon dropdowns, mini-slider, buttons, popups.
#include "widgets.hpp"

#include <algorithm>
#include <cwctype>

namespace snapback {
namespace {
Rgba fromRgb(uint32_t rgb, float a) {
    return {((rgb >> 16) & 0xFF) / 255.f, ((rgb >> 8) & 0xFF) / 255.f, (rgb & 0xFF) / 255.f, a};
}
} // namespace

bool UiWidgets::miniSlider(int id, D2D1_RECT_F rc, float& val, float minV, float maxV) {
    bool changed = false;
    const float w = std::max(1.f, rc.right - rc.left), cy = (rc.top + rc.bottom) * 0.5f;
    const bool hov = (in_->openDropdownId == 0 && hit({rc.left - 5.f, rc.top - 4.f, rc.right + 5.f, rc.bottom + 4.f}));
    if (hov && in_->pressed) in_->activeId = id;
    if (in_->activeId == id && in_->down) {
        const float n = std::clamp((in_->mx - rc.left) / w, 0.f, 1.f);
        const float nv = minV + n * (maxV - minV);
        if (std::abs(nv - val) > 1e-3f) { val = nv; changed = true; }
    }
    const float n = std::clamp((val - minV) / std::max(1e-4f, maxV - minV), 0.f, 1.f);
    const float kx = rc.left + w * n;
    gfx_->drawRoundedRect({rc.left, cy - 2.f, rc.right, cy + 2.f}, 2.f, {0.14f, 0.16f, 0.22f, 0.90f}, {0, 0, 0, 0}, 0.f);
    gfx_->drawRoundedRect({rc.left, cy - 2.f, std::max(rc.left + 2.f, kx), cy + 2.f}, 2.f, pal_->accent, {0, 0, 0, 0}, 0.f);
    gfx_->setColor({0.97f, 0.98f, 1.f, 1.f});
    gfx_->dc()->FillEllipse(D2D1::Ellipse({kx, cy}, hov || in_->activeId == id ? 5.f : 4.f, hov || in_->activeId == id ? 5.f : 4.f), gfx_->brush());
    return changed;
}

bool UiWidgets::toggle(int id, D2D1_RECT_F rc, const std::wstring& title, const std::wstring& desc, bool& val) {
    bool changed = false;
    const D2D1_RECT_F swRc{rc.right - 44.f, rc.top + 3.f, rc.right, rc.top + 24.f};
    const bool hov = (in_->openDropdownId == 0 && in_->openPickerId == 0 && hit(rc));
    if (hov && in_->pressed) { val = !val; changed = true; }
    auto& a = anim(id, val ? 1.f : 0.f);
    a.value = theme::springStep(a.value, val ? 1.f : 0.f, 18.f, in_->dt, style_->smoothAnims);
    a.hover = theme::springStep(a.hover, hov ? 1.f : 0.f, 16.f, in_->dt, style_->smoothAnims);
    if (a.hover > 0.02f) {
        gfx_->drawRoundedRect({rc.left - 5.f, rc.top - 2.f, rc.right + 5.f, rc.bottom + 2.f}, 7.f,
                              {0.08f, 0.09f, 0.12f, 0.28f * a.hover}, theme::withAlpha(pal_->accent, 0.28f * a.hover), 0.9f);
    }
    bg_->queueSdf({{swRc.left, swRc.top, swRc.right, swRc.bottom}, {2.0f, a.value, a.hover, in_->timeSec},
                   {pal_->accent.r, pal_->accent.g, pal_->accent.b, style_->bloomIntensity},
                   {static_cast<float>(bg_->width()), static_cast<float>(bg_->height()), 1.0f, 0.0f}});
    gfx_->drawText(title, {rc.left + a.hover * 2.f, rc.top, swRc.left - 8.f, desc.empty() ? rc.bottom : rc.top + 17.f}, 2,
                   theme::lerpColor(pal_->textPrimary, {1.f, 1.f, 1.f, 1.f}, a.hover));
    if (!desc.empty()) gfx_->drawText(desc, {rc.left + a.hover * 2.f, rc.top + 17.f, swRc.left - 8.f, rc.bottom}, 3, pal_->textMuted);
    return changed;
}

void UiWidgets::drawItemIcon(const DropItem& item, D2D1_RECT_F rc, float alpha) {
    if (item.icon) {
        gfx_->dc()->DrawBitmap(item.icon, rc, alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        return;
    }
    const Rgba br = fromRgb(item.brandRgb, 0.26f * alpha);
    const Rgba bd = fromRgb(item.brandRgb, 0.72f * alpha);
    gfx_->drawRoundedRect(rc, 5.f, br, bd, 1.0f);
    wchar_t ch = L'?';
    for (wchar_t c : item.label) if (std::iswalnum(c)) { ch = static_cast<wchar_t>(std::towupper(c)); break; }
    gfx_->drawText(std::wstring(1, ch), rc, 4, {0.96f, 0.98f, 1.f, alpha}, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void UiWidgets::drawItemBadge(const DropItem& item, D2D1_RECT_F rc, float alpha) {
    if (item.badge.empty()) return;
    const Rgba col = (item.badge == L"GAME") ? pal_->statusOk : (item.badge == L"AUTO" ? pal_->accent : fromRgb(item.brandRgb, 1.f));
    gfx_->drawRoundedRect(rc, 4.f, theme::withAlpha(col, 0.16f * alpha), theme::withAlpha(col, 0.45f * alpha), 0.8f);
    gfx_->drawText(item.badge, rc, 4, theme::withAlpha(col, 0.95f * alpha), DWRITE_TEXT_ALIGNMENT_CENTER);
}

bool UiWidgets::iconDropdown(int id, D2D1_RECT_F rc, const std::wstring& label, const std::vector<DropItem>& items, int& activeIdx) {
    if (items.empty()) return false;
    gfx_->drawText(label, {rc.left, rc.top, rc.right, rc.top + 15.f}, 3, pal_->textMuted);
    const D2D1_RECT_F box{rc.left, rc.top + 17.f, rc.right, rc.bottom};
    const bool open = (in_->openDropdownId == id), hov = hit(box);
    auto& a = anim(id, 0.f);
    a.hover = theme::springStep(a.hover, (hov || open) ? 1.f : 0.f, 16.f, in_->dt, style_->smoothAnims);
    a.value = theme::springStep(a.value, open ? -1.f : 1.f, 18.f, in_->dt, style_->smoothAnims);
    gfx_->drawRoundedRect(box, 8.f, theme::lerpColor({0.028f, 0.032f, 0.044f, 0.95f}, {0.06f, 0.07f, 0.10f, 0.98f}, a.hover),
                          theme::lerpColor({1.f, 1.f, 1.f, 0.12f}, theme::withAlpha(pal_->accent, 0.62f), a.hover), 1.0f);
    const int safe = std::clamp(activeIdx, 0, static_cast<int>(items.size()) - 1);
    const auto& cur = items[static_cast<size_t>(safe)];
    const float cy = (box.top + box.bottom) * 0.5f;
    drawItemIcon(cur, {box.left + 8.f, cy - 9.f, box.left + 26.f, cy + 9.f}, 1.0f);
    const float rightPad = cur.badge.empty() ? 24.f : 68.f;
    gfx_->drawText(cur.label, {box.left + 33.f, box.top, box.right - rightPad, box.bottom}, 2, pal_->textPrimary);
    if (!cur.badge.empty()) drawItemBadge(cur, {box.right - 64.f, cy - 8.f, box.right - 26.f, cy + 8.f}, 1.0f);
    const float cx = box.right - 13.f, dir = a.value;
    gfx_->setColor(pal_->textMuted);
    gfx_->dc()->DrawLine({cx - 3.5f, cy - 2.f * dir}, {cx, cy + 2.2f * dir}, gfx_->brush(), 1.4f);
    gfx_->dc()->DrawLine({cx, cy + 2.2f * dir}, {cx + 3.5f, cy - 2.f * dir}, gfx_->brush(), 1.4f);
    if (hit(box) && in_->pressed && (in_->openDropdownId == 0 || open)) { in_->openDropdownId = open ? 0 : id; popupDropScroll_ = 0.f; }
    if (in_->openDropdownId == id) { popupDropId_ = id; popupDropRc_ = box; popupDropItems_ = items; popupDropVal_ = &activeIdx; popupRichIcons_ = true; }
    else anim(9000 + id, 0.f).value = 0.f;
    return false;
}

bool UiWidgets::dropdown(int id, D2D1_RECT_F rc, const std::wstring& label, const std::vector<std::wstring>& items, int& activeIdx) {
    if (items.empty()) return false;
    gfx_->drawText(label, {rc.left, rc.top, rc.right, rc.top + 15.f}, 3, pal_->textMuted);
    const D2D1_RECT_F box{rc.left, rc.top + 17.f, rc.right, rc.bottom};
    const bool open = (in_->openDropdownId == id), hov = hit(box);
    auto& a = anim(id, 0.f);
    a.hover = theme::springStep(a.hover, (hov || open) ? 1.f : 0.f, 16.f, in_->dt, style_->smoothAnims);
    a.value = theme::springStep(a.value, open ? -1.f : 1.f, 18.f, in_->dt, style_->smoothAnims);
    gfx_->drawRoundedRect(box, 7.f, theme::lerpColor({0.028f, 0.032f, 0.044f, 0.95f}, {0.06f, 0.07f, 0.10f, 0.98f}, a.hover),
                          theme::lerpColor({1.f, 1.f, 1.f, 0.12f}, theme::withAlpha(pal_->accent, 0.60f), a.hover), 1.0f);
    const int safe = std::clamp(activeIdx, 0, static_cast<int>(items.size()) - 1);
    gfx_->drawText(items[static_cast<size_t>(safe)], {box.left + 10.f, box.top, box.right - 24.f, box.bottom}, 2, pal_->textPrimary);
    const float cx = box.right - 13.f, cy = (box.top + box.bottom) * 0.5f, dir = a.value;
    gfx_->setColor(pal_->textMuted);
    gfx_->dc()->DrawLine({cx - 3.5f, cy - 2.f * dir}, {cx, cy + 2.2f * dir}, gfx_->brush(), 1.4f);
    gfx_->dc()->DrawLine({cx, cy + 2.2f * dir}, {cx + 3.5f, cy - 2.f * dir}, gfx_->brush(), 1.4f);
    if (hit(box) && in_->pressed && (in_->openDropdownId == 0 || open)) { in_->openDropdownId = open ? 0 : id; popupDropScroll_ = 0.f; }
    if (in_->openDropdownId == id) {
        popupDropId_ = id; popupDropRc_ = box; popupDropItems_.clear();
        for (const auto& s : items) popupDropItems_.push_back({s, L"", L"", nullptr, 0x60A5FA, false});
        popupDropVal_ = &activeIdx; popupRichIcons_ = false;
    } else anim(9000 + id, 0.f).value = 0.f;
    return false;
}

bool UiWidgets::button(int id, D2D1_RECT_F rc, const std::wstring& label, bool primary, bool enabled) {
    auto& a = anim(id, 0.f);
    const bool hov = enabled && (in_->openDropdownId == 0 && in_->openPickerId == 0) && hit(rc);
    a.hover = theme::springStep(a.hover, hov ? 1.f : 0.f, 16.f, in_->dt, style_->smoothAnims);
    a.press = theme::springStep(a.press, (hov && in_->down) ? 1.f : 0.f, 24.f, in_->dt, style_->smoothAnims);
    bg_->queueSdf({{rc.left, rc.top, rc.right, rc.bottom}, {5.0f, (primary && enabled) ? 1.f : 0.f, a.hover, in_->timeSec},
                   {pal_->accent.r, pal_->accent.g, pal_->accent.b, style_->bloomIntensity},
                   {static_cast<float>(bg_->width()), static_cast<float>(bg_->height()), enabled ? 1.f : 0.72f, a.press}});
    topLabels_.push_back({label, rc, !enabled ? theme::withAlpha(pal_->textMuted, 0.92f) : theme::lerpColor(pal_->textPrimary, {1.f, 1.f, 1.f, 1.f}, a.hover)});
    return hov && in_->pressed;
}

bool UiWidgets::iconButton(int id, D2D1_RECT_F rc, IconKind icon, bool active) {
    auto& a = anim(id, active ? 1.f : 0.f);
    const bool hov = (in_->openDropdownId == 0 && in_->openPickerId == 0) && hit(rc);
    a.hover = theme::springStep(a.hover, hov ? 1.f : 0.f, 18.f, in_->dt, style_->smoothAnims);
    a.value = theme::springStep(a.value, active ? 1.f : 0.f, 16.f, in_->dt, style_->smoothAnims);
    const Rgba bg = theme::lerpColor({0.04f, 0.045f, 0.065f, 0.85f}, theme::withAlpha(pal_->accent, 0.25f), std::max(a.value, a.hover * 0.6f));
    const Rgba brd = theme::lerpColor({1.f, 1.f, 1.f, 0.11f}, theme::withAlpha(pal_->accent, 0.72f), std::max(a.value, a.hover));
    gfx_->drawRoundedRect(rc, 7.f, bg, brd, 1.0f);
    gfx_->drawIcon(icon, rc, active || hov ? Rgba{1, 1, 1, 1} : pal_->textMuted);
    return hov && in_->pressed;
}

void UiWidgets::toast(D2D1_RECT_F anchor, const ToastState& t) {
    if (t.timer <= 0.f || t.text.empty()) return;
    const float alpha = std::clamp(t.timer * 2.f, 0.f, 1.f);
    const D2D1_RECT_F rc{anchor.right - 300.f, anchor.bottom - 34.f, anchor.right, anchor.bottom};
    gfx_->drawRoundedRect(rc, 14.f, theme::withAlpha(pal_->cardElevated, 0.96f * alpha),
                          theme::withAlpha(pal_->accent, 0.58f * alpha), 1.0f);
    const float cx = rc.left + 16.f, cy = (rc.top + rc.bottom) * 0.5f;
    bg_->queueSdf({{cx - 6.5f, cy - 6.5f, cx + 6.5f, cy + 6.5f}, {1.0f, alpha, 0.f, in_->timeSec},
                   {pal_->accent.r, pal_->accent.g, pal_->accent.b, style_->bloomIntensity},
                   {static_cast<float>(bg_->width()), static_cast<float>(bg_->height()), alpha, 0.0f}});
    gfx_->drawText(t.text, {rc.left + 29.f, rc.top, rc.right - 10.f, rc.bottom}, 3, theme::withAlpha(pal_->textPrimary, alpha));
}

bool UiWidgets::endPopupsAndTopIcons() {
    bool changed = false;
    for (const auto& tg : topGlyphs_) gfx_->drawIcon(tg.kind, tg.rc, tg.col);
    for (const auto& tl : topLabels_) gfx_->drawText(tl.text, tl.rc, 2, tl.col, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (popupDropId_ != 0 && popupDropVal_ != nullptr) {
        auto& pa = anim(9000 + popupDropId_, 0.f);
        pa.value = theme::springStep(pa.value, 1.f, 22.f, in_->dt, style_->smoothAnims);
        const float rowH = popupRichIcons_ ? 32.f : 26.f;
        const int maxVis = popupRichIcons_ ? 9 : 8;
        const int total = static_cast<int>(popupDropItems_.size());
        const float visH = rowH * static_cast<float>(std::min(total, maxVis)) + 8.f;
        const float maxSc = std::max(0.f, rowH * static_cast<float>(total) - (visH - 8.f));
        const D2D1_RECT_F pr{popupDropRc_.left, popupDropRc_.bottom + 4.f, popupDropRc_.right, popupDropRc_.bottom + 4.f + visH * pa.value};
        if (hit(pr) && std::abs(in_->wheelDelta) > 0.1f) popupDropScroll_ = std::clamp(popupDropScroll_ - in_->wheelDelta, 0.f, maxSc);
        popupDropScroll_ = std::clamp(popupDropScroll_, 0.f, maxSc);
        gfx_->drawRoundedRect(pr, 10.f, theme::withAlpha(pal_->cardElevated, 0.98f * pa.value), theme::withAlpha(pal_->accent, 0.50f * pa.value), 1.0f);
        const D2D1_RECT_F inner{pr.left + 4.f, pr.top + 4.f, pr.right - 4.f, pr.bottom - 4.f};
        gfx_->dc()->PushAxisAlignedClip(inner, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        for (int i = 0; i < total; ++i) {
            const float y0 = inner.top + i * rowH * pa.value - popupDropScroll_;
            const D2D1_RECT_F rr{inner.left, y0, inner.right - (maxSc > 1.f ? 8.f : 0.f), y0 + rowH * pa.value};
            if (rr.bottom < inner.top || rr.top > inner.bottom) continue;
            const bool hov = hit(inner) && hit(rr);
            if (hov || i == *popupDropVal_) gfx_->drawRoundedRect(rr, 7.f, {0.13f, 0.17f, 0.25f, (hov ? 0.96f : 0.65f) * pa.value}, {0, 0, 0, 0}, 0.f);
            const auto& it = popupDropItems_[static_cast<size_t>(i)];
            if (popupRichIcons_) {
                const float cy = (rr.top + rr.bottom) * 0.5f;
                drawItemIcon(it, {rr.left + 6.f, cy - 10.f, rr.left + 26.f, cy + 10.f}, pa.value);
                const float rightEdge = rr.right - (it.badge.empty() ? 8.f : 50.f);
                if (!it.sub.empty()) {
                    gfx_->drawText(it.label, {rr.left + 34.f, rr.top + 2.f, rightEdge, cy + 1.f}, 2, theme::withAlpha(pal_->textPrimary, pa.value));
                    gfx_->drawText(it.sub, {rr.left + 34.f, cy, rightEdge, rr.bottom - 2.f}, 4, theme::withAlpha(pal_->textMuted, 0.85f * pa.value));
                } else {
                    gfx_->drawText(it.label, {rr.left + 34.f, rr.top, rightEdge, rr.bottom}, 2, theme::withAlpha(pal_->textPrimary, pa.value));
                }
                if (!it.badge.empty()) drawItemBadge(it, {rr.right - 44.f, cy - 8.f, rr.right - 6.f, cy + 8.f}, pa.value);
            } else {
                gfx_->drawText(it.label, {rr.left + 10.f, rr.top, rr.right - 8.f, rr.bottom}, 2, theme::withAlpha(pal_->textPrimary, pa.value));
            }
            if (hov && in_->pressed) { *popupDropVal_ = i; in_->openDropdownId = 0; pa.value = 0.f; changed = true; }
        }
        gfx_->dc()->PopAxisAlignedClip();
        if (maxSc > 1.f && pa.value > 0.7f) {
            const float trackH = inner.bottom - inner.top;
            const float thumbH = std::max(22.f, trackH * ((visH - 8.f) / (rowH * total)));
            const float thumbY = inner.top + (trackH - thumbH) * (popupDropScroll_ / maxSc);
            gfx_->drawRoundedRect({pr.right - 6.f, thumbY, pr.right - 2.5f, thumbY + thumbH}, 2.f, {1, 1, 1, 0.28f}, {0, 0, 0, 0}, 0.f);
        }
        if (in_->pressed && !changed && !hit(popupDropRc_) && !hit(pr)) { in_->openDropdownId = 0; pa.value = 0.f; }
    }
    return changed;
}

} // namespace snapback
