// widgets_extra.cpp — C++20, Windows Direct2D. Pure D2D buttons, Fluent toggles, safe flip-up icon dropdowns, toast.
#include "widgets.hpp"

#include <algorithm>
#include <cwctype>

namespace snapback {
namespace {
Rgba fromRgb(uint32_t rgb, float a) {
    return {((rgb >> 16) & 0xFF) / 255.f, ((rgb >> 8) & 0xFF) / 255.f, (rgb & 0xFF) / 255.f, a};
}
} // namespace

bool UiWidgets::toggle(int id, D2D1_RECT_F rc, const std::wstring& title, const std::wstring& desc, bool& val, bool enabled) {
    const float cy = (rc.top + rc.bottom) * 0.5f;
    const D2D1_RECT_F swRc{rc.right - 38.f, cy - 10.f, rc.right, cy + 10.f};
    const bool hov = enabled && noModal() && hit(rc);
    if (hov) in_->cursor = CursorKind::Hand;
    if (hov && in_->pressed) in_->activeId = id;
    const bool isPress = (in_->activeId == id && in_->down && hov);
    const bool fire = enabled && (in_->activeId == id && in_->released && hov);
    if (fire) val = !val;

    auto& a = anim(id, val ? 1.f : 0.f);
    a.value = step(a.value, val ? 1.f : 0.f, 24.f);
    a.hover = step(a.hover, hov ? 1.f : 0.f, 24.f);
    a.press = step(a.press, isPress ? 1.f : 0.f, 40.f);

    if (a.hover > 0.02f) {
        gfx_->drawRoundedRect(rc, 6.f, {1.f, 1.f, 1.f, 0.04f * a.hover}, {0, 0, 0, 0}, 0.f);
    }
    const float alpha = enabled ? 1.f : 0.42f;
    const Rgba trkFill = theme::lerpColor({0.135f, 0.152f, 0.200f, alpha}, theme::withAlpha(pal_->accent, alpha), a.value);
    const Rgba trkBrd = theme::lerpColor(theme::withAlpha(pal_->borderDefault, alpha), theme::withAlpha(pal_->accent, 0.9f * alpha), a.value);
    gfx_->drawRoundedRect(swRc, 10.f, trkFill, trkBrd, 1.0f);

    const float kw = 14.f + 3.f * a.press;
    const float kx = (swRc.left + 3.f) + ((swRc.right - swRc.left - 6.f - kw) * a.value);
    const Rgba kCol = theme::lerpColor(pal_->textSecondary, pal_->onAccent, a.value);
    gfx_->drawRoundedRect({kx, cy - 7.f, kx + kw, cy + 7.f}, 7.f, theme::withAlpha(kCol, alpha), {0, 0, 0, 0}, 0.f);

    const float padL = 6.f;
    if (desc.empty()) {
        gfx_->drawText(title, {rc.left + padL, rc.top, swRc.left - 10.f, rc.bottom}, 3, theme::withAlpha(pal_->textPrimary, alpha));
    } else {
        gfx_->drawText(title, {rc.left + padL, rc.top + 2.f, swRc.left - 10.f, cy + 1.f}, 3, theme::withAlpha(pal_->textPrimary, alpha));
        gfx_->drawText(desc, {rc.left + padL, cy, swRc.left - 10.f, rc.bottom - 2.f}, 4, theme::withAlpha(pal_->textMuted, alpha));
    }
    return fire;
}

void UiWidgets::drawItemIcon(const DropItem& item, D2D1_RECT_F rc, float alpha) {
    if (item.icon) {
        gfx_->dc()->DrawBitmap(item.icon, rc, alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        return;
    }
    gfx_->drawRoundedRect(rc, 5.f, fromRgb(item.brandRgb, 0.22f * alpha), fromRgb(item.brandRgb, 0.65f * alpha), 1.0f);
    wchar_t ch = L'?';
    for (wchar_t c : item.label) if (std::iswalnum(c)) { ch = static_cast<wchar_t>(std::towupper(c)); break; }
    gfx_->drawText(std::wstring(1, ch), rc, 6, {0.96f, 0.98f, 1.f, alpha}, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void UiWidgets::drawItemBadge(const DropItem& item, D2D1_RECT_F rc, float alpha) {
    if (item.badge.empty()) return;
    const Rgba col = (item.badge == L"GAME") ? pal_->statusOk : (item.badge == L"AUTO" ? pal_->accent : fromRgb(item.brandRgb, 1.f));
    gfx_->drawRoundedRect(rc, 4.f, theme::withAlpha(col, 0.15f * alpha), theme::withAlpha(col, 0.44f * alpha), 0.8f);
    gfx_->drawText(item.badge, rc, 6, theme::withAlpha(col, 0.95f * alpha), DWRITE_TEXT_ALIGNMENT_CENTER);
}

bool UiWidgets::applyCommittedDrop(int id, int count, int& activeIdx) {
    if (committedDropId_ == id && committedDropIdx_ >= 0 && committedDropIdx_ < count) {
        const bool diff = (activeIdx != committedDropIdx_);
        activeIdx = committedDropIdx_;
        committedDropId_ = 0; committedDropIdx_ = -1;
        return diff;
    }
    return false;
}

bool UiWidgets::iconDropdown(int id, D2D1_RECT_F rc, const std::wstring& label, const std::vector<DropItem>& items, int& activeIdx) {
    if (items.empty()) return false;
    const bool changed = applyCommittedDrop(id, static_cast<int>(items.size()), activeIdx);
    const float topOff = label.empty() ? 0.f : 18.f;
    if (!label.empty()) gfx_->drawText(label, {rc.left, rc.top, rc.right, rc.top + 15.f}, 4, pal_->textMuted);
    const D2D1_RECT_F box{rc.left, rc.top + topOff, rc.right, rc.bottom};
    const bool open = (in_->openDropdownId == id), hov = hit(box) && (noModal() || open);
    if (hov) in_->cursor = CursorKind::Hand;
    auto& a = anim(id, 0.f);
    a.hover = step(a.hover, (hov || open) ? 1.f : 0.f, 24.f);

    const Rgba bg = theme::lerpColor(pal_->bgControl, pal_->bgControlHover, a.hover);
    const Rgba brd = open ? theme::withAlpha(pal_->accent, 0.80f) : theme::lerpColor(pal_->borderDefault, pal_->borderStrong, a.hover);
    gfx_->drawRoundedRect(box, 7.f, bg, brd, 1.0f);
    gfx_->drawTopSheen(box, 7.f, 0.08f);

    const int safe = std::clamp(activeIdx, 0, static_cast<int>(items.size()) - 1);
    const auto& cur = items[static_cast<size_t>(safe)];
    const float cy = (box.top + box.bottom) * 0.5f;
    drawItemIcon(cur, {box.left + 9.f, cy - 10.f, box.left + 29.f, cy + 10.f}, 1.0f);
    const float rightPad = cur.badge.empty() ? 28.f : 74.f;
    gfx_->drawText(cur.label, {box.left + 38.f, box.top, box.right - rightPad, box.bottom}, 2, pal_->textPrimary);
    if (!cur.badge.empty()) drawItemBadge(cur, {box.right - 68.f, cy - 8.5f, box.right - 28.f, cy + 8.5f}, 1.0f);

    const float cx = box.right - 14.f, dir = open ? -1.f : 1.f;
    gfx_->setColor(pal_->textSecondary);
    gfx_->dc()->DrawLine({cx - 3.8f, cy - 1.8f * dir}, {cx, cy + 2.2f * dir}, gfx_->brush(), 1.5f, gfx_->roundStroke());
    gfx_->dc()->DrawLine({cx, cy + 2.2f * dir}, {cx + 3.8f, cy - 1.8f * dir}, gfx_->brush(), 1.5f, gfx_->roundStroke());

    if (hit(box) && in_->pressed) {
        in_->openDropdownId = open ? 0 : id;
        popupDropScroll_ = 0.f;
    }
    if (in_->openDropdownId == id) {
        popupDropId_ = id; popupDropCur_ = safe; popupDropRc_ = box;
        popupDropItems_ = items; popupRichIcons_ = true;
    } else anim(9000 + id, 0.f).value = 0.f;
    return changed;
}

bool UiWidgets::dropdown(int id, D2D1_RECT_F rc, const std::wstring& label, const std::vector<std::wstring>& items, int& activeIdx) {
    if (items.empty()) return false;
    const bool changed = applyCommittedDrop(id, static_cast<int>(items.size()), activeIdx);
    const float topOff = label.empty() ? 0.f : 18.f;
    if (!label.empty()) gfx_->drawText(label, {rc.left, rc.top, rc.right, rc.top + 15.f}, 4, pal_->textMuted);
    const D2D1_RECT_F box{rc.left, rc.top + topOff, rc.right, rc.bottom};
    const bool open = (in_->openDropdownId == id), hov = hit(box) && (noModal() || open);
    if (hov) in_->cursor = CursorKind::Hand;
    auto& a = anim(id, 0.f);
    a.hover = step(a.hover, (hov || open) ? 1.f : 0.f, 24.f);

    const Rgba bg = theme::lerpColor(pal_->bgControl, pal_->bgControlHover, a.hover);
    const Rgba brd = open ? theme::withAlpha(pal_->accent, 0.80f) : theme::lerpColor(pal_->borderDefault, pal_->borderStrong, a.hover);
    gfx_->drawRoundedRect(box, 7.f, bg, brd, 1.0f);
    gfx_->drawTopSheen(box, 7.f, 0.08f);

    const int safe = std::clamp(activeIdx, 0, static_cast<int>(items.size()) - 1);
    gfx_->drawText(items[static_cast<size_t>(safe)], {box.left + 11.f, box.top, box.right - 26.f, box.bottom}, 3, pal_->textPrimary);
    const float cx = box.right - 14.f, cy = (box.top + box.bottom) * 0.5f, dir = open ? -1.f : 1.f;
    gfx_->setColor(pal_->textSecondary);
    gfx_->dc()->DrawLine({cx - 3.8f, cy - 1.8f * dir}, {cx, cy + 2.2f * dir}, gfx_->brush(), 1.5f, gfx_->roundStroke());
    gfx_->dc()->DrawLine({cx, cy + 2.2f * dir}, {cx + 3.8f, cy - 1.8f * dir}, gfx_->brush(), 1.5f, gfx_->roundStroke());

    if (hit(box) && in_->pressed) {
        in_->openDropdownId = open ? 0 : id;
        popupDropScroll_ = 0.f;
    }
    if (in_->openDropdownId == id) {
        popupDropId_ = id; popupDropCur_ = safe; popupDropRc_ = box;
        popupDropItems_.clear();
        for (const auto& s : items) popupDropItems_.push_back({s, L"", L"", nullptr, 0x60A5FA, false});
        popupRichIcons_ = false;
    } else anim(9000 + id, 0.f).value = 0.f;
    return changed;
}

bool UiWidgets::button(int id, D2D1_RECT_F rc, const std::wstring& label, BtnStyle style, bool enabled, const std::wstring& keyHint) {
    auto& a = anim(id, 0.f);
    const bool hov = enabled && noModal() && hit(rc);
    if (hov) in_->cursor = CursorKind::Hand;
    if (hov && in_->pressed) in_->activeId = id;
    const bool isPress = enabled && (in_->activeId == id && in_->down && hov);
    const bool fire = enabled && (in_->activeId == id && in_->released && hov);

    a.hover = step(a.hover, hov ? 1.f : 0.f, 26.f);
    a.press = step(a.press, isPress ? 1.f : 0.f, 46.f);

    Rgba fill{}, brd{}, txt{};
    float sheen = 0.0f;
    if (!enabled) {
        fill = {0.082f, 0.092f, 0.118f, 0.65f}; brd = pal_->borderSubtle; txt = pal_->textMuted;
    } else if (style == BtnStyle::Primary) {
        fill = theme::lerpColor(pal_->accent, theme::scaleRgb(pal_->accent, 1.12f), a.hover);
        fill = theme::lerpColor(fill, theme::scaleRgb(pal_->accent, 0.86f), a.press);
        brd = theme::withAlpha(theme::lerpColor(pal_->accent, {1, 1, 1, 1}, 0.35f), 0.72f);
        txt = pal_->onAccent; sheen = 0.22f * (1.f - a.press);
    } else if (style == BtnStyle::Danger) {
        fill = theme::lerpColor(pal_->statusDanger, theme::scaleRgb(pal_->statusDanger, 1.12f), a.hover);
        fill = theme::lerpColor(fill, theme::scaleRgb(pal_->statusDanger, 0.84f), a.press);
        brd = theme::withAlpha({1.f, 0.65f, 0.65f, 1.f}, 0.55f);
        txt = {1.f, 1.f, 1.f, 1.f}; sheen = 0.16f * (1.f - a.press);
    } else if (style == BtnStyle::Ghost) {
        fill = {1.f, 1.f, 1.f, 0.075f * a.hover + 0.04f * a.press};
        brd = {1.f, 1.f, 1.f, 0.09f * a.hover};
        txt = theme::lerpColor(pal_->textSecondary, pal_->textPrimary, a.hover);
    } else {
        fill = theme::lerpColor(pal_->bgControl, pal_->bgControlHover, a.hover);
        fill = theme::lerpColor(fill, pal_->bgControlPress, a.press);
        brd = theme::lerpColor(pal_->borderDefault, pal_->borderStrong, a.hover);
        txt = pal_->textPrimary; sheen = 0.08f * (1.f - a.press);
    }

    D2D1::Matrix3x2F prev{};
    const bool scaleIt = (a.press > 0.01f);
    if (scaleIt) {
        gfx_->dc()->GetTransform(&prev);
        const float s = 1.f - 0.018f * a.press;
        gfx_->dc()->SetTransform(D2D1::Matrix3x2F::Scale(s, s, {(rc.left + rc.right) * 0.5f, (rc.top + rc.bottom) * 0.5f}) * prev);
    }
    gfx_->drawRoundedRect(rc, 7.f, fill, brd, 1.0f);
    if (sheen > 0.005f) gfx_->drawTopSheen(rc, 7.f, sheen);
    if (!keyHint.empty() && (rc.right - rc.left) > 150.f) {
        const float kw = std::clamp(static_cast<float>(keyHint.size()) * 6.8f + 16.f, 42.f, 94.f);
        const float cy = (rc.top + rc.bottom) * 0.5f;
        const D2D1_RECT_F kc{rc.right - kw - 10.f, cy - 10.f, rc.right - 10.f, cy + 10.f};
        gfx_->drawText(label, {rc.left + 14.f, rc.top, kc.left - 8.f, rc.bottom}, 2, txt);
        gfx_->drawRoundedRect(kc, 5.f, {0.f, 0.f, 0.f, style == BtnStyle::Primary ? 0.24f : 0.35f},
                              {1.f, 1.f, 1.f, style == BtnStyle::Primary ? 0.26f : 0.14f}, 1.0f);
        gfx_->drawText(keyHint, kc, 6, txt, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        gfx_->drawText(label, {rc.left + 6.f, rc.top, rc.right - 6.f, rc.bottom}, 2, txt, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    if (scaleIt) gfx_->dc()->SetTransform(prev);
    return fire;
}

bool UiWidgets::iconButton(int id, D2D1_RECT_F rc, IconKind icon, bool active, BtnStyle style, bool enabled) {
    auto& a = anim(id, active ? 1.f : 0.f);
    const bool hov = enabled && noModal() && hit(rc);
    if (hov) in_->cursor = CursorKind::Hand;
    if (hov && in_->pressed) in_->activeId = id;
    const bool isPress = enabled && (in_->activeId == id && in_->down && hov);
    const bool fire = enabled && (in_->activeId == id && in_->released && hov);

    a.hover = step(a.hover, hov ? 1.f : 0.f, 26.f);
    a.value = step(a.value, active ? 1.f : 0.f, 24.f);
    a.press = step(a.press, isPress ? 1.f : 0.f, 46.f);

    Rgba bg{}, brd{}, fg{};
    if (!enabled) {
        bg = {0, 0, 0, 0}; brd = pal_->borderSubtle; fg = pal_->textMuted;
    } else if (style == BtnStyle::Danger) {
        const float t = active ? 1.f : a.hover;
        bg = theme::lerpColor({0, 0, 0, 0}, pal_->statusDanger, t);
        brd = theme::withAlpha(pal_->statusDanger, active ? 0.85f : 0.70f * a.hover);
        fg = theme::lerpColor(pal_->textSecondary, {1.f, 1.f, 1.f, 1.f}, t);
    } else if (active) {
        bg = theme::withAlpha(pal_->accent, 0.20f + 0.08f * a.hover);
        brd = theme::withAlpha(pal_->accent, 0.65f);
        fg = pal_->accent;
    } else if (style == BtnStyle::Secondary) {
        bg = theme::lerpColor(pal_->bgControl, pal_->bgControlHover, a.hover);
        brd = theme::lerpColor(pal_->borderDefault, pal_->borderStrong, a.hover);
        fg = theme::lerpColor(pal_->textSecondary, pal_->textPrimary, a.hover);
    } else {
        bg = {1.f, 1.f, 1.f, 0.08f * a.hover + 0.04f * a.press};
        brd = {1.f, 1.f, 1.f, 0.10f * a.hover};
        fg = theme::lerpColor(pal_->textSecondary, pal_->textPrimary, a.hover);
    }
    gfx_->drawRoundedRect(rc, 7.f, bg, brd, 1.0f);
    gfx_->drawIcon(icon, rc, fg);
    return fire;
}

void UiWidgets::toast(D2D1_RECT_F anchor, const ToastState& t) {
    if (t.timer <= 0.f || t.text.empty()) return;
    const float alpha = std::clamp(t.timer * 2.5f, 0.f, 1.f);
    const D2D1_RECT_F rc{anchor.right - 290.f, anchor.top + 8.f, anchor.right - 12.f, anchor.top + 42.f};
    gfx_->drawDropShadow(rc, 9.f, alpha);
    gfx_->drawRoundedRect(rc, 9.f, theme::withAlpha(pal_->bgElevated, 0.98f * alpha),
                          theme::withAlpha(pal_->accent, 0.55f * alpha), 1.0f);
    const float cy = (rc.top + rc.bottom) * 0.5f;
    gfx_->setColor(theme::withAlpha(pal_->accent, alpha));
    gfx_->dc()->FillEllipse(D2D1::Ellipse({rc.left + 16.f, cy}, 4.f, 4.f), gfx_->brush());
    gfx_->drawText(t.text, {rc.left + 28.f, rc.top, rc.right - 10.f, rc.bottom}, 3, theme::withAlpha(pal_->textPrimary, alpha));
}

void UiWidgets::endPopups() {
    if (popupDropId_ != 0 && !popupDropItems_.empty()) {
        auto& pa = anim(9000 + popupDropId_, 0.f);
        pa.value = step(pa.value, 1.f, 28.f);
        const float rowH = popupRichIcons_ ? 34.f : 28.f;
        const int maxVis = popupRichIcons_ ? 8 : 7;
        const int total = static_cast<int>(popupDropItems_.size());
        const float fullH = rowH * static_cast<float>(std::min(total, maxVis)) + 8.f;
        const float maxSc = std::max(0.f, rowH * static_cast<float>(total) - (fullH - 8.f));

        // Flip upward automatically when near bottom of window!
        const bool flipUp = (popupDropRc_.bottom + 6.f + fullH > in_->winH - 12.f) && (popupDropRc_.top - 6.f - fullH >= 12.f);
        const float topY = flipUp ? (popupDropRc_.top - 4.f - fullH) : (popupDropRc_.bottom + 4.f);
        const D2D1_RECT_F pr{popupDropRc_.left, topY, popupDropRc_.right, topY + fullH};

        if (hit(pr) && std::abs(in_->wheelDelta) > 0.1f) popupDropScroll_ = std::clamp(popupDropScroll_ - in_->wheelDelta, 0.f, maxSc);
        popupDropScroll_ = std::clamp(popupDropScroll_, 0.f, maxSc);

        const float a = theme::easeOutCubic(pa.value);
        gfx_->drawDropShadow(pr, 9.f, a);
        gfx_->drawRoundedRect(pr, 9.f, theme::withAlpha(pal_->bgElevated, 0.99f * a), theme::withAlpha(pal_->borderStrong, a), 1.0f);

        const D2D1_RECT_F inner{std::floor(pr.left + 4.f), std::floor(pr.top + 4.f), std::ceil(pr.right - 4.f), std::ceil(pr.bottom - 4.f)};
        gfx_->dc()->PushAxisAlignedClip(inner, D2D1_ANTIALIAS_MODE_ALIASED);
        bool picked = false;
        for (int i = 0; i < total; ++i) {
            const float y0 = inner.top + i * rowH - popupDropScroll_;
            const D2D1_RECT_F rr{inner.left, y0, inner.right - (maxSc > 1.f ? 8.f : 0.f), y0 + rowH};
            if (rr.bottom < inner.top || rr.top > inner.bottom) continue;
            const bool hov = hit(inner) && hit(rr), sel = (i == popupDropCur_);
            if (hov) in_->cursor = CursorKind::Hand;
            if (hov || sel) gfx_->drawRoundedRect(rr, 6.f, sel ? theme::withAlpha(pal_->accent, 0.16f * a) : Rgba{1.f, 1.f, 1.f, 0.06f * a}, {0, 0, 0, 0}, 0.f);
            const auto& it = popupDropItems_[static_cast<size_t>(i)];
            const float cy = (rr.top + rr.bottom) * 0.5f;
            if (popupRichIcons_) {
                drawItemIcon(it, {rr.left + 6.f, cy - 10.f, rr.left + 26.f, cy + 10.f}, a);
                const float rightEdge = rr.right - (it.badge.empty() ? 24.f : 66.f);
                if (!it.sub.empty()) {
                    gfx_->drawText(it.label, {rr.left + 35.f, rr.top + 2.f, rightEdge, cy + 1.f}, 2, theme::withAlpha(pal_->textPrimary, a));
                    gfx_->drawText(it.sub, {rr.left + 35.f, cy, rightEdge, rr.bottom - 2.f}, 4, theme::withAlpha(pal_->textMuted, a));
                } else {
                    gfx_->drawText(it.label, {rr.left + 35.f, rr.top, rightEdge, rr.bottom}, 2, theme::withAlpha(pal_->textPrimary, a));
                }
                if (!it.badge.empty()) drawItemBadge(it, {rr.right - 60.f, cy - 8.f, rr.right - 22.f, cy + 8.f}, a);
            } else {
                gfx_->drawText(it.label, {rr.left + 10.f, rr.top, rr.right - 26.f, rr.bottom}, 3, theme::withAlpha(pal_->textPrimary, a));
            }
            if (sel) gfx_->drawIcon(IconKind::Check, {rr.right - 20.f, cy - 7.f, rr.right - 6.f, cy + 7.f}, theme::withAlpha(pal_->accent, a));
            if (hov && in_->released) { committedDropId_ = popupDropId_; committedDropIdx_ = i; in_->openDropdownId = 0; pa.value = 0.f; picked = true; }
        }
        gfx_->dc()->PopAxisAlignedClip();

        if (maxSc > 1.f) {
            const float th = std::max(24.f, (inner.bottom - inner.top) * ((fullH - 8.f) / (rowH * total)));
            const float ty = inner.top + ((inner.bottom - inner.top) - th) * (popupDropScroll_ / maxSc);
            gfx_->drawRoundedRect({pr.right - 6.f, ty, pr.right - 2.5f, ty + th}, 2.f, {1, 1, 1, 0.25f * a}, {0, 0, 0, 0}, 0.f);
        }
        if (in_->pressed && !picked && !hit(popupDropRc_) && !hit(pr)) { in_->openDropdownId = 0; pa.value = 0.f; }
    }
    if (!in_->down && in_->released) in_->activeId = 0;
}

} // namespace snapback
