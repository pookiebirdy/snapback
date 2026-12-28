// main.cpp — C++20, Windows 10/11 x64. Rounded obsidian DWM host, sharp fullscreen, waitable 0%-idle event loop.
#include "clip_engine.hpp"
#include "clip_library.hpp"
#include "clip_player.hpp"
#include "mf_trim.hpp"
#include "overlay_toast.hpp"
#include "paths.hpp"
#include "settings.hpp"
#include "startup.hpp"
#include "ui_tabs.hpp"
#include "window_enum.hpp"

#include <dwmapi.h>
#include <mfapi.h>
#include <psapi.h>
#include <shellapi.h>
#include <windowsx.h>
#include <winrt/base.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <filesystem>
#include <memory>

namespace snapback {
namespace {

constexpr float kDefaultDipW = 1280.0f, kDefaultDipH = 740.0f;
constexpr float kMinDipW = 960.0f, kMinDipH = 600.0f;
constexpr float kTopBarDipH = 48.0f;
constexpr DWORD kDwmwaWindowCornerPreference = 33;
constexpr DWORD kDwmwaBorderColor = 34;
constexpr DWORD kDwmcpDoNotRound = 1;
constexpr DWORD kDwmcpRound = 2;
constexpr COLORREF kDwmColorNone = 0xFFFFFFFEu;
constexpr COLORREF kWin11BorderColor = RGB(38, 38, 46);

bool gMinimizeToTray = true;
bool gPendingHideToTray = false;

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

void applyWindowChrome(HWND hwnd, bool isWin11, bool isFullscreen, bool isMaximized, float dpi, SceneBg* bg, bool force = false) {
    static HWND sLastHwnd = nullptr;
    static bool sLastFlat = false;
    static float sLastDpi = 0.0f;
    const bool flat = isFullscreen || isMaximized;
    const float sc = std::max(0.5f, dpi / 96.0f);
    if (isWin11) {
        if (force || hwnd != sLastHwnd || flat != sLastFlat || std::abs(dpi - sLastDpi) > 0.5f) {
            const DWORD pref = flat ? kDwmcpDoNotRound : kDwmcpRound;
            const COLORREF borderCol = flat ? kDwmColorNone : kWin11BorderColor;
            DwmSetWindowAttribute(hwnd, kDwmwaWindowCornerPreference, &pref, sizeof(pref));
            DwmSetWindowAttribute(hwnd, kDwmwaBorderColor, &borderCol, sizeof(borderCol));
            sLastHwnd = hwnd; sLastFlat = flat; sLastDpi = dpi;
        }
        if (bg) bg->setCornerRadius(0.0f);
    } else if (bg) {
        bg->setCornerRadius(flat ? 0.0f : (theme::kMetrics.windowRadius * sc));
    }
}

bool isTopBarHitClient(float lx, float winW) {
    const float cx = winW * 0.5f;
    if (lx >= 10.0f && lx <= 316.0f) return true;                     // Brand emblem + left nav pills
    if (lx >= cx - 130.0f && lx <= cx + 130.0f) return true;          // Center title pill
    if (lx >= winW - 234.0f && lx <= winW - 126.0f) return true;      // Right Save clip CTA
    if (lx >= winW - 116.0f && lx <= winW) return true;               // Right caption buttons
    return false;
}

bool hasAutoHideBarOnEdge(UINT edge, const RECT& monRc) {
    APPBARDATA abd{};
    abd.cbSize = sizeof(abd);
    abd.uEdge = edge;
    abd.rc = monRc;
    return SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &abd) != 0;
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* wc = reinterpret_cast<WindowCtx*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (wc && msg == paths::kTrayCallbackMsg) { wc->pendingTray = true; wc->pendingTrayLp = lp; return 0; }
    if (wc && msg == paths::kWakeWindowMsg) { wc->pendingWake = true; return 0; }
    if (wc && msg == paths::kFrameReadyMsg) { wc->inputDirty = true; return 0; }
    if (wc && wc->wmTaskbar != 0 && msg == wc->wmTaskbar) { wc->pendingTaskbar = true; return 0; }

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_NCACTIVATE:
            return TRUE;
        case WM_NCCALCSIZE:
            if (wp == TRUE) {
                if (IsZoomed(hwnd) && !(wc && wc->isFullscreen)) {
                    auto* p = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
                    MONITORINFO mi{sizeof(mi)};
                    if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
                        p->rgrc[0] = mi.rcWork;
                        APPBARDATA state{};
                        state.cbSize = sizeof(state);
                        if ((SHAppBarMessage(ABM_GETSTATE, &state) & ABS_AUTOHIDE) != 0) {
                            if (hasAutoHideBarOnEdge(ABE_BOTTOM, mi.rcMonitor)) p->rgrc[0].bottom -= 1;
                            else if (hasAutoHideBarOnEdge(ABE_TOP, mi.rcMonitor)) p->rgrc[0].top += 1;
                            else if (hasAutoHideBarOnEdge(ABE_LEFT, mi.rcMonitor)) p->rgrc[0].left += 1;
                            else if (hasAutoHideBarOnEdge(ABE_RIGHT, mi.rcMonitor)) p->rgrc[0].right -= 1;
                        }
                    }
                }
                return 0;
            }
            break;
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            const float sc = wc ? (wc->dpi / 96.0f) : 1.0f;
            mmi->ptMinTrackSize.x = static_cast<LONG>(std::round(kMinDipW * sc));
            mmi->ptMinTrackSize.y = static_cast<LONG>(std::round(kMinDipH * sc));
            MONITORINFO mi{sizeof(mi)};
            if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
                mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
                mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
                mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
            }
            return 0;
        }
        case WM_NCHITTEST: {
            if (!IsWindowVisible(hwnd)) return HTTRANSPARENT;
            if (wc && wc->isFullscreen) return HTCLIENT;
            RECT rc{};
            GetWindowRect(hwnd, &rc);
            const int x = GET_X_LPARAM(lp);
            const int y = GET_Y_LPARAM(lp);
            const float sc = wc ? (wc->dpi / 96.0f) : 1.0f;
            const int b = static_cast<int>(std::round(6.0f * sc));
            if (!IsZoomed(hwnd)) {
                const bool L = x < rc.left + b, R = x >= rc.right - b;
                const bool T = y < rc.top + b, B = y >= rc.bottom - b;
                if (T && L) return HTTOPLEFT;
                if (T && R) return HTTOPRIGHT;
                if (B && L) return HTBOTTOMLEFT;
                if (B && R) return HTBOTTOMRIGHT;
                if (L) return HTLEFT;
                if (R) return HTRIGHT;
                if (T) return HTTOP;
                if (B) return HTBOTTOM;
            }
            const int tbH = static_cast<int>(std::round(kTopBarDipH * sc));
            if (y < rc.top + tbH) {
                const float lx = static_cast<float>(x - rc.left) / sc;
                const float winW = static_cast<float>(rc.right - rc.left) / sc;
                return isTopBarHitClient(lx, winW) ? HTCLIENT : HTCAPTION;
            }
            return HTCLIENT;
        }
        case WM_SETCURSOR:
            if (wc && LOWORD(lp) == HTCLIENT) {
                LPCWSTR id = IDC_ARROW;
                if (wc->inp.cursor == CursorKind::Hand) id = IDC_HAND;
                else if (wc->inp.cursor == CursorKind::SizeWE) id = IDC_SIZEWE;
                else if (wc->inp.cursor == CursorKind::IBeam) id = IDC_IBEAM;
                SetCursor(LoadCursorW(nullptr, id));
                return TRUE;
            }
            break;
        case WM_DPICHANGED:
            if (wc) {
                wc->dpi = static_cast<float>(HIWORD(wp));
                if (const auto* sug = reinterpret_cast<const RECT*>(lp)) {
                    SetWindowPos(hwnd, nullptr, sug->left, sug->top,
                                 sug->right - sug->left, sug->bottom - sug->top,
                                 SWP_NOZORDER | SWP_NOACTIVATE);
                }
                wc->resized = true;
                wc->inputDirty = true;
            }
            return 0;
        case WM_ENTERSIZEMOVE:
            if (wc) wc->inSizeMove = true;
            return 0;
        case WM_EXITSIZEMOVE:
            if (wc) {
                wc->inSizeMove = false;
                wc->inputDirty = true;
            }
            return 0;
        case WM_CAPTURECHANGED:
            if (wc && reinterpret_cast<HWND>(lp) != hwnd && wc->inp.down) {
                wc->inp.down = false;
                wc->pendingRelease = true;
                wc->inputDirty = true;
            }
            return 0;
        case WM_SYSCOMMAND:
            if (wc && (wp & 0xFFF0) == SC_RESTORE) {
                wc->pendingWake = true;
            } else if ((wp & 0xFFF0) == SC_MINIMIZE && gMinimizeToTray) {
                gPendingHideToTray = true;
                return 0;
            }
            break;
        case WM_LBUTTONDBLCLK:
            if (wc) { wc->pendingDblClick = true; wc->inputDirty = true; }
            return 0;
        case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP:
            if (wc) {
                const float sc = wc->dpi / 96.0f;
                wc->mx = static_cast<float>(GET_X_LPARAM(lp)) / sc;
                wc->my = static_cast<float>(GET_Y_LPARAM(lp)) / sc;
                wc->inputDirty = true;
                if (!wc->mouseTracked) {
                    TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                    TrackMouseEvent(&tme);
                    wc->mouseTracked = true;
                }
                if (msg == WM_LBUTTONDOWN) { wc->inp.down = true; wc->pendingPress = true; SetCapture(hwnd); }
                if (msg == WM_LBUTTONUP) { wc->inp.down = false; wc->pendingRelease = true; ReleaseCapture(); }
            }
            return 0;
        case WM_MOUSELEAVE:
            if (wc) { wc->mouseTracked = false; wc->mx = wc->my = -10000.0f; wc->inputDirty = true; }
            return 0;
        case WM_XBUTTONDOWN:
            if (wc) {
                wc->capturedVk = (HIWORD(wp) == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2;
                wc->capturedMods = currentMods();
                wc->inputDirty = true;
            }
            return TRUE;
        case WM_MBUTTONDOWN:
            if (wc) { wc->capturedVk = VK_MBUTTON; wc->capturedMods = currentMods(); wc->inputDirty = true; }
            return 0;
        case WM_MOUSEWHEEL:
            if (wc) {
                wc->pendingWheel += static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA * 48.0f;
                wc->inputDirty = true;
            }
            return 0;
        case WM_CHAR:
            if (wc && wc->searchFocused) {
                const wchar_t ch = static_cast<wchar_t>(wp);
                if (ch >= 32 && ch != 127) {
                    wc->typedChars.push_back(ch);
                    wc->inputDirty = true;
                }
                return 0;
            }
            break;
        case WM_KEYDOWN: case WM_SYSKEYDOWN:
            if (msg == WM_SYSKEYDOWN && wp == VK_F4) break;
            if (wc) {
                wc->inputDirty = true;
                wc->keyShift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                if (wp == VK_ESCAPE) {
                    wc->keyEsc = true;
                } else if (wc->searchFocused) {
                    if (wp == VK_BACK) wc->keyBackspace = true;
                } else {
                    if (wp == 'F' || wp == VK_F11) wc->keyF = true;
                    else if (wp == VK_SPACE) wc->keySpace = true;
                    else if (wp == VK_LEFT) wc->keyLeft = true;
                    else if (wp == VK_RIGHT) wc->keyRight = true;
                    else if (wp == 'I') wc->keyI = true;
                    else if (wp == 'O') wc->keyO = true;
                    else if (wp == 'M') wc->keyM = true;
                    else if (wp == 'J') wc->keyJ = true;
                    else if (wp == 'K') wc->keyK = true;
                    else if (wp == 'L') wc->keyL = true;
                }
                if (wp != VK_CONTROL && wp != VK_MENU && wp != VK_SHIFT && wp != VK_LWIN && wp != VK_RWIN) {
                    wc->capturedVk = static_cast<uint32_t>(wp);
                    wc->capturedMods = currentMods();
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
                wc->resized = true;
                wc->inputDirty = true;
                if (wc->inSizeMove && wc->renderNow) wc->renderNow(true);
            }
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void releaseUi(AppRuntime& rt, ClipEngine& eng, ClipLibrary& lib, ClipPlayer& pl,
               std::unique_ptr<UiController>& ui, std::unique_ptr<SceneBg>& bg) {
    eng.setUiVisible(false);
    rt.playerFullscreen = false;
    rt.clipEditorOpen = false;
    rt.capturingHotkey = false;
    rt.targetPopoverOpen = false;
    pl.close();
    lib.releaseForTray();
    if (ui) { ui->releaseForTray(); ui.reset(); }
    if (bg) { bg->shutdown(); bg.reset(); }
    if (!eng.isCapturingActive()) {
        HeapCompact(GetProcessHeap(), 0);
        EmptyWorkingSet(GetCurrentProcess());
    }
}

void hideToTray(HWND hwnd, bool& vis, AppRuntime& rt, ClipEngine& eng, ClipLibrary& lib, ClipPlayer& pl,
                std::unique_ptr<UiController>& ui, std::unique_ptr<SceneBg>& bg) {
    vis = false;
    ShowWindow(hwnd, SW_HIDE);
    releaseUi(rt, eng, lib, pl, ui, bg);
}

bool ensureUi(HWND hwnd, uint32_t w, uint32_t h, float dpi, std::unique_ptr<SceneBg>& bg, std::unique_ptr<UiController>& ui) {
    if (bg && ui) return true;
    bg = std::make_unique<SceneBg>();
    ui = std::make_unique<UiController>();
    if (!bg->init(hwnd, w, h) || !ui->init(*bg, dpi)) {
        ui.reset();
        bg.reset();
        return false;
    }
    return true;
}

void showFront(HWND hwnd, WindowCtx& wc, bool& vis, bool& libScanned,
               const std::wstring& clipDir, ClipEngine& eng, ClipLibrary& lib, AppRuntime& rt,
               std::unique_ptr<SceneBg>& bg, std::unique_ptr<UiController>& ui) {
    vis = true;
    eng.setUiVisible(true);
    if (!libScanned) {
        lib.scanFolderAsync(clipDir);
        libScanned = true;
    }
    rt.tabAnim = 0.25f;
    if (ensureUi(hwnd, wc.winW, wc.winH, wc.dpi, bg, ui)) {
        applyWindowChrome(hwnd, wc.isWin11, wc.isFullscreen, IsZoomed(hwnd) != FALSE, wc.dpi, bg.get());
        if (wc.renderNow) wc.renderNow(true);
    }
    ShowWindow(hwnd, SW_SHOW);
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
}

void syncFullscreen(HWND hwnd, WindowCtx& wc, bool fs, bool& wasFs, WINDOWPLACEMENT& savedWp, SceneBg* bg, bool windowVisible) {
    if (fs == wasFs) return;
    wasFs = fs;
    wc.isFullscreen = fs;
    const UINT showFl = windowVisible ? SWP_SHOWWINDOW : 0u;
    if (fs) {
        savedWp.length = sizeof(WINDOWPLACEMENT);
        GetWindowPlacement(hwnd, &savedWp);
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        if (style & WS_MAXIMIZE) {
            SetWindowLongPtrW(hwnd, GWL_STYLE, style & ~static_cast<LONG_PTR>(WS_MAXIMIZE));
        }
        applyWindowChrome(hwnd, wc.isWin11, true, false, wc.dpi, bg, true);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | showFl);
    } else {
        savedWp.length = sizeof(WINDOWPLACEMENT);
        if (!windowVisible) savedWp.showCmd = SW_HIDE;
        SetWindowPlacement(hwnd, &savedWp);
        applyWindowChrome(hwnd, wc.isWin11, false, IsZoomed(hwnd) != FALSE, wc.dpi, bg, true);
        SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | showFl);
    }
}

