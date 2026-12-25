// game_libraries.hpp — C++20, Windows 10/11 x64. Dynamic Steam/Epic/Xbox/GOG/Ubisoft/Riot/EA scanner + engine detector.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace snapback::gamelib {

struct InstalledGameMatch {
    std::wstring displayName;
    std::wstring storeTag;
    uint32_t brandRgb = 0x60A5FA;
};

void ensureScanned();
void refreshAsync();
bool matchByExePath(const std::wstring& exePath, InstalledGameMatch& out);
bool detectGameEngineDir(const std::wstring& exePath);
size_t indexedGameCount();

} // namespace snapback::gamelib
