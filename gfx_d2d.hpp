// gfx_d2d.hpp — C++20, Windows Direct2D/DirectWrite. Zero-alloc studio renderer, DPI scaling, cached glyphs/brushes.
#pragma once

#include "app_state.hpp"
#include "theme.hpp"

#include <d3d11.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <string>

namespace snapback {

enum class IconKind {
    Bolt = 0, Window, Film, Palette, Gear, Play, Pause, Scissors, Folder, Trash,
    Pin, Minimize, Close, Tray, Fullscreen, ExitFullscreen, Mic, AudioWave, Share, Spark,
    Volume, Mute, Back, Check, Loop, Maximize, Restore, Refresh
};

class GfxD2D {
public:
    bool init(ID3D11Device* d3dDev, IDXGISwapChain1* swapChain, float dpi = 96.0f);
    void setDpi(float dpi);
    float dpiScale() const { return dpi_ / 96.0f; }
    float snapPx(float dip) const;
    D2D1_RECT_F snapHairline(D2D1_RECT_F rc) const;

    void releaseTarget();
    bool bindTarget(IDXGISwapChain1* swapChain);
    void shutdown();

    void beginDraw();
    void endDraw();

    void setColor(Rgba c);
    void drawStudioBackdrop(float w, float h, const theme::Palette& pal, bool liveCapture, float clipPulse);
    void drawRoundedRect(D2D1_RECT_F rc, float r, Rgba fill, Rgba stroke, float strokeW = 1.0f);
    void drawSurfaceCard(D2D1_RECT_F rc, float r, const theme::Palette& pal, bool elevated = false);
    void drawTopSheen(D2D1_RECT_F rc, float r, float alpha);
    void drawDropShadow(D2D1_RECT_F rc, float r, float alpha = 1.0f);
    void drawKeycap(D2D1_RECT_F rc, const std::wstring& keyText, const theme::Palette& pal);
    void drawBitmapFit(ID2D1Bitmap* bmp, D2D1_RECT_F rc, float cornerR = 8.0f);
    void drawBitmapCover(ID2D1Bitmap* bmp, D2D1_RECT_F rc, float cornerR = 8.0f);
    void drawSnapbackLogo(D2D1_POINT_2F center, float radius, Rgba accent);
    void drawIcon(IconKind kind, D2D1_RECT_F box, Rgba col);

    void drawText(const std::wstring& txt, D2D1_RECT_F rc, int styleIdx, Rgba col,
                  DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    bool hasTarget() const { return target_ != nullptr; }
    ID2D1DeviceContext* dc() const { return dc_.Get(); }
    ID2D1SolidColorBrush* brush() const { return brush_.Get(); }
    ID2D1StrokeStyle* roundStroke() const { return roundStroke_.Get(); }

private:
    void buildCachedGeometries();
    void ensureBackdropBrushes(float w, float h, Rgba tint);

    float dpi_ = 96.0f;
    float bgCacheW_ = 0.f, bgCacheH_ = 0.f;
    Rgba bgCacheTint_{};

    Microsoft::WRL::ComPtr<ID2D1Factory1> factory_;
    Microsoft::WRL::ComPtr<ID2D1Device> d2dDev_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> target_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    Microsoft::WRL::ComPtr<ID2D1BitmapBrush1> bmpBrush_;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> topWashBrush_;
    Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> ambientBrush_;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundStroke_;
    Microsoft::WRL::ComPtr<ID2D1PathGeometry> logoGeo_, playGeo_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmts_[7];
};

} // namespace snapback
