// shaders_laser.hpp — HLSL 5.0, Windows D3D11. Obsidian static film grain and cobalt/prism caustic backdrop.
#pragma once

namespace snapback::shaders {

inline constexpr const char* kLaserHlsl = R"HLSL(
cbuffer LaserCb : register(b0) {
    float4 time_res;   // x=time, y=aspect, z=parX, w=parY
    float4 fx_params;  // x=causticIntensity, y=staticGrain, z=bloom, w=unused
    float4 pulse_acc;  // rgb=accent, a=clipPulse (0..1)
};

struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };

VSOut vs_bg(uint id : SV_VertexID) {
    VSOut o;
    float2 p = float2((id << 1) & 2, id & 2);
    o.pos = float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.uv = p;
    return o;
}

float hash12(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float3 upperLobe(float2 q) {
    float2 c = float2(0.0, -0.52);
    float r = 0.52;
    float d = length(q - c) - r;
    float inside = 1.0 - smoothstep(-0.014, 0.016, d);
    float body = inside * exp(max(-1.1, d) * 3.0);
    float rim = exp(-pow(d / 0.024, 2.0));
    float arcMask = smoothstep(-0.72, -0.18, q.x) * (1.0 - smoothstep(0.04, 0.44, q.x));
    float topFade = 1.0 - smoothstep(0.14, 0.85, -q.y);
    float mask = saturate(arcMask * topFade);

    float salmon = exp(-pow((d + 0.008) / 0.024, 2.0)) * exp(-length(q - float2(0.02, -0.05)) * 7.5);
    float3 royalBlue = float3(0.16, 0.39, 0.96);
    float3 iceCyan = float3(0.64, 0.85, 1.00);
    float3 col = royalBlue * body * 0.95 + lerp(iceCyan, float3(1.0, 0.98, 0.96), saturate(rim)) * rim * 0.88;
    col += float3(1.00, 0.48, 0.38) * salmon * 0.62;
    return col * mask;
}

float3 lowerLobe(float2 q) {
    float2 c = float2(0.0, 0.52);
    float r = 0.52;
    float dBase = length(q - c) - r;
    float sideFade = smoothstep(-0.34, -0.02, q.x) * (1.0 - smoothstep(0.30, 0.76, q.x));
    float botFade = 1.0 - smoothstep(0.16, 0.88, q.y);
    float rimAngle = smoothstep(-0.04, 0.36, q.x);
    float mask = saturate(sideFade * botFade);

    float dB = dBase + 0.024 * rimAngle;
    float dG = dBase + 0.002 * rimAngle;
    float dR = dBase - 0.018 * rimAngle;
    float bodyB = (1.0 - smoothstep(-0.018, 0.018, dB)) * exp(max(-1.1, dB) * 2.9);
    float bodyG = (1.0 - smoothstep(-0.018, 0.018, dG)) * exp(max(-1.1, dG) * 3.7);
    float bodyR = (1.0 - smoothstep(-0.018, 0.018, dR)) * exp(max(-1.1, dR) * 4.6);

    float rimW = exp(-pow(dBase / 0.022, 2.0)) * (1.0 - smoothstep(0.06, 0.38, q.x));
    float arcR = exp(-pow(dR / 0.020, 2.0)) * rimAngle;
    float arcO = exp(-pow((dBase - 0.006 * rimAngle) / 0.018, 2.0)) * rimAngle;
    float arcE = exp(-pow((dBase + 0.014 * rimAngle) / 0.030, 2.0)) * smoothstep(0.14, 0.50, q.x);

    float3 col = float3(0.20 * bodyR, 0.44 * bodyG, 0.98 * bodyB) * 0.94;
    col += float3(0.98, 0.98, 1.00) * rimW * 0.85;
    col += float3(1.00, 0.24, 0.10) * arcR * 0.98 + float3(1.00, 0.66, 0.22) * arcO * 0.72;
    col += float3(0.20, 0.88, 0.66) * arcE * 0.45;
    return col * mask;
}

float4 ps_laser_bg(VSOut inp) : SV_Target {
    float t = time_res.x, aspect = time_res.y;
    float2 uv = inp.uv, par = time_res.zw * 0.022;
    float intensity = fx_params.x, grainAmt = fx_params.y, bloom = fx_params.z, pulse = pulse_acc.a;

    float2 p = float2((uv.x - 0.5) * aspect, uv.y - 0.5) - par;
    float a = 0.32 + 0.022 * sin(t * 0.30);
    float cs = cos(a), sn = sin(a);
    float2 q = float2(p.x * cs - p.y * sn, p.x * sn + p.y * cs) * 1.15;

    float3 col = float3(0.014, 0.015, 0.020);
    float3 caustic = upperLobe(q) + lowerLobe(q);
    float pinchStar = exp(-length(q * float2(1.4, 2.0)) * 22.0) * 0.38;
    col += (caustic + float3(0.96, 0.97, 1.0) * pinchStar) * intensity * (0.72 + 0.20 * bloom);

    float f = floor(t * 60.0);
    float g1 = hash12(floor(inp.pos.xy) + f * 17.3);
    float g2 = hash12(floor(inp.pos.xy) + f * 41.7 + 93.1);
    float tri = (g1 + g2 - 1.0);
    float coarse = hash12(floor(inp.pos.xy * 0.5) + f * 11.1) - 0.5;
    float grain = (tri * 0.72 + coarse * 0.28) * (0.12 * grainAmt);
    float salt = step(0.993, g1) * 0.07 * grainAmt;
    col = col * (1.0 + grain * 1.7) + max(grain, -0.014) * 0.50 + salt;

    if (pulse > 0.005) col += (pulse_acc.rgb * 0.45 + float3(0.4, 0.45, 0.55)) * pulse * 0.52;
    return float4(saturate(col), 1.0);
}

float4 ps_corner(VSOut inp) : SV_Target {
    float2 sz = time_res.xy;
    float r = max(1.0, time_res.z);
    float2 p = inp.pos.xy - sz * 0.5;
    float2 q = abs(p) - (sz * 0.5 - 0.2) + r;
    float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
    float m = 1.0 - smoothstep(-0.85, 0.85, d);
    return float4(0.0, 0.0, 0.0, m);
}
)HLSL";

} // namespace snapback::shaders
