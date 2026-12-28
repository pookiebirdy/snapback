// overlay_toast.hpp — C++20, Windows 10/11 x64. Topmost non-activating click-through corner HUD toast overlay.
#pragma once

#include <cstdint>
#include <string>

namespace snapback::overlay {

void showClipSavedToast(const std::wstring& gameName, int durationSec, uintptr_t targetHwnd = 0);
void showClipErrorToast(const std::wstring& message, uintptr_t targetHwnd = 0);
void shutdown();

} // namespace snapback::overlay
