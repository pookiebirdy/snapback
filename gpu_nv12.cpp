// gpu_nv12.cpp — C++20, Windows 10/11 x64. Cached-shader BT.709 Y/UV scaling with 2-stage zero-stall readback.
#include "gpu_nv12.hpp"

#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

namespace snapback {
namespace {

constexpr const char* kNv12Hlsl = R"HLSL(
Texture2D<float4> srcTex : register(t0);
SamplerState linSamp : register(s0);
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VSOut vs_quad(uint id : SV_VertexID) {
    VSOut o; float2 p = float2((id << 1) & 2, id & 2);
    o.pos = float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0); o.uv = p; return o;
}
float ps_y(VSOut i) : SV_Target {
    float3 rgb = srcTex.SampleLevel(linSamp, i.uv, 0).rgb;
    return saturate((0.182586 * rgb.r + 0.614231 * rgb.g + 0.062007 * rgb.b) + 16.0 / 255.0);
}
float2 ps_uv(VSOut i) : SV_Target {
    float3 rgb = srcTex.SampleLevel(linSamp, i.uv, 0).rgb;
    return saturate(float2((-0.100644 * rgb.r - 0.338572 * rgb.g + 0.439216 * rgb.b) + 128.0 / 255.0,
                           ( 0.439216 * rgb.r - 0.398942 * rgb.g - 0.040274 * rgb.b) + 128.0 / 255.0));
}
)HLSL";

struct CachedBlobs {
    Microsoft::WRL::ComPtr<ID3DBlob> vs, psy, psuv;
    bool ok = false;
};

const CachedBlobs& getBlobs() {
    static std::once_flag once;
    static CachedBlobs b;
    std::call_once(once, []() {
        auto comp = [](const char* entry, const char* target, ID3DBlob** out) {
            Microsoft::WRL::ComPtr<ID3DBlob> err;
            return SUCCEEDED(D3DCompile(kNv12Hlsl, std::strlen(kNv12Hlsl), nullptr, nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &err));
        };
        b.ok = comp("vs_quad", "vs_5_0", &b.vs) && comp("ps_y", "ps_5_0", &b.psy) && comp("ps_uv", "ps_5_0", &b.psuv);
    });
    return b;
}

} // namespace

bool GpuNv12Converter::init(ID3D11Device* device, ID3D11DeviceContext* ctx) {
    dev_ = device; ctx_ = ctx;
    if (!dev_ || !ctx_) return false;
    const auto& b = getBlobs();
    if (!b.ok) return false;
    if (FAILED(dev_->CreateVertexShader(b.vs->GetBufferPointer(), b.vs->GetBufferSize(), nullptr, &vs_)) ||
        FAILED(dev_->CreatePixelShader(b.psy->GetBufferPointer(), b.psy->GetBufferSize(), nullptr, &psY_)) ||
        FAILED(dev_->CreatePixelShader(b.psuv->GetBufferPointer(), b.psuv->GetBufferSize(), nullptr, &psUv_))) return false;
    D3D11_SAMPLER_DESC sd{}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (FAILED(dev_->CreateSamplerState(&sd, &samp_))) return false;
    D3D11_RASTERIZER_DESC rd{D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0.f, 0.f, TRUE, FALSE, FALSE, FALSE};
    return SUCCEEDED(dev_->CreateRasterizerState(&rd, &rs_));
}

