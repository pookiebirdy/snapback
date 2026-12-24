// gfx_icons.cpp — C++20, Windows Direct2D. Geometric Snapback aperture-rewind logo and vector UI glyphs.
#include "gfx_d2d.hpp"

#include <cmath>

namespace snapback {

void GfxD2D::drawSnapbackLogo(D2D1_POINT_2F c, float r, Rgba accent) {
    // Unified single closed path: continuous tapered ribbon flowing directly into its rewind arrowhead.
    const float rOut = r * 1.00f, rIn = r * 0.56f, rMid = (rOut + rIn) * 0.5f;
    constexpr float aStart = -112.f * 0.0174532925f, aEnd = 158.f * 0.0174532925f;
    constexpr int kSteps = 40;
    auto pt = [&](float a, float rad) { return D2D1::Point2F(c.x + std::cos(a) * rad, c.y + std::sin(a) * rad); };

    Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo; Microsoft::WRL::ComPtr<ID2D1GeometrySink> s;
    if (SUCCEEDED(factory_->CreatePathGeometry(&geo)) && SUCCEEDED(geo->Open(&s))) {
        s->BeginFigure(pt(aStart - 0.52f, rMid * 0.96f), D2D1_FIGURE_BEGIN_FILLED);
        s->AddLine(pt(aStart + 0.04f, rOut * 1.24f));
        for (int i = 0; i <= kSteps; ++i) {
            const float t = static_cast<float>(i) / kSteps;
            s->AddLine(pt(aStart + (aEnd - aStart) * t, rOut - t * t * r * 0.05f));
        }
        const float roE = rOut - r * 0.05f, riE = rIn + r * 0.05f, capR = (roE - riE) * 0.5f, capM = (roE + riE) * 0.5f;
        const float capX = c.x + std::cos(aEnd) * capM, capY = c.y + std::sin(aEnd) * capM;
        const float ux = std::cos(aEnd), uy = std::sin(aEnd), tx = -std::sin(aEnd), ty = std::cos(aEnd);
        for (int k = 1; k < 10; ++k) {
            const float ang = k * 0.31415926f, cs = std::cos(ang), sn = std::sin(ang);
            s->AddLine({capX + (ux * cs + tx * sn) * capR, capY + (uy * cs + ty * sn) * capR});
        }
        for (int i = kSteps; i >= 0; --i) {
            const float t = static_cast<float>(i) / kSteps;
            s->AddLine(pt(aStart + (aEnd - aStart) * t, rIn + t * t * r * 0.05f));
        }
        s->AddLine(pt(aStart + 0.04f, rIn * 0.60f));
        s->EndFigure(D2D1_FIGURE_END_CLOSED); s->Close();
        setColor(theme::withAlpha(accent, 0.30f)); dc_->DrawGeometry(geo.Get(), brush_.Get(), 2.2f);
        setColor(theme::lerpColor(accent, {0.96f, 0.98f, 1.0f, 1.0f}, 0.55f)); dc_->FillGeometry(geo.Get(), brush_.Get());
    }
}

void GfxD2D::drawIcon(IconKind kind, D2D1_RECT_F box, Rgba col) {
    const float cx = (box.left + box.right) * 0.5f, cy = (box.top + box.bottom) * 0.5f;
    const float rx = (box.right - box.left) * 0.36f, ry = (box.bottom - box.top) * 0.36f, sw = 1.55f;
    setColor(col);
    switch (kind) {
        case IconKind::Bolt:
            dc_->DrawLine({cx + rx * 0.25f, cy - ry}, {cx - rx * 0.45f, cy + ry * 0.08f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.45f, cy + ry * 0.08f}, {cx + rx * 0.30f, cy + ry * 0.08f}, brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.30f, cy + ry * 0.08f}, {cx - rx * 0.20f, cy + ry}, brush_.Get(), sw); break;
        case IconKind::Window:
            dc_->DrawRoundedRectangle(D2D1::RoundedRect({cx - rx, cy - ry * 0.8f, cx + rx, cy + ry * 0.8f}, 2.f, 2.f), brush_.Get(), sw);
            dc_->DrawLine({cx - rx, cy - ry * 0.25f}, {cx + rx, cy - ry * 0.25f}, brush_.Get(), sw * 0.9f); break;
        case IconKind::Film:
            dc_->DrawRoundedRectangle(D2D1::RoundedRect({cx - rx, cy - ry * 0.78f, cx + rx, cy + ry * 0.78f}, 2.f, 2.f), brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.4f, cy - ry * 0.78f}, {cx - rx * 0.4f, cy + ry * 0.78f}, brush_.Get(), 1.2f);
            dc_->DrawLine({cx + rx * 0.4f, cy - ry * 0.78f}, {cx + rx * 0.4f, cy + ry * 0.78f}, brush_.Get(), 1.2f); break;
        case IconKind::Palette:
            dc_->DrawEllipse(D2D1::Ellipse({cx, cy}, rx * 0.85f, ry * 0.85f), brush_.Get(), sw);
            dc_->FillEllipse(D2D1::Ellipse({cx - rx * 0.3f, cy - ry * 0.2f}, 1.6f, 1.6f), brush_.Get());
            dc_->FillEllipse(D2D1::Ellipse({cx + rx * 0.28f, cy - ry * 0.25f}, 1.6f, 1.6f), brush_.Get());
            dc_->FillEllipse(D2D1::Ellipse({cx, cy + ry * 0.32f}, 1.6f, 1.6f), brush_.Get()); break;
        case IconKind::Gear:
            dc_->DrawEllipse(D2D1::Ellipse({cx, cy}, rx * 0.46f, ry * 0.46f), brush_.Get(), sw);
            for (int i = 0; i < 6; ++i) { const float a = i * 1.047197f; dc_->DrawLine({cx + std::cos(a) * rx * 0.56f, cy + std::sin(a) * ry * 0.56f}, {cx + std::cos(a) * rx * 0.92f, cy + std::sin(a) * ry * 0.92f}, brush_.Get(), sw); } break;
        case IconKind::Play: {
            Microsoft::WRL::ComPtr<ID2D1PathGeometry> g; Microsoft::WRL::ComPtr<ID2D1GeometrySink> s;
            if (SUCCEEDED(factory_->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
                s->BeginFigure({cx - rx * 0.55f, cy - ry * 0.75f}, D2D1_FIGURE_BEGIN_FILLED);
                s->AddLine({cx + rx * 0.75f, cy}); s->AddLine({cx - rx * 0.55f, cy + ry * 0.75f});
                s->EndFigure(D2D1_FIGURE_END_CLOSED); s->Close(); dc_->FillGeometry(g.Get(), brush_.Get());
            } break;
        }
        case IconKind::Pause:
            dc_->FillRectangle(D2D1::RectF(cx - rx * 0.55f, cy - ry * 0.7f, cx - rx * 0.14f, cy + ry * 0.7f), brush_.Get());
            dc_->FillRectangle(D2D1::RectF(cx + rx * 0.14f, cy - ry * 0.7f, cx + rx * 0.55f, cy + ry * 0.7f), brush_.Get()); break;
        case IconKind::Scissors:
            dc_->DrawEllipse(D2D1::Ellipse({cx - rx * 0.45f, cy + ry * 0.45f}, rx * 0.30f, ry * 0.30f), brush_.Get(), sw);
            dc_->DrawEllipse(D2D1::Ellipse({cx + rx * 0.45f, cy + ry * 0.45f}, rx * 0.30f, ry * 0.30f), brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.3f, cy + ry * 0.2f}, {cx + rx * 0.55f, cy - ry * 0.75f}, brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.3f, cy + ry * 0.2f}, {cx - rx * 0.55f, cy - ry * 0.75f}, brush_.Get(), sw); break;
        case IconKind::Folder:
            dc_->DrawRoundedRectangle(D2D1::RoundedRect({cx - rx, cy - ry * 0.55f, cx + rx, cy + ry * 0.75f}, 2.f, 2.f), brush_.Get(), sw);
            dc_->DrawLine({cx - rx, cy - ry * 0.55f}, {cx - rx * 0.2f, cy - ry * 0.85f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.2f, cy - ry * 0.85f}, {cx + rx * 0.15f, cy - ry * 0.55f}, brush_.Get(), sw); break;
        case IconKind::Trash:
            dc_->DrawLine({cx - rx * 0.8f, cy - ry * 0.55f}, {cx + rx * 0.8f, cy - ry * 0.55f}, brush_.Get(), sw);
            dc_->DrawRoundedRectangle(D2D1::RoundedRect({cx - rx * 0.55f, cy - ry * 0.45f, cx + rx * 0.55f, cy + ry * 0.8f}, 2.f, 2.f), brush_.Get(), sw); break;
        case IconKind::Pin:
            dc_->DrawEllipse(D2D1::Ellipse({cx, cy - ry * 0.3f}, rx * 0.42f, ry * 0.42f), brush_.Get(), sw);
            dc_->DrawLine({cx, cy + ry * 0.12f}, {cx, cy + ry * 0.85f}, brush_.Get(), sw); break;
        case IconKind::Minimize: dc_->DrawLine({cx - rx * 0.6f, cy}, {cx + rx * 0.6f, cy}, brush_.Get(), sw); break;
        case IconKind::Close:
            dc_->DrawLine({cx - rx * 0.5f, cy - ry * 0.5f}, {cx + rx * 0.5f, cy + ry * 0.5f}, brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.5f, cy - ry * 0.5f}, {cx - rx * 0.5f, cy + ry * 0.5f}, brush_.Get(), sw); break;
        case IconKind::Tray:
            dc_->DrawLine({cx, cy - ry * 0.7f}, {cx, cy + ry * 0.3f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.4f, cy - ry * 0.1f}, {cx, cy + ry * 0.3f}, brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.4f, cy - ry * 0.1f}, {cx, cy + ry * 0.3f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.75f, cy + ry * 0.7f}, {cx + rx * 0.75f, cy + ry * 0.7f}, brush_.Get(), sw); break;
        case IconKind::Fullscreen:
            for (float sx : {-1.f, 1.f}) for (float sy : {-1.f, 1.f}) {
                dc_->DrawLine({cx + sx * rx * 0.8f, cy + sy * ry * 0.25f}, {cx + sx * rx * 0.8f, cy + sy * ry * 0.8f}, brush_.Get(), sw);
                dc_->DrawLine({cx + sx * rx * 0.8f, cy + sy * ry * 0.8f}, {cx + sx * rx * 0.25f, cy + sy * ry * 0.8f}, brush_.Get(), sw);
            } break;
        case IconKind::ExitFullscreen:
            for (float sx : {-1.f, 1.f}) for (float sy : {-1.f, 1.f}) {
                dc_->DrawLine({cx + sx * rx * 0.85f, cy + sy * ry * 0.34f}, {cx + sx * rx * 0.34f, cy + sy * ry * 0.34f}, brush_.Get(), sw);
                dc_->DrawLine({cx + sx * rx * 0.34f, cy + sy * ry * 0.34f}, {cx + sx * rx * 0.34f, cy + sy * ry * 0.85f}, brush_.Get(), sw);
            } break;
        case IconKind::Mic:
            dc_->DrawRoundedRectangle(D2D1::RoundedRect({cx - rx * 0.34f, cy - ry * 0.85f, cx + rx * 0.34f, cy + ry * 0.15f}, rx * 0.34f, rx * 0.34f), brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.62f, cy + ry * 0.1f}, {cx - rx * 0.62f, cy + ry * 0.42f}, brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.62f, cy + ry * 0.1f}, {cx + rx * 0.62f, cy + ry * 0.42f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.62f, cy + ry * 0.42f}, {cx + rx * 0.62f, cy + ry * 0.42f}, brush_.Get(), sw);
            dc_->DrawLine({cx, cy + ry * 0.42f}, {cx, cy + ry * 0.88f}, brush_.Get(), sw); break;
        case IconKind::AudioWave:
            dc_->DrawLine({cx - rx * 0.6f, cy - ry * 0.3f}, {cx - rx * 0.6f, cy + ry * 0.3f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.2f, cy - ry * 0.75f}, {cx - rx * 0.2f, cy + ry * 0.75f}, brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.2f, cy - ry * 0.45f}, {cx + rx * 0.2f, cy + ry * 0.45f}, brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.6f, cy - ry * 0.65f}, {cx + rx * 0.6f, cy + ry * 0.65f}, brush_.Get(), sw); break;
        case IconKind::Share:
            dc_->DrawLine({cx, cy + ry * 0.5f}, {cx, cy - ry * 0.6f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.45f, cy - ry * 0.15f}, {cx, cy - ry * 0.6f}, brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.45f, cy - ry * 0.15f}, {cx, cy - ry * 0.6f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.75f, cy + ry * 0.75f}, {cx + rx * 0.75f, cy + ry * 0.75f}, brush_.Get(), sw); break;
        case IconKind::Spark:
            dc_->DrawLine({cx, cy - ry * 0.85f}, {cx, cy + ry * 0.85f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.75f, cy}, {cx + rx * 0.75f, cy}, brush_.Get(), sw);
            dc_->FillEllipse(D2D1::Ellipse({cx, cy}, rx * 0.24f, ry * 0.24f), brush_.Get()); break;
        case IconKind::Volume:
            dc_->DrawLine({cx - rx * 0.75f, cy - ry * 0.30f}, {cx - rx * 0.35f, cy - ry * 0.30f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.75f, cy + ry * 0.30f}, {cx - rx * 0.35f, cy + ry * 0.30f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.75f, cy - ry * 0.30f}, {cx - rx * 0.75f, cy + ry * 0.30f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.35f, cy - ry * 0.30f}, {cx + rx * 0.12f, cy - ry * 0.72f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.35f, cy + ry * 0.30f}, {cx + rx * 0.12f, cy + ry * 0.72f}, brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.12f, cy - ry * 0.72f}, {cx + rx * 0.12f, cy + ry * 0.72f}, brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.44f, cy - ry * 0.34f}, {cx + rx * 0.56f, cy}, brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.56f, cy}, {cx + rx * 0.44f, cy + ry * 0.34f}, brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.72f, cy - ry * 0.56f}, {cx + rx * 0.86f, cy}, brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.86f, cy}, {cx + rx * 0.72f, cy + ry * 0.56f}, brush_.Get(), sw); break;
        case IconKind::Mute:
            dc_->DrawLine({cx - rx * 0.75f, cy - ry * 0.30f}, {cx - rx * 0.35f, cy - ry * 0.30f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.75f, cy + ry * 0.30f}, {cx - rx * 0.35f, cy + ry * 0.30f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.75f, cy - ry * 0.30f}, {cx - rx * 0.75f, cy + ry * 0.30f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.35f, cy - ry * 0.30f}, {cx + rx * 0.08f, cy - ry * 0.68f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.35f, cy + ry * 0.30f}, {cx + rx * 0.08f, cy + ry * 0.68f}, brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.08f, cy - ry * 0.68f}, {cx + rx * 0.08f, cy + ry * 0.68f}, brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.36f, cy - ry * 0.36f}, {cx + rx * 0.84f, cy + ry * 0.36f}, brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.84f, cy - ry * 0.36f}, {cx + rx * 0.36f, cy + ry * 0.36f}, brush_.Get(), sw); break;
        case IconKind::Back:
            dc_->DrawLine({cx + rx * 0.55f, cy}, {cx - rx * 0.55f, cy}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.12f, cy - ry * 0.52f}, {cx - rx * 0.58f, cy}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.12f, cy + ry * 0.52f}, {cx - rx * 0.58f, cy}, brush_.Get(), sw); break;
        case IconKind::Check:
            dc_->DrawLine({cx - rx * 0.62f, cy + ry * 0.05f}, {cx - rx * 0.14f, cy + ry * 0.54f}, brush_.Get(), sw);
            dc_->DrawLine({cx - rx * 0.14f, cy + ry * 0.54f}, {cx + rx * 0.68f, cy - ry * 0.52f}, brush_.Get(), sw); break;
        case IconKind::Loop:
            dc_->DrawRoundedRectangle(D2D1::RoundedRect({cx - rx * 0.72f, cy - ry * 0.48f, cx + rx * 0.72f, cy + ry * 0.48f}, 3.5f, 3.5f), brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.16f, cy - ry * 0.76f}, {cx + rx * 0.48f, cy - ry * 0.48f}, brush_.Get(), sw);
            dc_->DrawLine({cx + rx * 0.16f, cy - ry * 0.20f}, {cx + rx * 0.48f, cy - ry * 0.48f}, brush_.Get(), sw); break;
    }
}

} // namespace snapback