void handleFrameResult(HWND hwnd, const FrameResult& fr, AppSettings& cfg, AppRuntime& rt,
                       WindowCtx& wc, ClipEngine& engine, ClipLibrary& lib, ClipPlayer& player,
                       std::unique_ptr<UiController>& ui, std::unique_ptr<SceneBg>& bg,
                       startup::TrayIcon& tray, bool& windowVisible, bool& running,
                       bool& hkOk, bool& pendingSave, bool& pendingEngPush, bool& dirty,
                       ULONGLONG& pendingSaveSinceMs, ULONGLONG nowMs, bool portable) {
    if (fr.trayClicked) {
        if (cfg.startup.minimizeToTray) {
            hideToTray(hwnd, windowVisible, rt, engine, lib, player, ui, bg);
        } else {
            ShowWindow(hwnd, SW_MINIMIZE);
            releaseUi(rt, engine, lib, player, ui, bg);
        }
    }
    if (fr.maxClicked) {
        ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
        dirty = true;
    }
    if (fr.closeClicked) {
        if (cfg.startup.closeToTray) {
            hideToTray(hwnd, windowVisible, rt, engine, lib, player, ui, bg);
            tray.showBalloon(L"Snapback Running", L"Click tray icon to reopen.");
        } else {
            running = false;
        }
    }
    if (fr.clipNowClicked) { engine.triggerClip(); dirty = true; }
    if (fr.openFolderClicked) startup::openFolderInExplorer(cfg.clip.outputFolder);
    if (!fr.revealClipPath.empty()) {
        startup::openFolderInExplorer(std::filesystem::path(fr.revealClipPath).parent_path().wstring(), fr.revealClipPath);
    }
    if (fr.browseFolderClicked) {
        std::wstring ch;
        if (settings::browseFolderDialog(hwnd, ch)) {
            cfg.clip.outputFolder = ch;
            lib.scanFolderAsync(ch);
            settings::save(cfg);
            engine.updateConfig(cfg);
            rt.toast = {L"Output folder updated", 2.0f, 2.0f};
            rt.motion.toast.show(2.0f, rt.motion.enabled());
            dirty = true;
        }
    }
    if (fr.refreshWindowsClicked) { engine.refreshWindowsNow(); dirty = true; }
    if (fr.refreshClipsClicked) { lib.scanFolderAsync(cfg.clip.outputFolder); dirty = true; }
    if (fr.resetClicked) {
        cfg = AppSettings{};
        cfg.clip.outputFolder = paths::defaultClipsRoot();
        gMinimizeToTray = cfg.startup.minimizeToTray;
        settings::save(cfg);
        engine.updateConfig(cfg);
        registerClipHotkey(hwnd, cfg.clip.hotkey, hkOk);
        if (!portable) startup::setRunOnStartup(cfg.startup.runOnStartup, cfg.startup.startMinimized);
        rt.toast = {L"Defaults restored", 2.0f, 2.0f};
        rt.motion.toast.show(2.0f, rt.motion.enabled());
        dirty = true;
    }
    if (fr.configDirty) { pendingSave = pendingEngPush = true; pendingSaveSinceMs = nowMs; dirty = true; }
    if (fr.hotkeyDirty) { registerClipHotkey(hwnd, cfg.clip.hotkey, hkOk); pendingSave = true; pendingSaveSinceMs = nowMs; dirty = true; }
    if (fr.startupDirty) {
        gMinimizeToTray = cfg.startup.minimizeToTray;
        if (!portable) startup::setRunOnStartup(cfg.startup.runOnStartup, cfg.startup.startMinimized);
        pendingSave = true;
        pendingSaveSinceMs = nowMs;
        dirty = true;
    }
    (void)wc;
}

} // namespace
} // namespace snapback

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdLine, int) {
    using namespace snapback;
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    MFStartup(MF_VERSION);

    HANDLE instMtx = CreateMutexW(nullptr, TRUE, L"Local\\SnapbackSingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND ex = FindWindowW(paths::kWindowClass, nullptr)) PostMessageW(ex, paths::kWakeWindowMsg, 0, 0);
        if (instMtx) CloseHandle(instMtx);
        MFShutdown();
        winrt::uninit_apartment();
        return 0;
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
    const float initScale = static_cast<float>(sysDpi) / 96.0f;
    const uint32_t initW = static_cast<uint32_t>(std::round(kDefaultDipW * initScale));
    const uint32_t initH = static_cast<uint32_t>(std::round(kDefaultDipH * initScale));
    const int sx = (GetSystemMetrics(SM_CXSCREEN) - static_cast<int>(initW)) / 2;
    const int sy = (GetSystemMetrics(SM_CYSCREEN) - static_cast<int>(initH)) / 2;

    WindowCtx wc{};
    wc.winW = initW;
    wc.winH = initH;
    wc.dpi = static_cast<float>(sysDpi);
    wc.wmTaskbar = wmTaskbar;

    const DWORD style = WS_POPUP | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_CLIPCHILDREN;
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_NOREDIRECTIONBITMAP, paths::kWindowClass, paths::kWindowTitle,
                                style, sx, sy, static_cast<int>(initW), static_cast<int>(initH), nullptr, nullptr, inst, nullptr);
    if (!hwnd) {
        if (instMtx) CloseHandle(instMtx);
        MFShutdown();
        winrt::uninit_apartment();
        return 1;
    }

    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&wc));
    wc.dpi = static_cast<float>(GetDpiForWindow(hwnd));

    DWORD initPref = kDwmcpRound;
    wc.isWin11 = SUCCEEDED(DwmSetWindowAttribute(hwnd, kDwmwaWindowCornerPreference, &initPref, sizeof(initPref)));
    if (wc.isWin11) {
        const MARGINS margins{0, 0, 0, 1};
        DwmExtendFrameIntoClientArea(hwnd, &margins);
        const COLORREF bcol = kWin11BorderColor;
        DwmSetWindowAttribute(hwnd, kDwmwaBorderColor, &bcol, sizeof(bcol));
    }
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    RECT cr{};
    GetClientRect(hwnd, &cr);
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
    gMinimizeToTray = cfg.startup.minimizeToTray;

    bool hkOk = false;
    registerClipHotkey(hwnd, cfg.clip.hotkey, hkOk);
    startup::TrayIcon tray;
    tray.init(hwnd, inst, L"Snapback — Ready");

    ClipEngine engine;
    ClipLibrary lib;
    ClipPlayer player;
    player.setFrameReadyCallback([hwnd]() { PostMessageW(hwnd, paths::kFrameReadyMsg, 0, 0); });
    trim::ClipExporter exporter;

    std::unique_ptr<SceneBg> bg;
    std::unique_ptr<UiController> ui;
    bool windowVisible = !(startMin && cfg.startup.startMinimized);
    bool libScanned = false, wasFs = false, autoSelectedLatest = false;
    engine.setUiVisible(windowVisible);
    engine.start(cfg);

    AppRuntime rt{};
    rt.activeTab = AppTab::Library;
    rt.isWin11 = wc.isWin11;

    WINDOWPLACEMENT savedWp{};
    savedWp.length = sizeof(savedWp);
    GetWindowPlacement(hwnd, &savedWp);

    LARGE_INTEGER freq{}, tPrev{}, tNow{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&tPrev);
    ULONGLONG lastHkMs = 0, lastTelMs = 0, pendingSaveSinceMs = 0;
    uint64_t seenWinGen = 0;
    bool running = true, hkWas = false, dirty = true, pendingSave = false, pendingEngPush = false;

    wc.renderNow = [&](bool liveResize) {
        if (!bg || !ui) return;
        QueryPerformanceCounter(&tNow);
        const float dt = std::clamp(static_cast<float>(tNow.QuadPart - tPrev.QuadPart) / freq.QuadPart, 0.001f, 0.05f);
        tPrev = tNow;
        rt.elapsedSec += dt;
        rt.windowMaximized = (IsZoomed(hwnd) != FALSE);
        rt.isWin11 = wc.isWin11;

        if (wc.resized) {
            ui->setDpi(wc.dpi);
            ui->onResize();
            bg->resize(wc.winW, wc.winH);
            wc.resized = false;
        }
        applyWindowChrome(hwnd, wc.isWin11, wc.isFullscreen, rt.windowMaximized, wc.dpi, bg.get());

        wc.inp.mx = wc.mx;
        wc.inp.my = wc.my;
        wc.inp.pressed = false;
        wc.inp.released = false;
        wc.inp.dblClick = false;
        wc.inp.dt = dt;
        wc.inp.wheelDelta = 0.0f;

        const FrameResult fr = ui->render(*bg, cfg, rt, wc.inp, false, engine, lib, player, exporter);
        bg->present(!liveResize);
        if (fr.deviceLost || bg->deviceLost()) {
            player.resetBitmap();
            lib.clearThumbs();
            ui->releaseForTray();
            ui.reset();
            bg->shutdown();
            bg.reset();
            if (ensureUi(hwnd, wc.winW, wc.winH, wc.dpi, bg, ui)) {
                applyWindowChrome(hwnd, wc.isWin11, wc.isFullscreen, rt.windowMaximized, wc.dpi, bg.get(), true);
                dirty = true;
            }
        }
    };

    if (windowVisible && ensureUi(hwnd, wc.winW, wc.winH, wc.dpi, bg, ui)) {
        applyWindowChrome(hwnd, wc.isWin11, false, false, wc.dpi, bg.get());
        lib.scanFolderAsync(cfg.clip.outputFolder);
        libScanned = true;
        wc.renderNow(true);
        ShowWindow(hwnd, SW_SHOW);
    } else {
        windowVisible = false;
        ShowWindow(hwnd, SW_HIDE);
        HeapCompact(GetProcessHeap(), 0);
        EmptyWorkingSet(GetCurrentProcess());
    }

    MSG msg{};
    while (running) {
        bool wantClip = false;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { running = false; break; }
            if (msg.message == WM_HOTKEY && msg.wParam == paths::kHotkeyClipId) wantClip = true;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!running) break;

        if (gPendingHideToTray) {
            gPendingHideToTray = false;
            hideToTray(hwnd, windowVisible, rt, engine, lib, player, ui, bg);
        }
        if (wc.pendingTaskbar) {
            wc.pendingTaskbar = false;
            tray.shutdown();
            tray.init(hwnd, inst, L"Snapback — Ready");
        }
        if (wc.pendingTray) {
            wc.pendingTray = false;
            const auto tc = tray.handleMessage(hwnd, wc.pendingTrayLp);
            if (tc == startup::TrayCommand::ShowWindow) {
                showFront(hwnd, wc, windowVisible, libScanned, cfg.clip.outputFolder, engine, lib, rt, bg, ui);
                dirty = true;
            } else if (tc == startup::TrayCommand::ClipNow) {
                wantClip = true;
            } else if (tc == startup::TrayCommand::OpenFolder) {
                startup::openFolderInExplorer(cfg.clip.outputFolder);
            } else if (tc == startup::TrayCommand::Quit) {
                running = false;
            }
        }
        if (wc.pendingWake) {
            wc.pendingWake = false;
            showFront(hwnd, wc, windowVisible, libScanned, cfg.clip.outputFolder, engine, lib, rt, bg, ui);
            dirty = true;
        }

        // Apply search text input cleanly
        if (wc.searchFocused && (!wc.typedChars.empty() || wc.keyBackspace)) {
            if (!wc.typedChars.empty()) {
                rt.librarySearch += wc.typedChars;
                wc.typedChars.clear();
            }
            if (wc.keyBackspace && !rt.librarySearch.empty()) {
                rt.librarySearch.pop_back();
            }
            wc.keyBackspace = false;
            rt.clipsScroll = 0.0f;
            dirty = true;
        } else {
            wc.typedChars.clear();
            wc.keyBackspace = false;
        }

        if (rt.capturingHotkey && wc.capturedVk != 0) {
            if (wc.capturedVk == VK_ESCAPE) {
                rt.capturingHotkey = false;
                wc.keyEsc = false;
            } else {
                cfg.clip.hotkey = {wc.capturedMods, wc.capturedVk};
                registerClipHotkey(hwnd, cfg.clip.hotkey, hkOk);
                settings::save(cfg);
                engine.updateConfig(cfg);
                rt.capturingHotkey = false;
                rt.toast = {L"Hotkey set: " + winenum::formatHotkey(cfg.clip.hotkey), 2.2f, 2.2f};
                rt.motion.toast.show(2.2f, rt.motion.enabled());
            }
            dirty = true;
        }
        wc.capturedVk = 0;

        if (wc.keyEsc) {
            if (wc.inp.openDropdownId != 0) wc.inp.openDropdownId = 0;
            else if (rt.savePopoverOpen) rt.savePopoverOpen = false;
            else if (rt.targetPopoverOpen) rt.targetPopoverOpen = false;
            else if (rt.searchFocused) { rt.searchFocused = false; wc.searchFocused = false; }
            else if (rt.playerFullscreen) rt.playerFullscreen = false;
            else if (rt.activeTab == AppTab::Editor) {
                rt.activeTab = AppTab::Library;
                rt.clipEditorOpen = false;
                rt.tabAnim = 0.0f;
                rt.motion.tabPane.snap(0.0f);
                rt.motion.tabPane.setTarget(1.0f, 0.16f, anim::Curve::EaseOutStrong, rt.motion.enabled());
            } else if (rt.activeTab == AppTab::Library && !rt.libraryGridMode) {
                player.setPlaying(false);
                rt.libraryGridMode = true;
                rt.libraryDrawerOpen = false;
                rt.clipsScroll = 0.f;
            }
            dirty = true;
        }

        const bool inMediaTab = (rt.activeTab == AppTab::Library || rt.activeTab == AppTab::Editor);
        if (wc.keyF && inMediaTab && player.isOpen()) {
            rt.playerFullscreen = !rt.playerFullscreen;
            rt.fsIdleSec = 0.0f;
            dirty = true;
        }
        if ((wc.keySpace || wc.keyK) && inMediaTab && player.isOpen()) {
            player.togglePlay();
            rt.shuttleDir = 0;
            dirty = true;
        }
        if (wc.keyM && inMediaTab && player.isOpen()) {
            rt.playerMuted = !rt.playerMuted;
            player.setVolume(rt.playerMuted ? 0.0f : rt.savedVolume);
            dirty = true;
        }
        if (inMediaTab && player.isOpen()) {
            const double frameSec = 1.0 / std::max(1.0f, player.clipFps());
            const double arrowStep = player.isPlaying() ? (wc.keyShift ? 5.0 : 1.0) : (wc.keyShift ? frameSec * 5.0 : frameSec);
            if (wc.keyLeft) { player.stepBy(-arrowStep); dirty = true; }
            if (wc.keyRight) { player.stepBy(arrowStep); dirty = true; }
            if (wc.keyJ) { player.stepBy(wc.keyShift ? -10.0 : -5.0); dirty = true; }
            if (wc.keyL) { player.stepBy(wc.keyShift ? 10.0 : 5.0); dirty = true; }
            if (const double dur = player.durationSec(); dur > 0.5) {
                if (wc.keyI) {
                    rt.trimInNorm = std::clamp(static_cast<float>(player.positionSec() / dur), 0.0f, std::max(0.0f, rt.trimOutNorm - 0.02f));
                    player.setPreviewRange(rt.trimInNorm * dur, rt.trimOutNorm * dur);
                    dirty = true;
                }
                if (wc.keyO) {
                    rt.trimOutNorm = std::clamp(static_cast<float>(player.positionSec() / dur), std::min(1.0f, rt.trimInNorm + 0.02f), 1.0f);
                    player.setPreviewRange(rt.trimInNorm * dur, rt.trimOutNorm * dur);
                    dirty = true;
                }
            }
        }
        wc.keyEsc = wc.keyF = wc.keySpace = wc.keyLeft = wc.keyRight = false;
        wc.keyI = wc.keyO = wc.keyM = wc.keyJ = wc.keyK = wc.keyL = false;

        static ULONGLONG sClipPendingUntilMs = 0;
        const ULONGLONG nowMs = GetTickCount64();
        const bool hkDown = (!hkOk) ? winenum::isHotkeyDown(cfg.clip.hotkey) : false;
        if (!rt.capturingHotkey && (wantClip || (!hkOk && hkDown && !hkWas)) && (nowMs - lastHkMs >= 450ULL)) {
            lastHkMs = nowMs;
            sClipPendingUntilMs = nowMs + 4000ULL;
            engine.triggerClip();
            dirty = true;
        }
        hkWas = hkDown;

        if (std::wstring savedClip, saveErr; engine.consumeSavedClip(savedClip, saveErr)) {
            sClipPendingUntilMs = 0;
            const auto telNow = engine.telemetrySnapshot();
            if (!savedClip.empty()) {
                rt.clipPulse = 1.0f;
                rt.savedToastTimer = 2.0f;
                if (windowVisible) lib.scanFolderAsync(cfg.clip.outputFolder);
                else libScanned = false;
                rt.toast = {L"Clip saved!", 2.4f, 2.4f};
                rt.motion.toast.show(2.4f, rt.motion.enabled());

                std::wstring gameLbl = telNow.armedDisplay;
                if (gameLbl.empty() && !telNow.armedExe.empty()) gameLbl = theme::shortGameLabel(telNow.armedExe);
                if (gameLbl.empty()) {
                    const std::wstring stem = std::filesystem::path(savedClip).stem().wstring();
                    const size_t us = stem.find(L'_');
                    gameLbl = (us != std::wstring::npos && us > 0) ? stem.substr(0, us) : L"Gameplay";
                }
                int clipDurSec = cfg.clip.durationSec;
                const std::wstring stem = std::filesystem::path(savedClip).stem().wstring();
                if (const size_t us = stem.rfind(L'_'); us != std::wstring::npos && stem.size() > us + 2 && stem.back() == L's') {
                    const int parsed = _wtoi(stem.substr(us + 1, stem.size() - us - 2).c_str());
                    if (parsed > 0) clipDurSec = parsed;
                }
                overlay::showClipSavedToast(gameLbl, clipDurSec, telNow.armedHwnd);
            } else if (!saveErr.empty()) {
                rt.toast = {saveErr, 2.4f, 2.4f};
                rt.motion.toast.show(2.4f, rt.motion.enabled());
                overlay::showClipErrorToast(saveErr, telNow.armedHwnd);
            }
            dirty = true;
        }

        if ((pendingSave || pendingEngPush) && (!wc.inp.down || nowMs - pendingSaveSinceMs >= 300ULL)) {
            if (pendingEngPush) { engine.updateConfig(cfg); pendingEngPush = false; }
            if (pendingSave && !wc.inp.down) { settings::save(cfg); pendingSave = false; }
        }

        syncFullscreen(hwnd, wc, rt.playerFullscreen, wasFs, savedWp, bg.get(), windowVisible);
        if (!windowVisible || IsIconic(hwnd)) {
            if (bg || ui) releaseUi(rt, engine, lib, player, ui, bg);
            const DWORD idleWait = (nowMs < sClipPendingUntilMs) ? 35u : (hkOk ? 250u : 50u);
            MsgWaitForMultipleObjects(0, nullptr, FALSE, idleWait, QS_ALLINPUT);
            QueryPerformanceCounter(&tPrev);
            continue;
        }
        if (!bg || !ui) {
            engine.setUiVisible(true);
            if (!libScanned) { lib.scanFolderAsync(cfg.clip.outputFolder); libScanned = true; }
            if (!ensureUi(hwnd, wc.winW, wc.winH, wc.dpi, bg, ui)) {
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 120u, QS_ALLINPUT);
                continue;
            }
            applyWindowChrome(hwnd, wc.isWin11, wc.isFullscreen, IsZoomed(hwnd) != FALSE, wc.dpi, bg.get());
            dirty = true;
        }
        if (bg->isOccluded()) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 120u, QS_ALLINPUT);
            QueryPerformanceCounter(&tPrev);
            continue;
        }

        if (lib.pollUpdates()) {
            if (!rt.pendingSelectSavedClip.empty()) {
                for (const auto& item : lib.items()) {
                    if (item.fullPath == rt.pendingSelectSavedClip) {
                        rt.selectedClipPath = item.fullPath;
                        rt.pendingSelectSavedClip.clear();
                        break;
                    }
                }
            }
            if (!autoSelectedLatest && rt.selectedClipPath.empty() && !lib.items().empty()) {
                autoSelectedLatest = true;
                if (rt.libraryGridMode) {
                    rt.selectedClipPath = lib.items().front().fullPath;
                } else {
                    openOrSwitchClip(lib.items().front(), rt, player, false, true);
                }
            }
            dirty = true;
        }
        if (ui->consumeAsyncReady() || player.consumeNewFrameFlag()) dirty = true;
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
                                     (fresh.capturing && (std::round(fresh.gameAudioPeak * 20.0f) != std::round(rt.engine.gameAudioPeak * 20.0f) ||
                                                          std::round(fresh.micAudioPeak * 20.0f) != std::round(rt.engine.micAudioPeak * 20.0f))));
            rt.engine = fresh;
            if (telChanged) dirty = true;
        }
        if (wc.inputDirty || wc.resized) { wc.inputDirty = false; dirty = true; }
        if (rt.playerFullscreen && player.isPlaying() && rt.fsIdleSec < 2.4f) dirty = true;
        if (exporter.isBusy()) dirty = true;

        if (!dirty) {
            DWORD waitMs = rt.motion.nextWakeMs(player.isPlaying(), exporter.isBusy(), !hkOk, rt.engine.capturing);
            if (player.isPlaying()) waitMs = std::min<DWORD>(waitMs, 16u);
            if (player.isScrubbing() || player.hasPendingSeek() || rt.savedToastTimer > 0.0f) {
                waitMs = std::min<DWORD>(waitMs, 16u);
            }
            MsgWaitForMultipleObjects(0, nullptr, FALSE, waitMs, QS_ALLINPUT);
            QueryPerformanceCounter(&tPrev);
            continue;
        }

        if (HANDLE fw = bg->frameWaitable()) {
            MsgWaitForMultipleObjects(1, &fw, FALSE, 16u, QS_ALLINPUT);
        } else {
            bg->waitFrameReady(16u);
        }

        QueryPerformanceCounter(&tNow);
        const float dt = std::clamp(static_cast<float>(tNow.QuadPart - tPrev.QuadPart) / freq.QuadPart, 0.001f, 0.05f);
        tPrev = tNow;
        rt.elapsedSec += dt;
        rt.tabAnim = std::min(1.0f, rt.tabAnim + dt * 7.5f);
        rt.clipPulse = std::max(0.0f, rt.clipPulse - dt * 2.2f);
        if (rt.toast.timer > 0.0f) rt.toast.timer = std::max(0.0f, rt.toast.timer - dt);
        rt.windowMaximized = (IsZoomed(hwnd) != FALSE);
        rt.isWin11 = wc.isWin11;

        if (wc.resized) {
            ui->setDpi(wc.dpi);
            ui->onResize();
            bg->resize(wc.winW, wc.winH);
            wc.resized = false;
        }
        applyWindowChrome(hwnd, wc.isWin11, wc.isFullscreen, rt.windowMaximized, wc.dpi, bg.get());

        wc.inp.mx = wc.mx;
        wc.inp.my = wc.my;
        wc.inp.pressed = wc.pendingPress;
        wc.inp.released = wc.pendingRelease;
        const bool dbl = wc.pendingDblClick;
        wc.inp.dblClick = dbl;
        wc.pendingDblClick = false;
        wc.inp.dt = dt;
        wc.inp.wheelDelta = wc.pendingWheel;
        wc.pendingPress = wc.pendingRelease = false;
        wc.pendingWheel = 0.0f;

        if (wc.inp.openDropdownId == 0 && !rt.targetPopoverOpen && std::abs(wc.inp.wheelDelta) > 0.1f) {
            if (rt.activeTab == AppTab::Settings) {
                rt.settingsScroll = std::max(0.0f, rt.settingsScroll - wc.inp.wheelDelta);
            }
        }
        if (std::abs(wc.mx - rt.lastMouseX) > 1.5f || std::abs(wc.my - rt.lastMouseY) > 1.5f || wc.inp.pressed) {
            rt.lastMouseX = wc.mx;
            rt.lastMouseY = wc.my;
            rt.fsIdleSec = 0.0f;
        } else if (rt.playerFullscreen || (rt.activeTab == AppTab::Library && !rt.libraryGridMode && player.isPlaying())) {
            rt.fsIdleSec += dt;
        }

        const FrameResult fr = ui->render(*bg, cfg, rt, wc.inp, dbl, engine, lib, player, exporter);
        wc.searchFocused = rt.searchFocused;
        bg->present(true);

        if (fr.deviceLost || bg->deviceLost()) {
            player.resetBitmap();
            lib.clearThumbs();
            ui->releaseForTray();
            ui.reset();
            bg->shutdown();
            bg.reset();
            if (ensureUi(hwnd, wc.winW, wc.winH, wc.dpi, bg, ui)) {
                applyWindowChrome(hwnd, wc.isWin11, wc.isFullscreen, rt.windowMaximized, wc.dpi, bg.get(), true);
                dirty = true;
            }
            continue;
        }

        dirty = fr.anyAnimating || (wc.inp.down && wc.inp.activeId != 0) || player.isScrubbing() || player.hasPendingSeek();
        handleFrameResult(hwnd, fr, cfg, rt, wc, engine, lib, player, ui, bg, tray,
                          windowVisible, running, hkOk, pendingSave, pendingEngPush, dirty,
                          pendingSaveSinceMs, nowMs, portable);
    }

    if (hkOk) UnregisterHotKey(hwnd, paths::kHotkeyClipId);
    settings::save(cfg);
    overlay::shutdown();
    exporter.shutdown();
    player.setFrameReadyCallback(nullptr);
    player.close();
    engine.stop();
    tray.shutdown();
    if (ui) ui->shutdown();
    if (bg) bg->shutdown();
    if (instMtx) CloseHandle(instMtx);
    MFShutdown();
    winrt::uninit_apartment();
    return 0;
}
