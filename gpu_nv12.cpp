// gpu_nv12.cpp — C++20, Windows 10/11 x64. Zero-copy VRAM VideoProcessor/NV12-RTV scaler & staging fallback.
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
    if (FAILED(dev_->CreateRasterizerState(&rd, &rs_))) return false;
    dev_->QueryInterface(IID_PPV_ARGS(&vidDev_));
    ctx_->QueryInterface(IID_PPV_ARGS(&vidCtx_));
    return true;
}

bool GpuNv12Converter::ensureSrcCopy(uint32_t w, uint32_t h, DXGI_FORMAT fmt) {
    if (srcCopy_ && srcW_ == w && srcH_ == h && srcFmt_ == fmt) return true;
    srcSrv_.Reset(); srcCopy_.Reset();
    D3D11_TEXTURE2D_DESC td{w, h, 1, 1, fmt, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    if (FAILED(dev_->CreateTexture2D(&td, nullptr, &srcCopy_)) || FAILED(dev_->CreateShaderResourceView(srcCopy_.Get(), nullptr, &srcSrv_))) return false;
    srcW_ = w; srcH_ = h; srcFmt_ = fmt; return true;
}

ID3D11ShaderResourceView* GpuNv12Converter::bindSourceSrv(ID3D11Texture2D* srcBgra, const D3D11_TEXTURE2D_DESC& sd) {
    if ((sd.BindFlags & D3D11_BIND_SHADER_RESOURCE) != 0) {
        if (directTexPtr_ != srcBgra || !directSrv_) {
            directSrv_.Reset(); directTexPtr_ = srcBgra;
            dev_->CreateShaderResourceView(srcBgra, nullptr, &directSrv_);
        }
        if (directSrv_) return directSrv_.Get();
    }
    if (!ensureSrcCopy(sd.Width, sd.Height, sd.Format)) return nullptr;
    ctx_->CopyResource(srcCopy_.Get(), srcBgra);
    return srcSrv_.Get();
}

bool GpuNv12Converter::ensureMiniProbe() {
    if (miniTex_ && miniRtv_) return true;
    D3D11_TEXTURE2D_DESC rt{16, 16, 1, 1, DXGI_FORMAT_R8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    D3D11_TEXTURE2D_DESC st{16, 16, 1, 1, DXGI_FORMAT_R8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    if (FAILED(dev_->CreateTexture2D(&rt, nullptr, &miniTex_)) || FAILED(dev_->CreateRenderTargetView(miniTex_.Get(), nullptr, &miniRtv_))) return false;
    for (int i = 0; i < 2; ++i) if (FAILED(dev_->CreateTexture2D(&st, nullptr, &miniStage_[i]))) return false;
    miniIdx_ = 0; hasMiniPrev_ = false; return true;
}

bool GpuNv12Converter::updateMiniProbe(ID3D11ShaderResourceView* activeSrv) {
    if (++miniTick_ < 3 && hasMiniPrev_) return lastMiniStatic_;
    miniTick_ = 0;
    if (!activeSrv || !ensureMiniProbe()) return false;
    ID3D11ShaderResourceView* srvs[] = {activeSrv}; ID3D11SamplerState* samps[] = {samp_.Get()};
    ID3D11RenderTargetView* rtvs[] = {miniRtv_.Get()};
    D3D11_VIEWPORT vp{0.f, 0.f, 16.f, 16.f, 0.f, 1.f};
    ctx_->IASetInputLayout(nullptr); ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->RSSetState(rs_.Get()); ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
    ctx_->VSSetShader(vs_.Get(), nullptr, 0); ctx_->PSSetShaderResources(0, 1, srvs); ctx_->PSSetSamplers(0, 1, samps);
    ctx_->OMSetRenderTargets(1, rtvs, nullptr); ctx_->RSSetViewports(1, &vp); ctx_->PSSetShader(psY_.Get(), nullptr, 0);
    ctx_->Draw(3, 0);
    ID3D11RenderTargetView* nullRtv[] = {nullptr}; ID3D11ShaderResourceView* nullSrv[] = {nullptr};
    ctx_->OMSetRenderTargets(1, nullRtv, nullptr); ctx_->PSSetShaderResources(0, 1, nullSrv);

    const int wSlot = miniIdx_, rSlot = hasMiniPrev_ ? (1 - wSlot) : wSlot;
    ctx_->CopyResource(miniStage_[wSlot].Get(), miniTex_.Get());
    miniIdx_ = 1 - wSlot;
    D3D11_MAPPED_SUBRESOURCE ms{};
    if (hasMiniPrev_ && SUCCEEDED(ctx_->Map(miniStage_[rSlot].Get(), 0, D3D11_MAP_READ, 0, &ms))) {
        uint8_t cur[256]{};
        int diff = 0;
        for (uint32_t y = 0; y < 16; ++y) {
            const uint8_t* row = static_cast<const uint8_t*>(ms.pData) + static_cast<size_t>(y) * ms.RowPitch;
            for (uint32_t x = 0; x < 16; ++x) {
                const size_t idx = y * 16 + x;
                cur[idx] = row[x];
                if (prevSample_.size() == 256) diff += std::abs(static_cast<int>(cur[idx]) - static_cast<int>(prevSample_[idx]));
            }
        }
        ctx_->Unmap(miniStage_[rSlot].Get(), 0);
        lastMiniStatic_ = (prevSample_.size() == 256 && (diff / 256.0f) < 0.30f);
        prevSample_.assign(cur, cur + 256);
    } else {
        lastMiniStatic_ = false;
    }
    hasMiniPrev_ = true;
    return lastMiniStatic_;
}

bool GpuNv12Converter::ensureGpuNv12Pool(uint32_t srcW, uint32_t srcH, uint32_t dstW, uint32_t dstH) {
    if (nv12Pool_[0] && poolSrcW_ == srcW && poolSrcH_ == srcH && poolDstW_ == dstW && poolDstH_ == dstH) return true;
    vp_.Reset(); vpEnum_.Reset(); useVideoProc_ = false;
    for (int i = 0; i < kGpuPoolSize; ++i) { nv12Vpov_[i].Reset(); nv12YRtv_[i].Reset(); nv12UvRtv_[i].Reset(); nv12Pool_[i].Reset(); }

    D3D11_TEXTURE2D_DESC td{};
    td.Width = dstW; td.Height = dstH; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_NV12; td.SampleDesc = {1, 0};
    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    for (int i = 0; i < kGpuPoolSize; ++i) {
        if (FAILED(dev_->CreateTexture2D(&td, nullptr, &nv12Pool_[i]))) return false;
    }

    // Prefer hardware fixed-function ID3D11VideoProcessor (zero shader cost, true BT.709 scaler)
    if (vidDev_ && vidCtx_) {
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC cd{};
        cd.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        cd.InputWidth = srcW; cd.InputHeight = srcH;
        cd.OutputWidth = dstW; cd.OutputHeight = dstH;
        cd.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
        if (SUCCEEDED(vidDev_->CreateVideoProcessorEnumerator(&cd, &vpEnum_)) && vpEnum_ &&
            SUCCEEDED(vidDev_->CreateVideoProcessor(vpEnum_.Get(), 0, &vp_)) && vp_) {
            D3D11_VIDEO_PROCESSOR_COLOR_SPACE inCs{}, outCs{};
            inCs.Usage = 0; inCs.RGB_Range = 0; inCs.YCbCr_Matrix = 1; inCs.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
            outCs.Usage = 0; outCs.RGB_Range = 1; outCs.YCbCr_Matrix = 1; outCs.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
            vidCtx_->VideoProcessorSetStreamColorSpace(vp_.Get(), 0, &inCs);
            vidCtx_->VideoProcessorSetOutputColorSpace(vp_.Get(), &outCs);
            vidCtx_->VideoProcessorSetStreamAutoProcessingMode(vp_.Get(), 0, FALSE);
            D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC od{}; od.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
            bool ok = true;
            for (int i = 0; i < kGpuPoolSize; ++i) {
                if (FAILED(vidDev_->CreateVideoProcessorOutputView(nv12Pool_[i].Get(), vpEnum_.Get(), &od, &nv12Vpov_[i]))) { ok = false; break; }
            }
            useVideoProc_ = ok;
        }
    }

    // Backup GPU path: dual-plane R8_UNORM + R8G8_UNORM RTVs directly on DXGI_FORMAT_NV12 textures
    if (!useVideoProc_) {
        vp_.Reset(); vpEnum_.Reset();
        for (int i = 0; i < kGpuPoolSize; ++i) nv12Vpov_[i].Reset();
        D3D11_RENDER_TARGET_VIEW_DESC yd{}; yd.Format = DXGI_FORMAT_R8_UNORM; yd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        D3D11_RENDER_TARGET_VIEW_DESC uvd{}; uvd.Format = DXGI_FORMAT_R8G8_UNORM; uvd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        for (int i = 0; i < kGpuPoolSize; ++i) {
            if (FAILED(dev_->CreateRenderTargetView(nv12Pool_[i].Get(), &yd, &nv12YRtv_[i])) ||
                FAILED(dev_->CreateRenderTargetView(nv12Pool_[i].Get(), &uvd, &nv12UvRtv_[i]))) return false;
        }
    }
    poolSrcW_ = srcW; poolSrcH_ = srcH; poolDstW_ = dstW; poolDstH_ = dstH; poolIdx_ = 0;
    return true;
}

bool GpuNv12Converter::convertToGpuNv12(ID3D11Texture2D* srcBgra, uint32_t dstW, uint32_t dstH,
                                        ID3D11Texture2D*& outNv12Tex, bool& outNearlyStatic, bool runIdleProbe) {
    outNv12Tex = nullptr; outNearlyStatic = false;
    if (!dev_ || !ctx_ || !srcBgra) return false;
    dstW &= ~1u; dstH &= ~1u;
    if (dstW < 16 || dstH < 16) return false;
    D3D11_TEXTURE2D_DESC sd{}; srcBgra->GetDesc(&sd);
    if (!ensureGpuNv12Pool(sd.Width, sd.Height, dstW, dstH)) return false;

    const int slot = poolIdx_;
    poolIdx_ = (poolIdx_ + 1) % kGpuPoolSize;
    bool bltOk = false;

    if (useVideoProc_ && vidDev_ && vidCtx_ && vp_ && nv12Vpov_[slot]) {
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC id{};
        id.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        Microsoft::WRL::ComPtr<ID3D11VideoProcessorInputView> piv;
        if (SUCCEEDED(vidDev_->CreateVideoProcessorInputView(srcBgra, vpEnum_.Get(), &id, &piv))) {
            RECT srcRc{0, 0, static_cast<LONG>(sd.Width), static_cast<LONG>(sd.Height)};
            RECT dstRc{0, 0, static_cast<LONG>(dstW), static_cast<LONG>(dstH)};
            vidCtx_->VideoProcessorSetStreamSourceRect(vp_.Get(), 0, TRUE, &srcRc);
            vidCtx_->VideoProcessorSetStreamDestRect(vp_.Get(), 0, TRUE, &dstRc);
            vidCtx_->VideoProcessorSetOutputTargetRect(vp_.Get(), TRUE, &dstRc);
            D3D11_VIDEO_PROCESSOR_STREAM st{}; st.Enable = TRUE; st.pInputSurface = piv.Get();
            bltOk = SUCCEEDED(vidCtx_->VideoProcessorBlt(vp_.Get(), nv12Vpov_[slot].Get(), 0, 1, &st));
        }
    }

    ID3D11ShaderResourceView* activeSrv = (!bltOk || runIdleProbe) ? bindSourceSrv(srcBgra, sd) : nullptr;
    if (!bltOk) {
        if (!activeSrv) return false;
        if (!nv12YRtv_[slot] || !nv12UvRtv_[slot]) {
            D3D11_RENDER_TARGET_VIEW_DESC yd{}; yd.Format = DXGI_FORMAT_R8_UNORM; yd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            D3D11_RENDER_TARGET_VIEW_DESC uvd{}; uvd.Format = DXGI_FORMAT_R8G8_UNORM; uvd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            if (FAILED(dev_->CreateRenderTargetView(nv12Pool_[slot].Get(), &yd, &nv12YRtv_[slot])) ||
                FAILED(dev_->CreateRenderTargetView(nv12Pool_[slot].Get(), &uvd, &nv12UvRtv_[slot]))) return false;
        }
        ID3D11ShaderResourceView* srvs[] = {activeSrv}; ID3D11SamplerState* samps[] = {samp_.Get()};
        ctx_->IASetInputLayout(nullptr); ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->RSSetState(rs_.Get()); ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
        ctx_->VSSetShader(vs_.Get(), nullptr, 0); ctx_->PSSetShaderResources(0, 1, srvs); ctx_->PSSetSamplers(0, 1, samps);
        ID3D11RenderTargetView* rtvY[] = {nv12YRtv_[slot].Get()}; D3D11_VIEWPORT vpY{0.f, 0.f, static_cast<float>(dstW), static_cast<float>(dstH), 0.f, 1.f};
        ctx_->OMSetRenderTargets(1, rtvY, nullptr); ctx_->RSSetViewports(1, &vpY); ctx_->PSSetShader(psY_.Get(), nullptr, 0); ctx_->Draw(3, 0);
        ID3D11RenderTargetView* rtvUv[] = {nv12UvRtv_[slot].Get()}; D3D11_VIEWPORT vpUv{0.f, 0.f, static_cast<float>(dstW / 2), static_cast<float>(dstH / 2), 0.f, 1.f};
        ctx_->OMSetRenderTargets(1, rtvUv, nullptr); ctx_->RSSetViewports(1, &vpUv); ctx_->PSSetShader(psUv_.Get(), nullptr, 0); ctx_->Draw(3, 0);
        ID3D11RenderTargetView* nullRtv[] = {nullptr}; ID3D11ShaderResourceView* nullSrv[] = {nullptr};
        ctx_->OMSetRenderTargets(1, nullRtv, nullptr); ctx_->PSSetShaderResources(0, 1, nullSrv);
    }

    outNearlyStatic = runIdleProbe ? updateMiniProbe(activeSrv) : false;
    outNv12Tex = nv12Pool_[slot].Get();
    return outNv12Tex != nullptr;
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

    ID3D11ShaderResourceView* activeSrv = bindSourceSrv(srcBgra, sd);
    if (!activeSrv) return false;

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
    if (prevSample_.size() == 256 && (diffSum / 256.0f) < 0.30f) outNearlyStatic = true;
    prevSample_.assign(curSample, curSample + 256);
    return true;
}

void GpuNv12Converter::shutdown() {
    vp_.Reset(); vpEnum_.Reset(); vidCtx_.Reset(); vidDev_.Reset();
    for (int i = 0; i < kGpuPoolSize; ++i) { nv12Vpov_[i].Reset(); nv12YRtv_[i].Reset(); nv12UvRtv_[i].Reset(); nv12Pool_[i].Reset(); }
    miniRtv_.Reset(); miniTex_.Reset(); miniStage_[0].Reset(); miniStage_[1].Reset();
    yRtv_.Reset(); uvRtv_.Reset(); yTex_.Reset(); uvTex_.Reset();
    for (int i = 0; i < 2; ++i) { yStage_[i].Reset(); uvStage_[i].Reset(); }
    directSrv_.Reset(); directTexPtr_ = nullptr;
    srcSrv_.Reset(); srcCopy_.Reset(); rs_.Reset(); samp_.Reset(); psUv_.Reset(); psY_.Reset(); vs_.Reset();
    prevSample_.clear(); dev_ = nullptr; ctx_ = nullptr;
    srcW_ = srcH_ = dstW_ = dstH_ = poolSrcW_ = poolSrcH_ = poolDstW_ = poolDstH_ = 0;
    stageIdx_ = poolIdx_ = miniIdx_ = miniTick_ = 0;
    hasStagedPrev_ = hasMiniPrev_ = lastMiniStatic_ = useVideoProc_ = false;
}

} // namespace snapback
