// clip_library.hpp — C++20, Windows 10/11 x64. Clip scanner, audio-track & .moments prober, D2D thumb cache.
#pragma once

#include "app_state.hpp"

#include <d2d1_1.h>
#include <wrl/client.h>

#include <string>
#include <unordered_map>
#include <vector>

namespace snapback {

class ClipLibrary {
public:
    void scanFolder(const std::wstring& rootFolder);
    void beginUiFrame() { thumbExtractedThisFrame_ = false; }
    ID2D1Bitmap1* getOrLoadThumb(ID2D1DeviceContext* dc, const std::wstring& fullPath);
    void clearThumbs();
    bool deleteClip(const std::wstring& fullPath);

    const std::vector<ClipRecord>& items() const { return items_; }
    const std::vector<std::wstring>& games() const { return games_; }

private:
    bool probeMp4(const std::wstring& path, ClipRecord& rec);

    std::vector<ClipRecord> items_;
    std::vector<std::wstring> games_;
    std::unordered_map<std::wstring, ClipRecord> metaCache_;
    std::unordered_map<std::wstring, Microsoft::WRL::ComPtr<ID2D1Bitmap1>> thumbs_;
    bool thumbExtractedThisFrame_ = false;
};

} // namespace snapback
