// window_enum.cpp — C++20, Windows 10/11 x64. PID-cached window enumerator, catalog matcher, hotkey poll.
#include "window_enum.hpp"
#include "game_catalog.hpp"
#include "game_libraries.hpp"

#include <dwmapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cwctype>
#include <mutex>
#include <unordered_map>

namespace snapback::winenum {
namespace {

struct NtUnicodeStr { USHORT length, maxLength; PWSTR buffer; };
struct SystemPidInfo { HANDLE processId; NtUnicodeStr imageName; };
using PfnNtQuerySystemInfo = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);

std::wstring lowerStr(std::wstring s) { for (wchar_t& c : s) c = static_cast<wchar_t>(std::towlower(c)); return s; }
bool containsStr(const std::vector<std::wstring>& v, const std::wstring& n) {
    const std::wstring nl = lowerStr(n);
    return std::any_of(v.begin(), v.end(), [&](const std::wstring& x) { return lowerStr(x) == nl; });
}
bool isShellExe(const std::wstring& e) {
    return e == L"explorer.exe" || e == L"applicationframehost.exe" || e == L"textinputhost.exe" ||
           e == L"shellexperiencehost.exe" || e == L"searchhost.exe" || e == L"startmenuexperiencehost.exe";
}

std::wstring ntDeviceToDosPath(const std::wstring& ntPath) {
    if (ntPath.empty() || ntPath[0] != L'\\') return ntPath;
    wchar_t drives[512]{};
    if (GetLogicalDriveStringsW(511, drives) == 0) return ntPath;
    for (const wchar_t* d = drives; *d; d += std::wcslen(d) + 1) {
        wchar_t letter[3] = {d[0], L':', L'\0'};
        wchar_t dev[512]{};
        if (QueryDosDeviceW(letter, dev, 511) > 0) {
            const size_t dlen = std::wcslen(dev);
            if (ntPath.size() > dlen && _wcsnicmp(ntPath.c_str(), dev, dlen) == 0 && ntPath[dlen] == L'\\') {
                return std::wstring(letter) + ntPath.substr(dlen);
            }
        }
    }
    return ntPath;
}

bool queryPathViaNtSystemInfo(DWORD pid, std::wstring& outPath) {
    static const PfnNtQuerySystemInfo pfn = []() -> PfnNtQuerySystemInfo {
        if (HMODULE nt = GetModuleHandleW(L"ntdll.dll")) {
            return reinterpret_cast<PfnNtQuerySystemInfo>(GetProcAddress(nt, "NtQuerySystemInformation"));
        }
        return nullptr;
    }();
    if (!pfn) return false;
    wchar_t buf[1024]{};
    SystemPidInfo spi{};
    spi.processId = reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(pid));
    spi.imageName = {0, sizeof(buf) - sizeof(wchar_t), buf};
    // SystemProcessIdInformation (0x58) works on EAC/BattlEye/protected PIDs without OpenProcess
    if (pfn(0x58u, &spi, sizeof(spi), nullptr) >= 0 && spi.imageName.length > 0 && spi.imageName.buffer) {
        std::wstring raw(spi.imageName.buffer, spi.imageName.length / sizeof(wchar_t));
        outPath = ntDeviceToDosPath(raw);
        return !outPath.empty();
    }
    return false;
}

std::wstring queryExeViaToolhelp(DWORD pid) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return {};
    PROCESSENTRY32W pe{sizeof(pe)};
    std::wstring res;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == pid) { res = pe.szExeFile; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return res;
}

struct PidInfo { std::wstring exePath, exeName, exeLow; bool isEngineGame = false; };
PidInfo resolvePid(DWORD pid) {
    static std::mutex m;
    static std::unordered_map<DWORD, PidInfo> cache;
    {
        std::lock_guard<std::mutex> lk(m);
        if (auto it = cache.find(pid); it != cache.end()) return it->second;
    }
    PidInfo info{L"", L"unknown.exe", L"unknown.exe", false};
    bool resolved = false;
    if (HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t path[MAX_PATH * 2]{}; DWORD sz = MAX_PATH * 2;
        if (QueryFullProcessImageNameW(hp, 0, path, &sz) && sz > 0) {
            info.exePath.assign(path, sz);
            resolved = true;
        }
        CloseHandle(hp);
    }
    if (!resolved) resolved = queryPathViaNtSystemInfo(pid, info.exePath);
    if (resolved && !info.exePath.empty()) {
        const size_t sep = info.exePath.find_last_of(L"\\/");
        info.exeName = (sep == std::wstring::npos) ? info.exePath : info.exePath.substr(sep + 1);
        info.exeLow = lowerStr(info.exeName);
        info.isEngineGame = gamelib::detectGameEngineDir(info.exePath);
    } else if (std::wstring th = queryExeViaToolhelp(pid); !th.empty()) {
        info.exeName = std::move(th);
        info.exeLow = lowerStr(info.exeName);
        resolved = true;
    }
    if (resolved) {
        std::lock_guard<std::mutex> lk(m);
        if (cache.size() >= 192) cache.clear();
        cache[pid] = info;
    }
    return info;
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
    if (IsIconic(hwnd)) {
        WINDOWPLACEMENT wp{sizeof(wp)};
        if (GetWindowPlacement(hwnd, &wp)) rc = wp.rcNormalPosition;
    } else if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc)))) {
        GetWindowRect(hwnd, &rc);
    }
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w < 240 || h < 160) return TRUE;

    const PidInfo pi = resolvePid(pid);
    if (isShellExe(pi.exeLow)) return TRUE;

    std::wstring title(static_cast<size_t>(tlen) + 1, L'\0');
    GetWindowTextW(hwnd, title.data(), tlen + 1); title.resize(static_cast<size_t>(tlen));

    auto info = catalog::lookup(pi.exeName, title);
    if (!info.known && !pi.exePath.empty()) {
        gamelib::InstalledGameMatch gm{};
        if (gamelib::matchByExePath(pi.exePath, gm)) {
            info = {gm.displayName, AppCategory::Game, gm.brandRgb, true};
        } else if (pi.isEngineGame && info.category == AppCategory::Other) {
            info.category = AppCategory::Game;
            info.brandRgb = 0x38BDF8u;
            info.known = true;
        }
    }
    const uint64_t hv = reinterpret_cast<uint64_t>(hwnd);
    const bool pin = containsStr(*ctx->pinned, pi.exeName);
    const bool sel = (std::find(ctx->selected->begin(), ctx->selected->end(), hv) != ctx->selected->end()) || pin;
    const bool popupFs = (w >= 1024 && h >= 640 && (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_POPUP) != 0);
    const bool likely = (info.category == AppCategory::Game || info.category == AppCategory::Emulator) ||
                        (info.category == AppCategory::Other && popupFs);
    ctx->out.push_back({hv, pid, w, h, std::move(title), pi.exeName, pi.exePath, info.displayName,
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
