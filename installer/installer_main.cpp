// installer_main.cpp — C++20, Windows 10/11 x64. Small rounded glassy SnapbackSetup installer UI.
#include "gfx_d2d.hpp"
#include "installer_ops.hpp"
#include "scene_bg.hpp"
#include "settings.hpp"
#include "widgets.hpp"

#include <dwmapi.h>
#include <algorithm>
#include <cwchar>
#include <memory>

namespace snapback::setup {
namespace {
constexpr uint32_t kW = 490, kH = 330;
struct WinIn { float mx = 0.f, my = 0.f; bool down = false, press = false, rel = false; };

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* in = reinterpret_cast<WinIn*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (m == WM_NCHITTEST) return HTCLIENT;
    if ((m == WM_MOUSEMOVE || m == WM_LBUTTONDOWN || m == WM_LBUTTONUP) && in) {
        in->mx = static_cast<float>(static_cast<short>(LOWORD(l))); in->my = static_cast<float>(static_cast<short>(HIWORD(l)));
        if (m == WM_LBUTTONDOWN) { in->down = true; in->press = true; SetCapture(h); }
        if (m == WM_LBUTTONUP) { in->down = false; in->rel = true; ReleaseCapture(); }
        return 0;
    }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}

void drawInstallerFrame(HWND hwnd, SceneBg& bg, GfxD2D& gfx, UiWidgets& w, const StyleConfig& st, UiInput& inp,
                        const std::vector<DriveOption>& drives, int& driveIdx, std::wstring& dir,
                        bool& optStart, bool& optDesk, int& phase, float& prog, std::wstring& status, std::wstring& installedExe, bool& run) {
    const theme::Palette pal = theme::buildPalette(st);
    bg.renderBackdrop(st, inp.timeSec, 0.f, 0.f, 0.f);
    gfx.beginDraw();
    if (!gfx.dc()) return;
    w.beginFrame(&bg, &gfx, &pal, &st, &inp);

    gfx.drawRoundedRect({0.6f, 0.6f, kW - 0.6f, kH - 0.6f}, 18.f, {0, 0, 0, 0}, {1, 1, 1, 0.14f}, 1.0f);
    const D2D1_RECT_F clsRc{kW - 42.f, 12.f, kW - 14.f, 40.f};
    const bool hovCls = inp.mx >= clsRc.left && inp.mx <= clsRc.right && inp.my >= clsRc.top && inp.my <= clsRc.bottom;
    if (inp.pressed && inp.my < 48.f && !hovCls) { ReleaseCapture(); SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0); }
    if (hovCls && inp.pressed) run = false;

    gfx.drawSnapbackLogo({32.f, 30.f}, 11.f, pal.accent);
    gfx.drawText(L"Snapback", {50.f, 14.f, 180.f, 44.f}, 0, pal.textPrimary);
    gfx.drawText(L"v0.1.0", {148.f, 16.f, 220.f, 44.f}, 4, pal.textMuted);
    gfx.drawRoundedRect(clsRc, 14.f, hovCls ? theme::withAlpha(pal.statusWarn, 0.78f) : Rgba{0.08f, 0.09f, 0.12f, 0.45f}, {1, 1, 1, 0.10f}, 1.f);
    gfx.drawIcon(IconKind::Close, clsRc, pal.textPrimary);

    const D2D1_RECT_F card{22.f, 56.f, kW - 22.f, kH - 22.f};
    gfx.drawGlassCard(card, 14.f, pal, 0.25f);
    const float x = card.left + 22.f, cw = card.right - card.left - 44.f;
    float y = card.top + 18.f;

    gfx.drawText(L"Install drive", {x, y, x + cw, y + 16.f}, 3, pal.textMuted);
    y += 20.f;
    std::vector<std::wstring> dLabels;
    for (size_t i = 0; i < drives.size() && i < 4; ++i) dLabels.push_back(drives[i].label);
    if (dLabels.empty()) dLabels.push_back(L"C:");
    if (w.segmented(10, {x, y, x + cw, y + 32.f}, dLabels, driveIdx) && static_cast<size_t>(driveIdx) < drives.size()) {
        dir = defaultInstallDir(drives[static_cast<size_t>(driveIdx)].root);
    }

    y += 42.f;
    gfx.drawRoundedRect({x, y, x + cw - 84.f, y + 30.f}, 8.f, {0.02f, 0.024f, 0.035f, 0.90f}, pal.borderOuter, 1.f);
    gfx.drawText(dir, {x + 10.f, y, x + cw - 92.f, y + 30.f}, 4, pal.textPrimary);
    if (w.button(11, {x + cw - 76.f, y, x + cw, y + 30.f}, L"Browse", false, phase == 0)) {
        std::wstring picked;
        if (settings::browseFolderDialog(hwnd, picked)) dir = picked + L"\\Snapback";
    }

