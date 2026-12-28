// gfx_d2d.cpp — C++20, Windows Direct2D/DirectWrite. Matte obsidian renderer, LRU text layout cache, linear bitmap drawing.
#include "gfx_d2d.hpp"

#include <algorithm>
#include <cmath>
#include <functional>

namespace snapback {
namespace {

constexpr size_t kTextCacheCapacity = 256;

D2D1_COLOR_F toD2D(Rgba c) { return D2D1::ColorF(c.r, c.g, c.b, c.a); }

const wchar_t* pickFontFamily(IDWriteFontCollection* fonts, const wchar_t* const* candidates, size_t count,
                              const wchar_t* fallback) {
    if (!fonts) return fallback;
    for (size_t i = 0; i < count; ++i) {
        UINT32 idx = 0;
        BOOL exists = FALSE;
        if (SUCCEEDED(fonts->FindFamilyName(candidates[i], &idx, &exists)) && exists) {
            return candidates[i];
        }
    }
    return fallback;
}

} // namespace

size_t GfxD2D::TextKeyHash::operator()(const TextCacheKey& k) const noexcept {
    size_t h = std::hash<std::wstring>{}(k.text);
    auto mix = [&](size_t v) { h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2); };
    mix(static_cast<size_t>(k.styleIdx));
    mix(static_cast<size_t>(k.align) | (static_cast<size_t>(k.valign) << 8));
    mix(static_cast<size_t>(k.maxWpx));
    mix(static_cast<size_t>(k.maxHpx));
    return h;
}

bool GfxD2D::init(ID3D11Device* d3dDev, IDXGISwapChain1* swapChain, float dpi) {
    shutdown();
    if (!d3dDev || !swapChain) return false;
    dpi_ = std::max(72.0f, dpi);

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.ReleaseAndGetAddressOf()))) {
        shutdown();
        return false;
    }
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDev;
    if (FAILED(d3dDev->QueryInterface(IID_PPV_ARGS(&dxgiDev))) ||
        FAILED(factory_->CreateDevice(dxgiDev.Get(), &d2dDev_)) ||
        FAILED(d2dDev_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_)) ||
        FAILED(dc_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &brush_)) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dwrite_.ReleaseAndGetAddressOf())))) {
        shutdown();
        return false;
    }

    D2D1_STROKE_STYLE_PROPERTIES1 sp{};
    sp.startCap = D2D1_CAP_STYLE_ROUND;
    sp.endCap = D2D1_CAP_STYLE_ROUND;
    sp.dashCap = D2D1_CAP_STYLE_ROUND;
    sp.lineJoin = D2D1_LINE_JOIN_ROUND;
    sp.miterLimit = 10.0f;
    sp.dashStyle = D2D1_DASH_STYLE_SOLID;
    sp.dashOffset = 0.0f;
    sp.transformType = D2D1_STROKE_TRANSFORM_TYPE_FIXED;
    factory_->CreateStrokeStyle(&sp, nullptr, 0, &roundStroke_);

    dc_->CreateBitmapBrush(nullptr, nullptr, nullptr, &bmpBrush_);
    if (bmpBrush_) {
        bmpBrush_->SetExtendModeX(D2D1_EXTEND_MODE_CLAMP);
        bmpBrush_->SetExtendModeY(D2D1_EXTEND_MODE_CLAMP);
        bmpBrush_->SetInterpolationMode1(D2D1_INTERPOLATION_MODE_LINEAR);
    }

    if (SUCCEEDED(dwrite_->CreateTypography(&tnumTypo_)) && tnumTypo_) {
        const DWRITE_FONT_FEATURE tnum{DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1};
        tnumTypo_->AddFontFeature(tnum);
    }

    Microsoft::WRL::ComPtr<IDWriteFontCollection> sysFonts;
    dwrite_->GetSystemFontCollection(&sysFonts, FALSE);
    const wchar_t* kUiCandidates[] = {L"Inter", L"Segoe UI Variable Text", L"Segoe UI"};
    const wchar_t* kMonoCandidates[] = {L"Cascadia Mono", L"Consolas"};
    const wchar_t* uiFace = pickFontFamily(sysFonts.Get(), kUiCandidates, 3, L"Segoe UI");
    const wchar_t* monoFace = pickFontFamily(sysFonts.Get(), kMonoCandidates, 2, L"Consolas");

    const struct {
        const wchar_t* face;
        DWRITE_FONT_WEIGHT wt;
        float sz;
    } defs[8] = {
        {uiFace,   DWRITE_FONT_WEIGHT_SEMI_BOLD, 18.0f}, // 0: View Title
        {uiFace,   DWRITE_FONT_WEIGHT_SEMI_BOLD, 14.0f}, // 1: Card / Nav Header
        {uiFace,   DWRITE_FONT_WEIGHT_MEDIUM,    13.0f}, // 2: Buttons / Controls
        {uiFace,   DWRITE_FONT_WEIGHT_NORMAL,    12.5f}, // 3: Body / Subtitles
        {uiFace,   DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.5f}, // 4: Section Eyebrow
        {uiFace,   DWRITE_FONT_WEIGHT_MEDIUM,    11.5f}, // 5: Tabular Data / Timecode
        {monoFace, DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.0f}, // 6: Keycaps / Mono Badges
        {uiFace,   DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.0f}  // 7: Primary CTA
    };

    const DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    for (int i = 0; i < 8; ++i) {
        dwrite_->CreateTextFormat(defs[i].face, nullptr, defs[i].wt, DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, defs[i].sz, L"en-us", &fmts_[i]);
        if (fmts_[i]) {
            fmts_[i]->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            Microsoft::WRL::ComPtr<IDWriteInlineObject> ell;
            if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(fmts_[i].Get(), &ell))) {
                fmts_[i]->SetTrimming(&trim, ell.Get());
            }
        }
    }

    buildCachedGeometries();
    if (!bindTarget(swapChain)) {
        shutdown();
        return false;
    }
    return true;
}

