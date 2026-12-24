// icon_cache.cpp — C++20, Windows Direct2D/Win32. Extracts HICON from HWND or EXE into premultiplied 32x32 D2D bitmaps.
#include "icon_cache.hpp"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace snapback {
namespace {

HICON fetchIconHandle(const WindowEntry& win, bool& outOwned) {
    outOwned = false;
    HWND hwnd = reinterpret_cast<HWND>(win.hwndValue);
    if (hwnd && IsWindow(hwnd)) {
        DWORD_PTR res = 0;
        for (WPARAM kind : {static_cast<WPARAM>(ICON_BIG), static_cast<WPARAM>(ICON_SMALL2), static_cast<WPARAM>(ICON_SMALL)}) {
            res = 0;
            if (SendMessageTimeoutW(hwnd, WM_GETICON, kind, 0, SMTO_ABORTIFHUNG, 30, &res) && res != 0) {
                return reinterpret_cast<HICON>(res);
            }
        }
        if (ULONG_PTR c = GetClassLongPtrW(hwnd, GCLP_HICON); c != 0) return reinterpret_cast<HICON>(c);
        if (ULONG_PTR c = GetClassLongPtrW(hwnd, GCLP_HICONSM); c != 0) return reinterpret_cast<HICON>(c);
    }
    if (!win.exePath.empty()) {
        SHFILEINFOW sfi{};
        if (SHGetFileInfoW(win.exePath.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon) {
            outOwned = true;
            return sfi.hIcon;
        }
    }
    return nullptr;
}

Microsoft::WRL::ComPtr<ID2D1Bitmap1> hiconToD2D(ID2D1DeviceContext* dc, HICON ico) {
    if (!dc || !ico) return nullptr;
    constexpr int kSz = 32;
    HDC scr = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(scr);
    if (!mem) { if (scr) ReleaseDC(nullptr, scr); return nullptr; }

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = kSz;
    bi.bmiHeader.biHeight = -kSz;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        DeleteDC(mem);
        if (scr) ReleaseDC(nullptr, scr);
        return nullptr;
    }

    std::memset(bits, 0, kSz * kSz * 4);
    HGDIOBJ old = SelectObject(mem, dib);
    DrawIconEx(mem, 0, 0, ico, kSz, kSz, 0, nullptr, DI_NORMAL);
    SelectObject(mem, old);

    std::vector<uint8_t> px(kSz * kSz * 4);
    std::memcpy(px.data(), bits, px.size());

    // Handle legacy 24-bit icons where DrawIconEx writes alpha=0 on opaque pixels
    bool anyAlpha = false;
    for (size_t i = 3; i < px.size(); i += 4) if (px[i] != 0) { anyAlpha = true; break; }
    if (!anyAlpha) {
        std::memset(bits, 0xFF, kSz * kSz * 4);
        old = SelectObject(mem, dib);
        DrawIconEx(mem, 0, 0, ico, kSz, kSz, 0, nullptr, DI_MASK);
        SelectObject(mem, old);
        const auto* mask = static_cast<const uint8_t*>(bits);
        for (size_t i = 0; i < px.size(); i += 4) {
            const uint8_t a = (mask[i] < 128) ? 255 : 0;
            px[i + 3] = a;
            if (a == 0) px[i] = px[i + 1] = px[i + 2] = 0;
        }
    } else {
        // Premultiply alpha for Direct2D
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

    Microsoft::WRL::ComPtr<ID2D1Bitmap1> out;
    const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    dc->CreateBitmap(D2D1::SizeU(kSz, kSz), px.data(), kSz * 4, &bp, &out);
    return out;
}

} // namespace

ID2D1Bitmap1* IconCache::getForWindow(ID2D1DeviceContext* dc, const WindowEntry& win) {
    if (!dc) return nullptr;
    const std::wstring key = win.exePath.empty() ? (win.exeName + L"#" + std::to_wstring(win.hwndValue)) : win.exePath;
    if (auto it = cache_.find(key); it != cache_.end()) return it->second.Get();
    if (extractedThisFrame_ >= 4) return nullptr;
    if (cache_.size() >= 48) cache_.clear();
    ++extractedThisFrame_;

    bool owned = false;
    HICON ico = fetchIconHandle(win, owned);
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bmp = hiconToD2D(dc, ico);
    if (owned && ico) DestroyIcon(ico);
    cache_[key] = bmp;
    return bmp.Get();
}

} // namespace snapback
