// shaders_ui.hpp — HLSL 2D SDF preamble for crisp hairline smoked-glass controls.
#pragma once

namespace snapback::shaders {

inline constexpr const char* kUiSdfHeadHlsl = R"HLSL(
struct UiItem {
    float4 rect;   // left, top, right, bottom (px)
    float4 params; // x=kind(1=Ring,2=Toggle,3=Slider,4=Swatch,5=Button), y=val, z=hover, w=time
    float4 color;  // rgb=accent, a=bloom
    float4 extra;  // x=winW, y=winH, z=enabled, w=press
};

cbuffer UiBatch : register(b0) { UiItem items[64]; };
struct VSOut { float4 pos : SV_Position; float2 px : TEXCOORD0; nointerpolation uint idx : TEXCOORD1; };

VSOut vs_ui(uint vid : SV_VertexID) {
    uint idx = vid / 6; uint c = vid % 6;
    float2 quad[6] = { float2(0,0), float2(1,0), float2(0,1), float2(1,0), float2(1,1), float2(0,1) };
    UiItem it = items[idx]; float pad = 16.0;
    float4 r = float4(it.rect.x - pad, it.rect.y - pad, it.rect.z + pad, it.rect.w + pad);
    float2 p = lerp(r.xy, r.zw, quad[c]);
    VSOut o; o.px = p; o.idx = idx;
    o.pos = float4(p.x / it.extra.x * 2.0 - 1.0, 1.0 - p.y / it.extra.y * 2.0, 0.0, 1.0);
    return o;
}

float sdRoundBox(float2 p, float2 b, float r) {
    float2 q = abs(p) - b + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

float4 ps_ui(VSOut inp) : SV_Target {
    UiItem it = items[inp.idx];
    float2 p = inp.px, c = (it.rect.xy + it.rect.zw) * 0.5, sz = (it.rect.zw - it.rect.xy);
    float kind = it.params.x, val = it.params.y, hov = it.params.z;
    float bloom = it.color.a; float3 acc = it.color.rgb;

    if (kind < 1.5) {
        float rad = min(sz.x, sz.y) * 0.5, d = length(p - c) - rad;
        float en = it.extra.z, inside = 1.0 - smoothstep(-0.7, 0.7, d);
        float rim = exp(-pow(d / 1.0, 2.0)) * (0.20 + 0.72 * val + 0.30 * hov);
        float3 col = float3(0.055, 0.065, 0.088) * inside + lerp(float3(0.85, 0.90, 1.0), acc, 0.55) * rim;
        return float4(saturate(col), saturate(max(inside, rim)) * en);
    }
)HLSL";

} // namespace snapback::shaders
