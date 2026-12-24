// window_enum.cpp — C++20, Windows 10/11 x64. Cloaked filter, catalog recognition, auto-game pick, hotkey poll.
#include "window_enum.hpp"
#include "game_catalog.hpp"

#include <dwmapi.h>
#include <algorithm>
#include <cwctype>
#include <filesystem>

namespace snapback::winenum {
namespace {

std::wstring lowerStr(std::wstring s) { for (wchar_t& c : s) c = static_cast<wchar_t>(std::towlower(c)); return s; }
bool containsStr(const std::vector<std::wstring>& v, const std::wstring& n) {
    const std::wstring nl = lowerStr(n);
    return std::any_of(v.begin(), v.end(), [&](const std::wstring& x) { return lowerStr(x) == nl; });
}
bool isShellExe(const std::wstring& e) {
    return e == L"explorer.exe" || e == L"applicationframehost.exe" || e == L"textinputhost.exe" ||
           e == L"shellexperiencehost.exe" || e == L"searchhost.exe" || e == L"startmenuexperiencehost.exe";
}

struct EnumCtx {
    DWORD selfPid = 0; HWND fgHwnd = nullptr;
    const std::vector<std::wstring>* pinned = nullptr;
    const std::vector<uint64_t>* selected = nullptr;
    std::vector<WindowEntry> out;
};

BOOL CALLBACK enumProc(HWND hwnd, LPARAM lp) {
    auto* ctx = reinterpret_cast<EnumCtx*>(lp);
    if (!IsWindowVisible(hwnd) || (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0) return TRUE;
    BOOL cloaked = FALSE;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;
    const int tlen = GetWindowTextLengthW(hwnd);
    if (tlen <= 0) return TRUE;
    DWORD pid = 0; GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == ctx->selfPid) return TRUE;
    RECT rc{};
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) GetWindowRect(hwnd, &rc);
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w < 240 || h < 160) return TRUE;

    std::wstring title(static_cast<size_t>(tlen) + 1, L'\0');
    GetWindowTextW(hwnd, title.data(), tlen + 1); title.resize(static_cast<size_t>(tlen));
    std::wstring exeName = L"unknown.exe", exePath;
    if (HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t path[MAX_PATH * 2]{}; DWORD sz = MAX_PATH * 2;
        if (QueryFullProcessImageNameW(hp, 0, path, &sz)) {
            exePath = path;
            exeName = std::filesystem::path(path).filename().wstring();
        }
        CloseHandle(hp);
    }
    const std::wstring exeLow = lowerStr(exeName);
    if (isShellExe(exeLow)) return TRUE;

    const auto info = catalog::lookup(exeName, title);
    const uint64_t hv = reinterpret_cast<uint64_t>(hwnd);
    const bool pin = containsStr(*ctx->pinned, exeName);
    const bool sel = (std::find(ctx->selected->begin(), ctx->selected->end(), hv) != ctx->selected->end()) || pin;
    const bool popupFs = (w >= 1024 && h >= 640 && (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_POPUP) != 0);
    const bool likely = (info.category == AppCategory::Game || info.category == AppCategory::Emulator) ||
                        (info.category == AppCategory::Other && popupFs);
    ctx->out.push_back({hv, pid, w, h, title, exeName, exePath, info.displayName,
                        sel, pin, hwnd == ctx->fgHwnd, likely, info.category, info.brandRgb});
    return TRUE;
}

std::wstring vkName(uint32_t vk) {
    if (vk == VK_XBUTTON1) return L"Mouse4";
    if (vk == VK_XBUTTON2) return L"Mouse5";
    if (vk == VK_MBUTTON) return L"Mouse3";
    if (vk >= VK_F1 && vk <= VK_F24) return L"F" + std::to_wstring(vk - VK_F1 + 1);
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return std::wstring(1, static_cast<wchar_t>(vk));
    const UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    wchar_t buf[64]{};
    if (GetKeyNameTextW(static_cast<LONG>(scan << 16), buf, 64) > 0) return buf;
    return L"Key " + std::to_wstring(vk);
}

int catRank(AppCategory c) {
    if (c == AppCategory::Game) return 0;
    if (c == AppCategory::Emulator) return 1;
    if (c == AppCategory::App) return 2;
    return 3;
}

} // namespace

std::vector<WindowEntry> enumerateWindows(const std::vector<std::wstring>& pinnedExes, const std::vector<uint64_t>& selectedHwnds) {
    EnumCtx ctx{GetCurrentProcessId(), GetForegroundWindow(), &pinnedExes, &selectedHwnds, {}};
    EnumWindows(enumProc, reinterpret_cast<LPARAM>(&ctx));
    std::sort(ctx.out.begin(), ctx.out.end(), [](const WindowEntry& a, const WindowEntry& b) {
        if (a.selected != b.selected) return a.selected > b.selected;
        if (a.likelyGame != b.likelyGame) return a.likelyGame > b.likelyGame;
        if (catRank(a.category) != catRank(b.category)) return catRank(a.category) < catRank(b.category);
        if (a.foreground != b.foreground) return a.foreground > b.foreground;
        return a.displayName < b.displayName;
    });
    return ctx.out;
}

bool pickTargetWindow(const std::vector<WindowEntry>& entries, bool onlySelected,
                      bool onlyFocused, WindowEntry& outTarget, bool autoDetectGame) {
    const WindowEntry* fallback = nullptr;
    for (const auto& e : entries) {
        const bool isAutoGame = autoDetectGame && (e.category == AppCategory::Game || e.category == AppCategory::Emulator);
        if (onlySelected && !e.selected && !isAutoGame) continue;
        if (onlyFocused && !e.foreground) continue;
        if (e.selected && e.foreground) { outTarget = e; return true; }
        if (e.foreground) { outTarget = e; return true; }
        if (!fallback || (e.selected && !fallback->selected)) fallback = &e;
    }
    if (fallback) { outTarget = *fallback; return true; }
    return false;
}

std::wstring formatHotkey(const HotkeyBind& hk) {
    std::wstring s;
    if (hk.mods & MOD_CONTROL) s += L"Ctrl + ";
    if (hk.mods & MOD_ALT) s += L"Alt + ";
    if (hk.mods & MOD_SHIFT) s += L"Shift + ";
    return s + vkName(hk.vk);
}

bool isHotkeyDown(const HotkeyBind& hk) {
    if (hk.vk == 0) return false;
    auto dn = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
    if ((hk.mods & MOD_CONTROL) && !dn(VK_CONTROL)) return false;
    if ((hk.mods & MOD_ALT) && !dn(VK_MENU)) return false;
    if ((hk.mods & MOD_SHIFT) && !dn(VK_SHIFT)) return false;
    return dn(static_cast<int>(hk.vk));
}

} // namespace snapback::winenum
