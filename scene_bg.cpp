// scene_bg.cpp — C++20, Windows 10/11 x64. DirectComposition setup, HLSL compilation, backdrop pass, SDF flush.
#include "scene_bg.hpp"
#include "shaders_laser.hpp"
#include "shaders_ui.hpp"
#include "shaders_ui_controls.hpp"
#include "theme.hpp"

#include <d3dcompiler.h>

#include <algorithm>
#include <cstring>
#include <string>

namespace snapback {
namespace {

struct alignas(16) LaserCb { float timeRes[4]; float fxParams[4]; float pulseAcc[4]; };

Microsoft::WRL::ComPtr<ID3DBlob> compileHlsl(const char* src, const char* entry, const char* target) {
    Microsoft::WRL::ComPtr<ID3DBlob> code, err;
    const HRESULT hr = D3DCompile(src, std::strlen(src), nullptr, nullptr, nullptr,
                                  entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    return SUCCEEDED(hr) ? code : nullptr;
}

bool makeBlend(ID3D11Device* dev, BOOL en, D3D11_BLEND sb, D3D11_BLEND db, D3D11_BLEND sba, D3D11_BLEND dba, ID3D11BlendState** out) {
    D3D11_BLEND_DESC bd{}; auto& rt = bd.RenderTarget[0];
    rt.BlendEnable = en; rt.SrcBlend = sb; rt.DestBlend = db; rt.BlendOp = D3D11_BLEND_OP_ADD;
    rt.SrcBlendAlpha = sba; rt.DestBlendAlpha = dba; rt.BlendOpAlpha = D3D11_BLEND_OP_ADD; rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    return SUCCEEDED(dev->CreateBlendState(&bd, out));
}

} // namespace

bool SceneBg::init(HWND hwnd, uint32_t width, uint32_t height) {
    hwnd_ = hwnd; width_ = std::max(1u, width); height_ = std::max(1u, height);
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                 levels, 2, D3D11_SDK_VERSION, &device_, nullptr, &ctx_))) return false;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDev; Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
    if (FAILED(device_.As(&dxgiDev)) || FAILED(dxgiDev->GetAdapter(&adapter)) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) return false;

    DXGI_SWAP_CHAIN_DESC1 sc{};
    sc.Width = width_; sc.Height = height_; sc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sc.SampleDesc.Count = 1; sc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sc.BufferCount = 2; sc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD; sc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    if (FAILED(factory->CreateSwapChainForComposition(dxgiDev.Get(), &sc, nullptr, &swapChain_))) return false;
    if (FAILED(DCompositionCreateDevice(dxgiDev.Get(), IID_PPV_ARGS(&dcompDev_))) ||
        FAILED(dcompDev_->CreateTargetForHwnd(hwnd_, TRUE, &dcompTarget_)) ||
        FAILED(dcompDev_->CreateVisual(&dcompVisual_)) ||
        FAILED(dcompVisual_->SetContent(swapChain_.Get())) ||
        FAILED(dcompTarget_->SetRoot(dcompVisual_.Get())) || FAILED(dcompDev_->Commit())) return false;
    createTarget();
    return compileShaders();
}

void SceneBg::createTarget() {
    rtv_.Reset();
    Microsoft::WRL::ComPtr<ID3D11Texture2D> back;
    if (SUCCEEDED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&back)))) device_->CreateRenderTargetView(back.Get(), nullptr, &rtv_);
}

void SceneBg::resize(uint32_t width, uint32_t height) {
    if (!swapChain_ || width == 0 || height == 0 || (width == width_ && height == height_)) return;
    width_ = width; height_ = height;
    ctx_->OMSetRenderTargets(0, nullptr, nullptr); rtv_.Reset();
    swapChain_->ResizeBuffers(0, width_, height_, DXGI_FORMAT_UNKNOWN, 0);
    createTarget();
    if (dcompDev_) dcompDev_->Commit();
}

bool SceneBg::compileShaders() {
    auto vs = compileHlsl(shaders::kLaserHlsl, "vs_bg", "vs_5_0"), ps = compileHlsl(shaders::kLaserHlsl, "ps_laser_bg", "ps_5_0"), psc = compileHlsl(shaders::kLaserHlsl, "ps_corner", "ps_5_0");
    const std::string uiSrc = std::string(shaders::kUiSdfHeadHlsl) + shaders::kUiSdfBodyHlsl;
    auto uvs = compileHlsl(uiSrc.c_str(), "vs_ui", "vs_5_0"), ups = compileHlsl(uiSrc.c_str(), "ps_ui", "ps_5_0");
    if (!vs || !ps || !psc || !uvs || !ups) return false;
    device_->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vs_);
    device_->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &ps_);
    device_->CreatePixelShader(psc->GetBufferPointer(), psc->GetBufferSize(), nullptr, &psCorner_);
    device_->CreateVertexShader(uvs->GetBufferPointer(), uvs->GetBufferSize(), nullptr, &vsUi_);
    device_->CreatePixelShader(ups->GetBufferPointer(), ups->GetBufferSize(), nullptr, &psUi_);
    D3D11_BUFFER_DESC bd{sizeof(LaserCb), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    if (FAILED(device_->CreateBuffer(&bd, nullptr, &cb_))) return false;
    bd.ByteWidth = sizeof(UiSdfItem) * 64;
    if (FAILED(device_->CreateBuffer(&bd, nullptr, &cbUi_))) return false;
    D3D11_RASTERIZER_DESC rd{D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, 0, 0.f, 0.f, TRUE, FALSE, FALSE, FALSE};
    device_->CreateRasterizerState(&rd, &rs_);
    return makeBlend(device_.Get(), FALSE, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, &bsOpaque_) &&
           makeBlend(device_.Get(), TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, &bsAlpha_) &&
           makeBlend(device_.Get(), TRUE, D3D11_BLEND_ZERO, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_ZERO, D3D11_BLEND_SRC_ALPHA, &bsMask_);
}

