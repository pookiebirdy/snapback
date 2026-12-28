// gfx_d2d.hpp — C++20, Windows Direct2D/DirectWrite. Matte obsidian renderer, cached vector icons, LRU text layouts.
#pragma once

#include "app_state.hpp"
#include "theme.hpp"

#include <d3d11.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <list>
#include <string>
#include <unordered_map>

namespace snapback {

enum class IconKind {
    // Top bar
    Library = 0, Editor, Settings, SaveClip,
    Minimize, Maximize, Restore, Close,
    // Transport pill
    SkipBack, Play, Pause, SkipForward,
    VolumeHigh, VolumeLow, VolumeMute,
    StarOutline, StarFilled, FullscreenEnter, FullscreenExit,
    // Library & Editor
    ViewGrid, ViewShelf, Search, Folder, Trash, Trim, Waveform,
    Mic, MicOff, Headphones, Speed, Loop, Export, Check,
    ChevronDown, ChevronRight, Refresh, Pin, Sliders, RecordDot,
    StepBack, StepForward,
    // Compatibility & legacy
    Bolt, Window, Palette, Tray, Back,
    Count,
    // Convenient aliases
    Film = Library, Scissors = Editor, Gear = Settings, Spark = SaveClip,
    Volume = VolumeHigh, Mute = VolumeMute, Fullscreen = FullscreenEnter,
    ExitFullscreen = FullscreenExit, AudioWave = Waveform, Share = Export,
    Grid = ViewGrid, Star = StarOutline, PrevClip = SkipBack, NextClip = SkipForward,
    Gamepad = Headphones
};

class GfxD2D {
public:
    bool init(ID3D11Device* d3dDev, IDXGISwapChain1* swapChain, float dpi = 96.0f);
    void setDpi(float dpi);
    float dpiScale() const { return dpi_ / 96.0f; }
    float snapPx(float dip) const;
    float snapHalfPx(float dip) const;
    D2D1_RECT_F snapHairline(D2D1_RECT_F rc) const;

    void releaseTarget();
    bool bindTarget(IDXGISwapChain1* swapChain);
    void shutdown();

    void beginDraw();
    bool endDraw(); // returns false if D2DERR_RECREATE_TARGET (device lost)

    void setColor(Rgba c);
    void drawStudioBackdrop(float w, float h, const theme::Palette& pal, bool liveCapture, float clipPulse);
    void drawRoundedRect(D2D1_RECT_F rc, float r, Rgba fill, Rgba stroke, float strokeW = 1.0f);
    void drawSurfaceCard(D2D1_RECT_F rc, float r, const theme::Palette& pal, bool elevated = false);
    void drawFrostedBar(D2D1_RECT_F rc, float r, const theme::Palette& pal, float alpha = 1.0f);
    void drawTopSheen(D2D1_RECT_F rc, float r, float alpha);
    void drawDropShadow(D2D1_RECT_F rc, float r, float alpha = 1.0f);
    void drawKeycap(D2D1_RECT_F rc, const std::wstring& keyText, const theme::Palette& pal);
    void drawBitmapFit(ID2D1Bitmap* bmp, D2D1_RECT_F rc, float cornerR = 14.0f, Rgba wellFill = {0.020f, 0.020f, 0.024f, 1.0f});
    void drawBitmapCover(ID2D1Bitmap* bmp, D2D1_RECT_F rc, float cornerR = 8.0f);
    void drawBitmapSubrect(ID2D1Bitmap* bmp, D2D1_RECT_F dstRc, D2D1_RECT_F srcRc, float cornerR = 8.0f);
    void drawSnapbackLogo(D2D1_POINT_2F center, float radius, Rgba accent);
    void drawIcon(IconKind kind, D2D1_RECT_F box, Rgba col, float explicitSize = 0.0f);

    void drawText(const std::wstring& txt, D2D1_RECT_F rc, int styleIdx, Rgba col,
                  DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    bool hasTarget() const { return target_ != nullptr; }
    ID2D1Factory1* factory() const { return factory_.Get(); }
    ID2D1DeviceContext* dc() const { return dc_.Get(); }
    ID2D1SolidColorBrush* brush() const { return brush_.Get(); }
    ID2D1StrokeStyle* roundStroke() const { return roundStroke_.Get(); }

private:
    struct IconGeom {
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> strokeGeo;
        Microsoft::WRL::ComPtr<ID2D1PathGeometry> fillGeo;
        float strokeW = 1.5f;
    };
    struct TextCacheKey {
        int styleIdx = 0;
        uint8_t align = 0, valign = 0;
        int maxWpx = 0, maxHpx = 0;
        std::wstring text;
        bool operator==(const TextCacheKey& o) const = default;
    };
    struct TextKeyHash {
        size_t operator()(const TextCacheKey& k) const noexcept;
    };
    struct TextCacheEntry {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        std::list<TextCacheKey>::iterator lruIt;
    };

    void buildCachedGeometries();
    void buildIconGeometries();
    void clearTextCache();

    float dpi_ = 96.0f;

    Microsoft::WRL::ComPtr<ID2D1Factory1> factory_;
    Microsoft::WRL::ComPtr<ID2D1Device> d2dDev_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> target_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    Microsoft::WRL::ComPtr<ID2D1BitmapBrush1> bmpBrush_;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle1> roundStroke_;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> logoGeo_;
    std::array<IconGeom, static_cast<size_t>(IconKind::Count)> iconGeos_{};
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<IDWriteTypography> tnumTypo_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmts_[8];

    std::list<TextCacheKey> textLru_;
    std::unordered_map<TextCacheKey, TextCacheEntry, TextKeyHash> textCache_;
};

} // namespace snapback
