// widgets_extra.cpp — C++20, Windows Direct2D. Matte obsidian buttons, toggles, peak meters, origin-scale dropdowns, toast.
#include "widgets.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>

namespace snapback {
namespace {

Rgba fromRgb(uint32_t rgb, float a) {
    return {((rgb >> 16) & 0xFF) / 255.f, ((rgb >> 8) & 0xFF) / 255.f, (rgb & 0xFF) / 255.f, a};
}

float estBtnTextWidth(const std::wstring& s, float avgCharW) {
    float w = 0.0f;
    for (wchar_t ch : s) {
        if (ch == L'i' || ch == L'l' || ch == L'!' || ch == L'.' || ch == L':' || ch == L' ') w += avgCharW * 0.52f;
        else if (ch == L'm' || ch == L'w' || ch == L'M' || ch == L'W') w += avgCharW * 1.28f;
        else w += avgCharW;
    }
    return w;
}

float stepMotionSpring(anim::UiMotion* motion, anim::SpringFloat& sf, float target,
                       const anim::SpringSpec& sp, bool* outMoved) {
    (void)outMoved;
    return motion->stepSpring(sf, target, sp);
}

} // namespace

void UiWidgets::peakMeterBar(D2D1_RECT_F rc, const std::wstring& label, float level01, float hold01,
                             Rgba fillCol, bool enabled) {
    if (!gfx_ || !gfx_->dc() || !pal_) return;
    const float alpha = enabled ? 1.0f : 0.40f;
    const float cy = (rc.top + rc.bottom) * 0.5f;
    const float labelW = label.empty() ? 0.0f : 72.0f;
    const float dbW = 54.0f;
    const float trkL = rc.left + labelW;
    const float trkR = std::max(trkL + 24.0f, rc.right - dbW);
    const float trkW = trkR - trkL;
    const float hh = 3.5f;

    if (!label.empty()) {
        gfx_->drawText(label, {rc.left, rc.top, trkL - 8.f, rc.bottom}, 4,
                       theme::withAlpha(pal_->textMuted, alpha));
    }

    // Recessed obsidian track
    const D2D1_RECT_F trk{trkL, cy - hh, trkR, cy + hh};
    gfx_->drawRoundedRect(trk, hh, pal_->bgChrome, pal_->borderDefault, 1.0f);

    // Subtle dB reference notches (-24, -12, -6 dB)
    static constexpr float kDbTicks[] = {0.25f, 0.50f, 0.75f};
    gfx_->setColor({1.f, 1.f, 1.f, 0.16f * alpha});
    for (float u : kDbTicks) {
        const float tx = gfx_->snapHalfPx(trkL + trkW * u);
        gfx_->dc()->DrawLine({tx, trk.top + 1.f}, {tx, trk.bottom - 1.f}, gfx_->brush(), 1.0f);
    }

    const float lvl = enabled ? std::clamp(level01, 0.0f, 1.0f) : 0.0f;
    const float hld = enabled ? std::clamp(hold01, 0.0f, 1.0f) : 0.0f;

    if (lvl > 0.004f) {
        const float fillEnd = trkL + trkW * lvl;
        const Rgba colBase = fillCol;
        const float seg1End = std::min(fillEnd, trkL + trkW * 0.72f);
        if (seg1End > trkL + 0.5f) {
            gfx_->drawRoundedRect({trkL, cy - hh, seg1End, cy + hh}, hh,
                                  theme::withAlpha(colBase, alpha), {0, 0, 0, 0}, 0.f);
        }
        if (fillEnd > trkL + trkW * 0.72f) {
            const float seg2End = std::min(fillEnd, trkL + trkW * 0.90f);
            gfx_->setColor(theme::withAlpha(pal_->statusWarn, alpha));
            gfx_->dc()->FillRectangle({trkL + trkW * 0.72f, cy - hh, seg2End, cy + hh}, gfx_->brush());
        }
        if (fillEnd > trkL + trkW * 0.90f) {
            gfx_->drawRoundedRect({trkL + trkW * 0.90f, cy - hh, fillEnd, cy + hh}, hh,
                                  theme::withAlpha(pal_->statusDanger, alpha), {0, 0, 0, 0}, 0.f);
        }
    }

    // Crisp 2px peak-hold indicator
    if (hld > 0.01f) {
        const float hx = gfx_->snapPx(trkL + trkW * hld);
        const Rgba hCol = (hld >= 0.95f) ? pal_->statusDanger : ((hld >= 0.78f) ? pal_->statusWarn : pal_->textPrimary);
        gfx_->setColor(theme::withAlpha(hCol, 0.95f * alpha));
        gfx_->dc()->FillRectangle({hx - 1.0f, cy - hh - 2.0f, hx + 1.0f, cy + hh + 2.0f}, gfx_->brush());
    }

    // Tabular dB readout
    wchar_t dbBuf[24]{};
    const float ref = std::max(lvl, hld);
    if (!enabled || ref < 0.002f) {
        std::swprintf(dbBuf, 24, L"-\u221E dB");
    } else {
        const float db = std::clamp(20.0f * std::log10(ref), -60.0f, 0.0f);
        std::swprintf(dbBuf, 24, L"%.0f dB", db);
    }
    const Rgba txtCol = (hld >= 0.95f && enabled) ? pal_->statusDanger : pal_->textSecondary;
    gfx_->drawText(dbBuf, {trkR + 6.f, rc.top, rc.right, rc.bottom}, 6,
                   theme::withAlpha(txtCol, alpha), DWRITE_TEXT_ALIGNMENT_TRAILING);
}

bool UiWidgets::toggle(int id, D2D1_RECT_F rc, const std::wstring& title, const std::wstring& desc,
                       bool& val, bool enabled) {
    if (!gfx_ || !gfx_->dc() || !pal_ || !in_) return false;
    const float cy = (rc.top + rc.bottom) * 0.5f;
    const D2D1_RECT_F swRc{rc.right - 38.f, cy - 10.f, rc.right, cy + 10.f};
    const bool hov = enabled && noModal() && hit(rc);
    if (hov) in_->cursor = CursorKind::Hand;
    if (hov && in_->pressed) in_->activeId = id;
    const bool isPress = enabled && (in_->activeId == id && in_->down && hov);
    const bool fire = enabled && (in_->activeId == id && in_->released && hov);
    if (fire) val = !val;

    float vAnim = val ? 1.f : 0.f, hv = 0.f, pr = 0.f;
    if (motion_) {
        auto& wm = motion_->widget(id, val ? 1.f : 0.f);
        vAnim = stepMotionSpring(motion_, wm.value, val ? 1.f : 0.f, anim::presets::kToggle, &anyAnimMoved_);
        hv = stepMotionSpring(motion_, wm.hover, hov ? 1.f : 0.f, anim::presets::kHover, &anyAnimMoved_);
        pr = stepMotionSpring(motion_, wm.press, isPress ? 1.f : 0.f, anim::presets::kPress, &anyAnimMoved_);
    } else {
        auto& a = anim(id, val ? 1.f : 0.f);
        vAnim = a.value = step(a.value, val ? 1.f : 0.f, 26.f);
        hv = a.hover = step(a.hover, hov ? 1.f : 0.f, 26.f);
        pr = a.press = step(a.press, isPress ? 1.f : 0.f, 44.f);
    }

    if (hv > 0.02f) {
        gfx_->drawRoundedRect({rc.left - 8.f, rc.top, rc.right + 8.f, rc.bottom}, 7.f,
                              theme::withAlpha(pal_->bgGhostHover, pal_->bgGhostHover.a * hv), {0, 0, 0, 0}, 0.f);
    }
    const float alpha = enabled ? 1.f : 0.42f;
    const Rgba trkFill = theme::lerpColor(theme::withAlpha(pal_->bgWell, alpha),
                                          theme::withAlpha(pal_->accent, alpha), vAnim);
    const Rgba trkBrd = theme::lerpColor(theme::withAlpha(pal_->borderDefault, alpha),
                                         theme::withAlpha(pal_->accent, 0.85f * alpha), vAnim);
    gfx_->drawRoundedRect(swRc, 10.f, trkFill, trkBrd, 1.0f);

    const float kw = 14.f + 2.5f * pr;
    const float kx = (swRc.left + 3.f) + ((swRc.right - swRc.left - 6.f - kw) * vAnim);
    const Rgba kCol = theme::lerpColor(pal_->textSecondary, pal_->onAccent, vAnim);
    gfx_->drawRoundedRect({kx, cy - 7.f, kx + kw, cy + 7.f}, 7.f, theme::withAlpha(kCol, alpha), {0, 0, 0, 0}, 0.f);

    const float padL = 0.f;
    if (desc.empty()) {
        gfx_->drawText(title, {rc.left + padL, rc.top, swRc.left - 10.f, rc.bottom}, 3,
                       theme::withAlpha(pal_->textPrimary, alpha));
    } else {
        gfx_->drawText(title, {rc.left + padL, rc.top + 2.f, swRc.left - 10.f, cy + 1.f}, 3,
                       theme::withAlpha(pal_->textPrimary, alpha));
        gfx_->drawText(desc, {rc.left + padL, cy, swRc.left - 10.f, rc.bottom - 2.f}, 4,
                       theme::withAlpha(pal_->textMuted, alpha));
    }
    return fire;
}

void UiWidgets::drawItemIcon(const DropItem& item, D2D1_RECT_F rc, float alpha) {
    if (!gfx_ || !gfx_->dc()) return;
    if (item.icon) {
        gfx_->dc()->DrawBitmap(item.icon, rc, alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        return;
    }
    gfx_->drawRoundedRect(rc, 5.f, fromRgb(item.brandRgb, 0.20f * alpha), fromRgb(item.brandRgb, 0.55f * alpha), 1.0f);
    wchar_t ch = L'?';
    for (wchar_t c : item.label) {
        if (std::iswalnum(c)) { ch = static_cast<wchar_t>(std::towupper(c)); break; }
    }
    gfx_->drawText(std::wstring(1, ch), rc, 6, {0.96f, 0.96f, 0.97f, alpha}, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void UiWidgets::drawItemBadge(const DropItem& item, D2D1_RECT_F rc, float alpha) {
    if (!gfx_ || !pal_ || item.badge.empty()) return;
    const Rgba col = (item.badge == L"GAME") ? pal_->statusOk
                   : (item.badge == L"AUTO" ? pal_->textPrimary : fromRgb(item.brandRgb, 1.f));
    gfx_->drawRoundedRect(rc, 4.f, theme::withAlpha(col, 0.14f * alpha), theme::withAlpha(col, 0.36f * alpha), 0.8f);
    gfx_->drawText(item.badge, rc, 6, theme::withAlpha(col, 0.95f * alpha), DWRITE_TEXT_ALIGNMENT_CENTER);
}

bool UiWidgets::applyCommittedDrop(int id, int count, int& activeIdx) {
    if (committedDropId_ == id && committedDropIdx_ >= 0 && committedDropIdx_ < count) {
        const bool diff = (activeIdx != committedDropIdx_);
        activeIdx = committedDropIdx_;
        committedDropId_ = 0;
        committedDropIdx_ = -1;
        return diff;
    }
    return false;
}

bool UiWidgets::iconDropdown(int id, D2D1_RECT_F rc, const std::wstring& label,
                             const std::vector<DropItem>& items, int& activeIdx) {
    if (!gfx_ || !gfx_->dc() || !pal_ || !in_ || items.empty()) return false;
    const bool changed = applyCommittedDrop(id, static_cast<int>(items.size()), activeIdx);
    const float topOff = label.empty() ? 0.f : 18.f;
    if (!label.empty()) gfx_->drawText(label, {rc.left, rc.top, rc.right, rc.top + 15.f}, 4, pal_->textMuted);

    const D2D1_RECT_F box{rc.left, rc.top + topOff, rc.right, rc.bottom};
    const bool open = (in_->openDropdownId == id);
    const bool hov = hit(box) && (noModal() || open);
    if (hov) in_->cursor = CursorKind::Hand;

    float hv = 0.f;
    if (motion_) {
        auto& wm = motion_->widget(id, 0.f);
        hv = stepMotionSpring(motion_, wm.hover, (hov || open) ? 1.f : 0.f, anim::presets::kHover, &anyAnimMoved_);
    } else {
        auto& a = anim(id, 0.f);
        hv = a.hover = step(a.hover, (hov || open) ? 1.f : 0.f, 26.f);
    }

    const Rgba bg = theme::lerpColor(pal_->bgControl, pal_->bgControlHover, hv);
    const Rgba brd = open ? pal_->borderStrong : theme::lerpColor(pal_->borderDefault, pal_->borderStrong, hv);
    gfx_->drawRoundedRect(box, 8.f, bg, brd, 1.0f);

    const int safe = std::clamp(activeIdx, 0, static_cast<int>(items.size()) - 1);
    const auto& cur = items[static_cast<size_t>(safe)];
    const float cy = (box.top + box.bottom) * 0.5f;
    drawItemIcon(cur, {box.left + 9.f, cy - 10.f, box.left + 29.f, cy + 10.f}, 1.0f);
    const float rightPad = cur.badge.empty() ? 28.f : 74.f;
    gfx_->drawText(cur.label, {box.left + 38.f, box.top, box.right - rightPad, box.bottom}, 2, pal_->textPrimary);
    if (!cur.badge.empty()) drawItemBadge(cur, {box.right - 68.f, cy - 8.5f, box.right - 28.f, cy + 8.5f}, 1.0f);

    const float cx = box.right - 14.f, dir = open ? -1.f : 1.f;
    gfx_->setColor(pal_->textSecondary);
    gfx_->dc()->DrawLine({cx - 3.6f, cy - 1.7f * dir}, {cx, cy + 2.0f * dir}, gfx_->brush(), 1.5f, gfx_->roundStroke());
    gfx_->dc()->DrawLine({cx, cy + 2.0f * dir}, {cx + 3.6f, cy - 1.7f * dir}, gfx_->brush(), 1.5f, gfx_->roundStroke());

    if (hit(box) && in_->pressed) {
        in_->openDropdownId = open ? 0 : id;
        popupDropScroll_ = 0.f;
    }
    if (in_->openDropdownId == id) {
        popupDropId_ = id;
        popupDropCur_ = safe;
        popupDropRc_ = box;
        popupDropItems_ = items;
        popupRichIcons_ = true;
    } else {
        anim(9000 + id, 0.f).value = 0.f;
    }
    return changed;
}

bool UiWidgets::dropdown(int id, D2D1_RECT_F rc, const std::wstring& label,
                         const std::vector<std::wstring>& items, int& activeIdx) {
    if (!gfx_ || !gfx_->dc() || !pal_ || !in_ || items.empty()) return false;
    const bool changed = applyCommittedDrop(id, static_cast<int>(items.size()), activeIdx);
    const float topOff = label.empty() ? 0.f : 18.f;
    if (!label.empty()) gfx_->drawText(label, {rc.left, rc.top, rc.right, rc.top + 15.f}, 4, pal_->textMuted);

    const D2D1_RECT_F box{rc.left, rc.top + topOff, rc.right, rc.bottom};
    const bool open = (in_->openDropdownId == id);
    const bool hov = hit(box) && (noModal() || open);
    if (hov) in_->cursor = CursorKind::Hand;

    float hv = 0.f;
    if (motion_) {
        auto& wm = motion_->widget(id, 0.f);
        hv = stepMotionSpring(motion_, wm.hover, (hov || open) ? 1.f : 0.f, anim::presets::kHover, &anyAnimMoved_);
    } else {
        auto& a = anim(id, 0.f);
        hv = a.hover = step(a.hover, (hov || open) ? 1.f : 0.f, 26.f);
    }

    const Rgba bg = theme::lerpColor(pal_->bgControl, pal_->bgControlHover, hv);
    const Rgba brd = open ? pal_->borderStrong : theme::lerpColor(pal_->borderDefault, pal_->borderStrong, hv);
    gfx_->drawRoundedRect(box, 8.f, bg, brd, 1.0f);

    const int safe = std::clamp(activeIdx, 0, static_cast<int>(items.size()) - 1);
    gfx_->drawText(items[static_cast<size_t>(safe)], {box.left + 11.f, box.top, box.right - 26.f, box.bottom}, 3, pal_->textPrimary);
    const float cx = box.right - 14.f, cy = (box.top + box.bottom) * 0.5f, dir = open ? -1.f : 1.f;
    gfx_->setColor(pal_->textSecondary);
    gfx_->dc()->DrawLine({cx - 3.6f, cy - 1.7f * dir}, {cx, cy + 2.0f * dir}, gfx_->brush(), 1.5f, gfx_->roundStroke());
    gfx_->dc()->DrawLine({cx, cy + 2.0f * dir}, {cx + 3.6f, cy - 1.7f * dir}, gfx_->brush(), 1.5f, gfx_->roundStroke());

    if (hit(box) && in_->pressed) {
        in_->openDropdownId = open ? 0 : id;
        popupDropScroll_ = 0.f;
    }
    if (in_->openDropdownId == id) {
        popupDropId_ = id;
        popupDropCur_ = safe;
        popupDropRc_ = box;
        popupDropItems_.clear();
        for (const auto& s : items) popupDropItems_.push_back({s, L"", L"", nullptr, 0x5B9DF9, false});
        popupRichIcons_ = false;
    } else {
        anim(9000 + id, 0.f).value = 0.f;
    }
    return changed;
}

bool UiWidgets::button(int id, D2D1_RECT_F rc, const std::wstring& label, BtnStyle style,
                       bool enabled, const std::wstring& keyHint, IconKind leadIcon) {
    if (!gfx_ || !gfx_->dc() || !pal_ || !in_) return false;
    const bool hov = enabled && noModal() && hit(rc);
    if (hov) in_->cursor = CursorKind::Hand;
    if (hov && in_->pressed) in_->activeId = id;
    const bool isPress = enabled && (in_->activeId == id && in_->down && hov);
    const bool fire = enabled && (in_->activeId == id && in_->released && hov);

    float hv = 0.f, pr = 0.f;
    if (motion_) {
        auto& wm = motion_->widget(id, 0.f);
        hv = stepMotionSpring(motion_, wm.hover, hov ? 1.f : 0.f, anim::presets::kHover, &anyAnimMoved_);
        pr = stepMotionSpring(motion_, wm.press, isPress ? 1.f : 0.f, anim::presets::kPress, &anyAnimMoved_);
    } else {
        auto& a = anim(id, 0.f);
        hv = a.hover = step(a.hover, hov ? 1.f : 0.f, 28.f);
        pr = a.press = step(a.press, isPress ? 1.f : 0.f, 48.f);
    }

    Rgba fill{}, brd{}, txt{};
    float rad = 8.0f;
    if (!enabled) {
        fill = pal_->bgWell;
        brd = pal_->borderSubtle;
        txt = theme::withAlpha(pal_->textSecondary, 0.50f);
        if (style == BtnStyle::WhiteCta) rad = theme::kMetrics.ctaRadius;
    } else if (style == BtnStyle::WhiteCta) {
        rad = theme::kMetrics.ctaRadius;
        fill = theme::lerpColor(pal_->ctaFill, pal_->ctaHover, hv);
        fill = theme::lerpColor(fill, pal_->ctaPress, pr);
        brd = {0, 0, 0, 0};
        txt = pal_->ctaInk;
    } else if (style == BtnStyle::Primary) {
        fill = theme::lerpColor(pal_->accent, theme::scaleRgb(pal_->accent, 1.08f), hv);
        fill = theme::lerpColor(fill, theme::scaleRgb(pal_->accent, 0.88f), pr);
        brd = {0, 0, 0, 0};
        txt = pal_->onAccent;
    } else if (style == BtnStyle::Danger) {
        fill = theme::lerpColor(pal_->statusDanger, theme::scaleRgb(pal_->statusDanger, 1.08f), hv);
        fill = theme::lerpColor(fill, theme::scaleRgb(pal_->statusDanger, 0.86f), pr);
        brd = {0, 0, 0, 0};
        txt = {1.f, 1.f, 1.f, 1.f};
    } else if (style == BtnStyle::Ghost) {
        fill = theme::lerpColor({0, 0, 0, 0}, pal_->bgGhostHover, hv);
        if (pr > 0.01f) fill = theme::lerpColor(fill, pal_->bgGhostPress, pr);
        brd = {0, 0, 0, 0};
        txt = theme::lerpColor(pal_->textSecondary, pal_->textPrimary, hv);
    } else {
        fill = theme::lerpColor(pal_->bgControl, pal_->bgControlHover, hv);
        fill = theme::lerpColor(fill, pal_->bgControlPress, pr);
        brd = theme::lerpColor(pal_->borderDefault, pal_->borderStrong, hv);
        txt = pal_->textPrimary;
    }

    const anim::ScopedTransform xform(gfx_->dc(), anim::pressScaleMatrix(rc, pr, 0.97f), pr > 0.004f);
    gfx_->drawRoundedRect(rc, rad, fill, brd, 1.0f);

    const float cy = (rc.top + rc.bottom) * 0.5f;
    const bool hasIcon = (leadIcon != IconKind::Count);
    if (!keyHint.empty() && (rc.right - rc.left) > 150.f) {
        const float kw = std::clamp(static_cast<float>(keyHint.size()) * 6.8f + 16.f, 40.f, 94.f);
        const D2D1_RECT_F kc{rc.right - kw - 9.f, cy - 10.f, rc.right - 9.f, cy + 10.f};
        float txtL = rc.left + 12.f;
        if (hasIcon) {
            gfx_->drawIcon(leadIcon, {txtL, cy - 8.f, txtL + 15.f, cy + 8.f}, txt, 15.0f);
            txtL += 22.f;
        }
        gfx_->drawText(label, {txtL, rc.top, kc.left - 8.f, rc.bottom}, 2, txt);
        const bool lightBg = (style == BtnStyle::WhiteCta) || (style == BtnStyle::Primary && pal_->onAccent.r < 0.3f);
        gfx_->drawRoundedRect(kc, 5.f, lightBg ? Rgba{0.f, 0.f, 0.f, 0.12f} : pal_->bgWell,
                              lightBg ? Rgba{0.f, 0.f, 0.f, 0.18f} : pal_->borderSubtle, 1.0f);
        gfx_->drawText(keyHint, kc, 6, txt, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else if (hasIcon) {
        const float iconW = 15.0f;
        const float gap = 6.5f;
        const float txtW = estBtnTextWidth(label, 6.6f);
        const float totalW = iconW + gap + txtW;
        const float startX = std::max(rc.left + 9.f, (rc.left + rc.right - totalW) * 0.5f);
        gfx_->drawIcon(leadIcon, {startX, cy - 8.f, startX + iconW, cy + 8.f}, txt, 15.0f);
        gfx_->drawText(label, {startX + iconW + gap, rc.top, rc.right - 7.f, rc.bottom}, 2, txt);
    } else {
        gfx_->drawText(label, {rc.left + 6.f, rc.top, rc.right - 6.f, rc.bottom}, 2, txt, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    return fire;
}

bool UiWidgets::iconButton(int id, D2D1_RECT_F rc, IconKind icon, bool active, BtnStyle style,
                           bool enabled, float iconSize) {
    if (!gfx_ || !gfx_->dc() || !pal_ || !in_) return false;
    const bool hov = enabled && noModal() && hit(rc);
    if (hov) in_->cursor = CursorKind::Hand;
    if (hov && in_->pressed) in_->activeId = id;
    const bool isPress = enabled && (in_->activeId == id && in_->down && hov);
    const bool fire = enabled && (in_->activeId == id && in_->released && hov);

    float hv = 0.f, pr = 0.f;
    if (motion_) {
        auto& wm = motion_->widget(id, active ? 1.f : 0.f);
        hv = stepMotionSpring(motion_, wm.hover, hov ? 1.f : 0.f, anim::presets::kHover, &anyAnimMoved_);
        pr = stepMotionSpring(motion_, wm.press, isPress ? 1.f : 0.f, anim::presets::kPress, &anyAnimMoved_);
    } else {
        auto& a = anim(id, active ? 1.f : 0.f);
        hv = a.hover = step(a.hover, hov ? 1.f : 0.f, 28.f);
        pr = a.press = step(a.press, isPress ? 1.f : 0.f, 48.f);
    }

    Rgba bg{}, brd{}, fg{};
    if (!enabled) {
        bg = {0, 0, 0, 0};
        brd = {0, 0, 0, 0};
        fg = pal_->textMuted;
    } else if (style == BtnStyle::Danger) {
        const float t = active ? 1.f : hv;
        bg = theme::lerpColor({0, 0, 0, 0}, active ? pal_->statusDanger : pal_->dangerHoverBg, t);
        if (pr > 0.01f && !active) bg = theme::lerpColor(bg, pal_->statusDanger, pr * 0.85f);
        brd = {0, 0, 0, 0};
        fg = theme::lerpColor(pal_->textSecondary, active ? Rgba{1.f, 1.f, 1.f, 1.f} : pal_->statusDanger, t);
        if (pr > 0.01f && !active) fg = theme::lerpColor(fg, {1.f, 1.f, 1.f, 1.f}, pr);
    } else if (active) {
        bg = theme::lerpColor(pal_->bgActivePill, pal_->bgControlHover, hv);
        brd = pal_->borderDefault;
        fg = pal_->textPrimary;
    } else if (style == BtnStyle::WhiteCta) {
        bg = theme::lerpColor(pal_->ctaFill, pal_->ctaHover, hv);
        bg = theme::lerpColor(bg, pal_->ctaPress, pr);
        brd = {0, 0, 0, 0};
        fg = pal_->ctaInk;
    } else if (style == BtnStyle::Secondary) {
        bg = theme::lerpColor(pal_->bgControl, pal_->bgControlHover, hv);
        bg = theme::lerpColor(bg, pal_->bgControlPress, pr);
        brd = theme::lerpColor(pal_->borderDefault, pal_->borderStrong, hv);
        fg = theme::lerpColor(pal_->textSecondary, pal_->textPrimary, hv);
    } else {
        bg = theme::lerpColor({0, 0, 0, 0}, pal_->bgGhostHover, hv);
        if (pr > 0.01f) bg = theme::lerpColor(bg, pal_->bgGhostPress, pr);
        brd = {0, 0, 0, 0};
        fg = theme::lerpColor(pal_->textSecondary, pal_->textPrimary, hv);
    }

    const anim::ScopedTransform xform(gfx_->dc(), anim::pressScaleMatrix(rc, pr, 0.97f), pr > 0.004f);
    gfx_->drawRoundedRect(rc, 8.f, bg, brd, 1.0f);

    const float minSide = std::min(rc.right - rc.left, rc.bottom - rc.top);
    const float sz = (iconSize > 0.0f) ? iconSize : std::clamp(minSide * 0.48f, 14.0f, 16.0f);
    gfx_->drawIcon(icon, rc, fg, sz);
    return fire;
}

void UiWidgets::toast(D2D1_RECT_F anchor, const ToastState& t) {
    if (!gfx_ || !gfx_->dc() || !pal_ || t.text.empty()) return;
    float alpha = 0.0f;
    float offY = 0.0f;
    if (motion_ && motion_->toast.phase != anim::ToastAnim::Phase::Idle) {
        alpha = motion_->toast.alpha;
        offY = motion_->toast.offsetY;
    } else {
        if (t.timer <= 0.f) return;
        alpha = std::clamp(t.timer * 3.0f, 0.f, 1.f);
        offY = (1.f - alpha) * -6.f;
    }
    if (alpha <= 0.004f) return;

    const float pillW = std::clamp(estBtnTextWidth(t.text, 6.8f) + 46.f, 148.f, 320.f);
    const D2D1_RECT_F rc{anchor.right - pillW - 12.f, anchor.top + 8.f + offY, anchor.right - 12.f, anchor.top + 42.f + offY};
    gfx_->drawDropShadow(rc, 10.f, alpha);
    gfx_->drawRoundedRect(rc, 10.f, theme::withAlpha(pal_->bgElevated, 0.98f * alpha),
                          theme::withAlpha(pal_->borderDefault, alpha), 1.0f);
    const float cy = (rc.top + rc.bottom) * 0.5f;
    gfx_->setColor(theme::withAlpha(pal_->accent, alpha));
    gfx_->dc()->FillEllipse(D2D1::Ellipse({rc.left + 15.f, cy}, 3.5f, 3.5f), gfx_->brush());
    gfx_->drawText(t.text, {rc.left + 26.f, rc.top, rc.right - 10.f, rc.bottom}, 3,
                   theme::withAlpha(pal_->textPrimary, alpha));
}

void UiWidgets::endPopups() {
    if (!gfx_ || !gfx_->dc() || !pal_ || !in_) return;
    if (popupDropId_ != 0 && !popupDropItems_.empty()) {
        auto& pa = anim(9000 + popupDropId_, 0.f);
        pa.value = step(pa.value, 1.f, 28.f);

        const float rowH = popupRichIcons_ ? 34.f : 28.f;
        const int maxVis = popupRichIcons_ ? 8 : 7;
        const int total = static_cast<int>(popupDropItems_.size());
        const float fullH = rowH * static_cast<float>(std::min(total, maxVis)) + 8.f;
        const float maxSc = std::max(0.f, rowH * static_cast<float>(total) - (fullH - 8.f));

        const bool flipUp = (popupDropRc_.bottom + 6.f + fullH > in_->winH - 12.f) && (popupDropRc_.top - 6.f - fullH >= 12.f);
        const float topY = flipUp ? (popupDropRc_.top - 4.f - fullH) : (popupDropRc_.bottom + 4.f);
        const D2D1_RECT_F pr{popupDropRc_.left, topY, popupDropRc_.right, topY + fullH};

        if (hit(pr) && std::abs(in_->wheelDelta) > 0.1f) {
            popupDropScroll_ = std::clamp(popupDropScroll_ - in_->wheelDelta, 0.f, maxSc);
        }
        popupDropScroll_ = std::clamp(popupDropScroll_, 0.f, maxSc);

        const float a = anim::evalCurve(anim::Curve::EaseOutStrong, pa.value);
        const anim::ScopedTransform xform(gfx_->dc(), anim::popoverScaleMatrix(popupDropRc_, flipUp, a, 0.95f), a < 0.999f);

        gfx_->drawDropShadow(pr, 10.f, a);
        gfx_->drawRoundedRect(pr, 10.f, theme::withAlpha(pal_->bgElevated, 0.99f * a),
                              theme::withAlpha(pal_->borderDefault, a), 1.0f);

        const D2D1_RECT_F inner{std::floor(pr.left + 4.f), std::floor(pr.top + 4.f),
                                std::ceil(pr.right - 4.f), std::ceil(pr.bottom - 4.f)};
        gfx_->dc()->PushAxisAlignedClip(inner, D2D1_ANTIALIAS_MODE_ALIASED);
        bool picked = false;
        for (int i = 0; i < total; ++i) {
            const float y0 = inner.top + static_cast<float>(i) * rowH - popupDropScroll_;
            const D2D1_RECT_F rr{inner.left, y0, inner.right - (maxSc > 1.f ? 8.f : 0.f), y0 + rowH};
            if (rr.bottom < inner.top || rr.top > inner.bottom) continue;
            const bool hov = hit(inner) && hit(rr);
            const bool sel = (i == popupDropCur_);
            if (hov) in_->cursor = CursorKind::Hand;
            if (hov || sel) {
                const Rgba rowBg = sel ? pal_->bgControlHover : pal_->bgGhostHover;
                gfx_->drawRoundedRect(rr, 6.f, theme::withAlpha(rowBg, rowBg.a * a), {0, 0, 0, 0}, 0.f);
            }
            const auto& it = popupDropItems_[static_cast<size_t>(i)];
            const float cy = (rr.top + rr.bottom) * 0.5f;
            if (popupRichIcons_) {
                drawItemIcon(it, {rr.left + 6.f, cy - 10.f, rr.left + 26.f, cy + 10.f}, a);
                const float rightEdge = rr.right - (it.badge.empty() ? 24.f : 66.f);
                if (!it.sub.empty()) {
                    gfx_->drawText(it.label, {rr.left + 35.f, rr.top + 2.f, rightEdge, cy + 1.f}, 2,
                                   theme::withAlpha(pal_->textPrimary, a));
                    gfx_->drawText(it.sub, {rr.left + 35.f, cy, rightEdge, rr.bottom - 2.f}, 4,
                                   theme::withAlpha(pal_->textMuted, a));
                } else {
                    gfx_->drawText(it.label, {rr.left + 35.f, rr.top, rightEdge, rr.bottom}, 2,
                                   theme::withAlpha(pal_->textPrimary, a));
                }
                if (!it.badge.empty()) drawItemBadge(it, {rr.right - 60.f, cy - 8.f, rr.right - 22.f, cy + 8.f}, a);
            } else {
                gfx_->drawText(it.label, {rr.left + 10.f, rr.top, rr.right - 26.f, rr.bottom}, 3,
                               theme::withAlpha(pal_->textPrimary, a));
            }
            if (sel) {
                gfx_->drawIcon(IconKind::Check, {rr.right - 20.f, cy - 7.f, rr.right - 6.f, cy + 7.f},
                               theme::withAlpha(pal_->textPrimary, a), 13.0f);
            }
            if (hov && in_->released) {
                committedDropId_ = popupDropId_;
                committedDropIdx_ = i;
                in_->openDropdownId = 0;
                pa.value = 0.f;
                picked = true;
            }
        }
        gfx_->dc()->PopAxisAlignedClip();

        if (maxSc > 1.f) {
            const float th = std::max(24.f, (inner.bottom - inner.top) * ((fullH - 8.f) / (rowH * static_cast<float>(total))));
            const float ty = inner.top + ((inner.bottom - inner.top) - th) * (popupDropScroll_ / maxSc);
            gfx_->drawRoundedRect({pr.right - 6.f, ty, pr.right - 2.5f, ty + th}, 2.f,
                                  {1.f, 1.f, 1.f, 0.22f * a}, {0, 0, 0, 0}, 0.f);
        }
        if (in_->pressed && !picked && !hit(popupDropRc_) && !hit(pr)) {
            in_->openDropdownId = 0;
            pa.value = 0.f;
        }
    }
    if (!in_->down && in_->released) in_->activeId = 0;
}

} // namespace snapback
