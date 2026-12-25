// widgets.hpp — C++20, Windows Direct2D. Single-pass native studio controls, safe popups, NLE timeline.
#pragma once

#include "gfx_d2d.hpp"

#include <unordered_map>
#include <vector>

namespace snapback {

enum class BtnStyle : uint8_t { Primary = 0, Secondary, Ghost, Danger };
enum class CursorKind : uint8_t { Arrow = 0, Hand, SizeWE };

struct UiInput {
    float mx = -10000.f, my = -10000.f, dt = 0.016f, timeSec = 0.0f, wheelDelta = 0.0f;
    float winW = 1040.f, winH = 640.f;
    bool down = false, pressed = false, released = false;
    int activeId = 0, openDropdownId = 0;
    CursorKind cursor = CursorKind::Arrow;
};

struct WidgetAnim { float hover = 0.0f, value = 0.0f, press = 0.0f; };

struct DropItem {
    std::wstring label, sub, badge;
    ID2D1Bitmap* icon = nullptr;
    uint32_t brandRgb = 0x60A5FA;
    bool pinned = false;
};

struct TimelineResult {
    bool seekChanged = false;
    bool trimChanged = false;
    bool dragStarted = false;
    bool dragEnded = false;
    double seekSec = 0.0;
    int clickedAudioMode = -1; // -1=none, 0=Mix, 1=Game, 2=Mic
};

class UiWidgets {
public:
    void beginFrame(GfxD2D* gfx, const theme::Palette* pal, const StyleConfig* style, UiInput* inp);
    void endPopups();
    bool hasActiveAnims() const { return anyAnimMoved_; }

    bool navRailItem(int id, D2D1_RECT_F rc, IconKind icon, const std::wstring& label, int badgeCount, bool selected, bool compact = false);
    bool segmented(int id, D2D1_RECT_F rc, const std::vector<std::wstring>& labels, int& activeIdx);
    bool colorSwatches(int id, D2D1_RECT_F rc, int& activeIdx, bool& useCustom);
    bool slider(int id, D2D1_RECT_F rc, const std::wstring& label, float& val, float minV, float maxV,
                const wchar_t* unitSuffix = L"", bool enabled = true);
    bool miniSlider(int id, D2D1_RECT_F rc, float& val, float minV, float maxV);
    bool scrollbar(int id, D2D1_RECT_F trackRc, float contentH, float viewH, float& scrollY);
    bool timelineScrubber(int id, D2D1_RECT_F rc, double posSec, double durSec, float trimIn, float trimOut,
                          const std::vector<float>& momentPeaks, double& outSeekSec);
    TimelineResult studioTimeline(int id, D2D1_RECT_F rc, double posSec, double durSec,
                                  float& trimIn, float& trimOut, const std::vector<float>& momentPeaks,
                                  int audioTracks, int audioMode);
    bool toggle(int id, D2D1_RECT_F rc, const std::wstring& title, const std::wstring& desc, bool& val, bool enabled = true);
    bool dropdown(int id, D2D1_RECT_F rc, const std::wstring& label, const std::vector<std::wstring>& items, int& activeIdx);
    bool iconDropdown(int id, D2D1_RECT_F rc, const std::wstring& label, const std::vector<DropItem>& items, int& activeIdx);
    bool button(int id, D2D1_RECT_F rc, const std::wstring& label, BtnStyle style = BtnStyle::Secondary,
                bool enabled = true, const std::wstring& keyHint = L"");
    bool iconButton(int id, D2D1_RECT_F rc, IconKind icon, bool active = false, BtnStyle style = BtnStyle::Ghost, bool enabled = true);
    void toast(D2D1_RECT_F anchor, const ToastState& t);

    bool hit(D2D1_RECT_F rc) const;
    bool clicked(D2D1_RECT_F rc) const;
    bool noModal() const { return in_ && in_->openDropdownId == 0; }
    void setCursor(CursorKind c) { if (in_) in_->cursor = c; }

private:
    WidgetAnim& anim(int id, float initVal = 0.0f);
    float step(float cur, float target, float speed);
    void drawItemIcon(const DropItem& item, D2D1_RECT_F rc, float alpha);
    void drawItemBadge(const DropItem& item, D2D1_RECT_F rc, float alpha);
    bool applyCommittedDrop(int id, int count, int& activeIdx);

    GfxD2D* gfx_ = nullptr;
    const theme::Palette* pal_ = nullptr;
    const StyleConfig* style_ = nullptr;
    UiInput* in_ = nullptr;
    bool anyAnimMoved_ = false;
    std::unordered_map<int, WidgetAnim> anims_;

    int popupDropId_ = 0, popupDropCur_ = 0;
    D2D1_RECT_F popupDropRc_{};
    std::vector<DropItem> popupDropItems_;
    bool popupRichIcons_ = false;
    float popupDropScroll_ = 0.0f;
    int committedDropId_ = 0, committedDropIdx_ = -1;
};

} // namespace snapback