void GfxD2D::setDpi(float dpi) {
    dpi_ = std::max(72.0f, dpi);
    clearTextCache();
    if (dc_) dc_->SetDpi(dpi_, dpi_);
}

float GfxD2D::snapPx(float dip) const {
    const float sc = dpi_ / 96.0f;
    return std::floor(dip * sc + 0.5f) / sc;
}

float GfxD2D::snapHalfPx(float dip) const {
    const float sc = dpi_ / 96.0f;
    return (std::floor(dip * sc) + 0.5f) / sc;
}

D2D1_RECT_F GfxD2D::snapHairline(D2D1_RECT_F rc) const {
    return {snapHalfPx(rc.left), snapHalfPx(rc.top), snapHalfPx(rc.right), snapHalfPx(rc.bottom)};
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

void GfxD2D::clearTextCache() {
    textCache_.clear();
    textLru_.clear();
}

void GfxD2D::shutdown() {
    releaseTarget();
    clearTextCache();
    for (auto& f : fmts_) f.Reset();
    tnumTypo_.Reset();
    for (auto& g : iconGeos_) {
        g.strokeGeo.Reset();
        g.fillGeo.Reset();
    }
    logoGeo_.Reset();
    roundStroke_.Reset();
    bmpBrush_.Reset();
    dwrite_.Reset();
    brush_.Reset();
    dc_.Reset();
    d2dDev_.Reset();
    factory_.Reset();
}

void GfxD2D::buildCachedGeometries() {
    logoGeo_.Reset();
    if (!factory_) return;

    // Unit-radius Snapback rewind aperture built once at init (zero per-frame tessellation).
    constexpr float rOut = 1.00f, rIn = 0.56f, rMid = 0.78f;
    constexpr float aStart = -112.0f * 0.0174532925f, aEnd = 158.0f * 0.0174532925f;
    constexpr int kSteps = 32;
    auto pt = [](float a, float rad) { return D2D1::Point2F(std::cos(a) * rad, std::sin(a) * rad); };

    Microsoft::WRL::ComPtr<ID2D1GeometrySink> s;
    if (SUCCEEDED(factory_->CreatePathGeometry(&logoGeo_)) && SUCCEEDED(logoGeo_->Open(&s))) {
        s->BeginFigure(pt(aStart - 0.52f, rMid * 0.96f), D2D1_FIGURE_BEGIN_FILLED);
        s->AddLine(pt(aStart + 0.04f, rOut * 1.24f));
        for (int i = 0; i <= kSteps; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kSteps);
            s->AddLine(pt(aStart + (aEnd - aStart) * t, rOut - t * t * 0.05f));
        }
        const float roE = rOut - 0.05f, riE = rIn + 0.05f;
        const float capR = (roE - riE) * 0.5f, capM = (roE + riE) * 0.5f;
        const float capX = std::cos(aEnd) * capM, capY = std::sin(aEnd) * capM;
        const float ux = std::cos(aEnd), uy = std::sin(aEnd);
        const float tx = -std::sin(aEnd), ty = std::cos(aEnd);
        for (int k = 1; k < 8; ++k) {
            const float ang = static_cast<float>(k) * 0.392699f;
            const float cs = std::cos(ang), sn = std::sin(ang);
            s->AddLine({capX + (ux * cs + tx * sn) * capR, capY + (uy * cs + ty * sn) * capR});
        }
        for (int i = kSteps; i >= 0; --i) {
            const float t = static_cast<float>(i) / static_cast<float>(kSteps);
            s->AddLine(pt(aStart + (aEnd - aStart) * t, rIn + t * t * 0.05f));
        }
        s->AddLine(pt(aStart + 0.04f, rIn * 0.60f));
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
        s->Close();
    }

    buildIconGeometries();
}

