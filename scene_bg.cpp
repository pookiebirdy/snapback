// scene_bg.cpp — C++20, Windows 10/11 x64. Waitable DXGI flip-model swapchain + DComp rounded clip + device-lost tracking.
#include "scene_bg.hpp"

#include <algorithm>
#include <cmath>

namespace snapback {

bool SceneBg::init(HWND hwnd, uint32_t width, uint32_t height) {
    shutdown();
    hwnd_ = hwnd;
    width_ = std::max(1u, width);
    height_ = std::max(1u, height);

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                 levels, 2, D3D11_SDK_VERSION, &device_, nullptr, &ctx_))) {
        shutdown();
        return false;
    }

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDev;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
    if (FAILED(device_.As(&dxgiDev)) || FAILED(dxgiDev->GetAdapter(&adapter)) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) {
        shutdown();
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 sc{};
    sc.Width = width_;
    sc.Height = height_;
    sc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sc.SampleDesc.Count = 1;
    sc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sc.BufferCount = 3;
    sc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    sc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

    if (FAILED(factory->CreateSwapChainForComposition(dxgiDev.Get(), &sc, nullptr, &swapChain_))) {
        sc.Flags = 0;
        if (FAILED(factory->CreateSwapChainForComposition(dxgiDev.Get(), &sc, nullptr, &swapChain_))) {
            shutdown();
            return false;
        }
    } else {
        Microsoft::WRL::ComPtr<IDXGISwapChain2> sc2;
        if (SUCCEEDED(swapChain_.As(&sc2))) {
            sc2->SetMaximumFrameLatency(1);
            frameWaitable_ = sc2->GetFrameLatencyWaitableObject();
        }
    }

    if (FAILED(DCompositionCreateDevice(dxgiDev.Get(), IID_PPV_ARGS(&dcompDev_))) ||
        FAILED(dcompDev_->CreateTargetForHwnd(hwnd_, TRUE, &dcompTarget_)) ||
        FAILED(dcompDev_->CreateVisual(&dcompVisual_)) ||
        FAILED(dcompVisual_->SetContent(swapChain_.Get())) ||
        FAILED(dcompTarget_->SetRoot(dcompVisual_.Get()))) {
        shutdown();
        return false;
    }

    dcompDev_->CreateRectangleClip(&dcompClip_);
    applyCornerClip();
    if (FAILED(dcompDev_->Commit())) {
        shutdown();
        return false;
    }
    return true;
}

void SceneBg::applyCornerClip() {
    if (!dcompVisual_ || !dcompDev_) return;
    if (cornerRadiusPx_ > 0.5f && dcompClip_) {
        dcompClip_->SetLeft(0.0f);
        dcompClip_->SetTop(0.0f);
        dcompClip_->SetRight(static_cast<float>(width_));
        dcompClip_->SetBottom(static_cast<float>(height_));
        dcompClip_->SetTopLeftRadiusX(cornerRadiusPx_);
        dcompClip_->SetTopLeftRadiusY(cornerRadiusPx_);
        dcompClip_->SetTopRightRadiusX(cornerRadiusPx_);
        dcompClip_->SetTopRightRadiusY(cornerRadiusPx_);
        dcompClip_->SetBottomLeftRadiusX(cornerRadiusPx_);
        dcompClip_->SetBottomLeftRadiusY(cornerRadiusPx_);
        dcompClip_->SetBottomRightRadiusX(cornerRadiusPx_);
        dcompClip_->SetBottomRightRadiusY(cornerRadiusPx_);
        dcompVisual_->SetClip(dcompClip_.Get());
    } else {
        dcompVisual_->SetClip(nullptr);
    }
}

void SceneBg::setCornerRadius(float radiusPx) {
    const float clamped = std::max(0.0f, radiusPx);
    if (std::abs(clamped - cornerRadiusPx_) < 0.25f && (clamped > 0.5f) == (cornerRadiusPx_ > 0.5f)) return;
    cornerRadiusPx_ = clamped;
    applyCornerClip();
    if (dcompDev_) dcompDev_->Commit();
}

void SceneBg::resize(uint32_t width, uint32_t height) {
    if (!swapChain_ || width == 0 || height == 0 || (width == width_ && height == height_)) return;
    width_ = width;
    height_ = height;
    const UINT flags = frameWaitable_ ? DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT : 0u;
    const HRESULT hr = swapChain_->ResizeBuffers(0, width_, height_, DXGI_FORMAT_UNKNOWN, flags);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        deviceLost_ = true;
        return;
    }
    applyCornerClip();
    if (dcompDev_) dcompDev_->Commit();
}

void SceneBg::waitFrameReady(uint32_t timeoutMs) {
    if (frameWaitable_) WaitForSingleObject(frameWaitable_, timeoutMs);
}

bool SceneBg::present(bool vsync) {
    if (!swapChain_) return false;
    const HRESULT hr = swapChain_->Present(vsync ? 1u : 0u, 0u);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        deviceLost_ = true;
        occluded_ = false;
        return false;
    }
    occluded_ = (hr == DXGI_STATUS_OCCLUDED);
    return !occluded_ && SUCCEEDED(hr);
}

bool SceneBg::isOccluded() {
    if (!occluded_ || !swapChain_) return false;
    const HRESULT hr = swapChain_->Present(0u, DXGI_PRESENT_TEST);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        deviceLost_ = true;
        occluded_ = false;
        return false;
    }
    occluded_ = (hr == DXGI_STATUS_OCCLUDED);
    return occluded_;
}

void SceneBg::shutdown() {
    if (dcompTarget_) dcompTarget_->SetRoot(nullptr);
    if (dcompDev_) dcompDev_->Commit();
    if (frameWaitable_) {
        CloseHandle(frameWaitable_);
        frameWaitable_ = nullptr;
    }
    dcompClip_.Reset();
    dcompVisual_.Reset();
    dcompTarget_.Reset();
    dcompDev_.Reset();
    swapChain_.Reset();
    ctx_.Reset();
    device_.Reset();
    occluded_ = false;
    deviceLost_ = false;
}

} // namespace snapback
