// settings.cpp — C++20, Windows 10/11 x64. %APPDATA%\Snapback\settings.json serializer and folder picker.
#include "settings.hpp"
#include "paths.hpp"

#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace snapback::settings {
namespace {

std::string toUtf8(const std::wstring& ws) {
    if (ws.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), out.data(), n, nullptr, nullptr);
    return out;
}
std::wstring fromUtf8(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n);
    return out;
}
std::string esc(const std::string& s) {
    std::string o;
    for (char c : s) { if (c == '\\') o += "\\\\"; else if (c == '"') o += "\\\""; else o.push_back(c); }
    return o;
}
bool findRaw(const std::string& j, const char* k, std::string& out) {
    const size_t p = j.find(std::string("\"") + k + "\"");
    if (p == std::string::npos) return false;
    size_t c = j.find(':', p);
    if (c == std::string::npos) return false;
    while (++c < j.size() && std::isspace(static_cast<unsigned char>(j[c]))) {}
    if (c >= j.size()) return false;
    if (j[c] == '"') {
        std::string str;
        for (size_t i = c + 1; i < j.size(); ++i) {
            if (j[i] == '\\' && i + 1 < j.size()) { str.push_back(j[++i]); continue; }
            if (j[i] == '"') { out = str; return true; }
            str.push_back(j[i]);
        }
        return false;
    }
    size_t e = c;
    while (e < j.size() && j[e] != ',' && j[e] != '}' && j[e] != '\n' && j[e] != ']') ++e;
    out = j.substr(c, e - c);
    while (!out.empty() && std::isspace(static_cast<unsigned char>(out.back()))) out.pop_back();
    return !out.empty();
}
void rB(const std::string& j, const char* k, bool& v) { std::string s; if (findRaw(j, k, s)) v = (s == "true" || s == "1"); }
void rI(const std::string& j, const char* k, int& v) { std::string s; if (findRaw(j, k, s)) { try { v = std::stoi(s); } catch (...) {} } }
void rU(const std::string& j, const char* k, uint32_t& v) { std::string s; if (findRaw(j, k, s)) { try { v = static_cast<uint32_t>(std::stoul(s)); } catch (...) {} } }
void rF(const std::string& j, const char* k, float& v) { std::string s; if (findRaw(j, k, s)) { try { v = std::stof(s); } catch (...) {} } }
void rS(const std::string& j, const char* k, std::wstring& v) { std::string s; if (findRaw(j, k, s) && !s.empty()) v = fromUtf8(s); }

} // namespace

std::wstring settingsPath() {
    PWSTR appData = nullptr; std::filesystem::path base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) && appData) { base = appData; CoTaskMemFree(appData); }
    else base = std::filesystem::current_path();
    return (base / paths::kAppDataDir / paths::kSettingsFile).wstring();
}

bool load(AppSettings& cfg) {
    if (cfg.clip.outputFolder.empty()) cfg.clip.outputFolder = paths::defaultClipsRoot();
    std::ifstream ifs(settingsPath(), std::ios::binary);
    if (!ifs) return false;
    std::ostringstream ss; ss << ifs.rdbuf();
    const std::string j = ss.str();
    rI(j, "dur", cfg.clip.durationSec); rI(j, "dur_pre", cfg.clip.durationPreset); rI(j, "fps", cfg.clip.fps);
    rI(j, "res", cfg.clip.resPreset); rI(j, "mbps", cfg.clip.bitrateMbps); rI(j, "codec", cfg.clip.codecPref);
    rI(j, "qual", cfg.clip.qualityPreset); rB(j, "disk_ring", cfg.clip.useDiskRing); rB(j, "idle_skip", cfg.clip.adaptiveIdleSkip);
    rU(j, "hk_mods", cfg.clip.hotkey.mods); rU(j, "hk_vk", cfg.clip.hotkey.vk);
    rB(j, "sel_only", cfg.clip.onlySelectedWindows); rB(j, "auto_game", cfg.clip.autoDetectGame);
    rB(j, "focused", cfg.clip.onlyWhenFocused); rB(j, "open_fs", cfg.clip.openClipsFullscreen);
    rB(j, "cursor", cfg.clip.captureCursor); rB(j, "noborder", cfg.clip.hideCaptureBorder);
    rB(j, "by_game", cfg.clip.organizeByGame); rB(j, "by_date", cfg.clip.organizeByDate);
    rI(j, "cap_gb", cfg.clip.maxStorageGb); rS(j, "folder", cfg.clip.outputFolder);
    std::wstring pins; rS(j, "pins", pins); cfg.clip.pinnedExes.clear();
    std::wstringstream wss(pins); for (std::wstring tok; std::getline(wss, tok, L'|');) if (!tok.empty()) cfg.clip.pinnedExes.push_back(tok);
    rB(j, "aud_game", cfg.audio.captureGameAudio); rB(j, "aud_proc", cfg.audio.processLoopbackOnly);
    rB(j, "aud_mic", cfg.audio.captureMic); rB(j, "aud_sep", cfg.audio.separateAudioTracks);
    rS(j, "aud_mic_id", cfg.audio.micDeviceId); rF(j, "aud_gvol", cfg.audio.gameVolume); rF(j, "aud_mvol", cfg.audio.micVolume);
    rB(j, "aud_chime", cfg.audio.clipChime); rB(j, "st_run", cfg.startup.runOnStartup); rB(j, "st_min", cfg.startup.startMinimized);
    rB(j, "st_mtray", cfg.startup.minimizeToTray); rB(j, "st_ctray", cfg.startup.closeToTray);
    rI(j, "sty_acc", cfg.style.accentIdx); rF(j, "sty_static", cfg.style.staticAmount); rF(j, "sty_bloom", cfg.style.bloomIntensity);
    cfg.clip.durationSec = std::clamp(cfg.clip.durationSec, 5, 1200);
    cfg.clip.bitrateMbps = std::clamp(cfg.clip.bitrateMbps, 4, 60);
    return true;
}