void GfxD2D::beginDraw() {
    if (dc_) dc_->BeginDraw();
}

bool GfxD2D::endDraw() {
    if (!dc_) return false;
    const HRESULT hr = dc_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        releaseTarget();
        return false;
    }
    return SUCCEEDED(hr);
}

void GfxD2D::setColor(Rgba c) {
    if (brush_) brush_->SetColor(toD2D(c));
}

void GfxD2D::drawStudioBackdrop(float w, float h, const theme::Palette& pal, bool liveCapture, float clipPulse) {
    if (!dc_) return;
    dc_->Clear(toD2D(pal.bgChrome));
    if (clipPulse > 0.01f && w > 4.0f && h > 4.0f) {
        const Rgba pulseCol = liveCapture ? pal.statusOk : pal.accent;
        const float r = theme::kMetrics.windowRadius;
        setColor(theme::withAlpha(pulseCol, std::clamp(clipPulse, 0.0f, 1.0f) * 0.24f));
        dc_->DrawRoundedRectangle(D2D1::RoundedRect({1.0f, 1.0f, w - 1.0f, h - 1.0f}, r, r), brush_.Get(), 2.0f);
    }
}

void GfxD2D::drawRoundedRect(D2D1_RECT_F rc, float r, Rgba fill, Rgba stroke, float strokeW) {
    if (!dc_) return;
    if (fill.a > 0.002f) {
        setColor(fill);
        dc_->FillRoundedRectangle(D2D1::RoundedRect(rc, r, r), brush_.Get());
    }
    if (stroke.a > 0.002f && strokeW > 0.0f) {
        const D2D1_RECT_F hr = (strokeW <= 1.25f) ? snapHairline(rc) : rc;
        setColor(stroke);
        dc_->DrawRoundedRectangle(D2D1::RoundedRect(hr, r, r), brush_.Get(), strokeW);
    }
}

