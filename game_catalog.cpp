// game_catalog.cpp — C++20, Windows 10/11 x64. O(1) hash-indexed game/app matcher and label resolver.
#include "game_catalog.hpp"
#include "game_catalog_data.hpp"
#include "theme.hpp"

#include <cwctype>
#include <filesystem>
#include <unordered_map>

namespace snapback::catalog {
namespace {

std::wstring toLower(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

bool hasSub(const std::wstring& hay, const wchar_t* needle) {
    return hay.find(needle) != std::wstring::npos;
}

struct CatalogIndex {
    std::unordered_map<std::wstring, size_t> byExe;
    std::unordered_map<std::wstring, size_t> byLabel;
};

const CatalogIndex& index() {
    static const CatalogIndex kIdx = []() {
        CatalogIndex idx{};
        idx.byExe.reserve(detail::kEntryCount * 2);
        idx.byLabel.reserve(detail::kEntryCount * 2);
        for (size_t i = 0; i < detail::kEntryCount; ++i) {
            idx.byExe.emplace(detail::kEntries[i].exeLower, i);
            idx.byLabel.emplace(toLower(detail::kEntries[i].displayName), i);
        }
        return idx;
    }();
    return kIdx;
}

CatalogInfo matchRuntimeByTitle(const std::wstring& exeLow, const std::wstring& titleLow) {
    if (exeLow == L"javaw.exe" || exeLow == L"java.exe") {
        if (hasSub(titleLow, L"minecraft") || hasSub(titleLow, L"lunar client") ||
            hasSub(titleLow, L"badlion") || hasSub(titleLow, L"feather") ||
            hasSub(titleLow, L"fabric") || hasSub(titleLow, L"forge")) {
            return {L"Minecraft", AppCategory::Game, 0x52B755, true};
        }
        if (hasSub(titleLow, L"runelite") || hasSub(titleLow, L"old school")) {
            return {L"Old School RuneScape", AppCategory::Game, 0xEAB308, true};
        }
    }
    if (exeLow == L"windows10universal.exe" || exeLow == L"winstore.app.exe") {
        if (hasSub(titleLow, L"roblox")) return {L"Roblox", AppCategory::Game, 0xE2E8F0, true};
        if (hasSub(titleLow, L"minecraft")) return {L"Minecraft", AppCategory::Game, 0x52B755, true};
    }
    return {};
}

CatalogInfo matchPrefixRule(const std::wstring& exeLow) {
    struct PrefixRule { const wchar_t* key; const wchar_t* label; AppCategory cat; uint32_t rgb; };
    static constexpr PrefixRule kRules[] = {
        {L"fortniteclient", L"Fortnite", AppCategory::Game, 0x3B82F6},
        {L"valorant-win64", L"Valorant", AppCategory::Game, 0xFF4655},
        {L"straftat", L"STRAFTAT", AppCategory::Game, 0xF59E0B},
        {L"among us", L"Among Us", AppCategory::Game, 0xEF4444},
        {L"r.e.p.o", L"R.E.P.O.", AppCategory::Game, 0xFACC15},
        {L"robloxplayer", L"Roblox", AppCategory::Game, 0xE2E8F0},
        {L"fivem_", L"FiveM", AppCategory::Game, 0xF97316},
        {L"redm_", L"RedM", AppCategory::Game, 0xDC2626},
        {L"modernwarfare", L"Call of Duty", AppCategory::Game, 0x22C55E},
        {L"blackops", L"Call of Duty", AppCategory::Game, 0xF97316},
        {L"unrealeditor", L"Unreal Engine", AppCategory::App, 0x60A5FA},
        {L"ableton live", L"Ableton Live", AppCategory::App, 0x94A3B8},
        {L"godot_v", L"Godot", AppCategory::App, 0x478CBF},
        {L"gimp-", L"GIMP", AppCategory::App, 0x94A3B8},
        {L"pcsx2", L"PCSX2", AppCategory::Emulator, 0x3B82F6},
        {L"duckstation", L"DuckStation", AppCategory::Emulator, 0xFACC15},
        {L"ppsspp", L"PPSSPP", AppCategory::Emulator, 0x60A5FA},
        {L"dolphin", L"Dolphin", AppCategory::Emulator, 0x38BDF8},
        {L"ryujinx", L"Ryujinx", AppCategory::Emulator, 0x38BDF8},
        {L"shadps4", L"shadPS4", AppCategory::Emulator, 0x3B82F6}
    };
    for (const auto& r : kRules) {
        if (hasSub(exeLow, r.key)) return {r.label, r.cat, r.rgb, true};
    }
    return {};
}

} // namespace

CatalogInfo lookup(const std::wstring& exeNameOrPath, const std::wstring& windowTitle) {
    const size_t sep = exeNameOrPath.find_last_of(L"\\/");
    const std::wstring base = (sep == std::wstring::npos) ? exeNameOrPath : exeNameOrPath.substr(sep + 1);
    const std::wstring exeLow = toLower(base);
    if (!windowTitle.empty()) {
        if (const auto rt = matchRuntimeByTitle(exeLow, toLower(windowTitle)); rt.known) return rt;
    }
    const auto& idx = index();
    if (auto it = idx.byExe.find(exeLow); it != idx.byExe.end()) {
        const auto& e = detail::kEntries[it->second];
        return {e.displayName, e.category, e.rgb, true};
    }
    if (const auto pr = matchPrefixRule(exeLow); pr.known) return pr;

    if (!windowTitle.empty()) {
        std::wstring tl = toLower(windowTitle);
        while (!tl.empty() && std::iswspace(tl.front())) tl.erase(tl.begin());
        while (!tl.empty() && std::iswspace(tl.back())) tl.pop_back();
        if (auto it = idx.byLabel.find(tl); it != idx.byLabel.end()) {
            const auto& e = detail::kEntries[it->second];
            return {e.displayName, e.category, e.rgb, true};
        }
    }

    std::wstring fallback = theme::shortGameLabel(base);
    const bool looksGame = hasSub(exeLow, L"-win64-shipping") || hasSub(exeLow, L"-wingdk-shipping") ||
                           hasSub(exeLow, L"_eac") || hasSub(exeLow, L"_be.exe") || hasSub(exeLow, L"game");
    return {fallback, looksGame ? AppCategory::Game : AppCategory::Other, looksGame ? 0x60A5FAu : 0x64748Bu, false};
}

CatalogInfo lookupByLabel(const std::wstring& labelOrFolder) {
    const auto& idx = index();
    if (auto it = idx.byLabel.find(toLower(labelOrFolder)); it != idx.byLabel.end()) {
        const auto& e = detail::kEntries[it->second];
        return {e.displayName, e.category, e.rgb, true};
    }
    const auto byExe = lookup(labelOrFolder + L".exe");
    if (byExe.known) return byExe;
    return {theme::shortGameLabel(labelOrFolder), AppCategory::Other, 0x60A5FAu, false};
}

Rgba rgbToRgba(uint32_t rgb, float alpha) {
    return {((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, alpha};
}

const wchar_t* categoryTag(AppCategory cat) {
    switch (cat) {
        case AppCategory::Game: return L"GAME";
        case AppCategory::Emulator: return L"EMU";
        case AppCategory::App: return L"APP";
        default: return L"";
    }
}

size_t entryCount() { return detail::kEntryCount; }

} // namespace snapback::catalog
