// gfx_icons.cpp — C++20, Windows Direct2D. Pre-cached Snapback emblem, Play geometry, round-cap vector glyphs.
#include "gfx_d2d.hpp"

#include <cmath>

namespace snapback {

void GfxD2D::buildCachedGeometries() {
    logoGeo_.Reset(); playGeo_.Reset();
    if (!factory_) return;

    // Unit-radius Snapback rewind aperture built once at init (zero per-frame tessellation!)
    {
        constexpr float rOut = 1.00f, rIn = 0.56f, rMid = 0.78f;
        constexpr float aStart = -112.f * 0.0174532925f, aEnd = 158.f * 0.0174532925f;
        constexpr int kSteps = 32;
        auto pt = [](float a, float rad) { return D2D1::Point2F(std::cos(a) * rad, std::sin(a) * rad); };
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(factory_->CreatePathGeometry(&logoGeo_)) && SUCCEEDED(logoGeo_->Open(&s))) {
            s->BeginFigure(pt(aStart - 0.52f, rMid * 0.96f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddLine(pt(aStart + 0.04f, rOut * 1.24f));
            for (int i = 0; i <= kSteps; ++i) {
                const float t = static_cast<float>(i) / kSteps;
                s->AddLine(pt(aStart + (aEnd - aStart) * t, rOut - t * t * 0.05f));
            }
            const float roE = rOut - 0.05f, riE = rIn + 0.05f, capR = (roE - riE) * 0.5f, capM = (roE + riE) * 0.5f;
            const float capX = std::cos(aEnd) * capM, capY = std::sin(aEnd) * capM;
            const float ux = std::cos(aEnd), uy = std::sin(aEnd), tx = -std::sin(aEnd), ty = std::cos(aEnd);
            for (int k = 1; k < 8; ++k) {
                const float ang = k * 0.392699f, cs = std::cos(ang), sn = std::sin(ang);
                s->AddLine({capX + (ux * cs + tx * sn) * capR, capY + (uy * cs + ty * sn) * capR});
            }
            for (int i = kSteps; i >= 0; --i) {
                const float t = static_cast<float>(i) / kSteps;
                s->AddLine(pt(aStart + (aEnd - aStart) * t, rIn + t * t * 0.05f));
            }
            s->AddLine(pt(aStart + 0.04f, rIn * 0.60f));
            s->EndFigure(D2D1_FIGURE_END_CLOSED); s->Close();
        }
    }
    // Unit Play triangle built once at init
    {
        Microsoft::WRL::ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(factory_->CreatePathGeometry(&playGeo_)) && SUCCEEDED(playGeo_->Open(&s))) {
            s->BeginFigure({-0.52f, -0.72f}, D2D1_FIGURE_BEGIN_FILLED);
            s->AddLine({0.74f, 0.0f});
            s->AddLine({-0.52f, 0.72f});
            s->EndFigure(D2D1_FIGURE_END_CLOSED); s->Close();
        }
    }
}

void GfxD2D::drawSnapbackLogo(D2D1_POINT_2F c, float r, Rgba accent) {
    if (!dc_ || !logoGeo_) return;
    D2D1::Matrix3x2F prev{}; dc_->GetTransform(&prev);
    dc_->SetTransform(D2D1::Matrix3x2F::Scale(r, r) * D2D1::Matrix3x2F::Translation(c.x, c.y) * prev);
    setColor(theme::lerpColor(accent, {0.96f, 0.98f, 1.0f, 1.0f}, 0.35f));
    dc_->FillGeometry(logoGeo_.Get(), brush_.Get());
    dc_->SetTransform(prev);
}

void GfxD2D::drawIcon(IconKind kind, D2D1_RECT_F box, Rgba col) {
    if (!dc_) return;
    const float cx = (box.left + box.right) * 0.5f, cy = (box.top + box.bottom) * 0.5f;
    const float rx = (box.right - box.left) * 0.34f, ry = (box.bottom - box.top) * 0.34f, sw = 1.55f;
    ID2D1StrokeStyle* st = roundStroke_.Get();
    setColor(col);
    auto ln = [&](float x1, float y1, float x2, float y2, float w = 1.55f) { dc_->DrawLine({x1, y1}, {x2, y2}, brush_.Get(), w, st); };
    switch (kind) {
        case IconKind::Bolt:
            ln(cx + rx * 0.25f, cy - ry, cx - rx * 0.45f, cy + ry * 0.08f);
            ln(cx - rx * 0.45f, cy + ry * 0.08f, cx + rx * 0.30f, cy + ry * 0.08f);
            ln(cx + rx * 0.30f, cy + ry * 0.08f, cx - rx * 0.20f, cy + ry); break;
        case IconKind::Window:
            dc_->DrawRoundedRectangle(D2D1::RoundedRect({cx - rx, cy - ry * 0.8f, cx + rx, cy + ry * 0.8f}, 2.f, 2.f), brush_.Get(), sw, st);
            ln(cx - rx, cy - ry * 0.25f, cx + rx, cy - ry * 0.25f, sw * 0.9f); break;
        case IconKind::Film:
            dc_->DrawRoundedRectangle(D2D1::RoundedRect({cx - rx, cy - ry * 0.78f, cx + rx, cy + ry * 0.78f}, 2.f, 2.f), brush_.Get(), sw, st);
            ln(cx - rx * 0.42f, cy - ry * 0.78f, cx - rx * 0.42f, cy + ry * 0.78f, 1.2f);
            ln(cx + rx * 0.42f, cy - ry * 0.78f, cx + rx * 0.42f, cy + ry * 0.78f, 1.2f); break;
        case IconKind::Palette:
            dc_->DrawEllipse(D2D1::Ellipse({cx, cy}, rx * 0.85f, ry * 0.85f), brush_.Get(), sw, st);
            dc_->FillEllipse(D2D1::Ellipse({cx - rx * 0.3f, cy - ry * 0.2f}, 1.5f, 1.5f), brush_.Get());
            dc_->FillEllipse(D2D1::Ellipse({cx + rx * 0.28f, cy - ry * 0.25f}, 1.5f, 1.5f), brush_.Get());
            dc_->FillEllipse(D2D1::Ellipse({cx, cy + ry * 0.32f}, 1.5f, 1.5f), brush_.Get()); break;
        case IconKind::Gear:
            dc_->DrawEllipse(D2D1::Ellipse({cx, cy}, rx * 0.45f, ry * 0.45f), brush_.Get(), sw, st);
            for (int i = 0; i < 6; ++i) { const float a = i * 1.047197f; ln(cx + std::cos(a) * rx * 0.56f, cy + std::sin(a) * ry * 0.56f, cx + std::cos(a) * rx * 0.90f, cy + std::sin(a) * ry * 0.90f); } break;
        case IconKind::Play:
            if (playGeo_) {
                D2D1::Matrix3x2F prev{}; dc_->GetTransform(&prev);
                dc_->SetTransform(D2D1::Matrix3x2F::Scale(rx, ry) * D2D1::Matrix3x2F::Translation(cx, cy) * prev);
                dc_->FillGeometry(playGeo_.Get(), brush_.Get());
                dc_->SetTransform(prev);
            } break;
        case IconKind::Pause:
            dc_->FillRoundedRectangle(D2D1::RoundedRect({cx - rx * 0.55f, cy - ry * 0.68f, cx - rx * 0.14f, cy + ry * 0.68f}, 1.2f, 1.2f), brush_.Get());
            dc_->FillRoundedRectangle(D2D1::RoundedRect({cx + rx * 0.14f, cy - ry * 0.68f, cx + rx * 0.55f, cy + ry * 0.68f}, 1.2f, 1.2f), brush_.Get()); break;
        case IconKind::Scissors:
            dc_->DrawEllipse(D2D1::Ellipse({cx - rx * 0.45f, cy + ry * 0.45f}, rx * 0.28f, ry * 0.28f), brush_.Get(), sw, st);
            dc_->DrawEllipse(D2D1::Ellipse({cx + rx * 0.45f, cy + ry * 0.45f}, rx * 0.28f, ry * 0.28f), brush_.Get(), sw, st);
            ln(cx - rx * 0.3f, cy + ry * 0.2f, cx + rx * 0.55f, cy - ry * 0.75f);
            ln(cx + rx * 0.3f, cy + ry * 0.2f, cx - rx * 0.55f, cy - ry * 0.75f); break;
        case IconKind::Folder:
            dc_->DrawRoundedRectangle(D2D1::RoundedRect({cx - rx, cy - ry * 0.52f, cx + rx, cy + ry * 0.74f}, 2.f, 2.f), brush_.Get(), sw, st);
            ln(cx - rx, cy - ry * 0.52f, cx - rx * 0.22f, cy - ry * 0.84f);
            ln(cx - rx * 0.22f, cy - ry * 0.84f, cx + rx * 0.14f, cy - ry * 0.52f); break;
        case IconKind::Trash:
            ln(cx - rx * 0.78f, cy - ry * 0.55f, cx + rx * 0.78f, cy - ry * 0.55f);
            dc_->DrawRoundedRectangle(D2D1::RoundedRect({cx - rx * 0.54f, cy - ry * 0.44f, cx + rx * 0.54f, cy + ry * 0.80f}, 2.f, 2.f), brush_.Get(), sw, st); break;
        case IconKind::Pin:
            dc_->DrawEllipse(D2D1::Ellipse({cx, cy - ry * 0.30f}, rx * 0.42f, ry * 0.42f), brush_.Get(), sw, st);
            ln(cx, cy + ry * 0.14f, cx, cy + ry * 0.86f); break;
        case IconKind::Minimize: ln(cx - rx * 0.55f, cy, cx + rx * 0.55f, cy); break;
        case IconKind::Maximize:
            dc_->DrawRoundedRectangle(D2D1::RoundedRect({cx - rx * 0.58f, cy - ry * 0.58f, cx + rx * 0.58f, cy + ry * 0.58f}, 1.5f, 1.5f), brush_.Get(), sw, st); break;
        case IconKind::Restore:
            dc_->DrawRoundedRectangle(D2D1::RoundedRect({cx - rx * 0.62f, cy - ry * 0.36f, cx + rx * 0.34f, cy + ry * 0.62f}, 1.5f, 1.5f), brush_.Get(), sw, st);
            ln(cx - rx * 0.34f, cy - ry * 0.62f, cx + rx * 0.62f, cy - ry * 0.62f);
            ln(cx + rx * 0.62f, cy - ry * 0.62f, cx + rx * 0.62f, cy + ry * 0.34f); break;
        case IconKind::Refresh:
            dc_->DrawEllipse(D2D1::Ellipse({cx, cy}, rx * 0.68f, ry * 0.68f), brush_.Get(), sw, st);
            ln(cx + rx * 0.35f, cy - ry * 0.78f, cx + rx * 0.72f, cy - ry * 0.34f);
            ln(cx + rx * 0.72f, cy - ry * 0.34f, cx + rx * 0.25f, cy - ry * 0.26f); break;
        case IconKind::Close:
            ln(cx - rx * 0.50f, cy - ry * 0.50f, cx + rx * 0.50f, cy + ry * 0.50f);
            ln(cx + rx * 0.50f, cy - ry * 0.50f, cx - rx * 0.50f, cy + ry * 0.50f); break;
        case IconKind::Tray:
            ln(cx, cy - ry * 0.7f, cx, cy + ry * 0.3f); ln(cx - rx * 0.4f, cy - ry * 0.1f, cx, cy + ry * 0.3f);
            ln(cx + rx * 0.4f, cy - ry * 0.1f, cx, cy + ry * 0.3f); ln(cx - rx * 0.75f, cy + ry * 0.7f, cx + rx * 0.75f, cy + ry * 0.7f); break;
        case IconKind::Fullscreen:
            for (float sx : {-1.f, 1.f}) for (float sy : {-1.f, 1.f}) {
                ln(cx + sx * rx * 0.8f, cy + sy * ry * 0.25f, cx + sx * rx * 0.8f, cy + sy * ry * 0.8f);
                ln(cx + sx * rx * 0.8f, cy + sy * ry * 0.8f, cx + sx * rx * 0.25f, cy + sy * ry * 0.8f);
            } break;
        case IconKind::ExitFullscreen:
            for (float sx : {-1.f, 1.f}) for (float sy : {-1.f, 1.f}) {
                ln(cx + sx * rx * 0.85f, cy + sy * ry * 0.34f, cx + sx * rx * 0.34f, cy + sy * ry * 0.34f);
                ln(cx + sx * rx * 0.34f, cy + sy * ry * 0.34f, cx + sx * rx * 0.34f, cy + sy * ry * 0.85f);
            } break;
        case IconKind::Mic:
            dc_->DrawRoundedRectangle(D2D1::RoundedRect({cx - rx * 0.34f, cy - ry * 0.85f, cx + rx * 0.34f, cy + ry * 0.15f}, rx * 0.34f, rx * 0.34f), brush_.Get(), sw, st);
            ln(cx - rx * 0.62f, cy + ry * 0.1f, cx - rx * 0.62f, cy + ry * 0.42f); ln(cx + rx * 0.62f, cy + ry * 0.1f, cx + rx * 0.62f, cy + ry * 0.42f);
            ln(cx - rx * 0.62f, cy + ry * 0.42f, cx + rx * 0.62f, cy + ry * 0.42f); ln(cx, cy + ry * 0.42f, cx, cy + ry * 0.88f); break;
        case IconKind::AudioWave:
            ln(cx - rx * 0.6f, cy - ry * 0.3f, cx - rx * 0.6f, cy + ry * 0.3f); ln(cx - rx * 0.2f, cy - ry * 0.75f, cx - rx * 0.2f, cy + ry * 0.75f);
            ln(cx + rx * 0.2f, cy - ry * 0.45f, cx + rx * 0.2f, cy + ry * 0.45f); ln(cx + rx * 0.6f, cy - ry * 0.65f, cx + rx * 0.6f, cy + ry * 0.65f); break;
        case IconKind::Share:
            ln(cx, cy + ry * 0.5f, cx, cy - ry * 0.6f); ln(cx - rx * 0.45f, cy - ry * 0.15f, cx, cy - ry * 0.6f);
            ln(cx + rx * 0.45f, cy - ry * 0.15f, cx, cy - ry * 0.6f); ln(cx - rx * 0.75f, cy + ry * 0.75f, cx + rx * 0.75f, cy + ry * 0.75f); break;
        case IconKind::Spark:
            ln(cx, cy - ry * 0.85f, cx, cy + ry * 0.85f); ln(cx - rx * 0.75f, cy, cx + rx * 0.75f, cy);
            dc_->FillEllipse(D2D1::Ellipse({cx, cy}, rx * 0.24f, ry * 0.24f), brush_.Get()); break;
        case IconKind::Volume:
            ln(cx - rx * 0.72f, cy - ry * 0.28f, cx - rx * 0.32f, cy - ry * 0.28f); ln(cx - rx * 0.72f, cy + ry * 0.28f, cx - rx * 0.32f, cy + ry * 0.28f);
            ln(cx - rx * 0.72f, cy - ry * 0.28f, cx - rx * 0.72f, cy + ry * 0.28f); ln(cx - rx * 0.32f, cy - ry * 0.28f, cx + rx * 0.12f, cy - ry * 0.68f);
            ln(cx - rx * 0.32f, cy + ry * 0.28f, cx + rx * 0.12f, cy + ry * 0.68f); ln(cx + rx * 0.12f, cy - ry * 0.68f, cx + rx * 0.12f, cy + ry * 0.68f);
            ln(cx + rx * 0.46f, cy - ry * 0.34f, cx + rx * 0.58f, cy); ln(cx + rx * 0.58f, cy, cx + rx * 0.46f, cy + ry * 0.34f);
            ln(cx + rx * 0.72f, cy - ry * 0.56f, cx + rx * 0.86f, cy); ln(cx + rx * 0.86f, cy, cx + rx * 0.72f, cy + ry * 0.56f); break;
        case IconKind::Mute:
            ln(cx - rx * 0.72f, cy - ry * 0.28f, cx - rx * 0.32f, cy - ry * 0.28f); ln(cx - rx * 0.72f, cy + ry * 0.28f, cx - rx * 0.32f, cy + ry * 0.28f);
            ln(cx - rx * 0.72f, cy - ry * 0.28f, cx - rx * 0.72f, cy + ry * 0.28f); ln(cx - rx * 0.32f, cy - ry * 0.28f, cx + rx * 0.08f, cy - ry * 0.66f);
            ln(cx - rx * 0.32f, cy + ry * 0.28f, cx + rx * 0.08f, cy + ry * 0.66f); ln(cx + rx * 0.08f, cy - ry * 0.66f, cx + rx * 0.08f, cy + ry * 0.66f);
            ln(cx + rx * 0.36f, cy - ry * 0.34f, cx + rx * 0.84f, cy + ry * 0.34f); ln(cx + rx * 0.84f, cy - ry * 0.34f, cx + rx * 0.36f, cy + ry * 0.34f); break;
        case IconKind::Back:
            ln(cx + rx * 0.55f, cy, cx - rx * 0.55f, cy); ln(cx - rx * 0.10f, cy - ry * 0.50f, cx - rx * 0.55f, cy);
            ln(cx - rx * 0.10f, cy + ry * 0.50f, cx - rx * 0.55f, cy); break;
        case IconKind::Check:
            ln(cx - rx * 0.58f, cy + ry * 0.05f, cx - rx * 0.12f, cy + ry * 0.52f);
            ln(cx - rx * 0.12f, cy + ry * 0.52f, cx + rx * 0.66f, cy - ry * 0.48f); break;
        case IconKind::Loop:
            dc_->DrawRoundedRectangle(D2D1::RoundedRect({cx - rx * 0.70f, cy - ry * 0.46f, cx + rx * 0.70f, cy + ry * 0.46f}, 3.5f, 3.5f), brush_.Get(), sw, st);
            ln(cx + rx * 0.16f, cy - ry * 0.74f, cx + rx * 0.48f, cy - ry * 0.46f);
            ln(cx + rx * 0.16f, cy - ry * 0.18f, cx + rx * 0.48f, cy - ry * 0.46f); break;
    }
}

} // namespace snapback
