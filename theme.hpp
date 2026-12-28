// theme.hpp — C++20, Windows 10/11 x64. Matte Obsidian design tokens, semantic waveform colors, formatters.
#pragma once

#include "app_state.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>

namespace snapback::theme {

struct AccentPreset { const wchar_t* name; Rgba color; };

inline constexpr std::array<AccentPreset, 6> kAccents = {{
    {L"Obsidian White", {0.961f, 0.961f, 0.969f, 1.0f}},
    {L"Studio Blue",    {0.357f, 0.616f, 0.976f, 1.0f}},
    {L"Emerald Sync",   {0.243f, 0.812f, 0.557f, 1.0f}},
    {L"Coral Flare",    {0.960f, 0.410f, 0.320f, 1.0f}},
    {L"Prism Violet",   {0.620f, 0.390f, 0.960f, 1.0f}},
    {L"Amber Peak",     {0.961f, 0.725f, 0.259f, 1.0f}}
}};

struct Metrics {
    float topBarH = 48.0f;
    float stagePadX = 10.0f;
    float stagePadBottom = 10.0f;
    float windowRadius = 14.0f;
    float stageRadius = 14.0f;
    float navTabH = 32.0f;
    float navTabRadius = 9.0f;
    float ctaH = 32.0f;
    float ctaRadius = 10.0f;
    float barH = 48.0f;
    float barRadius = 13.0f;
    float barBottomInset = 18.0f;
    float cardRadius = 12.0f;
    float controlRadius = 8.0f;
    float badgeRadius = 6.0f;
};

inline constexpr Metrics kMetrics{};

struct Palette {
    // Matte Neutral Obsidian Chrome & Surfaces
    Rgba bgBase, bgChrome, bgFullscreen, bgRail, bgSurface, bgWell;
    Rgba bgActivePill, bgControl, bgControlHover, bgControlPress, bgElevated;
    Rgba bgGhostHover, bgGhostPress;

    // Floating Frosted Media Bar
    Rgba bgMediaBar, bgMediaBarHover, borderMediaBar;

    // Hairlines
    Rgba borderSubtle, borderDefault, borderStrong, specTop;

    // Typography & Primary Monochrome White CTA ("Save clip" / "Export Mix")
    Rgba textPrimary, textSecondary, textMuted, onAccent;
    Rgba ctaFill, ctaHover, ctaPress, ctaInk;

    // Scrubber & Trim
    Rgba scrubTrack, scrubHover, scrubFill, scrubKnob, trimCurtain;

