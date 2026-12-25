// icon_cache.cpp — C++20, Windows Direct2D/Win32. Off-thread HICON -> 32x32 BGRA extraction; zero UI stalls.
#include "icon_cache.hpp"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cstring>

namespace snapback {
namespace {

constexpr int kIconSz = 32;

HICON fetchIconHandle(uint64_t hwndVal, const std::wstring& exePath, bool& outOwned) {
    outOwned = false;
    HWND hwnd = reinterpret_cast<HWND>(hwndVal);
    if (hwnd && IsWindow(hwnd)) {
        DWORD_PTR res = 0;
        for (WPARAM kind : {static_cast<WPARAM>(ICON_BIG), static_cast<WPARAM>(ICON_SMALL2), static_cast<WPARAM>(ICON_SMALL)}) {
            res = 0;
            if (SendMessageTimeoutW(hwnd, WM_GETICON, kind, 0, SMTO_ABORTIFHUNG, 25, &res) && res != 0)
                return reinterpret_cast<HICON>(res);
        }
        if (ULONG_PTR c = GetClassLongPtrW(hwnd, GCLP_HICON); c != 0) return reinterpret_cast<HICON>(c);
        if (ULONG_PTR c = GetClassLongPtrW(hwnd, GCLP_HICONSM); c != 0) return reinterpret_cast<HICON>(c);
    }
    if (!exePath.empty()) {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(exePath.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon) {
            outOwned = true;
            return sfi.hIcon;
        }
    }
    return nullptr;
}

std::vector<uint8_t> hiconToPremulBgra(HICON ico) {
    if (!ico) return {};
    HDC scr = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(scr);
    if (!mem) { if (scr) ReleaseDC(nullptr, scr); return {}; }

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = kIconSz;
    bi.bmiHeader.biHeight = -kIconSz;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        DeleteDC(mem);
        if (scr) ReleaseDC(nullptr, scr);
        return {};
    }

    std::memset(bits, 0, kIconSz * kIconSz * 4);
    HGDIOBJ old = SelectObject(mem, dib);
    DrawIconEx(mem, 0, 0, ico, kIconSz, kIconSz, 0, nullptr, DI_NORMAL);
    SelectObject(mem, old);

    std::vector<uint8_t> px(kIconSz * kIconSz * 4);
    std::memcpy(px.data(), bits, px.size());

    bool anyAlpha = false;
    for (size_t i = 3; i < px.size(); i += 4) if (px[i] != 0) { anyAlpha = true; break; }
    if (!anyAlpha) {
        std::memset(bits, 0xFF, kIconSz * kIconSz * 4);
        old = SelectObject(mem, dib);
        DrawIconEx(mem, 0, 0, ico, kIconSz, kIconSz, 0, nullptr, DI_MASK);
        SelectObject(mem, old);
        const auto* mask = static_cast<const uint8_t*>(bits);
        for (size_t i = 0; i < px.size(); i += 4) {
            const uint8_t a = (mask[i] < 128) ? 255 : 0;
            px[i + 3] = a;
            if (a == 0) px[i] = px[i + 1] = px[i + 2] = 0;
        }
    } else {
        for (size_t i = 0; i < px.size(); i += 4) {
            const uint32_t a = px[i + 3];
            px[i] = static_cast<uint8_t>((px[i] * a) / 255);
            px[i + 1] = static_cast<uint8_t>((px[i + 1] * a) / 255);
            px[i + 2] = static_cast<uint8_t>((px[i + 2] * a) / 255);
        }
    }

    DeleteObject(dib);
    DeleteDC(mem);
    if (scr) ReleaseDC(nullptr, scr);
    return px;
}

} // namespace

IconCache::IconCache() { worker_ = std::thread(&IconCache::workerMain, this); }
IconCache::~IconCache() {
    stop_.store(true);
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
}

void IconCache::clear() {
    gpuCache_.clear();
    std::lock_guard<std::mutex> lk(mtx_);
    reqQueue_.clear();
    queued_.clear();
    cpuCache_.clear();
}

void IconCache::workerMain() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    while (!stop_.load()) {
        Req req{};
        {
            std::unique_lock<std::mutex> lk(mtx_);
            cv_.wait(lk, [&]() { return stop_.load() || !reqQueue_.empty(); });
            if (stop_.load()) break;
            req = std::move(reqQueue_.front());
            reqQueue_.pop_front();
        }
        bool owned = false;
        HICON ico = fetchIconHandle(req.hwndValue, req.exePath, owned);
        std::vector<uint8_t> px = hiconToPremulBgra(ico);
        if (owned && ico) DestroyIcon(ico);
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (cpuCache_.size() >= 64) cpuCache_.clear();
            cpuCache_[req.key] = std::move(px);
            queued_.erase(req.key);
        }
        readyDirty_.store(true, std::memory_order_relaxed);
    }
    CoUninitialize();
}

ID2D1Bitmap1* IconCache::getForWindow(ID2D1DeviceContext* dc, const WindowEntry& win) {
    if (!dc) return nullptr;
    const std::wstring key = win.exePath.empty() ? (win.exeName + L"#" + std::to_wstring(win.hwndValue)) : win.exePath;
    if (auto it = gpuCache_.find(key); it != gpuCache_.end()) return it->second.Get();

    std::vector<uint8_t> pixels;
    bool haveCpu = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (auto cit = cpuCache_.find(key); cit != cpuCache_.end()) {
            haveCpu = true;
            pixels = cit->second;
        } else if (queued_.insert(key).second) {
            reqQueue_.push_back({key, win.exePath, win.hwndValue});
            cv_.notify_one();
        }
    }
    if (!haveCpu) return nullptr;
    if (pixels.size() != kIconSz * kIconSz * 4) { gpuCache_[key] = nullptr; return nullptr; }
    if (uploadsThisFrame_ >= 4) return nullptr;
    ++uploadsThisFrame_;

    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bmp;
    const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    dc->CreateBitmap(D2D1::SizeU(kIconSz, kIconSz), pixels.data(), kIconSz * 4, &bp, &bmp);
    if (gpuCache_.size() >= 64) gpuCache_.clear();
    gpuCache_[key] = bmp;
    return bmp.Get();
}

} // namespace snapback
