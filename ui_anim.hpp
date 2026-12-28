// ui_anim.hpp — C++20, Windows Direct2D. Critically damped springs, custom bezier tweens, 0%-idle frame scheduler.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d2d1_1.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>

namespace snapback::anim {

enum class Curve : uint8_t {
    Linear = 0,
    EaseOutQuint,      // 1 - (1 - t)^5
    EaseOutStrong,     // cubic-bezier(0.23, 1.0, 0.32, 1.0)
    EaseDrawer,        // cubic-bezier(0.32, 0.72, 0.0, 1.0)
    EaseInOutStrong    // cubic-bezier(0.77, 0.0, 0.175, 1.0)
};

inline float cubicBezier(float x1, float y1, float x2, float y2, float t) noexcept {
    t = std::clamp(t, 0.0f, 1.0f);
    if (t == 0.0f || t == 1.0f) return t;
    const float cx = 3.0f * x1, bx = 3.0f * (x2 - x1) - cx, ax = 1.0f - cx - bx;
    const float cy = 3.0f * y1, by = 3.0f * (y2 - y1) - cy, ay = 1.0f - cy - by;
    auto sampleX = [&](float u) { return ((ax * u + bx) * u + cx) * u; };
    auto sampleY = [&](float u) { return ((ay * u + by) * u + cy) * u; };
    auto sampleDX = [&](float u) { return (3.0f * ax * u + 2.0f * bx) * u + cx; };
    float u = t;
    for (int i = 0; i < 6; ++i) {
        const float err = sampleX(u) - t;
        if (std::abs(err) < 1e-5f) return sampleY(u);
        const float dx = sampleDX(u);
        if (std::abs(dx) < 1e-5f) break;
        u = std::clamp(u - err / dx, 0.0f, 1.0f);
    }
    float lo = 0.0f, hi = 1.0f;
    u = t;
    for (int i = 0; i < 10; ++i) {
        const float x = sampleX(u);
        if (std::abs(x - t) < 1e-4f) break;
        if (x < t) lo = u; else hi = u;
        u = 0.5f * (lo + hi);
    }
    return sampleY(u);
}

inline float easeOutQuint(float t) noexcept {
    t = std::clamp(t, 0.0f, 1.0f);
    const float inv = 1.0f - t;
    const float inv2 = inv * inv;
    return 1.0f - inv2 * inv2 * inv;
}

inline float evalCurve(Curve c, float t) noexcept {
    switch (c) {
        case Curve::Linear:          return std::clamp(t, 0.0f, 1.0f);
        case Curve::EaseOutQuint:    return easeOutQuint(t);
        case Curve::EaseOutStrong:   return cubicBezier(0.23f, 1.0f, 0.32f, 1.0f, t);
        case Curve::EaseDrawer:      return cubicBezier(0.32f, 0.72f, 0.0f, 1.0f, t);
        case Curve::EaseInOutStrong: return cubicBezier(0.77f, 0.0f, 0.175f, 1.0f, t);
    }
    return easeOutQuint(t);
}

struct SpringSpec {
    float omega = 34.0f;
    float posEps = 0.001f;
    float velEps = 0.01f;
};

namespace presets {
    inline constexpr SpringSpec kTabPill     {34.0f, 0.08f,  0.50f};
    inline constexpr SpringSpec kTabIndex    {34.0f, 0.002f, 0.02f};
    inline constexpr SpringSpec kDockFade    {32.0f, 0.002f, 0.01f};
    inline constexpr SpringSpec kDockY       {30.0f, 0.08f,  0.50f};
    inline constexpr SpringSpec kThumbRadius {40.0f, 0.02f,  0.20f};
    inline constexpr SpringSpec kDrawerSlide {26.0f, 0.002f, 0.01f};
    inline constexpr SpringSpec kHover       {38.0f, 0.002f, 0.02f};
    inline constexpr SpringSpec kPress       {52.0f, 0.002f, 0.02f};
    inline constexpr SpringSpec kToggle      {36.0f, 0.002f, 0.02f};
    inline constexpr SpringSpec kMeterAttack {42.0f, 0.002f, 0.01f};
    inline constexpr SpringSpec kMeterDecay  {14.0f, 0.002f, 0.01f};
} // namespace presets

struct SpringFloat {
    float value = 0.0f;
    float velocity = 0.0f;
    float target = 0.0f;
    uint32_t lastFrame = 0;

    constexpr SpringFloat() = default;
    constexpr explicit SpringFloat(float initial) : value(initial), target(initial) {}

    void snap(float v) noexcept { value = v; target = v; velocity = 0.0f; }

    bool isSettled(const SpringSpec& sp) const noexcept {
        return std::abs(value - target) <= sp.posEps && std::abs(velocity) <= sp.velEps;
    }

