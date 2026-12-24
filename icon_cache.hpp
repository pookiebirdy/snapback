// icon_cache.hpp — C++20, Windows Direct2D/Win32. On-demand HWND/EXE HICON -> D2D bitmap cache (cleared on tray).
#pragma once

#include "app_state.hpp"

#include <d2d1_1.h>
#include <wrl/client.h>

#include <string>
#include <unordered_map>

namespace snapback {

class IconCache {
public:
    void beginFrame() { extractedThisFrame_ = 0; }
    ID2D1Bitmap1* getForWindow(ID2D1DeviceContext* dc, const WindowEntry& win);
    void clear() { cache_.clear(); }

private:
    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<ID2D1Bitmap1>> cache_;
    int extractedThisFrame_ = 0;
};

} // namespace snapback
