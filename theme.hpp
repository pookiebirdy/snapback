// theme.hpp — C++20, Windows 10/11 x64. Cobalt/ice obsidian palette, spring math, short labels, formatters.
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
    {L"Optical Cobalt", {0.38f, 0.66f, 1.00f, 1.0f}},
    {L"Coral Flare",    {1.00f, 0.44f, 0.34f, 1.0f}},
    {L"Prism Violet",   {0.68f, 0.42f, 1.00f, 1.0f}},
    {L"Emerald Sync",   {0.20f, 0.90f, 0.64f, 1.0f}},
    {L"Amber Peak",     {1.00f, 0.66f, 0.22f, 1.0f}},
    {L"Ice Chrome",     {0.88f, 0.93f, 1.00f, 1.0f}}
}};

struct Palette {
    Rgba windowBg, cardBg, cardElevated, borderOuter, borderSpec;
    Rgba textPrimary, textMuted, trackBg, accent, statusOk, statusWarn, peakAmber;
};

inline Rgba withAlpha(Rgba c, float a) { c.a = std::clamp(a, 0.0f, 1.0f); return c; }

inline Rgba lerpColor(Rgba a, Rgba b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}

inline Rgba resolveAccent(const StyleConfig& s) {
    if (s.useCustomAccent) return s.customAccent;
    return kAccents[static_cast<size_t>(std::clamp(s.accentIdx, 0, static_cast<int>(kAccents.size()) - 1))].color;
}

inline Palette buildPalette(const StyleConfig& s) {
    Palette p{};
    p.accent = resolveAccent(s);
    p.statusOk = {0.20f, 0.92f, 0.70f, 1.0f};
    p.statusWarn = {1.00f, 0.36f, 0.30f, 1.0f};
    p.peakAmber = {1.00f, 0.66f, 0.26f, 1.0f};
    p.windowBg = {0.015f, 0.016f, 0.022f, 0.96f};
    p.cardBg = {0.024f, 0.026f, 0.036f, 0.44f};
    p.cardElevated = {0.048f, 0.052f, 0.072f, 0.96f};
    p.borderOuter = {1.0f, 1.0f, 1.0f, 0.10f};
    p.borderSpec = {p.accent.r * 0.45f + 0.55f, p.accent.g * 0.45f + 0.55f, p.accent.b * 0.45f + 0.55f, 0.26f};
    p.textPrimary = {0.96f, 0.97f, 0.99f, 1.0f};
    p.textMuted = {0.58f, 0.62f, 0.70f, 1.0f};
    p.trackBg = {0.025f, 0.028f, 0.038f, 1.0f};
    return p;
}

inline float easeOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

inline float easeOutBack(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const float c1 = 1.05f, c3 = c1 + 1.0f, u = t - 1.0f;
    return 1.0f + c3 * u * u * u + c1 * u * u;
}

inline float snapFactor(float tabAnim, float delay) {
    if (tabAnim >= 0.999f) return 0.0f;
    return 1.0f - easeOutBack((tabAnim - delay) / std::max(0.05f, 1.0f - delay));
}

inline float springStep(float cur, float target, float speed, float dt, bool smooth) {
    if (!smooth) return target;
    return cur + (target - cur) * (1.0f - std::exp(-speed * std::clamp(dt, 0.0f, 0.05f)));
}

inline std::wstring fmtDuration(double sec) {
    const int total = std::max(0, static_cast<int>(std::round(sec)));
    wchar_t buf[32]{};
    std::swprintf(buf, 32, L"%d:%02d", total / 60, total % 60);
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
