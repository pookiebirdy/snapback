// installer_ops.cpp — C++20, Windows 10/11 x64. Fixed-drive scan, RCDATA extract, shortcuts, registry setup.
#include "installer_ops.hpp"
#include "paths.hpp"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <filesystem>
#include <fstream>

namespace snapback::setup {
namespace {

constexpr const wchar_t* kUninstKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Snapback";

bool createShortcut(const std::wstring& lnkPath, const std::wstring& targetExe, const std::wstring& desc) {
    Microsoft::WRL::ComPtr<IShellLinkW> sl;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl)))) return false;
    sl->SetPath(targetExe.c_str());
    sl->SetDescription(desc.c_str());
    sl->SetWorkingDirectory(std::filesystem::path(targetExe).parent_path().c_str());
    sl->SetIconLocation(targetExe.c_str(), 0);
    Microsoft::WRL::ComPtr<IPersistFile> pf;
    if (FAILED(sl.As(&pf))) return false;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(lnkPath).parent_path(), ec);
    return SUCCEEDED(pf->Save(lnkPath.c_str(), TRUE));
}

std::wstring knownDir(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr; std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) { out = p; CoTaskMemFree(p); }
    return out;
}

void writeRegStr(HKEY key, const wchar_t* name, const std::wstring& val) {
    RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(val.c_str()), static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
}

} // namespace

std::vector<DriveOption> listFixedDrives() {
    std::vector<DriveOption> out;
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if ((mask & (1u << i)) == 0) continue;
        const wchar_t letter = static_cast<wchar_t>(L'A' + i);
        const std::wstring root = std::wstring(1, letter) + L":\\";
        if (GetDriveTypeW(root.c_str()) != DRIVE_FIXED) continue;
        ULARGE_INTEGER avail{};
        const uint64_t gb = GetDiskFreeSpaceExW(root.c_str(), &avail, nullptr, nullptr) ? (avail.QuadPart / 1073741824ULL) : 0ULL;
        DriveOption d{}; d.root = root; d.freeGb = gb;
        d.label = std::wstring(1, letter) + L": · " + std::to_wstring(gb) + L" GB free";
        out.push_back(std::move(d));
    }
    return out;
}

std::wstring defaultInstallDir(const std::wstring& driveRoot) {
    std::wstring r = driveRoot;
    if (!r.empty() && r.back() != L'\\') r.push_back(L'\\');
    return r + L"Snapback";
}

bool installSnapback(const InstallOptions& opt, std::wstring& outExePath, std::wstring& outErr) {
    if (opt.targetDir.empty()) { outErr = L"Choose an install folder."; return false; }
    // Stop any running Snapback instance before overwriting
    if (HWND ex = FindWindowW(paths::kWindowClass, nullptr)) {
        DWORD pid = 0; GetWindowThreadProcessId(ex, &pid);
        PostMessageW(ex, WM_CLOSE, 0, 0);
        if (pid) { if (HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pid)) { if (WaitForSingleObject(h, 800) == WAIT_TIMEOUT) TerminateProcess(h, 0); CloseHandle(h); } }
    }
    const std::filesystem::path dir(opt.targetDir);
    std::error_code ec; std::filesystem::create_directories(dir, ec);
    if (ec) { outErr = L"Cannot create folder — try another drive."; return false; }

    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(201), RT_RCDATA);
    if (!res) { outErr = L"Embedded payload missing."; return false; }
    HGLOBAL loaded = LoadResource(nullptr, res);
    const void* ptr = loaded ? LockResource(loaded) : nullptr;
    const DWORD sz = SizeofResource(nullptr, res);
    if (!ptr || sz == 0) { outErr = L"Failed reading payload."; return false; }

    outExePath = (dir / L"Snapback.exe").wstring();
    {
        std::ofstream os(outExePath, std::ios::binary | std::ios::trunc);
        if (!os) { outErr = L"Cannot write Snapback.exe (try D:\\ or user folder)."; return false; }
        os.write(static_cast<const char*>(ptr), sz);
        if (!os.good()) { outErr = L"Disk write failed."; return false; }
    }
    // Copy installer itself as uninstaller
    wchar_t selfExe[MAX_PATH]{};
    const DWORD sn = GetModuleFileNameW(nullptr, selfExe, MAX_PATH);
    const std::wstring uninstExe = (dir / L"Uninstall.exe").wstring();
    if (sn > 0 && sn < MAX_PATH) std::filesystem::copy_file(selfExe, uninstExe, std::filesystem::copy_options::overwrite_existing, ec);

    const std::wstring startMenu = knownDir(FOLDERID_Programs);
    if (!startMenu.empty()) createShortcut((std::filesystem::path(startMenu) / L"Snapback.lnk").wstring(), outExePath, L"Snapback Game Clipper");
    if (opt.desktopShortcut) {
        const std::wstring desk = knownDir(FOLDERID_Desktop);
        if (!desk.empty()) createShortcut((std::filesystem::path(desk) / L"Snapback.lnk").wstring(), outExePath, L"Snapback Game Clipper");
    }

    HKEY runKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, paths::kRunRegSubKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &runKey, nullptr) == ERROR_SUCCESS) {
        if (opt.startWithWindows) writeRegStr(runKey, paths::kRunRegValue, L"\"" + outExePath + L"\" --minimized");
        else RegDeleteValueW(runKey, paths::kRunRegValue);
        RegCloseKey(runKey);
    }

    HKEY uk = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kUninstKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &uk, nullptr) == ERROR_SUCCESS) {
        writeRegStr(uk, L"DisplayName", L"Snapback");
        writeRegStr(uk, L"DisplayVersion", L"0.1.0");
        writeRegStr(uk, L"Publisher", L"Snapback");
        writeRegStr(uk, L"InstallLocation", dir.wstring());
        writeRegStr(uk, L"DisplayIcon", outExePath);
        writeRegStr(uk, L"UninstallString", L"\"" + uninstExe + L"\" --uninstall");
        DWORD noMod = 1, kb = sz / 1024;
        RegSetValueExW(uk, L"NoModify", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&noMod), 4);
        RegSetValueExW(uk, L"NoRepair", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&noMod), 4);
        RegSetValueExW(uk, L"EstimatedSize", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&kb), 4);
        RegCloseKey(uk);
    }
    return true;
}

