// widgets.hpp — C++20, Windows Direct2D/D3D11. Immediate-mode controls, peak-tick timeline, popups.
#pragma once

#include "gfx_d2d.hpp"
#include "scene_bg.hpp"

#include <unordered_map>
#include <vector>

namespace snapback {

struct UiInput {
    float mx = 0.0f, my = 0.0f, dt = 0.016f, timeSec = 0.0f, wheelDelta = 0.0f;
    bool down = false, pressed = false, released = false;
    int activeId = 0, openDropdownId = 0, openPickerId = 0;
};

struct WidgetAnim { float hover = 0.0f, value = 0.0f, press = 0.0f; };
struct TopGlyph { IconKind kind; D2D1_RECT_F rc; Rgba col; };
struct TopLabel { std::wstring text; D2D1_RECT_F rc; Rgba col; };

class UiWidgets {
public:
    void beginFrame(SceneBg* bg, GfxD2D* gfx, const theme::Palette* pal, const StyleConfig* style, UiInput* inp);
    bool endPopupsAndTopIcons();

    bool navItem(int id, D2D1_RECT_F rc, IconKind icon, const std::wstring& label, int badgeCount, bool selected);
    bool segmented(int id, D2D1_RECT_F rc, const std::vector<std::wstring>& labels, int& activeIdx);
    bool colorOrbs(int id, D2D1_RECT_F rc, int& activeIdx, bool& useCustom);
    bool slider(int id, D2D1_RECT_F rc, const std::wstring& label, float& val, float minV, float maxV,
                const wchar_t* unitSuffix = L"");
    bool timelineScrubber(int id, D2D1_RECT_F rc, double posSec, double durSec, float trimIn, float trimOut,
                          const std::vector<float>& momentPeaks, double& outSeekSec);
    bool toggle(int id, D2D1_RECT_F rc, const std::wstring& title, const std::wstring& desc, bool& val);
    bool dropdown(int id, D2D1_RECT_F rc, const std::wstring& label, const std::vector<std::wstring>& items, int& activeIdx);
    bool button(int id, D2D1_RECT_F rc, const std::wstring& label, bool primary, bool enabled = true);
    bool iconButton(int id, D2D1_RECT_F rc, IconKind icon, bool active = false);
    void toast(D2D1_RECT_F anchor, const ToastState& t);
    bool hit(D2D1_RECT_F rc) const;
    bool clicked(D2D1_RECT_F rc) const;

private:
    WidgetAnim& anim(int id, float initVal = 0.0f);

    SceneBg* bg_ = nullptr;
    GfxD2D* gfx_ = nullptr;
    const theme::Palette* pal_ = nullptr;
    const StyleConfig* style_ = nullptr;
    UiInput* in_ = nullptr;
    std::unordered_map<int, WidgetAnim> anims_;
    std::vector<TopGlyph> topGlyphs_;
    std::vector<TopLabel> topLabels_;

    int popupDropId_ = 0; D2D1_RECT_F popupDropRc_{}; std::vector<std::wstring> popupDropItems_; int* popupDropVal_ = nullptr;
};

} // namespace snapback
