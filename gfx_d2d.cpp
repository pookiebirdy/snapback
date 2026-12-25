// gfx_d2d.cpp — C++20, Windows Direct2D/DirectWrite. Zero-alloc studio renderer, bitmap-brush rounding, cached backdrop.
#include "gfx_d2d.hpp"

#include <algorithm>
#include <cmath>

namespace snapback {
namespace {
D2D1_COLOR_F toD2D(Rgba c) { return D2D1::ColorF(c.r, c.g, c.b, c.a); }
} // namespace

bool GfxD2D::init(ID3D11Device* d3dDev, IDXGISwapChain1* swapChain, float dpi) {
    if (!d3dDev || !swapChain) return false;
    dpi_ = std::max(72.f, dpi);
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.ReleaseAndGetAddressOf()))) return false;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDev;
    if (FAILED(d3dDev->QueryInterface(IID_PPV_ARGS(&dxgiDev))) ||
        FAILED(factory_->CreateDevice(dxgiDev.Get(), &d2dDev_)) ||
        FAILED(d2dDev_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_)) ||
        FAILED(dc_->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush_)) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dwrite_.ReleaseAndGetAddressOf())))) return false;

    const D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    factory_->CreateStrokeStyle(&sp, nullptr, 0, &roundStroke_);
    dc_->CreateBitmapBrush(nullptr, nullptr, nullptr, &bmpBrush_);
    if (bmpBrush_) {
        bmpBrush_->SetExtendModeX(D2D1_EXTEND_MODE_CLAMP);
        bmpBrush_->SetExtendModeY(D2D1_EXTEND_MODE_CLAMP);
        bmpBrush_->SetInterpolationMode1(D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
    }

    const struct { const wchar_t* face; DWRITE_FONT_WEIGHT wt; float sz; } defs[7] = {
        {L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 17.5f}, // 0: View Title
        {L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.5f}, // 1: Card / Nav Header
        {L"Segoe UI", DWRITE_FONT_WEIGHT_MEDIUM,    12.8f}, // 2: Buttons / Primary Controls
        {L"Segoe UI", DWRITE_FONT_WEIGHT_NORMAL,    12.0f}, // 3: Body / Subtitles
        {L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.5f}, // 4: Section Eyebrow
        {L"Consolas", DWRITE_FONT_WEIGHT_SEMI_BOLD, 11.0f}, // 5: Mono Data / Timecode
        {L"Consolas", DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.0f}  // 6: Keycaps / Badges
    };
    const DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    for (int i = 0; i < 7; ++i) {
        dwrite_->CreateTextFormat(defs[i].face, nullptr, defs[i].wt, DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, defs[i].sz, L"en-us", &fmts_[i]);
        if (fmts_[i]) {
            fmts_[i]->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            Microsoft::WRL::ComPtr<IDWriteInlineObject> ell;
            if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(fmts_[i].Get(), &ell))) fmts_[i]->SetTrimming(&trim, ell.Get());
        }
    }
    buildCachedGeometries();
    return bindTarget(swapChain);
}

void GfxD2D::setDpi(float dpi) {
    dpi_ = std::max(72.f, dpi);
    if (dc_) dc_->SetDpi(dpi_, dpi_);
}

float GfxD2D::snapPx(float dip) const {
    const float sc = dpi_ / 96.f;
    return std::floor(dip * sc + 0.5f) / sc;
}

D2D1_RECT_F GfxD2D::snapHairline(D2D1_RECT_F rc) const {
    const float sc = dpi_ / 96.f;
    auto sp = [&](float v) { return (std::floor(v * sc) + 0.5f) / sc; };
    return {sp(rc.left), sp(rc.top), sp(rc.right), sp(rc.bottom)};
}

void GfxD2D::releaseTarget() {
    if (bmpBrush_) bmpBrush_->SetBitmap(nullptr);
    if (dc_) dc_->SetTarget(nullptr);
    target_.Reset();
}

bool GfxD2D::bindTarget(IDXGISwapChain1* swapChain) {
    releaseTarget();
    if (!dc_ || !swapChain) return false;
    Microsoft::WRL::ComPtr<IDXGISurface> surf;
    if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(&surf)))) return false;
    const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi_, dpi_);
    if (FAILED(dc_->CreateBitmapFromDxgiSurface(surf.Get(), &bp, &target_))) return false;
    dc_->SetTarget(target_.Get());
    dc_->SetDpi(dpi_, dpi_);
    dc_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    dc_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return true;
}