bool extractPortable(const std::wstring& targetDir, std::wstring& outExePath, std::wstring& outErr) {
    if (HWND ex = FindWindowW(paths::kWindowClass, nullptr)) {
        DWORD pid = 0; GetWindowThreadProcessId(ex, &pid);
        PostMessageW(ex, WM_CLOSE, 0, 0);
        if (pid) { if (HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pid)) { if (WaitForSingleObject(h, 800) == WAIT_TIMEOUT) TerminateProcess(h, 0); CloseHandle(h); } }
    }
    const std::filesystem::path dir(targetDir.empty() ? L"C:\\Snapback" : targetDir);
    std::error_code ec; std::filesystem::create_directories(dir, ec);
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(201), RT_RCDATA);
    HGLOBAL loaded = res ? LoadResource(nullptr, res) : nullptr;
    const void* ptr = loaded ? LockResource(loaded) : nullptr;
    const DWORD sz = res ? SizeofResource(nullptr, res) : 0;
    if (!ptr || sz == 0) { outErr = L"Embedded payload missing."; return false; }
    outExePath = (dir / L"Snapback.exe").wstring();
    std::ofstream os(outExePath, std::ios::binary | std::ios::trunc);
    if (!os) { outErr = L"Cannot write Snapback.exe."; return false; }
    os.write(static_cast<const char*>(ptr), sz);
    if (!os.good()) { outErr = L"Disk write failed."; return false; }
    return true;
}

bool uninstallSnapback(std::wstring& outErr) {
    HKEY rk = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, paths::kRunRegSubKey, 0, KEY_SET_VALUE, &rk) == ERROR_SUCCESS) { RegDeleteValueW(rk, paths::kRunRegValue); RegCloseKey(rk); }
    RegDeleteKeyW(HKEY_CURRENT_USER, kUninstKey);
    std::error_code ec;
    const std::wstring sm = knownDir(FOLDERID_Programs), dk = knownDir(FOLDERID_Desktop);
    if (!sm.empty()) std::filesystem::remove(std::filesystem::path(sm) / L"Snapback.lnk", ec);
    if (!dk.empty()) std::filesystem::remove(std::filesystem::path(dk) / L"Snapback.lnk", ec);
    wchar_t self[MAX_PATH]{}; GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::filesystem::remove(std::filesystem::path(self).parent_path() / L"Snapback.exe", ec);
    (void)outErr; return true;
}

void launchSnapback(const std::wstring& exePath, bool portable) {
    ShellExecuteW(nullptr, L"open", exePath.c_str(), portable ? L"--portable" : nullptr,
                  std::filesystem::path(exePath).parent_path().c_str(), SW_SHOWNORMAL);
}

} // namespace snapback::setup
