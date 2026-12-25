// wgc_capture.cpp — C++20, Windows 10/11 x64. Win11 borderless WGC or strict Win10 DXGI Desktop Duplication.
#include "wgc_capture.hpp"
#include "dxgi_dup.hpp"

#include <unknwn.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Security.Authorization.AppCapabilityAccess.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

namespace snapback {
namespace wgc = winrt::Windows::Graphics::Capture;
namespace wgdx = winrt::Windows::Graphics::DirectX;
namespace {

bool canBorderlessWgc() {
    static const bool kCached = []() {
        using winrt::Windows::Foundation::Metadata::ApiInformation;
        if (!ApiInformation::IsPropertyPresent(L"Windows.Graphics.Capture.GraphicsCaptureSession", L"IsBorderRequired")) return false;
        if (!ApiInformation::IsTypePresent(L"Windows.Graphics.Capture.GraphicsCaptureAccess")) return true;
        try {
            auto st = wgc::GraphicsCaptureAccess::RequestAccessAsync(wgc::GraphicsCaptureAccessKind::Borderless).get();
            return st == winrt::Windows::Security::Authorization::AppCapabilityAccess::AppCapabilityAccessStatus::Allowed;
        } catch (...) { return false; }
    }();
    return kCached;
}

} // namespace

struct WgcCapturer::Impl {
    bool useDxgi = false;
    DxgiDupCapturer dxgi{};
    wgdx::Direct3D11::IDirect3DDevice dev{nullptr};
    wgc::GraphicsCaptureItem item{nullptr};
    wgc::Direct3D11CaptureFramePool pool{nullptr};
    wgc::GraphicsCaptureSession session{nullptr};
    winrt::event_token closedTok{};
    winrt::Windows::Graphics::SizeInt32 lastSize{};
};

WgcCapturer::WgcCapturer() : impl_(std::make_unique<Impl>()) {}
WgcCapturer::~WgcCapturer() { stop(); }

bool WgcCapturer::start(ID3D11Device* d3dDev, HWND targetHwnd, bool captureCursor, bool hideBorder) {
    stop();
    if (!d3dDev || !IsWindow(targetHwnd)) return false;
    const bool borderlessOk = canBorderlessWgc();
    if (hideBorder && !borderlessOk) {
        if (!impl_->dxgi.start(d3dDev, targetHwnd)) return false;
        impl_->useDxgi = true; hwnd_ = targetHwnd; return true;
    }
    try {
        Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDev; if (FAILED(d3dDev->QueryInterface(IID_PPV_ARGS(&dxgiDev)))) return false;
        winrt::com_ptr<IInspectable> insp; if (FAILED(CreateDirect3D11DeviceFromDXGIDevice(dxgiDev.Get(), insp.put()))) return false;
        impl_->dev = insp.as<wgdx::Direct3D11::IDirect3DDevice>();
        auto interop = winrt::get_activation_factory<wgc::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        if (FAILED(interop->CreateForWindow(targetHwnd, winrt::guid_of<wgc::GraphicsCaptureItem>(), winrt::put_abi(impl_->item))) || !impl_->item) { stop(); return false; }
        impl_->lastSize = impl_->item.Size();
        if (impl_->lastSize.Width <= 0 || impl_->lastSize.Height <= 0) { stop(); return false; }
        closed_.store(false);
        impl_->closedTok = impl_->item.Closed([this](auto&&, auto&&) { closed_.store(true); });
        impl_->pool = wgc::Direct3D11CaptureFramePool::CreateFreeThreaded(impl_->dev, wgdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, impl_->lastSize);
        impl_->session = impl_->pool.CreateCaptureSession(impl_->item);
        using winrt::Windows::Foundation::Metadata::ApiInformation;
        if (ApiInformation::IsPropertyPresent(L"Windows.Graphics.Capture.GraphicsCaptureSession", L"IsCursorCaptureEnabled")) impl_->session.IsCursorCaptureEnabled(captureCursor);
        if (hideBorder && borderlessOk) impl_->session.IsBorderRequired(false);
        impl_->session.StartCapture(); hwnd_ = targetHwnd; return true;
    } catch (...) { stop(); return false; }
}

bool WgcCapturer::pollLatestFrame(Microsoft::WRL::ComPtr<ID3D11Texture2D>& outTex, uint32_t& outW, uint32_t& outH) {
    if (impl_->useDxgi) return impl_->dxgi.pollLatestFrame(outTex, outW, outH);
    if (!impl_->pool || closed_.load() || !IsWindow(hwnd_)) return false;
    try {
        wgc::Direct3D11CaptureFrame frame{nullptr};
        while (auto next = impl_->pool.TryGetNextFrame()) frame = std::move(next);
        if (!frame) return false;
        const auto sz = frame.ContentSize();
        if (sz.Width > 0 && sz.Height > 0 && (sz.Width != impl_->lastSize.Width || sz.Height != impl_->lastSize.Height)) {
            impl_->lastSize = sz; impl_->pool.Recreate(impl_->dev, wgdx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, sz);
        }
        auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        if (FAILED(access->GetInterface(IID_PPV_ARGS(&outTex))) || !outTex) return false;
        outW = static_cast<uint32_t>(std::max(1, sz.Width)); outH = static_cast<uint32_t>(std::max(1, sz.Height)); return true;
    } catch (...) { return false; }
}

bool WgcCapturer::switchToDxgiFallback(ID3D11Device* d3dDev, HWND targetHwnd) {
    if (!d3dDev || !IsWindow(targetHwnd)) return false;
    stop();
    if (!impl_->dxgi.start(d3dDev, targetHwnd)) return false;
    impl_->useDxgi = true;
    hwnd_ = targetHwnd;
    return true;
}

bool WgcCapturer::isAlive() const { return impl_->useDxgi ? impl_->dxgi.isAlive() : (impl_->session != nullptr && !closed_.load() && IsWindow(hwnd_)); }
bool WgcCapturer::isOccluded() const { return impl_->useDxgi && impl_->dxgi.isOccluded(); }
bool WgcCapturer::usingDxgi() const { return impl_->useDxgi; }

void WgcCapturer::stop() {
    impl_->dxgi.stop(); impl_->useDxgi = false;
    try {
        if (impl_->item && impl_->closedTok.value != 0) impl_->item.Closed(impl_->closedTok);
        if (impl_->session) impl_->session.Close();
        if (impl_->pool) impl_->pool.Close();
    } catch (...) {}
    impl_->closedTok = {}; impl_->session = nullptr; impl_->pool = nullptr; impl_->item = nullptr; impl_->dev = nullptr;
    hwnd_ = nullptr; closed_.store(false);
}

} // namespace snapback
