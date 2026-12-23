// scene_bg.hpp — C++20, Windows 10/11 x64. D3D11 + DirectComposition swapchain and SDF batch compositor.
#pragma once

#include "app_state.hpp"

#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <cstdint>
#include <vector>

namespace snapback {

struct UiSdfItem {
    float rect[4];
    float params[4];
    float color[4];
    float extra[4];
};

class SceneBg {
public:
    bool init(HWND hwnd, uint32_t width, uint32_t height);
    void resize(uint32_t width, uint32_t height);
    void shutdown();

    void renderBackdrop(const StyleConfig& style, float timeSec, float parX, float parY, float clipPulse);
    void queueSdf(const UiSdfItem& item);
    void flushUiSdf();
    void endFrame(bool vsync = true, float cornerRadius = 14.0f);

    ID3D11Device* device() const { return device_.Get(); }
    IDXGISwapChain1* swapChain() const { return swapChain_.Get(); }
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }

private:
    bool compileShaders();
    void createTarget();
    void bindPass(ID3D11BlendState* bs);

    HWND hwnd_ = nullptr;
    uint32_t width_ = 920, height_ = 580;

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx_;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs_, vsUi_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ps_, psUi_, psCorner_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> cb_, cbUi_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rs_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> bsOpaque_, bsAlpha_, bsMask_;
    Microsoft::WRL::ComPtr<IDCompositionDevice> dcompDev_;
    Microsoft::WRL::ComPtr<IDCompositionTarget> dcompTarget_;
    Microsoft::WRL::ComPtr<IDCompositionVisual> dcompVisual_;
    std::vector<UiSdfItem> sdfQueue_;
};

} // namespace snapback