void GfxD2D::drawTopSheen(D2D1_RECT_F rc, float r, float alpha) {
    const float a = std::clamp(alpha, 0.0f, 1.0f) * 0.04f;
    if (!dc_ || a <= 0.002f || (rc.right - rc.left) < r * 2.0f + 4.0f) return;
    const float y = snapHalfPx(rc.top + 0.5f);
    const float pad = std::max(4.0f, r * 0.85f);
    setColor({1.0f, 1.0f, 1.0f, a});
    dc_->DrawLine({rc.left + pad, y}, {rc.right - pad, y}, brush_.Get(), 1.0f);
}

void GfxD2D::drawSurfaceCard(D2D1_RECT_F rc, float r, const theme::Palette& pal, bool elevated) {
    drawRoundedRect(rc, r, elevated ? pal.bgElevated : pal.bgSurface,
                    elevated ? pal.borderDefault : pal.borderSubtle, 1.0f);
    drawTopSheen(rc, r, elevated ? 0.5f : 0.25f);
}

void GfxD2D::drawFrostedBar(D2D1_RECT_F rc, float r, const theme::Palette& pal, float alpha) {
    if (!dc_ || alpha <= 0.01f) return;
    const float a = std::clamp(alpha, 0.0f, 1.0f);
    drawDropShadow(rc, r, a * 0.72f);
    drawRoundedRect(rc, r,
                    theme::withAlpha(pal.bgMediaBar, 0.68f * a),
                    theme::withAlpha(pal.borderMediaBar, 0.16f * a),
                    1.0f);
    const float y = snapHalfPx(rc.top + 1.0f);
    const float pad = std::max(6.0f, r * 0.85f);
    if (rc.right - rc.left > pad * 2.0f + 4.0f) {
        setColor({1.0f, 1.0f, 1.0f, 0.13f * a});
        dc_->DrawLine({rc.left + pad, y}, {rc.right - pad, y}, brush_.Get(), 1.0f);
    }
}

void GfxD2D::drawDropShadow(D2D1_RECT_F rc, float r, float alpha) {
    if (!dc_ || alpha <= 0.01f) return;
    const float clamped = std::clamp(alpha, 0.0f, 1.0f);
    for (int i = 3; i >= 1; --i) {
        const float pad = static_cast<float>(i) * 3.5f;
        const float a = (0.12f / static_cast<float>(i)) * clamped;
        setColor({0.0f, 0.0f, 0.0f, a});
        dc_->FillRoundedRectangle(
            D2D1::RoundedRect({rc.left - pad * 0.5f, rc.top + pad * 0.4f,
                               rc.right + pad * 0.5f, rc.bottom + pad},
                              r + pad * 0.4f, r + pad * 0.4f),
            brush_.Get());
    }
}

