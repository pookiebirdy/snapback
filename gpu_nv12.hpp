// gpu_nv12.hpp — C++20, Windows 10/11 x64. Double-buffered non-blocking GPU BGRA-to-NV12 scaler.
#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <vector>

namespace snapback {

class GpuNv12Converter {
public:
    bool init(ID3D11Device* device, ID3D11DeviceContext* ctx);
    bool convert(ID3D11Texture2D* srcBgra, uint32_t dstW, uint32_t dstH,
                 std::vector<uint8_t>& outNv12, bool& outNearlyStatic);
    void shutdown();

private:
    bool ensureSrcCopy(uint32_t w, uint32_t h, DXGI_FORMAT fmt);
    bool ensureDstTargets(uint32_t w, uint32_t h);

    ID3D11Device* dev_ = nullptr;
    ID3D11DeviceContext* ctx_ = nullptr;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> psY_, psUv_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> samp_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rs_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> srcCopy_, yTex_, uvTex_, yStage_[2], uvStage_[2];
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srcSrv_, directSrv_;
    ID3D11Texture2D* directTexPtr_ = nullptr;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> yRtv_, uvRtv_;
    uint32_t srcW_ = 0, srcH_ = 0, dstW_ = 0, dstH_ = 0;
    int stageIdx_ = 0;
    bool hasStagedPrev_ = false;
    DXGI_FORMAT srcFmt_ = DXGI_FORMAT_UNKNOWN;
    std::vector<uint8_t> prevSample_;
};

} // namespace snapback
