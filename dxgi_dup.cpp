// dxgi_dup.cpp — C++20, Windows 10/11 x64. Borderless GPU Desktop Duplication crop (zero yellow border).
#include "dxgi_dup.hpp"

#include <dwmapi.h>
#include <algorithm>

namespace snapback {
namespace {

bool queryWindowCropBox(HWND hwnd, const RECT& monRect, LONG& outX, LONG& outY, uint32_t& outW, uint32_t& outH, RECT& outScreen) {
    RECT wr{};
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &wr, sizeof(wr))) && !GetWindowRect(hwnd, &wr)) return false;
    const LONG deskW = monRect.right - monRect.left, deskH = monRect.bottom - monRect.top;
    const LONG sx = std::clamp(wr.left - monRect.left, 0L, deskW), sy = std::clamp(wr.top - monRect.top, 0L, deskH);
    const LONG ex = std::clamp(wr.right - monRect.left, 0L, deskW), ey = std::clamp(wr.bottom - monRect.top, 0L, deskH);
    if (ex - sx < 16 || ey - sy < 16) return false;
    outX = sx; outY = sy; outW = static_cast<uint32_t>(ex - sx); outH = static_cast<uint32_t>(ey - sy);
    outScreen = {monRect.left + sx, monRect.top + sy, monRect.left + ex, monRect.top + ey};
    return true;
}

bool isWindowOccluded(HWND target, const RECT& cropScreen) {
    DWORD targetPid = 0;
    GetWindowThreadProcessId(target, &targetPid);
    int steps = 0;
    for (HWND w = GetWindow(target, GW_HWNDPREV); w && steps < 512; w = GetWindow(w, GW_HWNDPREV), ++steps) {
        if (!IsWindowVisible(w) || IsIconic(w)) continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid == 0 || pid == targetPid) continue;
        BOOL cloaked = FALSE;
        if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) continue;
        const LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
        if ((ex & (WS_EX_LAYERED | WS_EX_TRANSPARENT)) == (WS_EX_LAYERED | WS_EX_TRANSPARENT)) continue;
        if (ex & WS_EX_LAYERED) {
            BYTE alpha = 255; DWORD flags = 0;
            if (GetLayeredWindowAttributes(w, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha == 0) continue;
        }
        RECT wr{};
        if (FAILED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &wr, sizeof(wr))) && !GetWindowRect(w, &wr)) continue;
        RECT inter{};
        if (IntersectRect(&inter, &cropScreen, &wr) && (inter.right - inter.left) > 8 && (inter.bottom - inter.top) > 8) return true;
    }
    return false;
}

} // namespace

bool DxgiDupCapturer::start(ID3D11Device* d3dDev, HWND targetHwnd) {
    stop();
    if (!d3dDev || !IsWindow(targetHwnd)) return false;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    dev_ = d3dDev; dev_->GetImmediateContext(&ctx_);
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDev; Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dev_.As(&dxgiDev)) || FAILED(dxgiDev->GetAdapter(&adapter))) { stop(); return false; }

    HMONITOR targetMon = MonitorFromWindow(targetHwnd, MONITOR_DEFAULTTONEAREST);
    Microsoft::WRL::ComPtr<IDXGIOutput> chosenOut;
    for (UINT i = 0;; ++i) {
        Microsoft::WRL::ComPtr<IDXGIOutput> out;
        if (adapter->EnumOutputs(i, &out) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_OUTPUT_DESC od{};
        if (SUCCEEDED(out->GetDesc(&od))) {
            if (!chosenOut) { chosenOut = out; monRect_ = od.DesktopCoordinates; }
            if (od.Monitor == targetMon) { chosenOut = out; monRect_ = od.DesktopCoordinates; break; }
        }
    }
    Microsoft::WRL::ComPtr<IDXGIOutput1> out1;
    if (!chosenOut || FAILED(chosenOut.As(&out1)) || FAILED(out1->DuplicateOutput(dev_.Get(), &dup_)) || !dup_) { stop(); return false; }
    hwnd_ = targetHwnd; accessLost_ = false;
    return true;
}

bool DxgiDupCapturer::pollLatestFrame(Microsoft::WRL::ComPtr<ID3D11Texture2D>& outTex, uint32_t& outW, uint32_t& outH) {
    if (!dup_ || !ctx_ || !IsWindow(hwnd_) || IsIconic(hwnd_)) { occluded_ = IsIconic(hwnd_) != 0; return false; }
    LONG sx = 0, sy = 0; uint32_t cw = 0, ch = 0; RECT cropScreen{};
    const bool validBox = queryWindowCropBox(hwnd_, monRect_, sx, sy, cw, ch, cropScreen);
    if (!validBox) { occluded_ = false; return false; }
    const ULONGLONG nowMs = GetTickCount64();
    if (nowMs - lastOccCheckMs_ >= 250ULL || lastOccCheckMs_ == 0ULL) {
        lastOccCheckMs_ = nowMs;
        occluded_ = isWindowOccluded(hwnd_, cropScreen);
    }
    if (occluded_) return false;
    Microsoft::WRL::ComPtr<IDXGIResource> res; DXGI_OUTDUPL_FRAME_INFO fi{};
    const HRESULT hr = dup_->AcquireNextFrame(cropTex_ ? 0u : 32u, &fi, &res);
    if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_INVALID_CALL) { accessLost_ = true; return false; }
    if (FAILED(hr) || !res) return false;
    if (fi.LastPresentTime.QuadPart == 0 && cropTex_) { dup_->ReleaseFrame(); return false; }
    Microsoft::WRL::ComPtr<ID3D11Texture2D> deskTex;
    if (SUCCEEDED(res.As(&deskTex))) {
        D3D11_TEXTURE2D_DESC dd{}; deskTex->GetDesc(&dd);
        if (static_cast<uint32_t>(sx) < dd.Width && static_cast<uint32_t>(sy) < dd.Height) {
            cw = std::min(cw, dd.Width - static_cast<uint32_t>(sx)); ch = std::min(ch, dd.Height - static_cast<uint32_t>(sy));
            if (cw >= 16 && ch >= 16) {
                if (!cropTex_ || cropW_ != cw || cropH_ != ch) {
                    cropTex_.Reset(); cropW_ = cw; cropH_ = ch;
                    D3D11_TEXTURE2D_DESC td{cw, ch, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0, 0};
                    dev_->CreateTexture2D(&td, nullptr, &cropTex_);
                }
                if (cropTex_) {
                    const D3D11_BOX box{static_cast<UINT>(sx), static_cast<UINT>(sy), 0, static_cast<UINT>(sx) + cw, static_cast<UINT>(sy) + ch, 1};
                    ctx_->CopySubresourceRegion(cropTex_.Get(), 0, 0, 0, 0, deskTex.Get(), 0, &box);
                    outTex = cropTex_; outW = cw; outH = ch;
                }
            }
        }
    }
    dup_->ReleaseFrame();
    return outTex != nullptr;
}

bool DxgiDupCapturer::isAlive() const { return dup_ != nullptr && !accessLost_ && IsWindow(hwnd_); }
void DxgiDupCapturer::stop() { cropTex_.Reset(); dup_.Reset(); ctx_.Reset(); dev_.Reset(); hwnd_ = nullptr; cropW_ = cropH_ = 0; accessLost_ = occluded_ = false; lastOccCheckMs_ = 0; }

} // namespace snapback