bool GpuNv12Converter::ensureSrcCopy(uint32_t w, uint32_t h, DXGI_FORMAT fmt) {
    if (srcCopy_ && srcW_ == w && srcH_ == h && srcFmt_ == fmt) return true;
    srcSrv_.Reset(); srcCopy_.Reset();
    D3D11_TEXTURE2D_DESC td{w, h, 1, 1, fmt, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    if (FAILED(dev_->CreateTexture2D(&td, nullptr, &srcCopy_)) || FAILED(dev_->CreateShaderResourceView(srcCopy_.Get(), nullptr, &srcSrv_))) return false;
    srcW_ = w; srcH_ = h; srcFmt_ = fmt; return true;
}

bool GpuNv12Converter::ensureDstTargets(uint32_t w, uint32_t h) {
    if (yTex_ && dstW_ == w && dstH_ == h) return true;
    yRtv_.Reset(); uvRtv_.Reset(); yTex_.Reset(); uvTex_.Reset();
    for (int i = 0; i < 2; ++i) { yStage_[i].Reset(); uvStage_[i].Reset(); }
    prevSample_.clear(); stageIdx_ = 0; hasStagedPrev_ = false;
    auto mk = [&](uint32_t tw, uint32_t th, DXGI_FORMAT f, D3D11_USAGE u, UINT bind, UINT cpu, ID3D11Texture2D** tex) {
        D3D11_TEXTURE2D_DESC td{tw, th, 1, 1, f, {1, 0}, u, bind, cpu, 0};
        return SUCCEEDED(dev_->CreateTexture2D(&td, nullptr, tex));
    };
    if (!mk(w, h, DXGI_FORMAT_R8_UNORM, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, &yTex_) ||
        !mk(w / 2, h / 2, DXGI_FORMAT_R8G8_UNORM, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, &uvTex_)) return false;
    for (int i = 0; i < 2; ++i) {
        if (!mk(w, h, DXGI_FORMAT_R8_UNORM, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, &yStage_[i]) ||
            !mk(w / 2, h / 2, DXGI_FORMAT_R8G8_UNORM, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, &uvStage_[i])) return false;
    }
    if (FAILED(dev_->CreateRenderTargetView(yTex_.Get(), nullptr, &yRtv_)) ||
        FAILED(dev_->CreateRenderTargetView(uvTex_.Get(), nullptr, &uvRtv_))) return false;
    dstW_ = w; dstH_ = h; return true;
}

bool GpuNv12Converter::convert(ID3D11Texture2D* srcBgra, uint32_t dstW, uint32_t dstH,
                               std::vector<uint8_t>& outNv12, bool& outNearlyStatic) {
    outNearlyStatic = false;
    if (!dev_ || !ctx_ || !srcBgra) return false;
    dstW &= ~1u; dstH &= ~1u;
    if (dstW < 16 || dstH < 16) return false;
    D3D11_TEXTURE2D_DESC sd{}; srcBgra->GetDesc(&sd);
    if (!ensureDstTargets(dstW, dstH)) return false;

    ID3D11ShaderResourceView* activeSrv = nullptr;
    if ((sd.BindFlags & D3D11_BIND_SHADER_RESOURCE) != 0) {
        if (directTexPtr_ != srcBgra || !directSrv_) {
            directSrv_.Reset(); directTexPtr_ = srcBgra;
            dev_->CreateShaderResourceView(srcBgra, nullptr, &directSrv_);
        }
        activeSrv = directSrv_.Get();
    }
    if (!activeSrv) {
        if (!ensureSrcCopy(sd.Width, sd.Height, sd.Format)) return false;
        ctx_->CopyResource(srcCopy_.Get(), srcBgra);
        activeSrv = srcSrv_.Get();
    }

    ID3D11ShaderResourceView* srvs[] = {activeSrv}; ID3D11SamplerState* samps[] = {samp_.Get()};
    ctx_->IASetInputLayout(nullptr); ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->RSSetState(rs_.Get()); ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
    ctx_->VSSetShader(vs_.Get(), nullptr, 0); ctx_->PSSetShaderResources(0, 1, srvs); ctx_->PSSetSamplers(0, 1, samps);

    ID3D11RenderTargetView* rtvY[] = {yRtv_.Get()}; D3D11_VIEWPORT vpY{0.f, 0.f, static_cast<float>(dstW), static_cast<float>(dstH), 0.f, 1.f};
    ctx_->OMSetRenderTargets(1, rtvY, nullptr); ctx_->RSSetViewports(1, &vpY); ctx_->PSSetShader(psY_.Get(), nullptr, 0); ctx_->Draw(3, 0);
    ID3D11RenderTargetView* rtvUv[] = {uvRtv_.Get()}; D3D11_VIEWPORT vpUv{0.f, 0.f, static_cast<float>(dstW / 2), static_cast<float>(dstH / 2), 0.f, 1.f};
    ctx_->OMSetRenderTargets(1, rtvUv, nullptr); ctx_->RSSetViewports(1, &vpUv); ctx_->PSSetShader(psUv_.Get(), nullptr, 0); ctx_->Draw(3, 0);
    ID3D11RenderTargetView* nullRtv[] = {nullptr}; ID3D11ShaderResourceView* nullSrv[] = {nullptr};
    ctx_->OMSetRenderTargets(1, nullRtv, nullptr); ctx_->PSSetShaderResources(0, 1, nullSrv);

    const int writeSlot = stageIdx_;
    const int readSlot = hasStagedPrev_ ? (1 - writeSlot) : writeSlot;
    ctx_->CopyResource(yStage_[writeSlot].Get(), yTex_.Get());
    ctx_->CopyResource(uvStage_[writeSlot].Get(), uvTex_.Get());
    stageIdx_ = 1 - writeSlot;
    hasStagedPrev_ = true;

    outNv12.resize(static_cast<size_t>(dstW) * dstH * 3 / 2);
    D3D11_MAPPED_SUBRESOURCE mY{}, mUv{};
    if (FAILED(ctx_->Map(yStage_[readSlot].Get(), 0, D3D11_MAP_READ, 0, &mY))) return false;
    for (uint32_t r = 0; r < dstH; ++r) std::memcpy(outNv12.data() + static_cast<size_t>(r) * dstW, static_cast<const uint8_t*>(mY.pData) + static_cast<size_t>(r) * mY.RowPitch, dstW);
    ctx_->Unmap(yStage_[readSlot].Get(), 0);
    if (FAILED(ctx_->Map(uvStage_[readSlot].Get(), 0, D3D11_MAP_READ, 0, &mUv))) return false;
    uint8_t* uvDst = outNv12.data() + static_cast<size_t>(dstW) * dstH;
    for (uint32_t r = 0; r < dstH / 2; ++r) std::memcpy(uvDst + static_cast<size_t>(r) * dstW, static_cast<const uint8_t*>(mUv.pData) + static_cast<size_t>(r) * mUv.RowPitch, dstW);
    ctx_->Unmap(uvStage_[readSlot].Get(), 0);

    uint8_t curSample[256]{};
    const uint32_t syStep = std::max(1u, dstH / 16), sxStep = std::max(1u, dstW / 16);
    int diffSum = 0;
    for (uint32_t i = 0; i < 256; ++i) {
        const uint32_t ry = ((i / 16) * syStep) % dstH, rx = ((i % 16) * sxStep) % dstW;
        curSample[i] = outNv12[static_cast<size_t>(ry) * dstW + rx];
        if (prevSample_.size() == 256) diffSum += std::abs(static_cast<int>(curSample[i]) - static_cast<int>(prevSample_[i]));
    }
    if (prevSample_.size() == 256 && (diffSum / 256.0f) < 0.75f) outNearlyStatic = true;
    prevSample_.assign(curSample, curSample + 256);
    return true;
}

void GpuNv12Converter::shutdown() {
    yRtv_.Reset(); uvRtv_.Reset(); yTex_.Reset(); uvTex_.Reset();
    for (int i = 0; i < 2; ++i) { yStage_[i].Reset(); uvStage_[i].Reset(); }
    directSrv_.Reset(); directTexPtr_ = nullptr;
    srcSrv_.Reset(); srcCopy_.Reset(); rs_.Reset(); samp_.Reset(); psUv_.Reset(); psY_.Reset(); vs_.Reset();
    prevSample_.clear(); dev_ = nullptr; ctx_ = nullptr; srcW_ = srcH_ = dstW_ = dstH_ = 0;
    stageIdx_ = 0; hasStagedPrev_ = false;
}

} // namespace snapback
