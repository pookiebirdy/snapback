// game_libraries.cpp — C++20, Windows 10/11 x64. Multi-store installed-game indexer (100,000+ Steam/Epic/Xbox/GOG/Ubi/Riot).
#include "game_libraries.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace snapback::gamelib {
namespace {

struct GameRoot {
    std::wstring rootNorm; // lowercase, backslash-normalized, trailing backslash
    std::wstring displayName;
    std::wstring storeTag;
    uint32_t brandRgb = 0x60A5FA;
};

std::mutex gMtx;
std::vector<GameRoot> gRoots;
std::atomic<bool> gScannedOnce{false};
std::atomic<bool> gScanning{false};

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::wstring normDir(std::wstring p) {
    for (wchar_t& c : p) {
        if (c == L'/') c = L'\\';
        else c = static_cast<wchar_t>(std::towlower(c));
    }
    while (p.size() > 3 && p.back() == L'\\') p.pop_back();
    if (!p.empty() && p.back() != L'\\') p.push_back(L'\\');
    return p;
}

uint32_t brandColorForName(const std::wstring& name) {
    static constexpr std::array<uint32_t, 12> kPalette = {
        0x3B82F6u, 0xF97316u, 0x22C55Eu, 0xEF4444u, 0xA855F7u, 0x06B6D4u,
        0xF59E0Bu, 0xEC4899u, 0x10B981u, 0x38BDF8u, 0x8B5CF6u, 0xEAB308u
    };
    uint32_t h = 2166136261u;
    for (wchar_t c : name) { h ^= static_cast<uint32_t>(std::towlower(c)); h *= 16777619u; }
    return kPalette[h % kPalette.size()];
}

bool isIgnoredGameName(const std::wstring& n) {
    std::wstring l = n;
    for (wchar_t& c : l) c = static_cast<wchar_t>(std::towlower(c));
    return l.empty() || l.find(L"steamworks") != std::wstring::npos || l.find(L"proton ") != std::wstring::npos ||
           l.find(L"steam linux runtime") != std::wstring::npos || l.find(L"directx") != std::wstring::npos ||
           l.find(L"redistributable") != std::wstring::npos || l == L"riot client" || l == L"epic online services";
}

bool isIgnoredHelperExe(const std::wstring& exeLow) {
    return exeLow.find(L"crashreport") != std::wstring::npos || exeLow.find(L"unins") != std::wstring::npos ||
           exeLow.find(L"setup") != std::wstring::npos || exeLow.find(L"prereq") != std::wstring::npos ||
           exeLow.find(L"easyanticheat") != std::wstring::npos || exeLow.find(L"battleye") != std::wstring::npos ||
           exeLow.find(L"cefsubprocess") != std::wstring::npos || exeLow.find(L"webhelper") != std::wstring::npos ||
           exeLow.find(L"launcher") != std::wstring::npos || exeLow.find(L"updater") != std::wstring::npos;
}

std::wstring readRegStr(HKEY root, const wchar_t* subKey, const wchar_t* valName) {
    HKEY hk = nullptr;
    if (RegOpenKeyExW(root, subKey, 0, KEY_READ, &hk) != ERROR_SUCCESS) return {};
    wchar_t buf[1024]{}; DWORD sz = sizeof(buf); DWORD type = 0;
    std::wstring res;
    if (RegQueryValueExW(hk, valName, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &sz) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && sz >= sizeof(wchar_t)) {
        res.assign(buf);
    }
    RegCloseKey(hk);
    return res;
}

std::string unescapeVdf(const std::string& raw) {
    std::string out; out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\' && i + 1 < raw.size() && (raw[i + 1] == '\\' || raw[i + 1] == '"')) {
            out.push_back(raw[++i]);
        } else out.push_back(raw[i]);
    }
    return out;
}