void SceneBg::bindPass(ID3D11BlendState* bs) {
    ID3D11RenderTargetView* rtvs[] = {rtv_.Get()};
    ctx_->OMSetRenderTargets(1, rtvs, nullptr);
    const D3D11_VIEWPORT vp{0.f, 0.f, static_cast<float>(width_), static_cast<float>(height_), 0.f, 1.f};
    ctx_->RSSetViewports(1, &vp); ctx_->RSSetState(rs_.Get()); ctx_->OMSetBlendState(bs, nullptr, 0xFFFFFFFFu);
    ctx_->IASetInputLayout(nullptr); ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

void SceneBg::renderBackdrop(const StyleConfig& style, float timeSec, float parX, float parY, float clipPulse) {
    sdfQueue_.clear();
    if (!ctx_ || !rtv_) return;
    bindPass(bsOpaque_.Get());
    const Rgba ac = theme::resolveAccent(style);
    const LaserCb cb{{timeSec, static_cast<float>(width_) / std::max(1u, height_), parX * style.parallaxStrength, parY * style.parallaxStrength},
                     {style.laserIntensity, style.staticAmount, style.bloomIntensity, 0.f},
                     {ac.r, ac.g, ac.b, clipPulse}};
    ctx_->UpdateSubresource(cb_.Get(), 0, nullptr, &cb, 0, 0);
    ctx_->VSSetShader(vs_.Get(), nullptr, 0); ctx_->PSSetShader(ps_.Get(), nullptr, 0);
    ctx_->PSSetConstantBuffers(0, 1, cb_.GetAddressOf());
    ctx_->Draw(3, 0);
}

void SceneBg::queueSdf(const UiSdfItem& item) { if (sdfQueue_.size() < 64) sdfQueue_.push_back(item); }

void SceneBg::flushUiSdf() {
    if (sdfQueue_.empty() || !ctx_ || !rtv_) return;
    bindPass(bsAlpha_.Get());
    UiSdfItem buf[64]{};
    std::memcpy(buf, sdfQueue_.data(), sdfQueue_.size() * sizeof(UiSdfItem));
    ctx_->UpdateSubresource(cbUi_.Get(), 0, nullptr, buf, 0, 0);
    ctx_->VSSetShader(vsUi_.Get(), nullptr, 0); ctx_->PSSetShader(psUi_.Get(), nullptr, 0);
    ctx_->VSSetConstantBuffers(0, 1, cbUi_.GetAddressOf()); ctx_->PSSetConstantBuffers(0, 1, cbUi_.GetAddressOf());
    ctx_->Draw(static_cast<UINT>(sdfQueue_.size() * 6), 0);
    sdfQueue_.clear();
}

void SceneBg::endFrame(bool vsync, float cornerRadius) {
    if (ctx_ && rtv_ && psCorner_) {
        bindPass(bsMask_.Get());
        const LaserCb cb{{static_cast<float>(width_), static_cast<float>(height_), cornerRadius, 0.f}, {0, 0, 0, 0}, {0, 0, 0, 0}};
        ctx_->UpdateSubresource(cb_.Get(), 0, nullptr, &cb, 0, 0);
        ctx_->VSSetShader(vs_.Get(), nullptr, 0); ctx_->PSSetShader(psCorner_.Get(), nullptr, 0);
        ctx_->PSSetConstantBuffers(0, 1, cb_.GetAddressOf()); ctx_->Draw(3, 0);
    }
    if (swapChain_) swapChain_->Present(vsync ? 1u : 0u, 0u);
}

void SceneBg::shutdown() {
    if (dcompTarget_) dcompTarget_->SetRoot(nullptr);
    if (dcompDev_) dcompDev_->Commit();
    dcompVisual_.Reset(); dcompTarget_.Reset(); dcompDev_.Reset(); rtv_.Reset(); cb_.Reset(); cbUi_.Reset();
    vs_.Reset(); ps_.Reset(); psCorner_.Reset(); vsUi_.Reset(); psUi_.Reset();
    rs_.Reset(); bsOpaque_.Reset(); bsAlpha_.Reset(); bsMask_.Reset(); swapChain_.Reset(); ctx_.Reset(); device_.Reset();
}

} // namespace snapback
