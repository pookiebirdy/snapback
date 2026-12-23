// shaders_ui_controls.hpp — HLSL 2D SDF body for frosted toggles, hairline sliders, sharp buttons.
#pragma once

namespace snapback::shaders {

inline constexpr const char* kUiSdfBodyHlsl = R"HLSL(
    if (kind < 2.5) {
        float2 halfS = sz * 0.5;
        float dTrk = sdRoundBox(p - c, halfS, halfS.y), trkM = 1.0 - smoothstep(-0.6, 0.6, dTrk);
        float3 trkCol = lerp(float3(0.05, 0.056, 0.072), lerp(float3(0.24, 0.50, 0.96), acc, 0.60) * 0.48, val);
        float2 tHalf = float2(halfS.y - 2.2, halfS.y - 2.2);
        float kx = lerp(c.x - halfS.x + tHalf.x + 2.4, c.x + halfS.x - tHalf.x - 2.4, val);
        float dK = sdRoundBox(p - float2(kx, c.y), tHalf, tHalf.y), kM = 1.0 - smoothstep(-0.6, 0.6, dK);
        float3 kFill = lerp(float3(0.66, 0.70, 0.78), float3(0.98, 0.99, 1.0), saturate(val + hov * 0.4));
        float rim = exp(-pow(abs(dTrk) / 0.75, 2.0)) * (0.18 + 0.34 * hov);
        return float4(saturate(lerp(trkCol * trkM, kFill, kM) + rim), saturate(max(trkM, kM)));
    }

    if (kind < 3.5) {
        float ty = c.y, dG = sdRoundBox(p - float2(c.x, ty), float2(sz.x * 0.5, 1.6), 1.6);
        float gM = 1.0 - smoothstep(-0.55, 0.55, dG), kx = lerp(it.rect.x + 6.5, it.rect.z - 6.5, val);
        float activeTrack = step(p.x, kx) * gM;
        float3 fill = lerp(acc * 0.9, float3(0.96, 0.98, 1.0), smoothstep(it.rect.x, max(it.rect.x + 2.0, kx), p.x) * 0.65);
        float3 col = lerp(float3(0.14, 0.155, 0.19) * gM, fill, activeTrack);
        float rad = 5.6 + 1.0 * hov;
        float dK = length(p - float2(kx, ty)) - rad, kM = 1.0 - smoothstep(-0.6, 0.6, dK);
        float kHalo = exp(-abs(dK) * 0.38) * (0.18 + 0.28 * hov) * bloom;
        col = lerp(col, float3(0.97, 0.98, 1.0), kM) + acc * kHalo * 0.85;
        return float4(saturate(col), saturate(max(gM, max(kM, kHalo))));
    }

    if (kind < 4.5) {
        float2 halfS = sz * 0.5 * (1.0 + 0.05 * hov);
        float d = sdRoundBox(p - c, halfS, halfS.y), m = 1.0 - smoothstep(-0.6, 0.6, d);
        float rim = exp(-pow(abs(d) / 0.8, 2.0)) * (0.22 + 0.52 * hov);
        return float4(saturate(acc * m + rim), m);
    }

    float en = it.extra.z, pressScale = 1.0 - 0.022 * it.extra.w;
    float2 halfS = sz * 0.5 * pressScale;
    float d = sdRoundBox(p - c, halfS, min(halfS.y, 9.0));
    float m = 1.0 - smoothstep(-0.6, 0.6, d);
    float ny = (p.y - c.y) / max(1.0, halfS.y);
    float3 glass = lerp(float3(0.095, 0.108, 0.145), float3(0.048, 0.056, 0.078), smoothstep(-1.0, 1.0, ny)) + float3(0.055, 0.068, 0.100) * hov;
    float3 prim = lerp(acc * 0.78, acc * 0.44, smoothstep(-1.0, 1.0, ny)) + float3(0.10, 0.15, 0.22) * hov;
    float3 body = lerp(glass, prim, val) * (1.0 - 0.14 * it.extra.w);
    float topSheen = exp(-pow(abs(ny + 0.86) / 0.18, 2.0)) * (0.08 + 0.06 * val + 0.05 * hov);
    float rim = exp(-pow(abs(d) / 0.55, 2.0)) * (0.20 + 0.26 * val + 0.42 * hov);
    float3 rimCol = lerp(float3(0.80, 0.85, 0.96), lerp(acc, float3(0.96, 0.98, 1.0), 0.50), val);
    return float4(saturate(((body + topSheen) * m + rimCol * rim) * en), saturate(m * 0.95 + rim * 0.34) * en);
}
)HLSL";

} // namespace snapback::shaders