bool extractQuotedPair(const std::string& line, std::string& k, std::string& v) {
    size_t p1 = line.find('"'); if (p1 == std::string::npos) return false;
    size_t p2 = line.find('"', p1 + 1); if (p2 == std::string::npos) return false;
    size_t p3 = line.find('"', p2 + 1); if (p3 == std::string::npos) return false;
    size_t p4 = p3 + 1;
    while (p4 < line.size()) {
        if (line[p4] == '\\' && p4 + 1 < line.size()) { p4 += 2; continue; }
        if (line[p4] == '"') break;
        ++p4;
    }
    if (p4 >= line.size()) return false;
    k = line.substr(p1 + 1, p2 - p1 - 1);
    v = unescapeVdf(line.substr(p3 + 1, p4 - p3 - 1));
    return true;
}

bool extractJsonField(const std::string& text, const std::string& key, std::string& outVal) {
    const std::string pat = "\"" + key + "\"";
    size_t pos = text.find(pat);
    if (pos == std::string::npos) return false;
    pos = text.find(':', pos + pat.size());
    if (pos == std::string::npos) return false;
    pos = text.find('"', pos + 1);
    if (pos == std::string::npos) return false;
    size_t end = pos + 1;
    while (end < text.size()) {
        if (text[end] == '\\' && end + 1 < text.size()) { end += 2; continue; }
        if (text[end] == '"') break;
        ++end;
    }
    if (end >= text.size()) return false;
    outVal = unescapeVdf(text.substr(pos + 1, end - pos - 1));
    return true;
}

void addRoot(std::vector<GameRoot>& roots, const std::wstring& dir, const std::wstring& name, const wchar_t* store) {
    if (dir.size() < 4 || isIgnoredGameName(name)) return;
    roots.push_back({normDir(dir), name, store, brandColorForName(name)});
}

