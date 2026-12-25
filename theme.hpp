// theme.hpp — C++20, Windows 10/11 x64. Obsidian-Zinc studio palette, WCAG contrast, settling springs, formatters.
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
    {L"Studio Cobalt", {0.231f, 0.510f, 0.965f, 1.0f}},
    {L"Coral Flare",   {0.960f, 0.410f, 0.320f, 1.0f}},
    {L"Prism Violet",  {0.620f, 0.390f, 0.960f, 1.0f}},
    {L"Emerald Sync",  {0.133f, 0.773f, 0.545f, 1.0f}},
    {L"Amber Peak",    {0.961f, 0.620f, 0.043f, 1.0f}},
    {L"Ice Chrome",    {0.850f, 0.900f, 0.980f, 1.0f}}
}};

struct Palette {
    Rgba bgBase, bgRail, bgSurface, bgWell, bgControl, bgControlHover, bgControlPress, bgElevated;
    Rgba borderSubtle, borderDefault, borderStrong, specTop;
    Rgba textPrimary, textSecondary, textMuted, onAccent;
    Rgba accent, statusOk, statusWarn, statusDanger, peakAmber;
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
    const float luma = 0.2126f * p.accent.r + 0.7152f * p.accent.g + 0.0722f * p.accent.b;
    p.onAccent = (luma > 0.58f) ? Rgba{0.043f, 0.047f, 0.059f, 1.0f} : Rgba{0.985f, 0.990f, 1.000f, 1.0f};
    p.bgBase = {0.043f, 0.047f, 0.059f, 1.0f};
    p.bgRail = {0.055f, 0.063f, 0.082f, 1.0f};
    p.bgSurface = {0.075f, 0.086f, 0.114f, 1.0f};
    p.bgWell = {0.051f, 0.059f, 0.078f, 1.0f};
    p.bgControl = {0.102f, 0.118f, 0.157f, 1.0f};
    p.bgControlHover = {0.138f, 0.158f, 0.210f, 1.0f};
    p.bgControlPress = {0.080f, 0.092f, 0.124f, 1.0f};
    p.bgElevated = {0.110f, 0.126f, 0.168f, 1.0f};
    p.borderSubtle = {1.0f, 1.0f, 1.0f, 0.065f};
    p.borderDefault = {1.0f, 1.0f, 1.0f, 0.115f};
    p.borderStrong = {1.0f, 1.0f, 1.0f, 0.200f};
    p.specTop = {1.0f, 1.0f, 1.0f, 0.11f};
    p.textPrimary = {0.957f, 0.965f, 0.980f, 1.0f};
    p.textSecondary = {0.616f, 0.647f, 0.720f, 1.0f};
    p.textMuted = {0.400f, 0.435f, 0.514f, 1.0f};
    p.statusOk = {0.133f, 0.773f, 0.545f, 1.0f};
    p.statusWarn = {0.961f, 0.620f, 0.043f, 1.0f};
    p.statusDanger = {0.937f, 0.267f, 0.267f, 1.0f};
    p.peakAmber = {0.961f, 0.620f, 0.043f, 1.0f};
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
