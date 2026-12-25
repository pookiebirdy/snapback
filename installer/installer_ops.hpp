// installer_ops.hpp — C++20, Windows 10/11 x64. Drive enum, payload extract, shortcuts, Run & Uninstall keys.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace snapback::setup {

struct DriveOption {
    std::wstring root;      // e.g. L"C:\\"
    std::wstring label;     // e.g. L"C: (142 GB)"
    uint64_t freeGb = 0;
};

struct InstallOptions {
    std::wstring targetDir; // e.g. L"C:\\Snapback" or L"D:\\Snapback"
    bool startWithWindows = true;
    bool desktopShortcut = true;
};

std::vector<DriveOption> listFixedDrives();
std::wstring defaultInstallDir(const std::wstring& driveRoot);
bool installSnapback(const InstallOptions& opt, std::wstring& outExePath, std::wstring& outErr);
bool extractPortable(const std::wstring& targetDir, std::wstring& outExePath, std::wstring& outErr);
bool uninstallSnapback(std::wstring& outErr);
void launchSnapback(const std::wstring& exePath, bool portable = false);

} // namespace snapback::setup