void GfxD2D::drawKeycap(D2D1_RECT_F rc, const std::wstring& keyText, const theme::Palette& pal) {
    drawRoundedRect(rc, 5.0f, pal.bgWell, pal.borderDefault, 1.0f);
    drawText(keyText, rc, 6, pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void GfxD2D::drawBitmapFit(ID2D1Bitmap* bmp, D2D1_RECT_F rc, float cornerR, Rgba wellFill) {
    if (!dc_) return;
    const float rw = rc.right - rc.left, rh = rc.bottom - rc.top;
    if (rw <= 0.5f || rh <= 0.5f) return;

    bool pushedLayer = false;
    if (cornerR > 0.5f && factory_) {
        Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> clipGeo;
        if (SUCCEEDED(factory_->CreateRoundedRectangleGeometry(D2D1::RoundedRect(rc, cornerR, cornerR), &clipGeo))) {
            D2D1_LAYER_PARAMETERS1 lp{};
            lp.contentBounds = rc;
            lp.geometricMask = clipGeo.Get();
            lp.maskAntialiasMode = D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
            lp.maskTransform = D2D1::Matrix3x2F::Identity();
            lp.opacity = 1.0f;
            lp.opacityBrush = nullptr;
            lp.layerOptions = D2D1_LAYER_OPTIONS1_NONE;
            dc_->PushLayer(&lp, nullptr);
            pushedLayer = true;
        }
    }

    if (wellFill.a > 0.002f) {
        setColor(wellFill);
        dc_->FillRectangle(rc, brush_.Get());
    }

    if (bmp) {
        const D2D1_SIZE_F bsz = bmp->GetSize();
        if (bsz.width > 0.0f && bsz.height > 0.0f) {
            const float sc = std::min(rw / bsz.width, rh / bsz.height);
            const float dw = bsz.width * sc, dh = bsz.height * sc;
            const D2D1_RECT_F dst{
                rc.left + (rw - dw) * 0.5f,
                rc.top + (rh - dh) * 0.5f,
                rc.left + (rw + dw) * 0.5f,
                rc.top + (rh + dh) * 0.5f
            };
            dc_->DrawBitmap(bmp, dst, 1.0f, D2D1_INTERPOLATION_MODE_LINEAR);
        }
    }

    if (pushedLayer) dc_->PopLayer();
}

void GfxD2D::drawBitmapCover(ID2D1Bitmap* bmp, D2D1_RECT_F rc, float cornerR) {
    if (!dc_ || !bmp) return;
    const float rw = rc.right - rc.left, rh = rc.bottom - rc.top;
    if (rw <= 0.5f || rh <= 0.5f) return;
    const D2D1_SIZE_F bsz = bmp->GetSize();
    if (bsz.width <= 0.0f || bsz.height <= 0.0f) return;

    const float sc = std::max(rw / bsz.width, rh / bsz.height);
    const float ox = rc.left + (rw - bsz.width * sc) * 0.5f;
    const float oy = rc.top + (rh - bsz.height * sc) * 0.5f;

    if (bmpBrush_) {
        bmpBrush_->SetBitmap(bmp);
        bmpBrush_->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc) * D2D1::Matrix3x2F::Translation(ox, oy));
        if (cornerR > 0.5f) {
            dc_->FillRoundedRectangle(D2D1::RoundedRect(rc, cornerR, cornerR), bmpBrush_.Get());
        } else {
            dc_->FillRectangle(rc, bmpBrush_.Get());
        }
        bmpBrush_->SetBitmap(nullptr);
        return;
    }

    dc_->PushAxisAlignedClip(rc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    dc_->DrawBitmap(bmp, {ox, oy, ox + bsz.width * sc, oy + bsz.height * sc},
                    1.0f, D2D1_INTERPOLATION_MODE_LINEAR);
    dc_->PopAxisAlignedClip();
}

void GfxD2D::drawBitmapSubrect(ID2D1Bitmap* bmp, D2D1_RECT_F dstRc, D2D1_RECT_F srcRc, float cornerR) {
    if (!dc_ || !bmp) return;
    const float dw = dstRc.right - dstRc.left, dh = dstRc.bottom - dstRc.top;
    if (dw <= 0.5f || dh <= 0.5f) return;
    const D2D1_SIZE_F bsz = bmp->GetSize();
    if (bsz.width <= 0.0f || bsz.height <= 0.0f) return;

    srcRc.left = std::clamp(srcRc.left, 0.0f, bsz.width);
    srcRc.right = std::clamp(srcRc.right, 0.0f, bsz.width);
    srcRc.top = std::clamp(srcRc.top, 0.0f, bsz.height);
    srcRc.bottom = std::clamp(srcRc.bottom, 0.0f, bsz.height);
    const float sw = srcRc.right - srcRc.left, sh = srcRc.bottom - srcRc.top;
    if (sw <= 0.5f || sh <= 0.5f) return;

    if (cornerR <= 0.5f || !bmpBrush_) {
        dc_->DrawBitmap(bmp, &dstRc, 1.0f, D2D1_INTERPOLATION_MODE_LINEAR, &srcRc, nullptr);
        return;
    }

    const float sx = dw / sw, sy = dh / sh;
    bmpBrush_->SetBitmap(bmp);
    bmpBrush_->SetTransform(
        D2D1::Matrix3x2F::Translation(-srcRc.left, -srcRc.top) *
        D2D1::Matrix3x2F::Scale(sx, sy) *
        D2D1::Matrix3x2F::Translation(dstRc.left, dstRc.top));
    dc_->FillRoundedRectangle(D2D1::RoundedRect(dstRc, cornerR, cornerR), bmpBrush_.Get());
    bmpBrush_->SetBitmap(nullptr);
}

void GfxD2D::drawSnapbackLogo(D2D1_POINT_2F center, float radius, Rgba accent) {
    if (!dc_ || !logoGeo_ || radius <= 0.1f) return;
    D2D1::Matrix3x2F prev{};
    dc_->GetTransform(&prev);
    dc_->SetTransform(D2D1::Matrix3x2F::Scale(radius, radius) *
                      D2D1::Matrix3x2F::Translation(center.x, center.y) * prev);
    setColor(theme::lerpColor(accent, {0.961f, 0.961f, 0.969f, 1.0f}, 0.25f));
    dc_->FillGeometry(logoGeo_.Get(), brush_.Get());
    dc_->SetTransform(prev);
}

void GfxD2D::drawText(const std::wstring& txt, D2D1_RECT_F rc, int styleIdx, Rgba col,
                      DWRITE_TEXT_ALIGNMENT align, DWRITE_PARAGRAPH_ALIGNMENT valign) {
    if (!dc_ || !dwrite_ || txt.empty()) return;
    const float rw = rc.right - rc.left, rh = rc.bottom - rc.top;
    if (rw <= 0.5f || rh <= 0.5f) return;

    const int idx = std::clamp(styleIdx, 0, 7);
    if (!fmts_[idx]) return;

    const float sc = dpi_ / 96.0f;
    const int maxWpx = std::max(1, static_cast<int>(std::lround(rw * sc)));
    const int maxHpx = std::max(1, static_cast<int>(std::lround(rh * sc)));

    TextCacheKey key{};
    key.styleIdx = idx;
    key.align = static_cast<uint8_t>(align);
    key.valign = static_cast<uint8_t>(valign);
    key.maxWpx = maxWpx;
    key.maxHpx = maxHpx;
    key.text = txt;

    IDWriteTextLayout* layoutPtr = nullptr;
    auto it = textCache_.find(key);
    if (it != textCache_.end()) {
        textLru_.splice(textLru_.begin(), textLru_, it->second.lruIt);
        layoutPtr = it->second.layout.Get();
    } else {
        const float layW = static_cast<float>(maxWpx) / sc;
        const float layH = static_cast<float>(maxHpx) / sc;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        if (FAILED(dwrite_->CreateTextLayout(txt.c_str(), static_cast<UINT32>(txt.size()),
                                             fmts_[idx].Get(), layW, layH, &layout)) || !layout) {
            return;
        }
        layout->SetTextAlignment(align);
        layout->SetParagraphAlignment(valign);
        if (idx == 5 && tnumTypo_) {
            const DWRITE_TEXT_RANGE range{0u, static_cast<UINT32>(txt.size())};
            layout->SetTypography(tnumTypo_.Get(), range);
        }

        while (textCache_.size() >= kTextCacheCapacity && !textLru_.empty()) {
            textCache_.erase(textLru_.back());
            textLru_.pop_back();
        }
        textLru_.push_front(key);
        auto [insIt, inserted] = textCache_.emplace(std::move(key), TextCacheEntry{std::move(layout), textLru_.begin()});
        if (!inserted) {
            textLru_.pop_front();
        }
        layoutPtr = insIt->second.layout.Get();
    }

    if (!layoutPtr) return;
    setColor(col);
    dc_->DrawTextLayout({rc.left, rc.top}, layoutPtr, brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

} // namespace snapback
