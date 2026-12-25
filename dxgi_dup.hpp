// dxgi_dup.hpp — C++20, Windows 10/11 x64. Borderless GPU DXGI Desktop Duplication window-crop capturer.
#pragma once

#include <d3d11.h>
#include <dxgi1_2.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstdint>

namespace snapback {

class DxgiDupCapturer {
public:
    bool start(ID3D11Device* d3dDev, HWND targetHwnd);
    bool pollLatestFrame(Microsoft::WRL::ComPtr<ID3D11Texture2D>& outTex, uint32_t& outW, uint32_t& outH);
    bool isAlive() const;
    bool isOccluded() const { return occluded_; }
    void stop();

private:
    Microsoft::WRL::ComPtr<ID3D11Device> dev_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx_;
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication> dup_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> cropTex_;
    RECT monRect_{};
    HWND hwnd_ = nullptr;
    uint32_t cropW_ = 0, cropH_ = 0;
    bool accessLost_ = false;
    bool occluded_ = false;
    ULONGLONG lastOccCheckMs_ = 0;
};

} // namespace snapback