void scanSteam(std::vector<GameRoot>& roots) {
    namespace fs = std::filesystem;
    std::vector<std::wstring> libs;
    auto pushLib = [&](const std::wstring& p) {
        if (p.empty()) return;
        const std::wstring n = normDir(p);
        if (std::find(libs.begin(), libs.end(), n) == libs.end()) libs.push_back(n);
    };
    const std::wstring s1 = readRegStr(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath");
    const std::wstring s2 = readRegStr(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath");
    pushLib(s1); pushLib(s2);
    for (const wchar_t* def : {L"C:\\Program Files (x86)\\Steam", L"D:\\Steam", L"D:\\SteamLibrary", L"E:\\SteamLibrary"}) {
        std::error_code ec;
        if (fs::exists(fs::path(def) / L"steamapps", ec)) pushLib(def);
    }

    // Parse libraryfolders.vdf to discover Steam libraries on every drive
    const size_t baseCount = libs.size();
    for (size_t i = 0; i < baseCount; ++i) {
        std::ifstream vdf(fs::path(libs[i]) / L"steamapps" / L"libraryfolders.vdf");
        std::string line, k, v;
        while (std::getline(vdf, line)) {
            if (extractQuotedPair(line, k, v) && (k == "path" || (!k.empty() && std::isdigit(static_cast<unsigned char>(k[0])) && v.find(":\\") != std::string::npos))) {
                pushLib(utf8ToWide(v));
            }
        }
    }

    // Parse every appmanifest_*.acf -> exact Steam game display name + installdir
    for (const auto& lib : libs) {
        std::error_code ec;
        const fs::path appsDir = fs::path(lib) / L"steamapps";
        if (!fs::exists(appsDir, ec)) continue;
        for (fs::directory_iterator it(appsDir, ec), end; it != end && !ec; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            const std::wstring fn = it->path().filename().wstring();
            if (fn.rfind(L"appmanifest_", 0) != 0 || it->path().extension() != L".acf") continue;
            std::ifstream acf(it->path());
            std::string line, k, v, name, dir;
            while (std::getline(acf, line)) {
                if (extractQuotedPair(line, k, v)) {
                    if (k == "name") name = v;
                    else if (k == "installdir") dir = v;
                }
                if (!name.empty() && !dir.empty()) break;
            }
            if (!name.empty() && !dir.empty()) {
                addRoot(roots, (appsDir / L"common" / utf8ToWide(dir)).wstring(), utf8ToWide(name), L"STEAM");
            }
        }
    }
}

void scanEpic(std::vector<GameRoot>& roots) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path manDir(L"C:\\ProgramData\\Epic\\EpicGamesLauncher\\Data\\Manifests");
    if (!fs::exists(manDir, ec)) return;
    for (fs::directory_iterator it(manDir, ec), end; it != end && !ec; it.increment(ec)) {
        if (!it->is_regular_file(ec) || it->path().extension() != L".item") continue;
        std::ifstream f(it->path());
        std::string txt((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        std::string name, loc;
        if (extractJsonField(txt, "DisplayName", name) && extractJsonField(txt, "InstallLocation", loc)) {
            addRoot(roots, utf8ToWide(loc), utf8ToWide(name), L"EPIC");
        }
    }
}

void scanRegGames(std::vector<GameRoot>& roots, const wchar_t* regRoot, const wchar_t* nameVal, const wchar_t* dirVal, const wchar_t* store) {
    HKEY hk = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, regRoot, 0, KEY_READ, &hk) != ERROR_SUCCESS) return;
    wchar_t sub[256]{};
    for (DWORD i = 0; i < 512; ++i) {
        DWORD len = 255;
        if (RegEnumKeyExW(hk, i, sub, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        const std::wstring full = std::wstring(regRoot) + L"\\" + sub;
        const std::wstring dir = readRegStr(HKEY_LOCAL_MACHINE, full.c_str(), dirVal);
        if (dir.empty()) continue;
        std::wstring name = nameVal ? readRegStr(HKEY_LOCAL_MACHINE, full.c_str(), nameVal) : L"";
        if (name.empty()) {
            std::filesystem::path p(dir);
            if (!p.has_filename()) p = p.parent_path();
            name = p.filename().wstring();
        }
        addRoot(roots, dir, name, store);
    }
    RegCloseKey(hk);
}

void scanDriveFolders(std::vector<GameRoot>& roots) {
    namespace fs = std::filesystem;
    wchar_t drives[512]{};
    if (GetLogicalDriveStringsW(511, drives) == 0) return;
    for (const wchar_t* d = drives; *d; d += std::wcslen(d) + 1) {
        if (GetDriveTypeW(d) != DRIVE_FIXED) continue;
        const std::wstring drv(d);
        struct FolderScan { const wchar_t* sub; const wchar_t* store; };
        static constexpr FolderScan kScans[] = {
            {L"XboxGames", L"XBOX"},
            {L"Riot Games", L"RIOT"},
            {L"Program Files\\EA Games", L"EA"},
            {L"Program Files (x86)\\Origin Games", L"EA"}
        };
        for (const auto& sc : kScans) {
            std::error_code ec;
            const fs::path base = fs::path(drv) / sc.sub;
            if (!fs::exists(base, ec)) continue;
            for (fs::directory_iterator it(base, ec), end; it != end && !ec; it.increment(ec)) {
                if (!it->is_directory(ec)) continue;
                const std::wstring name = it->path().filename().wstring();
                addRoot(roots, it->path().wstring(), name, sc.store);
            }
        }
    }
}

void runFullScan() {
    std::vector<GameRoot> fresh;
    fresh.reserve(128);
    scanSteam(fresh);
    scanEpic(fresh);
    scanRegGames(fresh, L"SOFTWARE\\WOW6432Node\\GOG.com\\Games", L"gameName", L"path", L"GOG");
    scanRegGames(fresh, L"SOFTWARE\\WOW6432Node\\Ubisoft\\Launcher\\Installs", nullptr, L"InstallDir", L"UBI");
    scanDriveFolders(fresh);

    // Longest-prefix first so nested game directories match the most specific manifest
    std::sort(fresh.begin(), fresh.end(), [](const GameRoot& a, const GameRoot& b) {
        return a.rootNorm.size() > b.rootNorm.size();
    });
    {
        std::lock_guard<std::mutex> lk(gMtx);
        gRoots = std::move(fresh);
    }
    gScannedOnce.store(true, std::memory_order_release);
    gScanning.store(false, std::memory_order_release);
}

} // namespace

void ensureScanned() {
    if (gScannedOnce.load(std::memory_order_acquire)) return;
    if (!gScanning.exchange(true)) {
        std::thread(&runFullScan).detach();
    }
}

void refreshAsync() {
    if (!gScanning.exchange(true)) {
        std::thread(&runFullScan).detach();
    }
}

bool matchByExePath(const std::wstring& exePath, InstalledGameMatch& out) {
    if (exePath.size() < 6) return false;
    ensureScanned();

    std::wstring low = exePath;
    for (wchar_t& c : low) { if (c == L'/') c = L'\\'; else c = static_cast<wchar_t>(std::towlower(c)); }
    const size_t sep = low.find_last_of(L'\\');
    const std::wstring exeLow = (sep == std::wstring::npos) ? low : low.substr(sep + 1);
    if (isIgnoredHelperExe(exeLow)) return false;

    std::lock_guard<std::mutex> lk(gMtx);
    for (const auto& r : gRoots) {
        if (low.size() > r.rootNorm.size() && low.compare(0, r.rootNorm.size(), r.rootNorm) == 0) {
            out = {r.displayName, r.storeTag, r.brandRgb};
            return true;
        }
    }
    return false;
}

bool detectGameEngineDir(const std::wstring& exePath) {
    if (exePath.size() < 6) return false;
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path p(exePath);
    std::wstring exeLow = p.filename().wstring();
    for (wchar_t& c : exeLow) c = static_cast<wchar_t>(std::towlower(c));
    if (isIgnoredHelperExe(exeLow)) return false;

    const fs::path dir = p.parent_path();
    if (dir.empty()) return false;

    // Exclude system/Windows/browser install folders
    std::wstring dirLow = dir.wstring();
    for (wchar_t& c : dirLow) c = static_cast<wchar_t>(std::towlower(c));
    if (dirLow.find(L"\\windows\\") != std::wstring::npos || dirLow.find(L"\\google\\chrome") != std::wstring::npos ||
        dirLow.find(L"\\microsoft\\edge") != std::wstring::npos || dirLow.find(L"\\discord") != std::wstring::npos ||
        dirLow.find(L"\\vscode") != std::wstring::npos || dirLow.find(L"\\microsoft vs code") != std::wstring::npos) {
        return false;
    }

    static constexpr const wchar_t* kEngineMarkers[] = {
        L"UnityPlayer.dll", L"steam_api64.dll", L"steam_api.dll", L"EOSSDK-Win64-Shipping.dll",
        L"nvngx_dlss.dll", L"amd_fidelityfx_dx12.dll", L"fmod.dll", L"fmodstudio.dll",
        L"bink2w64.dll", L"oo2core_9_win64.dll", L"Galaxy64.dll", L"GFSDK_Aftermath_Lib.x64.dll"
    };
    for (const wchar_t* m : kEngineMarkers) {
        if (fs::exists(dir / m, ec)) return true;
    }
    // Unreal Engine standard packaging layout: <Game>\Binaries\Win64\*.exe -> ..\..\Engine or ..\..\..\Engine
    if (dirLow.find(L"\\binaries\\win64") != std::wstring::npos) {
        const fs::path up2 = dir.parent_path().parent_path();
        if (fs::exists(up2 / L"Content" / L"Paks", ec) || fs::exists(up2.parent_path() / L"Engine", ec)) return true;
    }
    // Godot standalone PCK sidecar
    if (fs::exists(dir / (p.stem().wstring() + L".pck"), ec)) return true;
    return false;
}

size_t indexedGameCount() {
    if (!gScannedOnce.load(std::memory_order_acquire)) {
        if (!gScanning.exchange(true)) runFullScan();
    }
    std::lock_guard<std::mutex> lk(gMtx);
    return gRoots.size();
}

} // namespace snapback::gamelib
