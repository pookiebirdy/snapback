// widgets.hpp — C++20, Windows Direct2D. Matte obsidian controls, spring feedback, scrubbers, audio waveform editor.
#pragma once

#include "audio_waveform.hpp"
#include "gfx_d2d.hpp"
#include "ui_anim.hpp"

#include <unordered_map>
#include <vector>

namespace snapback {

enum class BtnStyle : uint8_t { Primary = 0, Secondary, Ghost, Danger, WhiteCta };
enum class CursorKind : uint8_t { Arrow = 0, Hand, SizeWE, IBeam };

struct UiInput {
    float mx = -10000.f, my = -10000.f, dt = 0.016f, timeSec = 0.0f, wheelDelta = 0.0f;
    float winW = 1040.f, winH = 640.f;
    bool down = false, pressed = false, released = false, dblClick = false;
    int activeId = 0, openDropdownId = 0;
    CursorKind cursor = CursorKind::Arrow;
};

struct WidgetAnim { float hover = 0.0f, value = 0.0f, press = 0.0f, radius = 0.0f; };

struct DropItem {
    std::wstring label, sub, badge;
    ID2D1Bitmap* icon = nullptr;
    uint32_t brandRgb = 0x5B9DF9;
    bool pinned = false;
};

struct ScrubResult {
    bool seekChanged = false;
    bool dragStarted = false;
    bool dragEnded = false;
    bool hovering = false;
    double seekSec = 0.0;
    float hoverNorm = 0.0f;
    float hoverX = 0.0f;
};

struct TimelineResult {
    bool seekChanged = false;
    bool trimChanged = false;
    bool dragStarted = false;
    bool dragEnded = false;
    bool mixChanged = false;
    bool resetTrimClicked = false;
    double seekSec = 0.0;
    int clickedAudioMode = -1;
};

struct EditorMixState {
    float gameGain = 1.0f;
    float micGain = 1.0f;
    bool gameMute = false;
    bool micMute = false;
    bool gameSolo = false;
    bool micSolo = false;
    float playGamePeak = 0.0f;
    float playMicPeak = 0.0f;
};

class UiWidgets {
public:
    void beginFrame(GfxD2D* gfx, const theme::Palette* pal, const StyleConfig* style, UiInput* inp, anim::UiMotion* motion = nullptr);
    void endPopups();
    bool hasActiveAnims() const { return anyAnimMoved_ || committedDropId_ != 0; }

    bool navRailItem(int id, D2D1_RECT_F rc, IconKind icon, const std::wstring& label, int badgeCount, bool selected, bool compact = false);
    bool topNavPill(int id, D2D1_RECT_F rc, IconKind icon, const std::wstring& label, bool selected);
    bool segmented(int id, D2D1_RECT_F rc, const std::vector<std::wstring>& labels, int& activeIdx);
    bool colorSwatches(int id, D2D1_RECT_F rc, int& activeIdx, bool& useCustom);
    bool slider(int id, D2D1_RECT_F rc, const std::wstring& label, float& val, float minV, float maxV,
                const wchar_t* unitSuffix = L"", bool enabled = true);
    bool miniSlider(int id, D2D1_RECT_F rc, float& val, float minV, float maxV, bool whiteStyle = false);
    bool scrollbar(int id, D2D1_RECT_F trackRc, float contentH, float viewH, float& scrollY);

    ScrubResult mediaScrubber(int id, D2D1_RECT_F rc, double posSec, double durSec,
                              const std::vector<float>& momentPeaks, float alpha = 1.0f);
    bool timelineScrubber(int id, D2D1_RECT_F rc, double posSec, double durSec, float trimIn, float trimOut,
                          const std::vector<float>& momentPeaks, double& outSeekSec);
    TimelineResult studioTimeline(int id, D2D1_RECT_F rc, double posSec, double durSec,
                                  float& trimIn, float& trimOut, const std::vector<float>& momentPeaks,
                                  int audioTracks, int audioMode);
    TimelineResult multiTrackWaveformTimeline(int id, D2D1_RECT_F rc, double posSec, double durSec,
                                              float& trimIn, float& trimOut, const std::vector<float>& momentPeaks,
                                              const ClipWaveform* wf, int audioTracks, EditorMixState& mix);

    void peakMeterBar(D2D1_RECT_F rc, const std::wstring& label, float level01, float hold01, Rgba fillCol, bool enabled = true);
    bool toggle(int id, D2D1_RECT_F rc, const std::wstring& title, const std::wstring& desc, bool& val, bool enabled = true);
    bool dropdown(int id, D2D1_RECT_F rc, const std::wstring& label, const std::vector<std::wstring>& items, int& activeIdx);
    bool iconDropdown(int id, D2D1_RECT_F rc, const std::wstring& label, const std::vector<DropItem>& items, int& activeIdx);
    bool button(int id, D2D1_RECT_F rc, const std::wstring& label, BtnStyle style = BtnStyle::Secondary,
                bool enabled = true, const std::wstring& keyHint = L"", IconKind leadIcon = IconKind::Count);
    bool iconButton(int id, D2D1_RECT_F rc, IconKind icon, bool active = false, BtnStyle style = BtnStyle::Ghost,
                    bool enabled = true, float iconSize = 0.0f);
    void toast(D2D1_RECT_F anchor, const ToastState& t);

    bool hit(D2D1_RECT_F rc) const;
    bool clicked(D2D1_RECT_F rc) const;
    bool noModal() const { return in_ && in_->openDropdownId == 0; }
    void setCursor(CursorKind c) { if (in_) in_->cursor = c; }
    UiInput* input() const { return in_; }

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
    anim::UiMotion* motion_ = nullptr;
    bool anyAnimMoved_ = false;
    float lastSeekTime_ = -1.0f;
    std::unordered_map<int, WidgetAnim> anims_;

    int popupDropId_ = 0, popupDropCur_ = 0;
    D2D1_RECT_F popupDropRc_{};
    std::vector<DropItem> popupDropItems_;
    bool popupRichIcons_ = false;
    float popupDropScroll_ = 0.0f;
    int committedDropId_ = 0, committedDropIdx_ = -1;
};

} // namespace snapback
