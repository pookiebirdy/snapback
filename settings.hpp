// settings.hpp — C++20, Windows 10/11 x64. JSON settings persistence and native folder dialog.
#pragma once

#include "app_state.hpp"

#include <windows.h>
#include <string>

namespace snapback::settings {

std::wstring settingsPath();
bool load(AppSettings& cfg);
bool save(const AppSettings& cfg);
bool browseFolderDialog(HWND owner, std::wstring& outPath);

} // namespace snapback::settings