bool save(const AppSettings& cfg) {
    const std::filesystem::path p = settingsPath();
    std::error_code ec; std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    auto b = [](bool v) { return v ? "true" : "false"; };
    std::wstring pins; for (size_t i = 0; i < cfg.clip.pinnedExes.size(); ++i) { if (i) pins.push_back(L'|'); pins += cfg.clip.pinnedExes[i]; }
    std::ostringstream os;
    os << "{\n  \"dur\": " << cfg.clip.durationSec << ", \"dur_pre\": " << cfg.clip.durationPreset << ", \"fps\": " << cfg.clip.fps
       << ", \"res\": " << cfg.clip.resPreset << ", \"mbps\": " << cfg.clip.bitrateMbps << ", \"codec\": " << cfg.clip.codecPref
       << ", \"qual\": " << cfg.clip.qualityPreset << ", \"disk_ring\": " << b(cfg.clip.useDiskRing) << ", \"idle_skip\": " << b(cfg.clip.adaptiveIdleSkip)
       << ", \"hk_mods\": " << cfg.clip.hotkey.mods << ", \"hk_vk\": " << cfg.clip.hotkey.vk << ",\n"
       << "  \"sel_only\": " << b(cfg.clip.onlySelectedWindows) << ", \"auto_game\": " << b(cfg.clip.autoDetectGame)
       << ", \"focused\": " << b(cfg.clip.onlyWhenFocused) << ", \"open_fs\": " << b(cfg.clip.openClipsFullscreen)
       << ", \"cursor\": " << b(cfg.clip.captureCursor) << ", \"noborder\": " << b(cfg.clip.hideCaptureBorder)
       << ", \"by_game\": " << b(cfg.clip.organizeByGame) << ", \"by_date\": " << b(cfg.clip.organizeByDate) << ", \"cap_gb\": " << cfg.clip.maxStorageGb << ",\n"
       << "  \"folder\": \"" << esc(toUtf8(cfg.clip.outputFolder)) << "\", \"pins\": \"" << esc(toUtf8(pins)) << "\",\n"
       << "  \"aud_game\": " << b(cfg.audio.captureGameAudio) << ", \"aud_proc\": " << b(cfg.audio.processLoopbackOnly)
       << ", \"aud_mic\": " << b(cfg.audio.captureMic) << ", \"aud_sep\": " << b(cfg.audio.separateAudioTracks)
       << ", \"aud_mic_id\": \"" << esc(toUtf8(cfg.audio.micDeviceId)) << "\", \"aud_gvol\": " << cfg.audio.gameVolume << ", \"aud_mvol\": " << cfg.audio.micVolume << ", \"aud_chime\": " << b(cfg.audio.clipChime) << ",\n"
       << "  \"st_run\": " << b(cfg.startup.runOnStartup) << ", \"st_min\": " << b(cfg.startup.startMinimized) << ", \"st_mtray\": " << b(cfg.startup.minimizeToTray) << ", \"st_ctray\": " << b(cfg.startup.closeToTray) << ",\n"
       << "  \"sty_acc\": " << cfg.style.accentIdx << ", \"sty_static\": " << cfg.style.staticAmount << ", \"sty_bloom\": " << cfg.style.bloomIntensity << "\n}\n";
    ofs << os.str();
    return ofs.good();
}

bool browseFolderDialog(HWND owner, std::wstring& outPath) {
    Microsoft::WRL::ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return false;
    DWORD opts = 0; dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(L"Select Snapback Output Folder");
    if (FAILED(dlg->Show(owner))) return false;
    Microsoft::WRL::ComPtr<IShellItem> item; if (FAILED(dlg->GetResult(&item))) return false;
    PWSTR p = nullptr; if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) || !p) return false;
    outPath = p; CoTaskMemFree(p);
    return true;
}

} // namespace snapback::settings