    bool step(float newTarget, float dt, const SpringSpec& sp, bool enabled = true) noexcept {
        target = newTarget;
        if (!enabled) { snap(newTarget); return false; }
        if (isSettled(sp)) { value = target; velocity = 0.0f; return false; }
        const float clampedDt = std::clamp(dt, 0.0f, 0.05f);
        const float w = sp.omega;
        const float x = value - target;
        const float e = std::exp(-w * clampedDt);
        const float c2 = velocity + w * x;
        value = target + (x + c2 * clampedDt) * e;
        velocity = (velocity - w * c2 * clampedDt) * e;
        if (isSettled(sp)) { value = target; velocity = 0.0f; return false; }
        return true;
    }

    bool stepAsymmetric(float newTarget, float dt, const SpringSpec& attack, const SpringSpec& release, bool enabled = true) noexcept {
        return step(newTarget, dt, (newTarget >= value) ? attack : release, enabled);
    }
};

struct TweenFloat {
    float value = 0.0f, from = 0.0f, to = 0.0f, elapsed = 0.0f, duration = 0.18f;
    Curve curve = Curve::EaseOutStrong;
    bool active = false;

    constexpr TweenFloat() = default;
    constexpr explicit TweenFloat(float initial) : value(initial), from(initial), to(initial) {}

    void snap(float v) noexcept { value = from = to = v; elapsed = duration; active = false; }

    void setTarget(float newTo, float durSec, Curve c = Curve::EaseOutStrong, bool enabled = true) noexcept {
        if (!enabled || durSec <= 0.001f) { snap(newTo); return; }
        if (active && std::abs(newTo - to) <= 1e-4f) return;
        if (!active && std::abs(newTo - value) <= 1e-4f) return;
        from = value; to = newTo; elapsed = 0.0f; duration = durSec; curve = c; active = true;
    }

    bool step(float dt, bool enabled = true) noexcept {
        if (!active) return false;
        if (!enabled) { snap(to); return false; }
        elapsed += std::clamp(dt, 0.0f, 0.05f);
        if (elapsed >= duration) { snap(to); return false; }
        value = from + (to - from) * evalCurve(curve, elapsed / duration);
        return true;
    }
};

struct ToastAnim {
    enum class Phase : uint8_t { Idle = 0, Entering, Holding, Exiting };
    Phase phase = Phase::Idle;
    float holdRemaining = 0.0f, alpha = 0.0f, offsetY = -8.0f;
    TweenFloat progress{0.0f};

    static constexpr float kEnterSec = 0.18f;
    static constexpr float kExitSec = 0.14f;

    void show(float holdSec = 2.0f, bool enabled = true) noexcept {
        holdRemaining = std::max(0.0f, holdSec);
        if (!enabled) { phase = Phase::Holding; alpha = 1.0f; offsetY = 0.0f; progress.snap(1.0f); return; }
        phase = Phase::Entering;
        progress.snap(0.0f);
        progress.setTarget(1.0f, kEnterSec, Curve::EaseOutQuint, true);
    }

    void dismissInstant() noexcept { phase = Phase::Idle; alpha = 0.0f; offsetY = -8.0f; progress.snap(0.0f); holdRemaining = 0.0f; }

    bool step(float dt, bool enabled = true) noexcept {
        if (phase == Phase::Idle) return false;
        if (phase == Phase::Entering) {
            const bool moving = progress.step(dt, enabled);
            alpha = progress.value;
            offsetY = (1.0f - progress.value) * -8.0f;
            if (!moving) phase = Phase::Holding;
            return moving;
        }
        if (phase == Phase::Holding) {
            holdRemaining -= std::clamp(dt, 0.0f, 0.5f);
            if (holdRemaining <= 0.0f) {
                if (!enabled) { dismissInstant(); return false; }
                phase = Phase::Exiting;
                progress.setTarget(0.0f, kExitSec, Curve::EaseOutStrong, true);
                return true;
            }
            return false;
        }
        const bool moving = progress.step(dt, enabled);
        alpha = progress.value;
        offsetY = (1.0f - progress.value) * -6.0f;
        if (!moving) dismissInstant();
        return moving;
    }

