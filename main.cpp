// main.cpp — C++20, Windows 10/11 x64. DPI-aware resizable Obsidian Studio host, demand-driven 0% idle GPU loop.
#include "clip_engine.hpp"
#include "clip_library.hpp"
#include "clip_player.hpp"
#include "mf_trim.hpp"
#include "paths.hpp"
#include "settings.hpp"
#include "startup.hpp"
#include "ui_tabs.hpp"
#include "window_enum.hpp"

#include <dwmapi.h>
#include <mfapi.h>
#include <windowsx.h>
#include <winrt/base.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <filesystem>
#include <memory>

namespace snapback {
namespace {
constexpr float kDefaultDipW = 1040.f, kDefaultDipH = 640.f;
constexpr float kMinDipW = 860.f, kMinDipH = 560.f;

uint32_t currentMods() {
    return ((GetAsyncKeyState(VK_CONTROL) & 0x8000) ? MOD_CONTROL : 0) |
           ((GetAsyncKeyState(VK_MENU) & 0x8000) ? MOD_ALT : 0) |
           ((GetAsyncKeyState(VK_SHIFT) & 0x8000) ? MOD_SHIFT : 0);
}

void registerClipHotkey(HWND hwnd, const HotkeyBind& hk, bool& ok) {
    if (ok) UnregisterHotKey(hwnd, paths::kHotkeyClipId);
    ok = (hk.vk != VK_XBUTTON1 && hk.vk != VK_XBUTTON2 && hk.vk != VK_MBUTTON) &&
         (RegisterHotKey(hwnd, paths::kHotkeyClipId, hk.mods | MOD_NOREPEAT, hk.vk) != FALSE);
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* wc = reinterpret_cast<WindowCtx*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (wc && msg == paths::kTrayCallbackMsg) { wc->pendingTray = true; wc->pendingTrayLp = lp; return 0; }
    if (wc && msg == paths::kWakeWindowMsg) { wc->pendingWake = true; return 0; }
    if (wc && wc->wmTaskbar != 0 && msg == wc->wmTaskbar) { wc->pendingTaskbar = true; return 0; }

    switch (msg) {
        case WM_NCACTIVATE:
            return TRUE;
        case WM_NCCALCSIZE:
            if (wp == TRUE) {
                if (IsZoomed(hwnd)) {
                    auto* p = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
                    MONITORINFO mi{sizeof(mi)};
                    if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) p->rgrc[0] = mi.rcWork;
                }
                return 0;
            }
            break;
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            const float sc = wc ? (wc->dpi / 96.f) : 1.f;
            mmi->ptMinTrackSize.x = static_cast<LONG>(std::round(kMinDipW * sc));
            mmi->ptMinTrackSize.y = static_cast<LONG>(std::round(kMinDipH * sc));
            return 0;
        }
        case WM_NCHITTEST: {
            if (!IsWindowVisible(hwnd)) return HTTRANSPARENT;
            RECT rc{}; GetWindowRect(hwnd, &rc);
            const int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
            const float sc = wc ? (wc->dpi / 96.f) : 1.f;
            const int b = static_cast<int>(std::round(6.f * sc));
            if (!IsZoomed(hwnd)) {
                const bool L = x < rc.left + b, R = x >= rc.right - b, T = y < rc.top + b, B = y >= rc.bottom - b;
                if (T && L) return HTTOPLEFT; if (T && R) return HTTOPRIGHT;
                if (B && L) return HTBOTTOMLEFT; if (B && R) return HTBOTTOMRIGHT;
                if (L) return HTLEFT; if (R) return HTRIGHT; if (T) return HTTOP; if (B) return HTBOTTOM;
            }
            const int tbH = static_cast<int>(std::round(40.f * sc));
            const int capRight = static_cast<int>(std::round(126.f * sc));
            if (y < rc.top + tbH && x < rc.right - capRight) return HTCAPTION;
            return HTCLIENT;
        }
        case WM_SETCURSOR:
            if (wc && LOWORD(lp) == HTCLIENT) {
                const LPCWSTR id = (wc->inp.cursor == CursorKind::Hand) ? IDC_HAND
                                 : (wc->inp.cursor == CursorKind::SizeWE ? IDC_SIZEWE : IDC_ARROW);
                SetCursor(LoadCursorW(nullptr, id));
                return TRUE;
            }
            break;
        case WM_DPICHANGED:
            if (wc) {
                wc->dpi = static_cast<float>(HIWORD(wp));
                if (const auto* sug = reinterpret_cast<const RECT*>(lp)) {
                    SetWindowPos(hwnd, nullptr, sug->left, sug->top, sug->right - sug->left, sug->bottom - sug->top, SWP_NOZORDER | SWP_NOACTIVATE);
                }
                wc->resized = true; wc->inputDirty = true;
            }
            return 0;
        case WM_SYSCOMMAND:
            if (wc && (wp & 0xFFF0) == SC_RESTORE) wc->pendingWake = true;
            break;
        case WM_LBUTTONDBLCLK:
            if (wc) { wc->pendingDblClick = true; wc->inputDirty = true; }
            return 0;
        case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP:
            if (wc) {
                const float sc = wc->dpi / 96.f;
                wc->mx = static_cast<float>(GET_X_LPARAM(lp)) / sc;
                wc->my = static_cast<float>(GET_Y_LPARAM(lp)) / sc;
                wc->inputDirty = true;
                if (!wc->mouseTracked) {
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                    TrackMouseEvent(&tme); wc->mouseTracked = true;
                }
                if (msg == WM_LBUTTONDOWN) { wc->inp.down = true; wc->pendingPress = true; SetCapture(hwnd); }
                if (msg == WM_LBUTTONUP) { wc->inp.down = false; wc->pendingRelease = true; ReleaseCapture(); }
            }
            return 0;
        case WM_MOUSELEAVE:
            if (wc) { wc->mouseTracked = false; wc->mx = wc->my = -10000.f; wc->inputDirty = true; }
            return 0;
        case WM_XBUTTONDOWN:
            if (wc) { wc->capturedVk = (HIWORD(wp) == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2; wc->capturedMods = currentMods(); wc->inputDirty = true; }
            return TRUE;
        case WM_MBUTTONDOWN:
            if (wc) { wc->capturedVk = VK_MBUTTON; wc->capturedMods = currentMods(); wc->inputDirty = true; }
            return 0;
        case WM_MOUSEWHEEL:
            if (wc) { wc->pendingWheel += static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA * 48.f; wc->inputDirty = true; }
            return 0;
        case WM_KEYDOWN: case WM_SYSKEYDOWN:
            if (msg == WM_SYSKEYDOWN && wp == VK_F4) break; // Allow Alt+F4 cleanly
            if (wc) {
                wc->inputDirty = true;
                if (wp == 'F') wc->keyF = true; else if (wp == VK_ESCAPE) wc->keyEsc = true; else if (wp == VK_SPACE) wc->keySpace = true;
                else if (wp == VK_LEFT) wc->keyLeft = true; else if (wp == VK_RIGHT) wc->keyRight = true;
                else if (wp == 'I') wc->keyI = true; else if (wp == 'O') wc->keyO = true; else if (wp == 'M') wc->keyM = true;
                if (wp != VK_CONTROL && wp != VK_MENU && wp != VK_SHIFT && wp != VK_LWIN && wp != VK_RWIN) {
                    wc->capturedVk = static_cast<uint32_t>(wp); wc->capturedMods = currentMods();
                }
            }
            return 0;
        case WM_PAINT:
            ValidateRect(hwnd, nullptr);
            return 0;
        case WM_SIZE:
            if (wc && wp != SIZE_MINIMIZED) {
                wc->winW = std::max(1u, static_cast<uint32_t>(LOWORD(lp)));
                wc->winH = std::max(1u, static_cast<uint32_t>(HIWORD(lp)));
                wc->resized = true; wc->inputDirty = true;
            }
            return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
        default: break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void releaseUi(AppRuntime& rt, ClipEngine& eng, ClipLibrary& lib, ClipPlayer& pl,
               std::unique_ptr<UiController>& ui, std::unique_ptr<SceneBg>& bg) {
    eng.setUiVisible(false);
    rt.playerFullscreen = false; rt.clipEditorOpen = false; rt.capturingHotkey = false;
    pl.close(); lib.clearThumbs();
    if (ui) { ui->shutdown(); ui.reset(); }
    if (bg) { bg->shutdown(); bg.reset(); }
    if (!eng.isCapturingActive()) {
        SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    }
}

void hideToTray(HWND hwnd, bool& vis, AppRuntime& rt, ClipEngine& eng, ClipLibrary& lib, ClipPlayer& pl,
                std::unique_ptr<UiController>& ui, std::unique_ptr<SceneBg>& bg) {
    vis = false; ShowWindow(hwnd, SW_HIDE); releaseUi(rt, eng, lib, pl, ui, bg);
}

bool ensureUi(HWND hwnd, uint32_t w, uint32_t h, float dpi, std::unique_ptr<SceneBg>& bg, std::unique_ptr<UiController>& ui) {
    if (bg && ui) return true;
    bg = std::make_unique<SceneBg>(); ui = std::make_unique<UiController>();
    if (!bg->init(hwnd, w, h) || !ui->init(*bg, dpi)) { ui.reset(); bg.reset(); return false; }
    return true;
}

void showFront(HWND hwnd, uint32_t w, uint32_t h, float dpi, bool& vis, bool& libScanned,
               const std::wstring& clipDir, ClipEngine& eng, ClipLibrary& lib, AppRuntime& rt,
               std::unique_ptr<SceneBg>& bg, std::unique_ptr<UiController>& ui) {
    vis = true; eng.setUiVisible(true);
    if (!libScanned) { lib.scanFolderAsync(clipDir); libScanned = true; }
    ShowWindow(hwnd, SW_SHOW); if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    BringWindowToTop(hwnd); SetForegroundWindow(hwnd);
    rt.tabAnim = 0.25f; ensureUi(hwnd, w, h, dpi, bg, ui);
}

void syncFullscreen(HWND hwnd, bool fs, bool& wasFs, RECT& rc, bool& wasMax) {
    if (fs == wasFs) return;
    wasFs = fs;
    const DWORD pref = fs ? 1u : 2u; DwmSetWindowAttribute(hwnd, 33, &pref, sizeof(pref));
    if (fs) {
        wasMax = (IsZoomed(hwnd) != FALSE);
        if (wasMax) ShowWindow(hwnd, SW_RESTORE);
        GetWindowRect(hwnd, &rc);
        MONITORINFO mi{sizeof(mi)}; GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    } else {
        SetWindowPos(hwnd, HWND_NOTOPMOST, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        if (wasMax) ShowWindow(hwnd, SW_MAXIMIZE);
    }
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
    const bool portable = (cmdLine && std::wcsstr(cmdLine, L"--portable") != nullptr);

    HICON bigIco = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(101), IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR));
    HICON smIco = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
    WNDCLASSEXW cls{sizeof(cls), CS_DBLCLKS, wndProc, 0, 0, inst, bigIco, LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr, paths::kWindowClass, smIco};
    RegisterClassExW(&cls);

    const UINT sysDpi = GetDpiForSystem();
    const float initScale = static_cast<float>(sysDpi) / 96.f;
    const uint32_t initW = static_cast<uint32_t>(std::round(kDefaultDipW * initScale));
    const uint32_t initH = static_cast<uint32_t>(std::round(kDefaultDipH * initScale));
    const int sx = (GetSystemMetrics(SM_CXSCREEN) - static_cast<int>(initW)) / 2;
    const int sy = (GetSystemMetrics(SM_CYSCREEN) - static_cast<int>(initH)) / 2;

    WindowCtx wc{}; wc.winW = initW; wc.winH = initH; wc.dpi = static_cast<float>(sysDpi); wc.wmTaskbar = wmTaskbar;
    const DWORD style = WS_POPUP | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_CLIPCHILDREN;
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_NOREDIRECTIONBITMAP, paths::kWindowClass, paths::kWindowTitle,
                                style, sx, sy, static_cast<int>(initW), static_cast<int>(initH), nullptr, nullptr, inst, nullptr);
    if (!hwnd) return 1;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&wc));
    wc.dpi = static_cast<float>(GetDpiForWindow(hwnd));
    const DWORD pref = 2; DwmSetWindowAttribute(hwnd, 33, &pref, sizeof(pref));
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    RECT cr{}; GetClientRect(hwnd, &cr);
    wc.winW = std::max(1u, static_cast<uint32_t>(cr.right - cr.left));
    wc.winH = std::max(1u, static_cast<uint32_t>(cr.bottom - cr.top));

    AppSettings cfg{};
    if (!settings::load(cfg)) {
        if (portable) cfg.startup.runOnStartup = false;
        else startup::setRunOnStartup(cfg.startup.runOnStartup, cfg.startup.startMinimized);
        settings::save(cfg);
    } else if (!portable) {
        cfg.startup.runOnStartup = startup::isRunOnStartupEnabled();
    }

    bool hkOk = false; registerClipHotkey(hwnd, cfg.clip.hotkey, hkOk);
    startup::TrayIcon tray; tray.init(hwnd, inst, L"Snapback — Ready");
    ClipEngine engine; ClipLibrary lib; ClipPlayer player; trim::ClipExporter exporter;

    std::unique_ptr<SceneBg> bg; std::unique_ptr<UiController> ui;
    bool windowVisible = !(startMin && cfg.startup.startMinimized), libScanned = false, wasFs = false, wasMax = false;
    engine.setUiVisible(windowVisible);
    engine.start(cfg);
    RECT restoreRc{sx, sy, sx + static_cast<LONG>(initW), sy + static_cast<LONG>(initH)};
    if (windowVisible && ensureUi(hwnd, wc.winW, wc.winH, wc.dpi, bg, ui)) {
        lib.scanFolderAsync(cfg.clip.outputFolder); libScanned = true;
        ShowWindow(hwnd, SW_SHOW);
    } else {
        windowVisible = false; ShowWindow(hwnd, SW_HIDE);
        SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    }

    AppRuntime rt{}; LARGE_INTEGER freq{}, tPrev{}, tNow{}; QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&tPrev);
    ULONGLONG lastHkMs = 0, lastTelMs = 0, pendingSaveSinceMs = 0;
    uint64_t seenWinGen = 0;
    bool running = true, hkWas = false, dirty = true, pendingSave = false, pendingEngPush = false;
    MSG msg{};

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
            if (tc == startup::TrayCommand::ShowWindow) { showFront(hwnd, wc.winW, wc.winH, wc.dpi, windowVisible, libScanned, cfg.clip.outputFolder, engine, lib, rt, bg, ui); dirty = true; }
            else if (tc == startup::TrayCommand::ClipNow) wantClip = true;
            else if (tc == startup::TrayCommand::OpenFolder) startup::openFolderInExplorer(cfg.clip.outputFolder);
            else if (tc == startup::TrayCommand::Quit) running = false;
        }
        if (wc.pendingWake) { wc.pendingWake = false; showFront(hwnd, wc.winW, wc.winH, wc.dpi, windowVisible, libScanned, cfg.clip.outputFolder, engine, lib, rt, bg, ui); dirty = true; }

        if (rt.capturingHotkey && wc.capturedVk != 0) {
            if (wc.capturedVk == VK_ESCAPE) rt.capturingHotkey = false;
            else {
                cfg.clip.hotkey = {wc.capturedMods, wc.capturedVk};
                registerClipHotkey(hwnd, cfg.clip.hotkey, hkOk); settings::save(cfg); engine.updateConfig(cfg);
                rt.capturingHotkey = false; rt.toast = {L"Hotkey set: " + winenum::formatHotkey(cfg.clip.hotkey), 2.2f, 2.2f};
            }
            dirty = true;
        }
        wc.capturedVk = 0;

        if (wc.keyEsc) {
            if (wc.inp.openDropdownId != 0) wc.inp.openDropdownId = 0;
            else if (rt.playerFullscreen) rt.playerFullscreen = false;
            else if (rt.activeTab == AppTab::Clips && rt.clipEditorOpen) { rt.clipEditorOpen = false; player.close(); }
            dirty = true;
        }
        if (wc.keyF && rt.activeTab == AppTab::Clips && player.isOpen()) { rt.playerFullscreen = !rt.playerFullscreen; rt.fsIdleSec = 0.f; dirty = true; }
        if (wc.keySpace && rt.activeTab == AppTab::Clips && player.isOpen()) { player.togglePlay(); dirty = true; }
        if (wc.keyM && rt.activeTab == AppTab::Clips && player.isOpen()) { rt.playerMuted = !rt.playerMuted; player.setVolume(rt.playerMuted ? 0.f : rt.savedVolume); dirty = true; }
        if (rt.activeTab == AppTab::Clips && player.isOpen()) {
            const double step = player.isPlaying() ? 1.0 : 0.05;
            if (wc.keyLeft) { player.stepBy(-step); dirty = true; }
            if (wc.keyRight) { player.stepBy(step); dirty = true; }
            if (const double dur = player.durationSec(); dur > 0.5) {
                if (wc.keyI) { rt.trimInNorm = std::clamp(static_cast<float>(player.positionSec() / dur), 0.f, std::max(0.f, rt.trimOutNorm - 0.02f)); player.setPreviewRange(rt.trimInNorm * dur, rt.trimOutNorm * dur); dirty = true; }
                if (wc.keyO) { rt.trimOutNorm = std::clamp(static_cast<float>(player.positionSec() / dur), std::min(1.f, rt.trimInNorm + 0.02f), 1.f); player.setPreviewRange(rt.trimInNorm * dur, rt.trimOutNorm * dur); dirty = true; }
            }
        }
        wc.keyEsc = wc.keyF = wc.keySpace = wc.keyLeft = wc.keyRight = wc.keyI = wc.keyO = wc.keyM = false;

        const ULONGLONG nowMs = GetTickCount64();
        const bool hkDown = (!hkOk) ? winenum::isHotkeyDown(cfg.clip.hotkey) : false;
        if (!rt.capturingHotkey && (wantClip || (!hkOk && hkDown && !hkWas)) && (nowMs - lastHkMs >= 450ULL)) { lastHkMs = nowMs; engine.triggerClip(); dirty = true; }
        hkWas = hkDown;

        if (std::wstring savedClip, saveErr; engine.consumeSavedClip(savedClip, saveErr)) {
            if (!savedClip.empty()) {
                rt.clipPulse = 1.0f;
                if (windowVisible) lib.scanFolderAsync(cfg.clip.outputFolder);
                else libScanned = false;
                rt.toast = {L"Clip saved!", 2.4f, 2.4f};
                tray.showBalloon(L"Snapback Saved", std::filesystem::path(savedClip).filename().wstring());
            } else if (!saveErr.empty()) rt.toast = {saveErr, 2.4f, 2.4f};
            dirty = true;
        }

        // Flush debounced settings & engine updates once drag releases or 300ms elapsed
        if ((pendingSave || pendingEngPush) && (!wc.inp.down || nowMs - pendingSaveSinceMs >= 300ULL)) {
            if (pendingEngPush) { engine.updateConfig(cfg); pendingEngPush = false; }
            if (pendingSave && !wc.inp.down) { settings::save(cfg); pendingSave = false; }
        }

        syncFullscreen(hwnd, rt.playerFullscreen, wasFs, restoreRc, wasMax);
        if (!windowVisible || IsIconic(hwnd)) {
            if (bg || ui) releaseUi(rt, engine, lib, player, ui, bg);
            MsgWaitForMultipleObjects(0, nullptr, FALSE, hkOk ? 250u : 50u, QS_ALLINPUT);
            QueryPerformanceCounter(&tPrev); continue;
        }
        if (!bg || !ui) {
            engine.setUiVisible(true);
            if (!libScanned) { lib.scanFolderAsync(cfg.clip.outputFolder); libScanned = true; }
            if (!ensureUi(hwnd, wc.winW, wc.winH, wc.dpi, bg, ui)) { MsgWaitForMultipleObjects(0, nullptr, FALSE, 120, QS_ALLINPUT); continue; }
            dirty = true;
        }
        if (bg->isOccluded()) { MsgWaitForMultipleObjects(0, nullptr, FALSE, 120, QS_ALLINPUT); QueryPerformanceCounter(&tPrev); continue; }

        if (lib.pollUpdates() || ui->consumeAsyncReady() || player.consumeNewFrameFlag()) dirty = true;
        if (const uint64_t wg = engine.windowsGeneration(); wg != seenWinGen) { seenWinGen = wg; dirty = true; }
        const ULONGLONG telCadence = rt.engine.capturing ? 120ULL : 1000ULL;
        if (nowMs - lastTelMs >= telCadence) {
            lastTelMs = nowMs;
            const auto fresh = engine.telemetrySnapshot();
            const bool telChanged = (fresh.capturing != rt.engine.capturing || fresh.armed != rt.engine.armed ||
                                     fresh.pausedOccluded != rt.engine.pausedOccluded || fresh.armedHwnd != rt.engine.armedHwnd ||
                                     fresh.encodeW != rt.engine.encodeW || fresh.encodeH != rt.engine.encodeH ||
                                     fresh.statusLine != rt.engine.statusLine ||
                                     std::round(fresh.bufferedSec) != std::round(rt.engine.bufferedSec) ||
                                     std::round(fresh.processWsMb * 10.0) != std::round(rt.engine.processWsMb * 10.0) ||
                                     (fresh.capturing && (std::round(fresh.gameAudioPeak * 20.f) != std::round(rt.engine.gameAudioPeak * 20.f) ||
                                                          std::round(fresh.micAudioPeak * 20.f) != std::round(rt.engine.micAudioPeak * 20.f))));
            rt.engine = fresh;
            if (telChanged) dirty = true;
        }
        if (wc.inputDirty || wc.resized) { wc.inputDirty = false; dirty = true; }
        if (rt.playerFullscreen && player.isPlaying() && rt.fsIdleSec < 2.4f) dirty = true;
        if (exporter.isBusy()) dirty = true;

        if (!dirty) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, hkOk ? 180u : 45u, QS_ALLINPUT);
            QueryPerformanceCounter(&tPrev); continue;
        }

        bg->waitFrameReady(16);
        QueryPerformanceCounter(&tNow);
        const float dt = std::clamp(static_cast<float>(tNow.QuadPart - tPrev.QuadPart) / freq.QuadPart, 0.001f, 0.05f);
        tPrev = tNow;
        rt.elapsedSec += dt;
        rt.tabAnim = std::min(1.f, rt.tabAnim + dt * 7.5f);
        rt.clipPulse = std::max(0.f, rt.clipPulse - dt * 2.2f);
        if (rt.toast.timer > 0.f) rt.toast.timer = std::max(0.f, rt.toast.timer - dt);
        rt.windowMaximized = (IsZoomed(hwnd) != FALSE);

        if (wc.resized) { ui->setDpi(wc.dpi); ui->onResize(); bg->resize(wc.winW, wc.winH); wc.resized = false; }
        bg->setCornerRadius((rt.playerFullscreen || rt.windowMaximized) ? 0.f : 12.f * (wc.dpi / 96.f));

        wc.inp.mx = wc.mx; wc.inp.my = wc.my; wc.inp.pressed = wc.pendingPress; wc.inp.released = wc.pendingRelease;
        const bool dbl = wc.pendingDblClick; wc.pendingDblClick = false;
        wc.inp.dt = dt; wc.inp.wheelDelta = wc.pendingWheel;
        wc.pendingPress = wc.pendingRelease = false; wc.pendingWheel = 0.f;

        if (wc.inp.openDropdownId == 0 && std::abs(wc.inp.wheelDelta) > 0.1f) {
            if (rt.activeTab == AppTab::Clips && !rt.playerFullscreen && !rt.clipEditorOpen) rt.clipsScroll = std::max(0.f, rt.clipsScroll - wc.inp.wheelDelta);
            else if (rt.activeTab == AppTab::Setup) rt.settingsScroll = std::max(0.f, rt.settingsScroll - wc.inp.wheelDelta);
        }
        if (std::abs(wc.mx - rt.lastMouseX) > 1.5f || std::abs(wc.my - rt.lastMouseY) > 1.5f || wc.inp.pressed) {
            rt.lastMouseX = wc.mx; rt.lastMouseY = wc.my; rt.fsIdleSec = 0.f;
        } else if (rt.playerFullscreen) {
            rt.fsIdleSec += dt;
        }

        const FrameResult fr = ui->render(*bg, cfg, rt, wc.inp, dbl, engine, lib, player, exporter);
        bg->present(true);

        dirty = fr.anyAnimating || (wc.inp.down && wc.inp.activeId != 0) || player.isPlaying();

        if (fr.trayClicked) { ShowWindow(hwnd, SW_MINIMIZE); releaseUi(rt, engine, lib, player, ui, bg); }
        if (fr.maxClicked) { ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE); dirty = true; }
        if (fr.closeClicked) {
            if (cfg.startup.closeToTray) { hideToTray(hwnd, windowVisible, rt, engine, lib, player, ui, bg); tray.showBalloon(L"Snapback Running", L"Click tray icon to reopen."); }
            else running = false;
        }
        if (fr.clipNowClicked) { engine.triggerClip(); dirty = true; }
        if (fr.openFolderClicked) startup::openFolderInExplorer(cfg.clip.outputFolder);
        if (!fr.revealClipPath.empty()) startup::openFolderInExplorer(std::filesystem::path(fr.revealClipPath).parent_path().wstring(), fr.revealClipPath);
        if (fr.browseFolderClicked) {
            std::wstring ch;
            if (settings::browseFolderDialog(hwnd, ch)) {
                cfg.clip.outputFolder = ch; lib.scanFolderAsync(ch); settings::save(cfg); engine.updateConfig(cfg);
                rt.toast = {L"Output folder updated", 2.0f, 2.0f}; dirty = true;
            }
        }
        if (fr.refreshWindowsClicked) { engine.refreshWindowsNow(); dirty = true; }
        if (fr.refreshClipsClicked) { lib.scanFolderAsync(cfg.clip.outputFolder); dirty = true; }
        if (fr.resetClicked) {
            cfg = AppSettings{}; cfg.clip.outputFolder = paths::defaultClipsRoot();
            settings::save(cfg); engine.updateConfig(cfg); registerClipHotkey(hwnd, cfg.clip.hotkey, hkOk);
            if (!portable) startup::setRunOnStartup(cfg.startup.runOnStartup, cfg.startup.startMinimized);
            rt.toast = {L"Defaults restored", 2.0f, 2.0f}; dirty = true;
        }
        if (fr.configDirty) { pendingSave = pendingEngPush = true; pendingSaveSinceMs = nowMs; dirty = true; }
        if (fr.hotkeyDirty) { registerClipHotkey(hwnd, cfg.clip.hotkey, hkOk); pendingSave = true; pendingSaveSinceMs = nowMs; dirty = true; }
        if (fr.startupDirty) {
            if (!portable) startup::setRunOnStartup(cfg.startup.runOnStartup, cfg.startup.startMinimized);
            pendingSave = true; pendingSaveSinceMs = nowMs; dirty = true;
        }
    }

    if (hkOk) UnregisterHotKey(hwnd, paths::kHotkeyClipId);
    settings::save(cfg);
    exporter.shutdown();
    player.close();
    engine.stop();
    tray.shutdown();
    if (ui) ui->shutdown();
    if (bg) bg->shutdown();
    if (instMtx) CloseHandle(instMtx);
    MFShutdown(); winrt::uninit_apartment();
    return 0;
}
