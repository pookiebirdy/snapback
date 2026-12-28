// gfx_icons.cpp — C++20, Windows Direct2D. Pre-cached Snapback emblem and full 0..24 vector icon geometry bank.
#include "gfx_d2d.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>

namespace snapback {
namespace {

using Microsoft::WRL::ComPtr;

constexpr float kPi = 3.14159265358979323846f;
constexpr float kDegToRad = kPi / 180.0f;

D2D1_POINT_2F pt(float x, float y) { return D2D1::Point2F(x, y); }

bool openGeo(ID2D1Factory1* factory, ComPtr<ID2D1PathGeometry>& outGeo, ComPtr<ID2D1GeometrySink>& outSink) {
    outGeo.Reset();
    outSink.Reset();
    return factory &&
           SUCCEEDED(factory->CreatePathGeometry(&outGeo)) &&
           SUCCEEDED(outGeo->Open(&outSink));
}

void addLine(ID2D1GeometrySink* s, float x0, float y0, float x1, float y1) {
    s->BeginFigure(pt(x0, y0), D2D1_FIGURE_BEGIN_HOLLOW);
    s->AddLine(pt(x1, y1));
    s->EndFigure(D2D1_FIGURE_END_OPEN);
}

void addPolyline(ID2D1GeometrySink* s, std::initializer_list<D2D1_POINT_2F> pts, bool closed, bool filled = false) {
    if (pts.size() < 2) return;
    auto it = pts.begin();
    s->BeginFigure(*it++, filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
    for (; it != pts.end(); ++it) s->AddLine(*it);
    s->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
}

void addArc(ID2D1GeometrySink* s, float cx, float cy, float r, float degStart, float degEnd, bool startFigure = true) {
    const float a0 = degStart * kDegToRad;
    const float a1 = degEnd * kDegToRad;
    const D2D1_POINT_2F p0 = pt(cx + std::cos(a0) * r, cy + std::sin(a0) * r);
    const D2D1_POINT_2F p1 = pt(cx + std::cos(a1) * r, cy + std::sin(a1) * r);
    const float sweep = degEnd - degStart;
    if (startFigure) s->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
    s->AddArc(D2D1::ArcSegment(
        p1, D2D1::SizeF(r, r), 0.0f,
        sweep >= 0.0f ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
        std::abs(sweep) > 180.0f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
    if (startFigure) s->EndFigure(D2D1_FIGURE_END_OPEN);
}

void addCircle(ID2D1GeometrySink* s, float cx, float cy, float r, bool filled = false) {
    const D2D1_SIZE_F sz = D2D1::SizeF(r, r);
    s->BeginFigure(pt(cx + r, cy), filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
    s->AddArc(D2D1::ArcSegment(pt(cx - r, cy), sz, 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    s->AddArc(D2D1::ArcSegment(pt(cx + r, cy), sz, 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    s->EndFigure(D2D1_FIGURE_END_CLOSED);
}

void addRoundRect(ID2D1GeometrySink* s, float l, float t, float r, float b, float rad, bool filled = false) {
    const float w = std::max(0.0f, r - l);
    const float h = std::max(0.0f, b - t);
    const float cr = std::clamp(rad, 0.0f, std::min(w, h) * 0.5f);
    if (cr <= 0.01f) {
        addPolyline(s, {pt(l, t), pt(r, t), pt(r, b), pt(l, b)}, true, filled);
        return;
    }
    const D2D1_SIZE_F sz = D2D1::SizeF(cr, cr);
    s->BeginFigure(pt(l + cr, t), filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
    s->AddLine(pt(r - cr, t));
    s->AddArc(D2D1::ArcSegment(pt(r, t + cr), sz, 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    s->AddLine(pt(r, b - cr));
    s->AddArc(D2D1::ArcSegment(pt(r - cr, b), sz, 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    s->AddLine(pt(l + cr, b));
    s->AddArc(D2D1::ArcSegment(pt(l, b - cr), sz, 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    s->AddLine(pt(l, t + cr));
    s->AddArc(D2D1::ArcSegment(pt(l + cr, t), sz, 0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    s->EndFigure(D2D1_FIGURE_END_CLOSED);
}

void addCornerBezier(ID2D1GeometrySink* s, D2D1_POINT_2F prev, D2D1_POINT_2F curr, D2D1_POINT_2F next,
                     float cornerR, bool beginFig = false, bool filled = false) {
    const float v1x = prev.x - curr.x, v1y = prev.y - curr.y;
    const float v2x = next.x - curr.x, v2y = next.y - curr.y;
    const float l1 = std::hypot(v1x, v1y);
    const float l2 = std::hypot(v2x, v2y);
    if (l1 < 1e-4f || l2 < 1e-4f || cornerR <= 0.01f) {
        if (beginFig) s->BeginFigure(curr, filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
        else s->AddLine(curr);
        return;
    }
    const float d = std::min({cornerR, l1 * 0.45f, l2 * 0.45f});
    const D2D1_POINT_2F pIn = pt(curr.x + v1x * (d / l1), curr.y + v1y * (d / l1));
    const D2D1_POINT_2F pOut = pt(curr.x + v2x * (d / l2), curr.y + v2y * (d / l2));
    if (beginFig) s->BeginFigure(pIn, filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
    else s->AddLine(pIn);
    s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(curr, pOut));
}

void addRoundedPoly(ID2D1GeometrySink* s, const D2D1_POINT_2F* pts, size_t n, float cornerR, bool filled) {
    if (n < 3) return;
    for (size_t i = 0; i < n; ++i) {
        addCornerBezier(s, pts[(i + n - 1) % n], pts[i], pts[(i + 1) % n], cornerR, i == 0, filled);
    }
    s->EndFigure(D2D1_FIGURE_END_CLOSED);
}

void addBracket(ID2D1GeometrySink* s, D2D1_POINT_2F p0, D2D1_POINT_2F corner, D2D1_POINT_2F p1, float rad) {
    s->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
    addCornerBezier(s, p0, corner, p1, rad);
    s->AddLine(p1);
    s->EndFigure(D2D1_FIGURE_END_OPEN);
}

void addSpeakerCone(ID2D1GeometrySink* s) {
    const D2D1_POINT_2F cone[6] = {
        pt(4.0f, 9.2f), pt(7.6f, 9.2f), pt(12.2f, 5.2f),
        pt(12.2f, 18.8f), pt(7.6f, 14.8f), pt(4.0f, 14.8f)
    };
    addRoundedPoly(s, cone, 6, 0.85f, false);
}

void addStarPath(ID2D1GeometrySink* s, bool filled) {
    std::array<D2D1_POINT_2F, 10> pts{};
    constexpr float cx = 12.0f, cy = 12.2f, rOut = 8.6f, rIn = 3.95f;
    for (size_t i = 0; i < 10; ++i) {
        const float a = (-90.0f + static_cast<float>(i) * 36.0f) * kDegToRad;
        const float rad = (i % 2 == 0) ? rOut : rIn;
        pts[i] = pt(cx + std::cos(a) * rad, cy + std::sin(a) * rad);
    }
    addRoundedPoly(s, pts.data(), pts.size(), 0.55f, filled);
}

void addMicBody(ID2D1GeometrySink* s) {
    addRoundRect(s, 9.0f, 3.6f, 15.0f, 13.4f, 3.0f, false);
    addArc(s, 12.0f, 10.6f, 5.4f, 0.0f, 180.0f);
    addLine(s, 12.0f, 16.0f, 12.0f, 20.2f);
    addLine(s, 8.6f, 20.2f, 15.4f, 20.2f);
}

void addTrayArrow(ID2D1GeometrySink* s, bool up) {
    if (up) {
        addLine(s, 12.0f, 14.6f, 12.0f, 4.2f);
        addPolyline(s, {pt(8.0f, 8.2f), pt(12.0f, 4.2f), pt(16.0f, 8.2f)}, false);
    } else {
        addLine(s, 12.0f, 4.2f, 12.0f, 14.6f);
        addPolyline(s, {pt(8.0f, 10.6f), pt(12.0f, 14.6f), pt(16.0f, 10.6f)}, false);
    }
    s->BeginFigure(pt(4.2f, 14.2f), D2D1_FIGURE_BEGIN_HOLLOW);
    addCornerBezier(s, pt(4.2f, 14.2f), pt(4.2f, 19.8f), pt(19.8f, 19.8f), 2.0f);
    addCornerBezier(s, pt(4.2f, 19.8f), pt(19.8f, 19.8f), pt(19.8f, 14.2f), 2.0f);
    s->AddLine(pt(19.8f, 14.2f));
    s->EndFigure(D2D1_FIGURE_END_OPEN);
}

} // namespace

void GfxD2D::buildIconGeometries() {
    for (auto& g : iconGeos_) {
        g.strokeGeo.Reset();
        g.fillGeo.Reset();
        g.strokeW = 1.5f;
    }
    if (!factory_) return;

    auto stroke = [&](IconKind k, float w, auto&& fn) {
        IconGeom& g = iconGeos_[static_cast<size_t>(k)];
        g.strokeW = w;
        ComPtr<ID2D1GeometrySink> s;
        if (openGeo(factory_.Get(), g.strokeGeo, s)) {
            fn(s.Get());
            s->Close();
        }
    };
    auto fill = [&](IconKind k, auto&& fn) {
        IconGeom& g = iconGeos_[static_cast<size_t>(k)];
        ComPtr<ID2D1GeometrySink> s;
        if (openGeo(factory_.Get(), g.fillGeo, s)) {
            fn(s.Get());
            s->Close();
        }
    };

    // ── Top bar ───────────────────────────────────────────────────────────────
    stroke(IconKind::Library, 1.35f, [](ID2D1GeometrySink* s) {
        addRoundRect(s, 3.0f, 4.0f, 21.0f, 20.0f, 2.2f);
        addLine(s, 7.4f, 4.0f, 7.4f, 20.0f);
        addLine(s, 16.6f, 4.0f, 16.6f, 20.0f);
        addLine(s, 3.0f, 9.33f, 7.4f, 9.33f);
        addLine(s, 3.0f, 14.67f, 7.4f, 14.67f);
        addLine(s, 16.6f, 9.33f, 21.0f, 9.33f);
        addLine(s, 16.6f, 14.67f, 21.0f, 14.67f);
    });

    stroke(IconKind::Editor, 1.45f, [](ID2D1GeometrySink* s) {
        addCircle(s, 6.0f, 6.2f, 2.7f);
        addCircle(s, 6.0f, 17.8f, 2.7f);
        addLine(s, 8.1f, 8.0f, 19.8f, 18.2f);
        addLine(s, 8.1f, 16.0f, 19.8f, 5.8f);
    });

    stroke(IconKind::Settings, 1.35f, [](ID2D1GeometrySink* s) {
        constexpr int kSamples = 128;
        s->BeginFigure(pt(12.0f + 10.1f, 12.0f), D2D1_FIGURE_BEGIN_HOLLOW);
        for (int i = 1; i <= kSamples; ++i) {
            const float a = static_cast<float>(i) * (2.0f * kPi / static_cast<float>(kSamples));
            const float wave = std::cos(8.0f * a);
            const float t = std::clamp((wave + 0.25f) * 2.0f, 0.0f, 1.0f);
            const float lobe = t * t * (3.0f - 2.0f * t);
            const float r = 7.6f + 2.5f * lobe;
            s->AddLine(pt(12.0f + std::cos(a) * r, 12.0f + std::sin(a) * r));
        }
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
        addCircle(s, 12.0f, 12.0f, 3.1f);
    });

    fill(IconKind::SaveClip, [](ID2D1GeometrySink* s) {
        addCircle(s, 8.2f, 9.4f, 1.45f, true);
        addCircle(s, 14.4f, 7.6f, 1.15f, true);
        addCircle(s, 16.0f, 13.8f, 1.45f, true);
        addCircle(s, 10.2f, 16.4f, 1.15f, true);
    });

    stroke(IconKind::Minimize, 1.25f, [](ID2D1GeometrySink* s) {
        addLine(s, 6.0f, 12.0f, 18.0f, 12.0f);
    });

    stroke(IconKind::Maximize, 1.25f, [](ID2D1GeometrySink* s) {
        addRoundRect(s, 6.0f, 6.0f, 18.0f, 18.0f, 1.4f);
    });

    stroke(IconKind::Restore, 1.25f, [](ID2D1GeometrySink* s) {
        addRoundRect(s, 5.2f, 8.2f, 15.8f, 18.8f, 1.2f);
        s->BeginFigure(pt(8.2f, 8.2f), D2D1_FIGURE_BEGIN_HOLLOW);
        addCornerBezier(s, pt(8.2f, 8.2f), pt(8.2f, 5.2f), pt(18.8f, 5.2f), 1.2f);
        addCornerBezier(s, pt(8.2f, 5.2f), pt(18.8f, 5.2f), pt(18.8f, 15.8f), 1.2f);
        addCornerBezier(s, pt(18.8f, 5.2f), pt(18.8f, 15.8f), pt(15.8f, 15.8f), 1.2f);
        s->AddLine(pt(15.8f, 15.8f));
        s->EndFigure(D2D1_FIGURE_END_OPEN);
    });

    stroke(IconKind::Close, 1.25f, [](ID2D1GeometrySink* s) {
        addLine(s, 6.2f, 6.2f, 17.8f, 17.8f);
        addLine(s, 17.8f, 6.2f, 6.2f, 17.8f);
    });

    // ── Transport pill ────────────────────────────────────────────────────────
    fill(IconKind::SkipBack, [](ID2D1GeometrySink* s) {
        addRoundRect(s, 5.2f, 5.6f, 7.6f, 18.4f, 1.0f, true);
        const D2D1_POINT_2F tri[3] = {pt(9.0f, 12.0f), pt(18.6f, 5.6f), pt(18.6f, 18.4f)};
        addRoundedPoly(s, tri, 3, 0.9f, true);
    });

    fill(IconKind::Play, [](ID2D1GeometrySink* s) {
        const D2D1_POINT_2F tri[3] = {pt(7.4f, 5.0f), pt(19.6f, 12.0f), pt(7.4f, 19.0f)};
        addRoundedPoly(s, tri, 3, 1.3f, true);
    });

    fill(IconKind::Pause, [](ID2D1GeometrySink* s) {
        addRoundRect(s, 6.0f, 5.0f, 10.2f, 19.0f, 1.3f, true);
        addRoundRect(s, 13.8f, 5.0f, 18.0f, 19.0f, 1.3f, true);
    });

    fill(IconKind::SkipForward, [](ID2D1GeometrySink* s) {
        const D2D1_POINT_2F tri[3] = {pt(5.4f, 5.6f), pt(15.0f, 12.0f), pt(5.4f, 18.4f)};
        addRoundedPoly(s, tri, 3, 0.9f, true);
        addRoundRect(s, 16.4f, 5.6f, 18.8f, 18.4f, 1.0f, true);
    });

    stroke(IconKind::VolumeHigh, 1.45f, [](ID2D1GeometrySink* s) {
        addSpeakerCone(s);
        addArc(s, 11.8f, 12.0f, 4.1f, -46.0f, 46.0f);
        addArc(s, 11.8f, 12.0f, 7.6f, -50.0f, 50.0f);
    });

    stroke(IconKind::VolumeLow, 1.45f, [](ID2D1GeometrySink* s) {
        addSpeakerCone(s);
        addArc(s, 11.8f, 12.0f, 4.1f, -46.0f, 46.0f);
    });

    stroke(IconKind::VolumeMute, 1.45f, [](ID2D1GeometrySink* s) {
        addSpeakerCone(s);
        addLine(s, 15.2f, 9.6f, 20.0f, 14.4f);
        addLine(s, 20.0f, 9.6f, 15.2f, 14.4f);
    });

    stroke(IconKind::StarOutline, 1.45f, [](ID2D1GeometrySink* s) {
        addStarPath(s, false);
    });

    fill(IconKind::StarFilled, [](ID2D1GeometrySink* s) {
        addStarPath(s, true);
    });

    stroke(IconKind::FullscreenEnter, 1.45f, [](ID2D1GeometrySink* s) {
        addBracket(s, pt(4.5f, 9.2f), pt(4.5f, 4.5f), pt(9.2f, 4.5f), 1.6f);
        addBracket(s, pt(14.8f, 4.5f), pt(19.5f, 4.5f), pt(19.5f, 9.2f), 1.6f);
        addBracket(s, pt(19.5f, 14.8f), pt(19.5f, 19.5f), pt(14.8f, 19.5f), 1.6f);
        addBracket(s, pt(9.2f, 19.5f), pt(4.5f, 19.5f), pt(4.5f, 14.8f), 1.6f);
    });

    stroke(IconKind::FullscreenExit, 1.45f, [](ID2D1GeometrySink* s) {
        addBracket(s, pt(4.2f, 8.8f), pt(8.8f, 8.8f), pt(8.8f, 4.2f), 1.2f);
        addBracket(s, pt(15.2f, 4.2f), pt(15.2f, 8.8f), pt(19.8f, 8.8f), 1.2f);
        addBracket(s, pt(19.8f, 15.2f), pt(15.2f, 15.2f), pt(15.2f, 19.8f), 1.2f);
        addBracket(s, pt(8.8f, 19.8f), pt(8.8f, 15.2f), pt(4.2f, 15.2f), 1.2f);
    });

    // ── Library & Editor ──────────────────────────────────────────────────────
    stroke(IconKind::ViewGrid, 1.45f, [](ID2D1GeometrySink* s) {
        addRoundRect(s, 3.6f, 3.6f, 10.2f, 10.2f, 1.8f);
        addRoundRect(s, 13.8f, 3.6f, 20.4f, 10.2f, 1.8f);
        addRoundRect(s, 3.6f, 13.8f, 10.2f, 20.4f, 1.8f);
        addRoundRect(s, 13.8f, 13.8f, 20.4f, 20.4f, 1.8f);
    });

    stroke(IconKind::ViewShelf, 1.4f, [](ID2D1GeometrySink* s) {
        addRoundRect(s, 3.6f, 3.8f, 20.4f, 13.4f, 1.8f);
        addRoundRect(s, 3.6f, 16.0f, 8.1f, 20.2f, 1.0f);
        addRoundRect(s, 9.75f, 16.0f, 14.25f, 20.2f, 1.0f);
        addRoundRect(s, 15.9f, 16.0f, 20.4f, 20.2f, 1.0f);
    });

    stroke(IconKind::Search, 1.5f, [](ID2D1GeometrySink* s) {
        addCircle(s, 10.6f, 10.6f, 6.2f);
        addLine(s, 15.1f, 15.1f, 19.8f, 19.8f);
    });

    stroke(IconKind::Folder, 1.45f, [](ID2D1GeometrySink* s) {
        const D2D1_POINT_2F folder[6] = {
            pt(3.5f, 5.4f), pt(8.8f, 5.4f), pt(10.8f, 7.6f),
            pt(20.5f, 7.6f), pt(20.5f, 18.8f), pt(3.5f, 18.8f)
        };
        addRoundedPoly(s, folder, 6, 1.6f, false);
    });

    stroke(IconKind::Trash, 1.45f, [](ID2D1GeometrySink* s) {
        addLine(s, 4.0f, 6.6f, 20.0f, 6.6f);
        s->BeginFigure(pt(9.0f, 6.6f), D2D1_FIGURE_BEGIN_HOLLOW);
        addCornerBezier(s, pt(9.0f, 6.6f), pt(9.0f, 4.2f), pt(15.0f, 4.2f), 1.1f);
        addCornerBezier(s, pt(9.0f, 4.2f), pt(15.0f, 4.2f), pt(15.0f, 6.6f), 1.1f);
        s->AddLine(pt(15.0f, 6.6f));
        s->EndFigure(D2D1_FIGURE_END_OPEN);
        s->BeginFigure(pt(5.8f, 6.6f), D2D1_FIGURE_BEGIN_HOLLOW);
        addCornerBezier(s, pt(5.8f, 6.6f), pt(6.8f, 19.6f), pt(17.2f, 19.6f), 1.8f);
        addCornerBezier(s, pt(6.8f, 19.6f), pt(17.2f, 19.6f), pt(18.2f, 6.6f), 1.8f);
        s->AddLine(pt(18.2f, 6.6f));
        s->EndFigure(D2D1_FIGURE_END_OPEN);
        addLine(s, 10.1f, 10.6f, 10.3f, 15.8f);
        addLine(s, 13.9f, 10.6f, 13.7f, 15.8f);
    });

    stroke(IconKind::Trim, 1.45f, [](ID2D1GeometrySink* s) {
        addRoundRect(s, 4.8f, 6.8f, 19.2f, 17.2f, 1.8f);
        addLine(s, 8.2f, 6.8f, 8.2f, 17.2f);
        addLine(s, 15.8f, 6.8f, 15.8f, 17.2f);
        addLine(s, 12.0f, 3.6f, 12.0f, 20.4f);
    });

    stroke(IconKind::Waveform, 1.5f, [](ID2D1GeometrySink* s) {
        addLine(s, 4.0f, 9.5f, 4.0f, 14.5f);
        addLine(s, 8.0f, 6.0f, 8.0f, 18.0f);
        addLine(s, 12.0f, 3.4f, 12.0f, 20.6f);
        addLine(s, 16.0f, 7.0f, 16.0f, 17.0f);
        addLine(s, 20.0f, 9.2f, 20.0f, 14.8f);
    });

    stroke(IconKind::Mic, 1.45f, [](ID2D1GeometrySink* s) {
        addMicBody(s);
    });

    stroke(IconKind::MicOff, 1.45f, [](ID2D1GeometrySink* s) {
        addMicBody(s);
        addLine(s, 4.2f, 4.2f, 19.8f, 19.8f);
    });

    stroke(IconKind::Headphones, 1.45f, [](ID2D1GeometrySink* s) {
        addArc(s, 12.0f, 13.0f, 8.4f, 180.0f, 360.0f);
        addRoundRect(s, 3.6f, 12.6f, 7.6f, 19.8f, 1.8f);
        addRoundRect(s, 16.4f, 12.6f, 20.4f, 19.8f, 1.8f);
    });

    stroke(IconKind::Speed, 1.45f, [](ID2D1GeometrySink* s) {
        addArc(s, 12.0f, 14.0f, 8.2f, 150.0f, 390.0f);
        addLine(s, 12.0f, 14.0f, 16.4f, 8.6f);
    });
    fill(IconKind::Speed, [](ID2D1GeometrySink* s) {
        addCircle(s, 12.0f, 14.0f, 1.35f, true);
    });

    stroke(IconKind::Loop, 1.45f, [](ID2D1GeometrySink* s) {
        s->BeginFigure(pt(4.2f, 11.2f), D2D1_FIGURE_BEGIN_HOLLOW);
        addCornerBezier(s, pt(4.2f, 11.2f), pt(4.2f, 6.2f), pt(19.0f, 6.2f), 2.4f);
        s->AddLine(pt(19.0f, 6.2f));
        s->EndFigure(D2D1_FIGURE_END_OPEN);
        addPolyline(s, {pt(16.2f, 3.6f), pt(19.0f, 6.2f), pt(16.2f, 8.8f)}, false);

        s->BeginFigure(pt(19.8f, 12.8f), D2D1_FIGURE_BEGIN_HOLLOW);
        addCornerBezier(s, pt(19.8f, 12.8f), pt(19.8f, 17.8f), pt(5.0f, 17.8f), 2.4f);
        s->AddLine(pt(5.0f, 17.8f));
        s->EndFigure(D2D1_FIGURE_END_OPEN);
        addPolyline(s, {pt(7.8f, 15.2f), pt(5.0f, 17.8f), pt(7.8f, 20.4f)}, false);
    });

    stroke(IconKind::Export, 1.45f, [](ID2D1GeometrySink* s) {
        addTrayArrow(s, true);
    });

    stroke(IconKind::Check, 1.6f, [](ID2D1GeometrySink* s) {
        addPolyline(s, {pt(5.0f, 12.6f), pt(9.8f, 17.4f), pt(19.2f, 6.8f)}, false);
    });

    stroke(IconKind::ChevronDown, 1.55f, [](ID2D1GeometrySink* s) {
        addPolyline(s, {pt(6.2f, 9.4f), pt(12.0f, 15.2f), pt(17.8f, 9.4f)}, false);
    });

    stroke(IconKind::ChevronRight, 1.55f, [](ID2D1GeometrySink* s) {
        addPolyline(s, {pt(9.4f, 6.2f), pt(15.2f, 12.0f), pt(9.4f, 17.8f)}, false);
    });

    stroke(IconKind::Refresh, 1.45f, [](ID2D1GeometrySink* s) {
        addArc(s, 12.0f, 12.0f, 7.2f, 20.0f, 315.0f);
        addPolyline(s, {pt(13.2f, 6.91f), pt(17.09f, 6.91f), pt(17.09f, 3.02f)}, false);
    });

    stroke(IconKind::Pin, 1.45f, [](ID2D1GeometrySink* s) {
        addLine(s, 8.6f, 4.4f, 15.4f, 4.4f);
        addPolyline(s, {pt(14.5f, 4.4f), pt(15.1f, 11.4f), pt(17.8f, 13.8f),
                        pt(6.2f, 13.8f), pt(8.9f, 11.4f), pt(9.5f, 4.4f)}, false);
        addLine(s, 12.0f, 13.8f, 12.0f, 20.4f);
    });

    stroke(IconKind::Sliders, 1.45f, [](ID2D1GeometrySink* s) {
        addLine(s, 4.0f, 6.5f, 6.9f, 6.5f);
        addCircle(s, 9.0f, 6.5f, 2.1f);
        addLine(s, 11.1f, 6.5f, 20.0f, 6.5f);

        addLine(s, 4.0f, 12.0f, 12.9f, 12.0f);
        addCircle(s, 15.0f, 12.0f, 2.1f);
        addLine(s, 17.1f, 12.0f, 20.0f, 12.0f);

        addLine(s, 4.0f, 17.5f, 8.4f, 17.5f);
        addCircle(s, 10.5f, 17.5f, 2.1f);
        addLine(s, 12.6f, 17.5f, 20.0f, 17.5f);
    });

    stroke(IconKind::RecordDot, 1.45f, [](ID2D1GeometrySink* s) {
        addCircle(s, 12.0f, 12.0f, 7.8f);
    });
    fill(IconKind::RecordDot, [](ID2D1GeometrySink* s) {
        addCircle(s, 12.0f, 12.0f, 3.6f, true);
    });

    stroke(IconKind::StepBack, 1.5f, [](ID2D1GeometrySink* s) {
        addLine(s, 6.4f, 6.0f, 6.4f, 18.0f);
        addPolyline(s, {pt(17.0f, 6.4f), pt(10.6f, 12.0f), pt(17.0f, 17.6f)}, false);
    });

    stroke(IconKind::StepForward, 1.5f, [](ID2D1GeometrySink* s) {
        addPolyline(s, {pt(7.0f, 6.4f), pt(13.4f, 12.0f), pt(7.0f, 17.6f)}, false);
        addLine(s, 17.6f, 6.0f, 17.6f, 18.0f);
    });

    // ── Compatibility & legacy ────────────────────────────────────────────────
    stroke(IconKind::Bolt, 1.45f, [](ID2D1GeometrySink* s) {
        const D2D1_POINT_2F bolt[6] = {
            pt(13.2f, 3.2f), pt(5.2f, 13.4f), pt(11.6f, 13.4f),
            pt(10.4f, 20.8f), pt(18.8f, 10.6f), pt(12.4f, 10.6f)
        };
        addRoundedPoly(s, bolt, 6, 0.7f, false);
    });

    stroke(IconKind::Window, 1.45f, [](ID2D1GeometrySink* s) {
        addRoundRect(s, 3.5f, 4.5f, 20.5f, 19.5f, 2.0f);
        addLine(s, 3.5f, 9.2f, 20.5f, 9.2f);
    });
    fill(IconKind::Window, [](ID2D1GeometrySink* s) {
        addCircle(s, 6.6f, 6.85f, 0.85f, true);
        addCircle(s, 9.5f, 6.85f, 0.85f, true);
    });

    stroke(IconKind::Palette, 1.45f, [](ID2D1GeometrySink* s) {
        addCircle(s, 12.0f, 12.0f, 8.2f);
    });
    fill(IconKind::Palette, [](ID2D1GeometrySink* s) {
        addCircle(s, 8.2f, 10.2f, 1.15f, true);
        addCircle(s, 11.6f, 7.6f, 1.15f, true);
        addCircle(s, 15.6f, 9.4f, 1.15f, true);
        addCircle(s, 15.0f, 13.8f, 1.15f, true);
    });

    stroke(IconKind::Tray, 1.45f, [](ID2D1GeometrySink* s) {
        addTrayArrow(s, false);
    });

    stroke(IconKind::Back, 1.55f, [](ID2D1GeometrySink* s) {
        addLine(s, 19.2f, 12.0f, 5.0f, 12.0f);
        addPolyline(s, {pt(10.6f, 6.4f), pt(5.0f, 12.0f), pt(10.6f, 17.6f)}, false);
    });
}

void GfxD2D::drawIcon(IconKind kind, D2D1_RECT_F box, Rgba col, float explicitSize) {
    if (!dc_) return;
    const size_t idx = static_cast<size_t>(kind);
    if (idx >= iconGeos_.size()) return;

    const float bw = std::max(0.0f, box.right - box.left);
    const float bh = std::max(0.0f, box.bottom - box.top);
    const float avail = std::min(bw, bh);
    if (avail < 1.0f) return;

    const float sz = std::clamp(explicitSize > 0.0f ? explicitSize : snapPx(avail * 0.68f), 1.0f, avail);
    const float ox = snapPx(box.left + (bw - sz) * 0.5f);
    const float oy = snapPx(box.top + (bh - sz) * 0.5f);
    const float sc = sz / 24.0f;

    D2D1::Matrix3x2F prev{};
    dc_->GetTransform(&prev);
    dc_->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc) * D2D1::Matrix3x2F::Translation(ox, oy) * prev);

    setColor(col);
    const IconGeom& g = iconGeos_[idx];
    if (g.fillGeo) dc_->FillGeometry(g.fillGeo.Get(), brush_.Get());
    if (g.strokeGeo) dc_->DrawGeometry(g.strokeGeo.Get(), brush_.Get(), g.strokeW, roundStroke_.Get());

    dc_->SetTransform(prev);
}

} // namespace snapback
