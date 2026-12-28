// paths.hpp — C++20, Windows 10/11 x64. App identifiers, Videos\Snapback root, temp disk ring dir, Run key.
#pragma once

#include <windows.h>
#include <shlobj.h>

#include <filesystem>
#include <string>

namespace snapback::paths {

inline constexpr const wchar_t* kAppName = L"Snapback";
inline constexpr const wchar_t* kWindowClass = L"SnapbackMainWnd";
inline constexpr const wchar_t* kWindowTitle = L"Snapback";
inline constexpr const wchar_t* kAppDataDir = L"Snapback";
inline constexpr const wchar_t* kSettingsFile = L"settings.json";
inline constexpr const wchar_t* kRunRegSubKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr const wchar_t* kRunRegValue = L"Snapback";
inline constexpr UINT kTrayCallbackMsg = WM_APP + 101;
inline constexpr UINT kWakeWindowMsg = WM_APP + 102;
inline constexpr UINT kFrameReadyMsg = WM_APP + 103;
inline constexpr UINT kHotkeyClipId = 1001;

inline std::wstring defaultClipsRoot() {
    PWSTR vidPath = nullptr;
    std::filesystem::path base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, 0, nullptr, &vidPath)) && vidPath) {
        base = vidPath; CoTaskMemFree(vidPath);
    } else {
        base = std::filesystem::current_path();
    }
    return (base / L"Snapback").wstring();
}

inline std::wstring diskRingDir() {
    PWSTR localPath = nullptr;
    std::filesystem::path base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localPath)) && localPath) {
        base = localPath; CoTaskMemFree(localPath);
    } else {
        base = std::filesystem::temp_directory_path();
    }
    return (base / L"Snapback" / L"ring").wstring();
}

} // namespace snapback::paths
