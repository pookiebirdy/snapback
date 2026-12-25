// gpu_nv12.hpp — C++20, Windows 10/11 x64. Zero-copy GPU NV12 (VideoProcessor + RTV pool) & staging fallback.
#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <vector>

namespace snapback {

class GpuNv12Converter {
public:
    static constexpr int kGpuPoolSize = 4;

    bool init(ID3D11Device* device, ID3D11DeviceContext* ctx);
    // True zero-copy path: converts srcBgra -> GPU DXGI_FORMAT_NV12 pool texture in VRAM (no full-frame PCIe readback).
    bool convertToGpuNv12(ID3D11Texture2D* srcBgra, uint32_t dstW, uint32_t dstH,
                          ID3D11Texture2D*& outNv12Tex, bool& outNearlyStatic, bool runIdleProbe = false);
    // Double-buffered staging fallback for software or non-DXGI encoders.
    bool convert(ID3D11Texture2D* srcBgra, uint32_t dstW, uint32_t dstH,
                 std::vector<uint8_t>& outNv12, bool& outNearlyStatic);
    void shutdown();

private:
    bool ensureSrcCopy(uint32_t w, uint32_t h, DXGI_FORMAT fmt);
    bool ensureDstTargets(uint32_t w, uint32_t h);
    bool ensureGpuNv12Pool(uint32_t srcW, uint32_t srcH, uint32_t dstW, uint32_t dstH);
    bool ensureMiniProbe();
    bool updateMiniProbe(ID3D11ShaderResourceView* activeSrv);
    ID3D11ShaderResourceView* bindSourceSrv(ID3D11Texture2D* srcBgra, const D3D11_TEXTURE2D_DESC& sd);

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

    // Zero-copy VRAM NV12 pool (VideoProcessor hardware path with dual-plane NV12 RTV fallback)
    Microsoft::WRL::ComPtr<ID3D11VideoDevice> vidDev_;
    Microsoft::WRL::ComPtr<ID3D11VideoContext> vidCtx_;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorEnumerator> vpEnum_;
    Microsoft::WRL::ComPtr<ID3D11VideoProcessor> vp_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> nv12Pool_[kGpuPoolSize];
    Microsoft::WRL::ComPtr<ID3D11VideoProcessorOutputView> nv12Vpov_[kGpuPoolSize];
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> nv12YRtv_[kGpuPoolSize], nv12UvRtv_[kGpuPoolSize];
    uint32_t poolSrcW_ = 0, poolSrcH_ = 0, poolDstW_ = 0, poolDstH_ = 0;
    int poolIdx_ = 0;
    bool useVideoProc_ = false;

    // 16x16 (256-byte) luma probe for zero-copy idle-frame skip detection
    Microsoft::WRL::ComPtr<ID3D11Texture2D> miniTex_, miniStage_[2];
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> miniRtv_;
    int miniIdx_ = 0, miniTick_ = 0;
    bool hasMiniPrev_ = false, lastMiniStatic_ = false;

    uint32_t srcW_ = 0, srcH_ = 0, dstW_ = 0, dstH_ = 0;
    int stageIdx_ = 0;
    bool hasStagedPrev_ = false;
    DXGI_FORMAT srcFmt_ = DXGI_FORMAT_UNKNOWN;
    std::vector<uint8_t> prevSample_;
};

} // namespace snapback