    y += 42.f;
    if (phase == 0) {
        w.toggle(12, {x, y, x + cw, y + 28.f}, L"Boot up with Windows", L"", optStart);
        y += 32.f;
        w.toggle(13, {x, y, x + cw, y + 28.f}, L"Desktop shortcut", L"", optDesk);
    } else {
        gfx.drawText(status, {x, y + 4.f, x + cw, y + 26.f}, 2, phase == 2 ? pal.statusOk : pal.textPrimary);
        gfx.drawRoundedRect({x, y + 34.f, x + cw, y + 42.f}, 4.f, {0.05f, 0.06f, 0.09f, 0.95f}, pal.borderOuter, 0.8f);
        gfx.drawRoundedRect({x, y + 34.f, x + std::max(8.f, cw * prog), y + 42.f}, 4.f, pal.accent, {0, 0, 0, 0}, 0.f);
    }

    const float bw = cw * 0.62f;
    const D2D1_RECT_F instRc{x, card.bottom - 54.f, x + bw, card.bottom - 16.f};
    const D2D1_RECT_F portRc{x + bw + 8.f, card.bottom - 54.f, x + cw, card.bottom - 16.f};
    const D2D1_RECT_F fullRc{x, card.bottom - 54.f, x + cw, card.bottom - 16.f};
    if (phase == 0 && w.button(20, instRc, L"Install", true, true)) {
        phase = 1; prog = 0.35f; status = L"Installing Snapback..."; std::wstring err;
        if (installSnapback({dir, optStart, optDesk}, installedExe, err)) { phase = 2; prog = 1.0f; status = L"Installed to " + dir; }
        else { phase = 0; prog = 0.0f; status = err; }
    } else if (phase == 0 && w.button(22, portRc, L"Run Portable", false, true)) {
        std::wstring err;
        if (extractPortable(dir, installedExe, err)) { launchSnapback(installedExe); run = false; }
        else status = err;
    } else if (phase == 2 && w.button(21, fullRc, L"Launch Snapback", true, true)) {
        launchSnapback(installedExe); run = false;
    }
    if (phase == 0 && !status.empty()) gfx.drawText(status, {x, card.bottom - 74.f, x + cw, card.bottom - 56.f}, 4, pal.statusWarn);

    gfx.endDraw();
    bg.flushUiSdf();
    gfx.beginDraw();
    if (gfx.dc()) { w.endPopupsAndTopIcons(); gfx.endDraw(); }
}
} // namespace
} // namespace snapback::setup

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int) {
    using namespace snapback; using namespace snapback::setup;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) SetProcessDPIAware();
    if (cmd && std::wcsstr(cmd, L"--uninstall")) { std::wstring err; uninstallSnapback(err); MessageBoxW(nullptr, L"Snapback has been uninstalled.", L"Snapback", MB_OK | MB_ICONINFORMATION); CoUninitialize(); return 0; }

    HICON bigIco = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(101), IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR));
    WNDCLASSEXW cls{sizeof(cls), CS_OWNDC, proc, 0, 0, inst, bigIco, LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr, L"SnapbackSetupWnd", nullptr};
    RegisterClassExW(&cls);
    const int sx = (GetSystemMetrics(SM_CXSCREEN) - static_cast<int>(kW)) / 2, sy = (GetSystemMetrics(SM_CYSCREEN) - static_cast<int>(kH)) / 2;
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_NOREDIRECTIONBITMAP, L"SnapbackSetupWnd", L"Snapback Setup", WS_POPUP | WS_SYSMENU, sx, sy, kW, kH, nullptr, nullptr, inst, nullptr);
    if (!hwnd) return 1;
    WinIn wi{}; SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&wi));
    const DWORD pref = 2; DwmSetWindowAttribute(hwnd, 33, &pref, sizeof(pref));

    SceneBg bg; GfxD2D gfx; UiWidgets w;
    if (!bg.init(hwnd, kW, kH) || !gfx.init(bg.device(), bg.swapChain())) return 1;
    ShowWindow(hwnd, SW_SHOW);

    const auto drives = listFixedDrives();
    int driveIdx = 0, phase = 0; float prog = 0.f; bool optStart = true, optDesk = true, run = true;
    std::wstring dir = drives.empty() ? L"C:\\Snapback" : defaultInstallDir(drives[0].root), status, installedExe;
    StyleConfig st{}; st.staticAmount = 0.70f; st.cornerRadius = 18.f;
    LARGE_INTEGER fq{}, t0{}, t1{}; QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&t0);
    MSG msg{}; double tAcc = 0.0;
    while (run) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { if (msg.message == WM_QUIT) { run = false; break; } TranslateMessage(&msg); DispatchMessageW(&msg); }
        if (!run) break;
        QueryPerformanceCounter(&t1); const float dt = std::clamp(static_cast<float>(t1.QuadPart - t0.QuadPart) / fq.QuadPart, 0.001f, 0.05f);
        t0 = t1; tAcc += dt;
        UiInput inp{}; inp.mx = wi.mx; inp.my = wi.my; inp.down = wi.down; inp.pressed = wi.press; inp.released = wi.rel; inp.dt = dt; inp.timeSec = static_cast<float>(tAcc);
        wi.press = wi.rel = false;
        drawInstallerFrame(hwnd, bg, gfx, w, st, inp, drives, driveIdx, dir, optStart, optDesk, phase, prog, status, installedExe, run);
        bg.endFrame(true, 18.f);
    }
    gfx.shutdown(); bg.shutdown(); CoUninitialize(); return 0;
}
