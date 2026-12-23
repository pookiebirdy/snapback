// gfx_d2d.cpp — C++20, Windows Direct2D/DirectWrite. Obsidian glass cards, NO_WRAP ellipsis typography, bitmap fit.
#include "gfx_d2d.hpp"

#include <algorithm>

namespace snapback {
namespace {
D2D1_COLOR_F toD2D(Rgba c) { return D2D1::ColorF(c.r, c.g, c.b, c.a); }
} // namespace

bool GfxD2D::init(ID3D11Device* d3dDev, IDXGISwapChain1* swapChain) {
    if (!d3dDev || !swapChain) return false;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.ReleaseAndGetAddressOf()))) return false;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDev;
    if (FAILED(d3dDev->QueryInterface(IID_PPV_ARGS(&dxgiDev))) ||
        FAILED(factory_->CreateDevice(dxgiDev.Get(), &d2dDev_)) ||
        FAILED(d2dDev_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_)) ||
        FAILED(dc_->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush_)) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dwrite_.ReleaseAndGetAddressOf())))) return false;

    const struct { const wchar_t* face; DWRITE_FONT_WEIGHT wt; float sz; } defs[5] = {
        {L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 18.0f},
        {L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.5f},
        {L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL,    12.0f},
        {L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL,    11.0f},
        {L"Consolas", DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.5f}
    };
    const DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    for (int i = 0; i < 5; ++i) {
        dwrite_->CreateTextFormat(defs[i].face, nullptr, defs[i].wt, DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, defs[i].sz, L"en-us", &fmts_[i]);
        if (fmts_[i]) {
            fmts_[i]->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            Microsoft::WRL::ComPtr<IDWriteInlineObject> ell;
            if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(fmts_[i].Get(), &ell))) fmts_[i]->SetTrimming(&trim, ell.Get());
        }
    }
    return bindTarget(swapChain);
}

void GfxD2D::releaseTarget() { if (dc_) dc_->SetTarget(nullptr); target_.Reset(); }

bool GfxD2D::bindTarget(IDXGISwapChain1* swapChain) {
    releaseTarget();
    if (!dc_ || !swapChain) return false;
    Microsoft::WRL::ComPtr<IDXGISurface> surf;
    if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(&surf)))) return false;
    const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(dc_->CreateBitmapFromDxgiSurface(surf.Get(), &bp, &target_))) return false;
    dc_->SetTarget(target_.Get());
    dc_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    dc_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return true;
}

void GfxD2D::shutdown() {
    releaseTarget();
    for (auto& f : fmts_) f.Reset();
    dwrite_.Reset(); brush_.Reset(); dc_.Reset(); d2dDev_.Reset(); factory_.Reset();
}

void GfxD2D::beginDraw() { if (dc_) dc_->BeginDraw(); }
void GfxD2D::endDraw() { if (dc_ && dc_->EndDraw() == D2DERR_RECREATE_TARGET) releaseTarget(); }
void GfxD2D::setColor(Rgba c) { if (brush_) brush_->SetColor(toD2D(c)); }

void GfxD2D::drawRoundedRect(D2D1_RECT_F rc, float r, Rgba fill, Rgba stroke, float strokeW) {
    const D2D1_ROUNDED_RECT rr{rc, r, r};
    if (fill.a > 0.002f) { setColor(fill); dc_->FillRoundedRectangle(rr, brush_.Get()); }
    if (stroke.a > 0.002f && strokeW > 0.0f) { setColor(stroke); dc_->DrawRoundedRectangle(rr, brush_.Get(), strokeW); }
}

void GfxD2D::drawRadialGlow(D2D1_POINT_2F center, float rx, float ry, Rgba col, float alpha) {
    if (!dc_ || alpha <= 0.002f) return;
    const D2D1_GRADIENT_STOP stops[3] = {
        {0.0f, toD2D(theme::withAlpha(col, alpha))},
        {0.45f, toD2D(theme::withAlpha(col, alpha * 0.34f))},
        {1.0f, toD2D(theme::withAlpha(col, 0.0f))}
    };
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> coll;
    Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> rad;
    if (SUCCEEDED(dc_->CreateGradientStopCollection(stops, 3, &coll)) &&
        SUCCEEDED(dc_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(center, {0, 0}, rx, ry), coll.Get(), &rad))) {
        dc_->FillEllipse(D2D1::Ellipse(center, rx, ry), rad.Get());
    }
}

void GfxD2D::drawGlassCard(D2D1_RECT_F rc, float r, const theme::Palette& pal, float edgeAlpha) {
    (void)pal;
    const D2D1_ROUNDED_RECT rr{rc, r, r};
    setColor({0.018f, 0.020f, 0.028f, 0.46f});
    dc_->FillRoundedRectangle(rr, brush_.Get());
    setColor({1.0f, 1.0f, 1.0f, std::clamp(edgeAlpha * 0.48f, 0.08f, 0.16f)});
    dc_->DrawRoundedRectangle(rr, brush_.Get(), 1.0f);
}

void GfxD2D::drawBitmapFit(ID2D1Bitmap* bmp, D2D1_RECT_F rc, float cornerR) {
    if (!dc_ || !bmp) return;
    const D2D1_SIZE_F bsz = bmp->GetSize();
    const float rw = std::max(1.f, rc.right - rc.left), rh = std::max(1.f, rc.bottom - rc.top);
    const float sc = std::min(rw / std::max(1.f, bsz.width), rh / std::max(1.f, bsz.height));
    const float dw = bsz.width * sc, dh = bsz.height * sc;
    const D2D1_RECT_F dst{rc.left + (rw - dw) * 0.5f, rc.top + (rh - dh) * 0.5f,
                          rc.left + (rw + dw) * 0.5f, rc.top + (rh + dh) * 0.5f};
    Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> geo;
    if (SUCCEEDED(factory_->CreateRoundedRectangleGeometry(D2D1::RoundedRect(rc, cornerR, cornerR), &geo))) {
        dc_->PushLayer(D2D1::LayerParameters(rc, geo.Get()), nullptr);
        dc_->DrawBitmap(bmp, dst, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        dc_->PopLayer();
    } else {
        dc_->DrawBitmap(bmp, dst);
    }
}

void GfxD2D::drawText(const std::wstring& txt, D2D1_RECT_F rc, int styleIdx, Rgba col,
                      DWRITE_TEXT_ALIGNMENT align, DWRITE_PARAGRAPH_ALIGNMENT valign) {
    const int idx = std::clamp(styleIdx, 0, 4);
    if (!dc_ || !fmts_[idx]) return;
    fmts_[idx]->SetTextAlignment(align); fmts_[idx]->SetParagraphAlignment(valign);
    setColor(col);
    dc_->DrawText(txt.c_str(), static_cast<UINT32>(txt.size()), fmts_[idx].Get(), rc, brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

} // namespace snapback
