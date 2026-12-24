// main.cpp — C++20, Windows 10/11 x64. Borderless popup, tray GPU teardown, MsgWait idle, custom keybind capture.
#include "clip_engine.hpp"
#include "clip_library.hpp"
#include "clip_player.hpp"
#include "paths.hpp"
#include "settings.hpp"
#include "startup.hpp"
#include "ui_tabs.hpp"
#include "window_enum.hpp"

#include <dwmapi.h>
#include <mfapi.h>
#include <winrt/base.h>
#include <algorithm>
#include <cwchar>
#include <filesystem>
#include <memory>

namespace snapback {
namespace {
constexpr uint32_t kWinW = 920, kWinH = 580;

uint32_t currentMods() { return ((GetAsyncKeyState(VK_CONTROL) & 0x8000) ? MOD_CONTROL : 0) | ((GetAsyncKeyState(VK_MENU) & 0x8000) ? MOD_ALT : 0) | ((GetAsyncKeyState(VK_SHIFT) & 0x8000) ? MOD_SHIFT : 0); }
void registerClipHotkey(HWND hwnd, const HotkeyBind& hk, bool& ok) {
    if (ok) UnregisterHotKey(hwnd, paths::kHotkeyClipId);
    ok = (hk.vk != VK_XBUTTON1 && hk.vk != VK_XBUTTON2 && hk.vk != VK_MBUTTON) && (RegisterHotKey(hwnd, paths::kHotkeyClipId, hk.mods | MOD_NOREPEAT, hk.vk) != FALSE);
}
LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* wc = reinterpret_cast<WindowCtx*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (wc && msg == paths::kTrayCallbackMsg) { wc->pendingTray = true; wc->pendingTrayLp = lp; return 0; }
    if (wc && msg == paths::kWakeWindowMsg) { wc->pendingWake = true; return 0; }
    if (wc && wc->wmTaskbar != 0 && msg == wc->wmTaskbar) { wc->pendingTaskbar = true; return 0; }
    switch (msg) {
        case WM_SYSCOMMAND: if (wc && (wp & 0xFFF0) == SC_RESTORE) wc->pendingWake = true; break;
        case WM_NCHITTEST: return IsWindowVisible(hwnd) ? HTCLIENT : HTTRANSPARENT;
        case WM_LBUTTONDBLCLK: if (wc) wc->pendingDblClick = true; return 0;
        case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP:
            if (wc) { wc->mx = static_cast<float>(static_cast<short>(LOWORD(lp))); wc->my = static_cast<float>(static_cast<short>(HIWORD(lp))); if (msg == WM_LBUTTONDOWN) { wc->inp.down = true; wc->pendingPress = true; SetCapture(hwnd); } if (msg == WM_LBUTTONUP) { wc->inp.down = false; wc->pendingRelease = true; ReleaseCapture(); } } return 0;
        case WM_XBUTTONDOWN: if (wc) { wc->capturedVk = (HIWORD(wp) == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2; wc->capturedMods = currentMods(); } return TRUE;
        case WM_MBUTTONDOWN: if (wc) { wc->capturedVk = VK_MBUTTON; wc->capturedMods = currentMods(); } return 0;
        case WM_MOUSEWHEEL: if (wc) wc->pendingWheel += static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA * 44.0f; return 0;
        case WM_KEYDOWN: case WM_SYSKEYDOWN:
            if (wc) {
                if (wp == 'F') wc->keyF = true; else if (wp == VK_ESCAPE) wc->keyEsc = true; else if (wp == VK_SPACE) wc->keySpace = true;
                else if (wp == VK_LEFT) wc->keyLeft = true; else if (wp == VK_RIGHT) wc->keyRight = true;
                else if (wp == 'I') wc->keyI = true; else if (wp == 'O') wc->keyO = true;
                if (wp != VK_CONTROL && wp != VK_MENU && wp != VK_SHIFT && wp != VK_LWIN && wp != VK_RWIN) { wc->capturedVk = static_cast<uint32_t>(wp); wc->capturedMods = currentMods(); }
            } return 0;
        case WM_SIZE: if (wc && wp != SIZE_MINIMIZED) { wc->winW = std::max(1u, static_cast<uint32_t>(LOWORD(lp))); wc->winH = std::max(1u, static_cast<uint32_t>(HIWORD(lp))); wc->resized = true; } return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
        default: break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
void releaseUi(AppRuntime& rt, ClipLibrary& lib, ClipPlayer& pl, std::unique_ptr<UiController>& ui, std::unique_ptr<SceneBg>& bg) {
    rt.playerFullscreen = false; rt.clipEditorOpen = false; rt.capturingHotkey = false; pl.close(); lib.clearThumbs();
    if (ui) { ui->shutdown(); ui.reset(); } if (bg) { bg->shutdown(); bg.reset(); }
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}
void hideToTray(HWND hwnd, bool& vis, AppRuntime& rt, ClipLibrary& lib, ClipPlayer& pl, std::unique_ptr<UiController>& ui, std::unique_ptr<SceneBg>& bg) {
    vis = false; ShowWindow(hwnd, SW_HIDE); releaseUi(rt, lib, pl, ui, bg);
}
bool ensureUi(HWND hwnd, uint32_t w, uint32_t h, std::unique_ptr<SceneBg>& bg, std::unique_ptr<UiController>& ui) {
    if (bg && ui) return true;
    bg = std::make_unique<SceneBg>(); ui = std::make_unique<UiController>();
    if (!bg->init(hwnd, w, h) || !ui->init(*bg)) { ui.reset(); bg.reset(); return false; } return true;
}
void showFront(HWND hwnd, uint32_t w, uint32_t h, bool& vis, AppRuntime& rt, std::unique_ptr<SceneBg>& bg, std::unique_ptr<UiController>& ui) {
    vis = true; ShowWindow(hwnd, SW_SHOW); ShowWindow(hwnd, SW_RESTORE); BringWindowToTop(hwnd);
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow(hwnd); rt.openAnim = 0.f; ensureUi(hwnd, w, h, bg, ui);
}
void syncFullscreen(HWND hwnd, bool fs, bool& wasFs, RECT& rc) {
    if (fs == wasFs) return; wasFs = fs;
    const DWORD pref = fs ? 1u : 2u; DwmSetWindowAttribute(hwnd, 33, &pref, sizeof(pref));
    if (fs) { GetWindowRect(hwnd, &rc); MONITORINFO mi{sizeof(mi)}; GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi); SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW); }
    else SetWindowPos(hwnd, HWND_NOTOPMOST, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
}
void applyFrameResult(HWND hwnd, const FrameResult& fr, AppSettings& cfg, AppRuntime& rt, ClipEngine& eng, ClipLibrary& lib,
                      ClipPlayer& pl, std::unique_ptr<UiController>& ui, std::unique_ptr<SceneBg>& bg, bool& vis, bool& run, bool& hkOk, startup::TrayIcon& tray) {
    if (fr.titlebarDrag && !rt.playerFullscreen) { ReleaseCapture(); SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0); }
    if (fr.trayClicked) { ShowWindow(hwnd, SW_MINIMIZE); releaseUi(rt, lib, pl, ui, bg); }
    if (fr.closeClicked) { if (cfg.startup.closeToTray) { hideToTray(hwnd, vis, rt, lib, pl, ui, bg); tray.showBalloon(L"Snapback Running", L"Click tray icon to reopen."); } else run = false; }
    if (fr.clipNowClicked) eng.triggerClip();
    if (fr.openFolderClicked) startup::openFolderInExplorer(cfg.clip.outputFolder);
    if (!fr.revealClipPath.empty()) startup::openFolderInExplorer(std::filesystem::path(fr.revealClipPath).parent_path().wstring(), fr.revealClipPath);
    if (fr.browseFolderClicked) { std::wstring ch; if (settings::browseFolderDialog(hwnd, ch)) { cfg.clip.outputFolder = ch; lib.scanFolder(ch); settings::save(cfg); eng.updateConfig(cfg); rt.toast = {L"Output folder updated", 2.0f, 2.0f}; } }
    if (fr.refreshWindowsClicked) eng.refreshWindowsNow(); if (fr.refreshClipsClicked) lib.scanFolder(cfg.clip.outputFolder);
    if (fr.resetClicked) { cfg = AppSettings{}; cfg.clip.outputFolder = paths::defaultClipsRoot(); rt.toast = {L"Defaults restored", 2.0f, 2.0f}; }
    if (fr.settingsDirty || fr.resetClicked) { settings::save(cfg); eng.updateConfig(cfg); registerClipHotkey(hwnd, cfg.clip.hotkey, hkOk); startup::setRunOnStartup(cfg.startup.runOnStartup, cfg.startup.startMinimized); }
}
} // namespace
} // namespace snapback

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdLine, int) {
    using namespace snapback;
    winrt::init_apartment(winrt::apartment_type::single_threaded); MFStartup(MF_VERSION);
    HANDLE instMtx = CreateMutexW(nullptr, TRUE, L"Local\\SnapbackSingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND ex = FindWindowW(paths::kWindowClass, nullptr)) PostMessageW(ex, paths::kWakeWindowMsg, 0, 0);
        if (instMtx) CloseHandle(instMtx); MFShutdown(); winrt::uninit_apartment(); return 0;
    }
    const UINT wmTaskbar = RegisterWindowMessageW(L"TaskbarCreated");
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) SetProcessDPIAware();
    const bool startMin = (cmdLine && (std::wcsstr(cmdLine, L"--minimized") || std::wcsstr(cmdLine, L"--tray")));
    WindowCtx wc{}; wc.winW = kWinW; wc.winH = kWinH; wc.wmTaskbar = wmTaskbar; HICON bigIco = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(101), IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR));
    HICON smIco = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
    WNDCLASSEXW cls{sizeof(cls), CS_OWNDC | CS_DBLCLKS, wndProc, 0, 0, inst, bigIco, LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr, paths::kWindowClass, smIco}; RegisterClassExW(&cls);
    const int sx = (GetSystemMetrics(SM_CXSCREEN) - static_cast<int>(kWinW)) / 2, sy = (GetSystemMetrics(SM_CYSCREEN) - static_cast<int>(kWinH)) / 2;
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_NOREDIRECTIONBITMAP, paths::kWindowClass, paths::kWindowTitle, WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN, sx, sy, kWinW, kWinH, nullptr, nullptr, inst, nullptr);
    if (!hwnd) return 1; SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&wc));
    const DWORD pref = 2; DwmSetWindowAttribute(hwnd, 33, &pref, sizeof(pref)); AppSettings cfg{};
    if (!settings::load(cfg)) { startup::setRunOnStartup(cfg.startup.runOnStartup, cfg.startup.startMinimized); settings::save(cfg); }
    else cfg.startup.runOnStartup = startup::isRunOnStartupEnabled();
    bool hkOk = false; registerClipHotkey(hwnd, cfg.clip.hotkey, hkOk); startup::TrayIcon tray; tray.init(hwnd, inst, L"Snapback — Ready");
    ClipEngine engine; ClipLibrary lib; ClipPlayer player; lib.scanFolder(cfg.clip.outputFolder); engine.start(cfg);
    std::unique_ptr<SceneBg> bg; std::unique_ptr<UiController> ui; bool windowVisible = !(startMin && cfg.startup.startMinimized), wasFs = false;
    RECT restoreRc{sx, sy, sx + static_cast<LONG>(kWinW), sy + static_cast<LONG>(kWinH)};
    if (windowVisible && ensureUi(hwnd, kWinW, kWinH, bg, ui)) ShowWindow(hwnd, SW_SHOW);
    else { windowVisible = false; ShowWindow(hwnd, SW_HIDE); SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1)); }
    AppRuntime rt{}; LARGE_INTEGER freq{}, tPrev{}, tNow{}; QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&tPrev);
    ULONGLONG lastHkMs = 0; float parX = 0.f, parY = 0.f; bool running = true, hkWas = false; MSG msg{};
    while (running) {
        bool wantClip = false;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { running = false; break; }
            if (msg.message == WM_HOTKEY && msg.wParam == paths::kHotkeyClipId) wantClip = true;
            TranslateMessage(&msg); DispatchMessageW(&msg);
        }
        if (!running) break;
        if (wc.pendingTaskbar) { wc.pendingTaskbar = false; tray.shutdown(); tray.init(hwnd, inst, L"Snapback — Ready"); }
        if (wc.pendingTray) {
            wc.pendingTray = false;
            const auto tc = tray.handleMessage(hwnd, wc.pendingTrayLp);
            if (tc == startup::TrayCommand::ShowWindow) showFront(hwnd, wc.winW, wc.winH, windowVisible, rt, bg, ui);
            else if (tc == startup::TrayCommand::ClipNow) wantClip = true;
            else if (tc == startup::TrayCommand::OpenFolder) startup::openFolderInExplorer(cfg.clip.outputFolder);
            else if (tc == startup::TrayCommand::Quit) running = false;
        }
        if (wc.pendingWake) { wc.pendingWake = false; showFront(hwnd, wc.winW, wc.winH, windowVisible, rt, bg, ui); }
        if (rt.capturingHotkey && wc.capturedVk != 0) {
            if (wc.capturedVk == VK_ESCAPE) rt.capturingHotkey = false;
            else { cfg.clip.hotkey = {wc.capturedMods, wc.capturedVk}; registerClipHotkey(hwnd, cfg.clip.hotkey, hkOk); settings::save(cfg); engine.updateConfig(cfg); rt.capturingHotkey = false; rt.toast = {L"Hotkey set: " + winenum::formatHotkey(cfg.clip.hotkey), 2.2f, 2.2f}; }
        }
        wc.capturedVk = 0;
        if (wc.keyEsc) {
            if (rt.playerFullscreen) rt.playerFullscreen = false;
            else if (rt.activeTab == AppTab::Clips && rt.clipEditorOpen) { rt.clipEditorOpen = false; player.close(); }
        }
        if (wc.keyF && rt.activeTab == AppTab::Clips && player.isOpen()) { rt.playerFullscreen = !rt.playerFullscreen; rt.fsIdleSec = 0.f; }
        if (wc.keySpace && rt.activeTab == AppTab::Clips && player.isOpen()) player.togglePlay();
        if (rt.activeTab == AppTab::Clips && player.isOpen()) {
            const double step = player.isPlaying() ? 1.0 : 0.05;
            if (wc.keyLeft) player.stepBy(-step);
            if (wc.keyRight) player.stepBy(step);
            if (const double dur = player.durationSec(); dur > 0.5) {
                if (wc.keyI) { rt.trimInNorm = std::clamp(static_cast<float>(player.positionSec() / dur), 0.f, std::max(0.f, rt.trimOutNorm - 0.03f)); player.setPreviewRange(rt.trimInNorm * dur, rt.trimOutNorm * dur); }
                if (wc.keyO) { rt.trimOutNorm = std::clamp(static_cast<float>(player.positionSec() / dur), std::min(1.f, rt.trimInNorm + 0.03f), 1.f); player.setPreviewRange(rt.trimInNorm * dur, rt.trimOutNorm * dur); }
            }
        }
        wc.keyEsc = wc.keyF = wc.keySpace = wc.keyLeft = wc.keyRight = wc.keyI = wc.keyO = false; const bool hkDown = winenum::isHotkeyDown(cfg.clip.hotkey);
        if (const ULONGLONG nowMs = GetTickCount64(); !rt.capturingHotkey && (wantClip || (!hkOk && hkDown && !hkWas)) && (nowMs - lastHkMs >= 450ULL)) { lastHkMs = nowMs; engine.triggerClip(); }
        hkWas = hkDown;
        if (std::wstring savedClip, saveErr; engine.consumeSavedClip(savedClip, saveErr)) {
            if (!savedClip.empty()) { rt.clipPulse = 1.0f; lib.scanFolder(cfg.clip.outputFolder); rt.toast = {L"Clip saved!", 2.4f, 2.4f}; tray.showBalloon(L"Snapback Saved", std::filesystem::path(savedClip).filename().wstring()); }
            else if (!saveErr.empty()) rt.toast = {saveErr, 2.4f, 2.4f};
        }
        syncFullscreen(hwnd, rt.playerFullscreen, wasFs, restoreRc);
        if (!windowVisible || IsIconic(hwnd)) {
            if (bg || ui) releaseUi(rt, lib, player, ui, bg);
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 120, QS_ALLINPUT); QueryPerformanceCounter(&tPrev); continue;
        }
        if (!bg || !ui) { if (!ensureUi(hwnd, wc.winW, wc.winH, bg, ui)) { MsgWaitForMultipleObjects(0, nullptr, FALSE, 120, QS_ALLINPUT); continue; } }
        QueryPerformanceCounter(&tNow);
        const float dt = std::clamp(static_cast<float>(tNow.QuadPart - tPrev.QuadPart) / freq.QuadPart, 0.001f, 0.05f);
        tPrev = tNow; rt.elapsedSec += dt; rt.openAnim = std::min(1.f, rt.openAnim + dt * 4.2f); rt.tabAnim = std::min(1.f, rt.tabAnim + dt * 3.1f);
        rt.clipPulse = std::max(0.f, rt.clipPulse - dt * 1.8f); if (rt.toast.timer > 0.f) rt.toast.timer = std::max(0.f, rt.toast.timer - dt);
        rt.engine = engine.telemetrySnapshot();
        if (wc.resized) { ui->onResize(lib, player); bg->resize(wc.winW, wc.winH); wc.resized = false; }
        wc.inp.mx = wc.mx; wc.inp.my = wc.my; wc.inp.pressed = wc.pendingPress; wc.inp.released = wc.pendingRelease;
        const bool dbl = wc.pendingDblClick; wc.pendingDblClick = false; wc.inp.dt = dt; wc.inp.wheelDelta = wc.pendingWheel; wc.pendingPress = wc.pendingRelease = false; wc.pendingWheel = 0.f;
        if (rt.activeTab == AppTab::Clips && !rt.playerFullscreen && !rt.clipEditorOpen && wc.inp.openDropdownId == 0) rt.clipsScroll = std::max(0.f, rt.clipsScroll - wc.inp.wheelDelta);
        if (std::abs(wc.mx - rt.lastMouseX) > 1.5f || std::abs(wc.my - rt.lastMouseY) > 1.5f || wc.inp.pressed) { rt.lastMouseX = wc.mx; rt.lastMouseY = wc.my; rt.fsIdleSec = 0.f; }
        else if (rt.playerFullscreen) rt.fsIdleSec += dt;
        parX = theme::springStep(parX, std::clamp((wc.mx / static_cast<float>(std::max(1u, wc.winW))) * 2.f - 1.f, -1.f, 1.f), 7.5f, dt, cfg.style.smoothAnims);
        parY = theme::springStep(parY, std::clamp((wc.my / static_cast<float>(std::max(1u, wc.winH))) * 2.f - 1.f, -1.f, 1.f), 7.5f, dt, cfg.style.smoothAnims);
        const FrameResult fr = ui->render(*bg, cfg, rt, wc.inp, dbl, engine, lib, player, parX, parY);
        bg->endFrame(true, rt.playerFullscreen ? 0.f : cfg.style.cornerRadius);
        applyFrameResult(hwnd, fr, cfg, rt, engine, lib, player, ui, bg, windowVisible, running, hkOk, tray);
    }
    if (hkOk) UnregisterHotKey(hwnd, paths::kHotkeyClipId);
    settings::save(cfg); player.close(); engine.stop(); tray.shutdown(); if (ui) ui->shutdown(); if (bg) bg->shutdown(); if (instMtx) CloseHandle(instMtx); MFShutdown(); winrt::uninit_apartment(); return 0;
}
