// scene_bg.hpp — C++20, Windows 10/11 x64. Waitable DXGI flip-model + DirectComposition rounded-clip host.
#pragma once

#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_3.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstdint>

namespace snapback {

class SceneBg {
public:
    bool init(HWND hwnd, uint32_t width, uint32_t height);
    void resize(uint32_t width, uint32_t height);
    void setCornerRadius(float radiusPx);
    void waitFrameReady(uint32_t timeoutMs = 16);
    bool present(bool vsync);
    bool isOccluded();
    bool deviceLost() const { return deviceLost_; }
    void shutdown();

    ID3D11Device* device() const { return device_.Get(); }
    IDXGISwapChain1* swapChain() const { return swapChain_.Get(); }
    HANDLE frameWaitable() const { return frameWaitable_; }
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }

private:
    void applyCornerClip();

    HWND hwnd_ = nullptr;
    uint32_t width_ = 1, height_ = 1;
    float cornerRadiusPx_ = 14.0f;
    bool occluded_ = false;
    bool deviceLost_ = false;
    HANDLE frameWaitable_ = nullptr;

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx_;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain_;
    Microsoft::WRL::ComPtr<IDCompositionDevice> dcompDev_;
    Microsoft::WRL::ComPtr<IDCompositionTarget> dcompTarget_;
    Microsoft::WRL::ComPtr<IDCompositionVisual> dcompVisual_;
    Microsoft::WRL::ComPtr<IDCompositionRectangleClip> dcompClip_;
};

} // namespace snapback