void GfxD2D::shutdown() {
    releaseTarget();
    for (auto& f : fmts_) f.Reset();
    logoGeo_.Reset(); playGeo_.Reset(); roundStroke_.Reset();
    topWashBrush_.Reset(); ambientBrush_.Reset(); bmpBrush_.Reset();
    dwrite_.Reset(); brush_.Reset(); dc_.Reset(); d2dDev_.Reset(); factory_.Reset();
    bgCacheW_ = bgCacheH_ = 0.f;
}

void GfxD2D::beginDraw() { if (dc_) dc_->BeginDraw(); }
void GfxD2D::endDraw() { if (dc_ && dc_->EndDraw() == D2DERR_RECREATE_TARGET) releaseTarget(); }
void GfxD2D::setColor(Rgba c) { if (brush_) brush_->SetColor(toD2D(c)); }

void GfxD2D::ensureBackdropBrushes(float w, float h, Rgba tint) {
    const bool sameTint = std::abs(tint.r - bgCacheTint_.r) < 0.01f && std::abs(tint.g - bgCacheTint_.g) < 0.01f && std::abs(tint.b - bgCacheTint_.b) < 0.01f;
    if (topWashBrush_ && ambientBrush_ && std::abs(w - bgCacheW_) < 1.f && std::abs(h - bgCacheH_) < 1.f && sameTint) return;
    bgCacheW_ = w; bgCacheH_ = h; bgCacheTint_ = tint;
    topWashBrush_.Reset(); ambientBrush_.Reset();

    const D2D1_GRADIENT_STOP linStops[2] = {
        {0.0f, D2D1::ColorF(0.070f, 0.082f, 0.116f, 0.55f)},
        {1.0f, D2D1::ColorF(0.043f, 0.047f, 0.059f, 0.00f)}
    };
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> lc;
    if (SUCCEEDED(dc_->CreateGradientStopCollection(linStops, 2, &lc))) {
        dc_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0.f, 0.f}, {0.f, 220.f}), lc.Get(), &topWashBrush_);
    }

    const D2D1_GRADIENT_STOP radStops[3] = {
        {0.0f, toD2D(theme::withAlpha(tint, 0.085f))},
        {0.5f, toD2D(theme::withAlpha(tint, 0.028f))},
        {1.0f, toD2D(theme::withAlpha(tint, 0.000f))}
    };
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> rc;
    if (SUCCEEDED(dc_->CreateGradientStopCollection(radStops, 3, &rc))) {
        dc_->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({w * 0.26f, 0.f}, {0.f, 0.f}, w * 0.65f, h * 0.65f), rc.Get(), &ambientBrush_);
    }
}

void GfxD2D::drawStudioBackdrop(float w, float h, const theme::Palette& pal, bool liveCapture, float clipPulse) {
    if (!dc_) return;
    dc_->Clear(toD2D(pal.bgBase));
    const Rgba tint = liveCapture ? pal.statusOk : pal.accent;
    ensureBackdropBrushes(w, h, tint);
    if (topWashBrush_) dc_->FillRectangle({0.f, 0.f, w, std::min(h, 220.f)}, topWashBrush_.Get());
    if (ambientBrush_) dc_->FillRectangle({0.f, 0.f, w, h}, ambientBrush_.Get());
    if (clipPulse > 0.01f) {
        setColor(theme::withAlpha(pal.accent, clipPulse * 0.14f));
        dc_->FillRectangle({0.f, 0.f, w, h}, brush_.Get());
    }
}

void GfxD2D::drawRoundedRect(D2D1_RECT_F rc, float r, Rgba fill, Rgba stroke, float strokeW) {
    if (fill.a > 0.002f) { setColor(fill); dc_->FillRoundedRectangle(D2D1::RoundedRect(rc, r, r), brush_.Get()); }
    if (stroke.a > 0.002f && strokeW > 0.0f) {
        const D2D1_RECT_F hr = (strokeW <= 1.25f) ? snapHairline(rc) : rc;
        setColor(stroke); dc_->DrawRoundedRectangle(D2D1::RoundedRect(hr, r, r), brush_.Get(), strokeW);
    }
}

void GfxD2D::drawTopSheen(D2D1_RECT_F rc, float r, float alpha) {
    if (!dc_ || alpha <= 0.005f || (rc.right - rc.left) < r * 2.f + 4.f) return;
    const float y = snapPx(rc.top + 0.5f) + 0.5f / (dpi_ / 96.f);
    setColor({1.f, 1.f, 1.f, alpha});
    dc_->DrawLine({rc.left + std::max(4.f, r * 0.8f), y}, {rc.right - std::max(4.f, r * 0.8f), y}, brush_.Get(), 1.0f);
}