    uint32_t nextWakeMs() const noexcept {
        if (phase == Phase::Entering || phase == Phase::Exiting) return 0u;
        if (phase == Phase::Holding) return static_cast<uint32_t>(std::ceil(std::max(0.0f, holdRemaining) * 1000.0f));
        return UINT32_MAX;
    }
};

struct WidgetMotion {
    SpringFloat hover{0.0f}, value{0.0f}, press{0.0f}, radius{0.0f};
    uint32_t lastFrame = 0;
};

inline D2D1::Matrix3x2F pressScaleMatrix(D2D1_RECT_F rc, float press01, float pressedScale = 0.97f) noexcept {
    const float s = 1.0f - (1.0f - pressedScale) * std::clamp(press01, 0.0f, 1.0f);
    return D2D1::Matrix3x2F::Scale(s, s, {(rc.left + rc.right) * 0.5f, (rc.top + rc.bottom) * 0.5f});
}

inline D2D1::Matrix3x2F popoverScaleMatrix(D2D1_RECT_F triggerRc, bool flipUp, float open01, float minScale = 0.95f) noexcept {
    const float s = minScale + (1.0f - minScale) * std::clamp(open01, 0.0f, 1.0f);
    const D2D1_POINT_2F origin{(triggerRc.left + triggerRc.right) * 0.5f, flipUp ? triggerRc.top : triggerRc.bottom};
    return D2D1::Matrix3x2F::Scale(s, s, origin);
}

class ScopedTransform {
public:
    ScopedTransform(ID2D1DeviceContext* dc, const D2D1::Matrix3x2F& local, bool active = true) noexcept
        : dc_(dc), active_(active && dc != nullptr) {
        if (active_) { dc_->GetTransform(&prev_); dc_->SetTransform(local * prev_); }
    }
    ~ScopedTransform() noexcept { if (active_) dc_->SetTransform(prev_); }
    ScopedTransform(const ScopedTransform&) = delete;
    ScopedTransform& operator=(const ScopedTransform&) = delete;
private:
    ID2D1DeviceContext* dc_ = nullptr;
    D2D1::Matrix3x2F prev_{};
    bool active_ = false;
};

inline bool osAllowsAnimations() noexcept {
    BOOL enabled = TRUE;
    return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) ? (enabled != FALSE) : true;
}

class UiMotion {
public:
    SpringFloat tabPillX{10.0f};
    SpringFloat tabPillW{88.0f};
    TweenFloat  tabPane{1.0f};
    SpringFloat transportFade{1.0f};
    SpringFloat transportY{0.0f};
    SpringFloat drawerSlide{0.0f};
    SpringFloat popoverFade{0.0f};
    SpringFloat savePopoverFade{0.0f};
    SpringFloat gameMeter{0.0f};
    SpringFloat micMeter{0.0f};
    SpringFloat playGameMeter{0.0f};
    SpringFloat playMicMeter{0.0f};
    SpringFloat clipPulse{0.0f};
    ToastAnim   toast{};

    void beginFrame(float dt, bool smoothAnims, bool osAnimAllowed = true) noexcept {
        dt_ = std::clamp(dt, 0.0f, 0.05f);
        enabled_ = smoothAnims && osAnimAllowed;
        anyActive_ = false;
        ++frameId_;
        anyActive_ |= toast.step(dt_, enabled_);
        anyActive_ |= tabPane.step(dt_, enabled_);
    }

    float dt() const noexcept { return dt_; }
    bool enabled() const noexcept { return enabled_; }
    uint32_t frameId() const noexcept { return frameId_; }

    float stepSpring(SpringFloat& s, float target, const SpringSpec& sp) noexcept {
        s.lastFrame = frameId_;
        if (s.step(target, dt_, sp, enabled_)) anyActive_ = true;
        return s.value;
    }

    float stepMeter(SpringFloat& m, float rawPeak) noexcept {
        m.lastFrame = frameId_;
        if (m.stepAsymmetric(std::clamp(rawPeak, 0.0f, 1.0f), dt_, presets::kMeterAttack, presets::kMeterDecay, enabled_)) anyActive_ = true;
        return m.value;
    }

    WidgetMotion& widget(int id, float initVal = 0.0f, float initRadius = 0.0f) {
        auto [it, inserted] = widgets_.try_emplace(id);
        if (inserted) { it->second.value.snap(initVal); it->second.radius.snap(initRadius); }
        it->second.lastFrame = frameId_;
        return it->second;
    }

    void onKeyboardInstantSnap() noexcept {
        transportY.snap(transportFade.target > 0.5f ? 0.0f : 10.0f);
        tabPane.snap(1.0f);
    }

    void pruneStaleWidgets(uint32_t maxIdleFrames = 240) {
        for (auto it = widgets_.begin(); it != widgets_.end(); ) {
            if (frameId_ - it->second.lastFrame > maxIdleFrames) it = widgets_.erase(it);
            else ++it;
        }
    }

    bool needsAnimationFrame(bool videoPlaying = false, bool exporterBusy = false) const noexcept {
        return anyActive_ || videoPlaying || exporterBusy;
    }

    DWORD nextWakeMs(bool videoPlaying, bool exporterBusy, bool hotkeyPollFallback, bool liveTelemetry = false) const noexcept {
        if (anyActive_) return 0u;
        uint32_t wake = toast.nextWakeMs();
        if (videoPlaying) wake = std::min<uint32_t>(wake, 33u);
        if (exporterBusy) wake = std::min<uint32_t>(wake, 100u);
        if (liveTelemetry) wake = std::min<uint32_t>(wake, 100u);
        if (hotkeyPollFallback) wake = std::min<uint32_t>(wake, 50u);
        return (wake == UINT32_MAX) ? INFINITE : static_cast<DWORD>(wake);
    }

private:
    float dt_ = 0.016f;
    bool enabled_ = true;
    bool anyActive_ = false;
    uint32_t frameId_ = 0;
    std::unordered_map<int, WidgetMotion> widgets_;
};

} // namespace snapback::anim
