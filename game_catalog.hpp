// game_catalog.hpp — C++20, Windows 10/11 x64. Zero-heap static catalog of 300+ games, emulators, and apps.
#pragma once

#include "app_state.hpp"

#include <cstdint>
#include <string>

namespace snapback::catalog {

struct CatalogInfo {
    std::wstring displayName;
    AppCategory category = AppCategory::Other;
    uint32_t brandRgb = 0x60A5FA;
    bool known = false;
};

CatalogInfo lookup(const std::wstring& exeNameOrPath, const std::wstring& windowTitle = L"");
CatalogInfo lookupByLabel(const std::wstring& labelOrFolder);
Rgba rgbToRgba(uint32_t rgb, float alpha = 1.0f);
const wchar_t* categoryTag(AppCategory cat);
size_t entryCount();

} // namespace snapback::catalog