void GfxD2D::drawSurfaceCard(D2D1_RECT_F rc, float r, const theme::Palette& pal, bool elevated) {
    drawRoundedRect(rc, r, elevated ? pal.bgElevated : pal.bgSurface, elevated ? pal.borderDefault : pal.borderSubtle, 1.0f);
    drawTopSheen(rc, r, elevated ? 0.09f : 0.055f);
}

void GfxD2D::drawDropShadow(D2D1_RECT_F rc, float r, float alpha) {
    if (!dc_ || alpha <= 0.01f) return;
    for (int i = 3; i >= 1; --i) {
        const float pad = static_cast<float>(i) * 3.5f;
        const float a = (0.11f / static_cast<float>(i)) * alpha;
        setColor({0.f, 0.f, 0.f, a});
        dc_->FillRoundedRectangle(D2D1::RoundedRect({rc.left - pad * 0.5f, rc.top + pad * 0.4f, rc.right + pad * 0.5f, rc.bottom + pad}, r + pad * 0.4f, r + pad * 0.4f), brush_.Get());
    }
}

void GfxD2D::drawKeycap(D2D1_RECT_F rc, const std::wstring& keyText, const theme::Palette& pal) {
    drawRoundedRect(rc, 5.f, pal.bgWell, pal.borderDefault, 1.0f);
    drawText(keyText, rc, 6, pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void GfxD2D::drawBitmapFit(ID2D1Bitmap* bmp, D2D1_RECT_F rc, float cornerR) {
    if (!dc_ || !bmp) return;
    const D2D1_SIZE_F bsz = bmp->GetSize();
    const float rw = std::max(1.f, rc.right - rc.left), rh = std::max(1.f, rc.bottom - rc.top);
    const float sc = std::min(rw / std::max(1.f, bsz.width), rh / std::max(1.f, bsz.height));
    const float dw = bsz.width * sc, dh = bsz.height * sc;
    const D2D1_RECT_F dst{rc.left + (rw - dw) * 0.5f, rc.top + (rh - dh) * 0.5f,
                          rc.left + (rw + dw) * 0.5f, rc.top + (rh + dh) * 0.5f};
    if (cornerR <= 0.5f || !bmpBrush_) {
        dc_->DrawBitmap(bmp, dst, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        return;
    }
    bmpBrush_->SetBitmap(bmp);
    bmpBrush_->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc) * D2D1::Matrix3x2F::Translation(dst.left, dst.top));
    dc_->FillRoundedRectangle(D2D1::RoundedRect(dst, cornerR, cornerR), bmpBrush_.Get());
    bmpBrush_->SetBitmap(nullptr);
}

void GfxD2D::drawBitmapCover(ID2D1Bitmap* bmp, D2D1_RECT_F rc, float cornerR) {
    if (!dc_ || !bmp || !bmpBrush_) return;
    const D2D1_SIZE_F bsz = bmp->GetSize();
    const float rw = std::max(1.f, rc.right - rc.left), rh = std::max(1.f, rc.bottom - rc.top);
    const float sc = std::max(rw / std::max(1.f, bsz.width), rh / std::max(1.f, bsz.height));
    const float ox = rc.left + (rw - bsz.width * sc) * 0.5f;
    const float oy = rc.top + (rh - bsz.height * sc) * 0.5f;
    bmpBrush_->SetBitmap(bmp);
    bmpBrush_->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc) * D2D1::Matrix3x2F::Translation(ox, oy));
    dc_->FillRoundedRectangle(D2D1::RoundedRect(rc, cornerR, cornerR), bmpBrush_.Get());
    bmpBrush_->SetBitmap(nullptr);
}

void GfxD2D::drawText(const std::wstring& txt, D2D1_RECT_F rc, int styleIdx, Rgba col,
                      DWRITE_TEXT_ALIGNMENT align, DWRITE_PARAGRAPH_ALIGNMENT valign) {
    const int idx = std::clamp(styleIdx, 0, 6);
    if (!dc_ || !fmts_[idx]) return;
    fmts_[idx]->SetTextAlignment(align); fmts_[idx]->SetParagraphAlignment(valign);
    setColor(col);
    dc_->DrawText(txt.c_str(), static_cast<UINT32>(txt.size()), fmts_[idx].Get(), rc, brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

} // namespace snapback
