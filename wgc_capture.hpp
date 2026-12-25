// wgc_capture.hpp — C++20, Windows 10/11 x64. Unified WGC / borderless DXGI window frame grabber.
#pragma once

#include <d3d11.h>
#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <memory>

namespace snapback {

class WgcCapturer {
public:
    WgcCapturer();
    ~WgcCapturer();

    bool start(ID3D11Device* d3dDev, HWND targetHwnd, bool captureCursor, bool hideBorder);
    bool switchToDxgiFallback(ID3D11Device* d3dDev, HWND targetHwnd);
    bool pollLatestFrame(Microsoft::WRL::ComPtr<ID3D11Texture2D>& outTex, uint32_t& outW, uint32_t& outH);
    void stop();
    bool isAlive() const;
    bool isOccluded() const;
    bool usingDxgi() const;
    HWND targetHwnd() const { return hwnd_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    HWND hwnd_ = nullptr;
    std::atomic<bool> closed_{false};
};

} // namespace snapback
