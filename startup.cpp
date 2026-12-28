// startup.cpp — C++20, Windows 10/11 x64. Registry startup registration and Shell_NotifyIconW tray menu.
#include "startup.hpp"
#include "paths.hpp"

#include <filesystem>

namespace snapback::startup {

bool isRunOnStartupEnabled() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, paths::kRunRegSubKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return false;
    wchar_t buf[MAX_PATH * 2]{}; DWORD sz = sizeof(buf), type = 0;
    const LSTATUS st = RegQueryValueExW(key, paths::kRunRegValue, nullptr, &type, reinterpret_cast<BYTE*>(buf), &sz);
    RegCloseKey(key);
    return (st == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && buf[0] != L'\0');
}

bool setRunOnStartup(bool enable, bool startMinimized) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, paths::kRunRegSubKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
    bool ok = false;
    if (!enable) {
        const LSTATUS st = RegDeleteValueW(key, paths::kRunRegValue);
        ok = (st == ERROR_SUCCESS || st == ERROR_FILE_NOT_FOUND);
    } else {
        wchar_t exe[MAX_PATH]{}; const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            std::wstring cmd = std::wstring(L"\"") + exe + L"\"";
            if (startMinimized) cmd += L" --minimized";
            ok = (RegSetValueExW(key, paths::kRunRegValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()), static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS);
        }
    }
    RegCloseKey(key);
    return ok;
}

void openFolderInExplorer(const std::wstring& folderPath, const std::wstring& selectFile) {
    std::error_code ec;
    if (!folderPath.empty()) std::filesystem::create_directories(folderPath, ec);
    if (!selectFile.empty() && std::filesystem::exists(selectFile, ec)) {
        const std::wstring args = L"/select,\"" + selectFile + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        return;
    }
    if (!folderPath.empty()) ShellExecuteW(nullptr, L"open", folderPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool TrayIcon::init(HWND hwnd, HINSTANCE inst, const std::wstring& tip) {
    shutdown();
    nid_.cbSize = sizeof(nid_);
    nid_.hWnd = hwnd;
    nid_.uID = 1;
    nid_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid_.uCallbackMessage = paths::kTrayCallbackMsg;
    nid_.hIcon = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
    if (!nid_.hIcon) {
        if (HICON fallback = LoadIconW(nullptr, IDI_APPLICATION)) {
            nid_.hIcon = CopyIcon(fallback);
        }
    }
    wcsncpy_s(nid_.szTip, tip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_DELETE, &nid_);
    added_ = (Shell_NotifyIconW(NIM_ADD, &nid_) != FALSE);
    if (!added_ && nid_.hIcon) {
        DestroyIcon(nid_.hIcon);
        nid_.hIcon = nullptr;
    }
    return added_;
}

void TrayIcon::updateTip(const std::wstring& tip) {
    if (!added_) return;
    nid_.uFlags = NIF_TIP;
    wcsncpy_s(nid_.szTip, tip.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid_);
}

void TrayIcon::showBalloon(const std::wstring& title, const std::wstring& body) {
    if (!added_) return;
    nid_.uFlags = NIF_INFO;
    nid_.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
    wcsncpy_s(nid_.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(nid_.szInfo, body.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid_);
}

TrayCommand TrayIcon::handleMessage(HWND hwnd, LPARAM lp) {
    const UINT ev = LOWORD(lp);
    if (ev == WM_LBUTTONDBLCLK || ev == WM_LBUTTONUP || ev == NIN_SELECT || ev == NIN_KEYSELECT) return TrayCommand::ShowWindow;
    if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
        HMENU menu = CreatePopupMenu();
        if (!menu) return TrayCommand::None;
        AppendMenuW(menu, MF_STRING, 1, L"Show Snapback");
        AppendMenuW(menu, MF_STRING, 2, L"Snap Clip Now");
        AppendMenuW(menu, MF_STRING, 3, L"Open Clips Folder");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, 4, L"Quit Snapback");
        POINT pt{};
        GetCursorPos(&pt);
        SetForegroundWindow(hwnd);
        const UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, nullptr);
        PostMessageW(hwnd, WM_NULL, 0, 0);
        DestroyMenu(menu);
        if (cmd == 1) return TrayCommand::ShowWindow;
        if (cmd == 2) return TrayCommand::ClipNow;
        if (cmd == 3) return TrayCommand::OpenFolder;
        if (cmd == 4) return TrayCommand::Quit;
    }
    return TrayCommand::None;
}

void TrayIcon::shutdown() {
    if (added_) {
        Shell_NotifyIconW(NIM_DELETE, &nid_);
        added_ = false;
    }
    if (nid_.hIcon) {
        DestroyIcon(nid_.hIcon);
    }
    nid_ = {};
}

} // namespace snapback::startup
