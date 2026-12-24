// window_enum.hpp — C++20, Windows 10/11 x64. Window enumerator, whitelist matcher, universal keybind helper.
#pragma once

#include "app_state.hpp"

#include <windows.h>
#include <string>
#include <vector>

namespace snapback::winenum {

std::vector<WindowEntry> enumerateWindows(const std::vector<std::wstring>& pinnedExes,
                                          const std::vector<uint64_t>& selectedHwnds);

bool pickTargetWindow(const std::vector<WindowEntry>& entries, bool onlySelected,
                      bool onlyFocused, WindowEntry& outTarget, bool autoDetectGame = false);

std::wstring formatHotkey(const HotkeyBind& hk);
bool isHotkeyDown(const HotkeyBind& hk);

} // namespace snapback::winenum