    // Semantic Status & Audio Waveforms (Game vs Mic)
    Rgba accent, brandAccent, statusOk, statusWarn, statusDanger, dangerHoverBg, peakAmber;
    Rgba waveGame, waveGameFill, waveGameBorder;
    Rgba waveMic, waveMicFill, waveMicBorder;
    Rgba waveMuted;
};

inline Rgba withAlpha(Rgba c, float a) { c.a = std::clamp(a, 0.0f, 1.0f); return c; }

inline Rgba lerpColor(Rgba a, Rgba b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}

inline Rgba scaleRgb(Rgba c, float s) {
    return {std::clamp(c.r * s, 0.f, 1.f), std::clamp(c.g * s, 0.f, 1.f), std::clamp(c.b * s, 0.f, 1.f), c.a};
}

inline Rgba resolveAccent(const StyleConfig& s) {
    if (s.useCustomAccent) return s.customAccent;
    return kAccents[static_cast<size_t>(std::clamp(s.accentIdx, 0, static_cast<int>(kAccents.size()) - 1))].color;
}

inline Palette buildPalette(const StyleConfig& s) {
    Palette p{};
    p.accent = resolveAccent(s);
    p.brandAccent = {0.310f, 0.561f, 0.969f, 1.0f}; // #4F8FF7 Snapback signature steel-blue
    const float luma = 0.2126f * p.accent.r + 0.7152f * p.accent.g + 0.0722f * p.accent.b;
    p.onAccent = (luma > 0.58f) ? Rgba{0.039f, 0.039f, 0.047f, 1.0f} : Rgba{0.985f, 0.990f, 1.000f, 1.0f};

    p.bgChrome       = {0.039f, 0.039f, 0.047f, 1.0f}; // #0A0A0C
    p.bgBase         = p.bgChrome;
    p.bgFullscreen   = {0.000f, 0.000f, 0.000f, 1.0f}; // #000000
    p.bgRail         = {0.055f, 0.055f, 0.067f, 1.0f}; // #0E0E11
    p.bgSurface      = {0.071f, 0.071f, 0.082f, 1.0f}; // #121215
    p.bgWell         = {0.086f, 0.086f, 0.102f, 1.0f}; // #16161A
    p.bgActivePill   = {0.110f, 0.110f, 0.129f, 1.0f}; // #1C1C21
    p.bgControl      = p.bgActivePill;
    p.bgControlHover = {0.137f, 0.137f, 0.161f, 1.0f}; // #232329
    p.bgControlPress = {0.094f, 0.094f, 0.114f, 1.0f}; // #18181D
    p.bgElevated     = {0.110f, 0.110f, 0.129f, 1.0f}; // #1C1C21
    p.bgGhostHover   = {1.0f, 1.0f, 1.0f, 0.06f};
    p.bgGhostPress   = {1.0f, 1.0f, 1.0f, 0.10f};

    p.bgMediaBar      = {0.071f, 0.071f, 0.086f, 0.80f};
    p.bgMediaBarHover = {0.071f, 0.071f, 0.086f, 0.90f};
    p.borderMediaBar  = {1.0f, 1.0f, 1.0f, 0.12f};

    p.borderSubtle  = {1.0f, 1.0f, 1.0f, 0.065f};
    p.borderDefault = {0.169f, 0.169f, 0.200f, 1.0f}; // #2B2B33
    p.borderStrong  = {0.220f, 0.220f, 0.259f, 1.0f}; // #383842
    p.specTop       = {1.0f, 1.0f, 1.0f, 0.0f};       // Flat matte obsidian

    p.textPrimary   = {0.961f, 0.961f, 0.969f, 1.0f}; // #F5F5F7
    p.textSecondary = {0.557f, 0.557f, 0.596f, 1.0f}; // #8E8E98
    p.textMuted     = {0.361f, 0.361f, 0.400f, 1.0f}; // #5C5C66

    p.ctaFill  = {0.961f, 0.961f, 0.969f, 1.0f};      // #F5F5F7
    p.ctaHover = {1.000f, 1.000f, 1.000f, 1.0f};      // #FFFFFF
    p.ctaPress = {0.863f, 0.863f, 0.886f, 1.0f};      // #DCDCE2
    p.ctaInk   = {0.039f, 0.039f, 0.047f, 1.0f};      // #0A0A0C

    p.scrubTrack  = {1.0f, 1.0f, 1.0f, 0.24f};
    p.scrubHover  = {1.0f, 1.0f, 1.0f, 0.36f};
    p.scrubFill   = {0.961f, 0.961f, 0.969f, 1.0f};
    p.scrubKnob   = {1.000f, 1.000f, 1.000f, 1.0f};
    p.trimCurtain = {0.024f, 0.024f, 0.031f, 0.72f};

    p.statusOk      = {0.188f, 0.820f, 0.345f, 1.0f}; // #30D158
    p.statusWarn    = {0.961f, 0.725f, 0.259f, 1.0f}; // #F5B942
    p.statusDanger  = {0.898f, 0.282f, 0.302f, 1.0f}; // #E5484D
    p.dangerHoverBg = {0.898f, 0.282f, 0.302f, 0.16f};
    p.peakAmber     = {0.961f, 0.725f, 0.259f, 1.0f};

    p.waveGame       = {0.357f, 0.616f, 0.976f, 1.0f}; // #5B9DF9
    p.waveGameFill   = {0.357f, 0.616f, 0.976f, 0.16f};
    p.waveGameBorder = {0.357f, 0.616f, 0.976f, 0.45f};
    p.waveMic        = {0.243f, 0.812f, 0.557f, 1.0f}; // #3ECF8E
    p.waveMicFill    = {0.243f, 0.812f, 0.557f, 0.16f};
    p.waveMicBorder  = {0.243f, 0.812f, 0.557f, 0.45f};
    p.waveMuted      = {0.290f, 0.290f, 0.329f, 1.0f}; // #4A4A54
    return p;
}

inline float easeOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

inline float springStep(float cur, float target, float speed, float dt, bool smooth, bool* outMoved = nullptr) {
    if (!smooth || std::abs(target - cur) < 0.002f) return target;
    if (outMoved) *outMoved = true;
    const float next = cur + (target - cur) * (1.0f - std::exp(-speed * std::clamp(dt, 0.0f, 0.05f)));
    if (std::abs(target - next) < 0.002f) return target;
    return next;
}

inline std::wstring fmtDuration(double sec) {
    const int total = std::max(0, static_cast<int>(std::round(sec)));
    wchar_t buf[32]{};
    std::swprintf(buf, 32, L"%d:%02d", total / 60, total % 60);
    return buf;
}

inline std::wstring fmtDurationTenth(double sec) {
    const double s = std::max(0.0, sec);
    const int mins = static_cast<int>(s) / 60;
    const double rem = s - mins * 60.0;
    wchar_t buf[32]{};
    std::swprintf(buf, 32, L"%d:%04.1f", mins, rem);
    return buf;
}

inline std::wstring fmtDurationCenti(double sec) {
    const double s = std::max(0.0, sec);
    const int mins = static_cast<int>(s) / 60;
    const double rem = s - mins * 60.0;
    wchar_t buf[32]{};
    std::swprintf(buf, 32, L"%d:%05.2f", mins, rem);
    return buf;
}

inline std::wstring fmtBytes(uint64_t bytes) {
    wchar_t buf[32]{};
    if (bytes >= (1ULL << 30)) std::swprintf(buf, 32, L"%.2f GB", bytes / 1073741824.0);
    else if (bytes >= (1ULL << 20)) std::swprintf(buf, 32, L"%.1f MB", bytes / 1048576.0);
    else std::swprintf(buf, 32, L"%.0f KB", bytes / 1024.0);
    return buf;
}

inline std::wstring sanitizeFolderName(const std::wstring& raw) {
    std::wstring out;
    for (wchar_t ch : raw) {
        if (ch == L'\\' || ch == L'/' || ch == L':' || ch == L'*' ||
            ch == L'?' || ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|') out.push_back(L'_');
        else if (ch >= 32) out.push_back(ch);
    }
    while (!out.empty() && (out.back() == L' ' || out.back() == L'.')) out.pop_back();
    return out.empty() ? L"Game" : out;
}

inline std::wstring shortGameLabel(std::wstring name) {
    if (name.size() > 4 && name.substr(name.size() - 4) == L".exe") name.resize(name.size() - 4);
    for (const wchar_t* sfx : {L"-Win64-Shipping", L"-Win32-Shipping", L"-WinGDK-Shipping", L"_BE", L"_EAC"}) {
        const size_t pos = name.find(sfx);
        if (pos != std::wstring::npos && pos >= 3) name.resize(pos);
    }
    return name.empty() ? L"Game" : name;
}

} // namespace snapback::theme
