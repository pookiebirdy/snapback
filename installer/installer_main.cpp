// installer_main.cpp — C++20, Windows 10/11 x64. DPI-scaled pure-D2D Obsidian Studio async installer.
#include "gfx_d2d.hpp"
#include "installer_ops.hpp"
#include "scene_bg.hpp"
#include "settings.hpp"
#include "widgets.hpp"

#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cwchar>
#include <mutex>
#include <thread>

namespace snapback::setup {
namespace {
constexpr float kDipW = 520.f, kDipH = 380.f;

struct WinIn {
    float dpi = 96.f, mx = -10000.f, my = -10000.f;
    bool down = false, press = false, rel = false, tracked = false, dirty = true;
    CursorKind cursor = CursorKind::Arrow;
};

struct AsyncJob {
    std::atomic<int> phase{0}; // 0=ready, 1=installing, 2=done, 3=portable_ready
    std::atomic<float> prog{0.f};
    std::mutex mtx;
    std::wstring status, err, exePath;
    std::thread worker;
    ~AsyncJob() { if (worker.joinable()) worker.join(); }
};

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* in = reinterpret_cast<WinIn*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (m == WM_NCHITTEST && in) {
        RECT rc{}; GetWindowRect(h, &rc);
        const float sc = in->dpi / 96.f;
        const int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
        if (y < rc.top + static_cast<int>(44.f * sc) && x < rc.right - static_cast<int>(48.f * sc)) return HTCAPTION;
        return HTCLIENT;
    }
    if (m == WM_SETCURSOR && in && LOWORD(l) == HTCLIENT) {
        SetCursor(LoadCursorW(nullptr, in->cursor == CursorKind::Hand ? IDC_HAND : IDC_ARROW));
        return TRUE;
    }
    if ((m == WM_MOUSEMOVE || m == WM_LBUTTONDOWN || m == WM_LBUTTONUP) && in) {
        const float sc = in->dpi / 96.f;
        in->mx = static_cast<float>(GET_X_LPARAM(l)) / sc;
        in->my = static_cast<float>(GET_Y_LPARAM(l)) / sc;
        in->dirty = true;
        if (!in->tracked) { TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0}; TrackMouseEvent(&tme); in->tracked = true; }
        if (m == WM_LBUTTONDOWN) { in->down = true; in->press = true; SetCapture(h); }
        if (m == WM_LBUTTONUP) { in->down = false; in->rel = true; ReleaseCapture(); }
        return 0;
    }
    if (m == WM_MOUSELEAVE && in) { in->tracked = false; in->mx = in->my = -10000.f; in->dirty = true; return 0; }
    if (m == WM_PAINT) { ValidateRect(h, nullptr); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}

void startInstall(AsyncJob& job, InstallOptions opt) {
    if (job.worker.joinable()) job.worker.join();
    job.phase.store(1); job.prog.store(0.28f);
    { std::lock_guard<std::mutex> lk(job.mtx); job.status = L"Installing Snapback..."; job.err.clear(); }
    job.worker = std::thread([&job, opt = std::move(opt)]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        std::wstring exe, err;
        const bool ok = installSnapback(opt, exe, err);
        {
            std::lock_guard<std::mutex> lk(job.mtx);
            if (ok) { job.exePath = exe; job.status = L"Installed to " + opt.targetDir; job.err.clear(); }
            else { job.err = err; job.status.clear(); }
        }
        job.prog.store(ok ? 1.f : 0.f);
        job.phase.store(ok ? 2 : 0);
        CoUninitialize();
    });
}

void startPortable(AsyncJob& job, std::wstring dir) {
    if (job.worker.joinable()) job.worker.join();
    job.phase.store(1); job.prog.store(0.45f);
    { std::lock_guard<std::mutex> lk(job.mtx); job.status = L"Extracting portable executable..."; job.err.clear(); }
    job.worker = std::thread([&job, dir = std::move(dir)]() {
        std::wstring exe, err;
        const bool ok = extractPortable(dir, exe, err);
        {
            std::lock_guard<std::mutex> lk(job.mtx);
            if (ok) { job.exePath = exe; job.err.clear(); }
            else { job.err = err; job.status.clear(); }
        }
        job.prog.store(ok ? 1.f : 0.f);
        job.phase.store(ok ? 3 : 0);
    });
}

} // namespace
} // namespace snapback::setup

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int) {
    using namespace snapback; using namespace snapback::setup;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (!SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) SetProcessDPIAware();
    if (cmd && std::wcsstr(cmd, L"--uninstall")) {
        std::wstring err; uninstallSnapback(err);
        MessageBoxW(nullptr, L"Snapback has been uninstalled.", L"Snapback", MB_OK | MB_ICONINFORMATION);
        CoUninitialize(); return 0;
    }

    const UINT sysDpi = GetDpiForSystem();
    const float sc = static_cast<float>(sysDpi) / 96.f;
    const uint32_t physW = static_cast<uint32_t>(std::round(kDipW * sc));
    const uint32_t physH = static_cast<uint32_t>(std::round(kDipH * sc));
    HICON bigIco = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(101), IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR));
    WNDCLASSEXW cls{sizeof(cls), 0, proc, 0, 0, inst, bigIco, LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr, L"SnapbackSetupWnd", nullptr};
    RegisterClassExW(&cls);
    const int sx = (GetSystemMetrics(SM_CXSCREEN) - static_cast<int>(physW)) / 2;
    const int sy = (GetSystemMetrics(SM_CYSCREEN) - static_cast<int>(physH)) / 2;
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_NOREDIRECTIONBITMAP, L"SnapbackSetupWnd", L"Snapback Setup",
                                WS_POPUP | WS_SYSMENU, sx, sy, static_cast<int>(physW), static_cast<int>(physH), nullptr, nullptr, inst, nullptr);
    if (!hwnd) return 1;
    WinIn wi{}; wi.dpi = static_cast<float>(GetDpiForWindow(hwnd));
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&wi));
    const DWORD pref = 2; DwmSetWindowAttribute(hwnd, 33, &pref, sizeof(pref));

    SceneBg bg; GfxD2D gfx; UiWidgets w;
    if (!bg.init(hwnd, physW, physH) || !gfx.init(bg.device(), bg.swapChain(), wi.dpi)) return 1;
    bg.setCornerRadius(12.f * (wi.dpi / 96.f));
    ShowWindow(hwnd, SW_SHOW);

    const auto drives = listFixedDrives();
    int driveIdx = 0; bool optStart = true, optDesk = true, run = true, dirty = true;
    std::wstring dir = drives.empty() ? L"C:\\Snapback" : defaultInstallDir(drives[0].root);
    StyleConfig st{}; AsyncJob job{};
    LARGE_INTEGER fq{}, t0{}, t1{}; QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&t0);
    MSG msg{}; double tAcc = 0.0;

    while (run) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { if (msg.message == WM_QUIT) { run = false; break; } TranslateMessage(&msg); DispatchMessage(&msg); }
        if (!run) break;
        if (job.phase.load() == 3) {
            std::wstring exe; { std::lock_guard<std::mutex> lk(job.mtx); exe = job.exePath; }
            launchSnapback(exe, true); break;
        }
        if (IsIconic(hwnd) || bg.isOccluded()) { MsgWaitForMultipleObjects(0, nullptr, FALSE, 120, QS_ALLINPUT); QueryPerformanceCounter(&t0); continue; }
        if (wi.dirty || job.phase.load() == 1) { wi.dirty = false; dirty = true; }
        if (!dirty) { MsgWaitForMultipleObjects(0, nullptr, FALSE, 150, QS_ALLINPUT); QueryPerformanceCounter(&t0); continue; }

        bg.waitFrameReady(16);
        QueryPerformanceCounter(&t1); const float dt = std::clamp(static_cast<float>(t1.QuadPart - t0.QuadPart) / fq.QuadPart, 0.001f, 0.05f);
        t0 = t1; tAcc += dt;

        UiInput inp{}; inp.mx = wi.mx; inp.my = wi.my; inp.down = wi.down; inp.pressed = wi.press; inp.released = wi.rel;
        inp.dt = dt; inp.timeSec = static_cast<float>(tAcc); inp.winW = kDipW; inp.winH = kDipH;
        wi.press = wi.rel = false;

        const theme::Palette pal = theme::buildPalette(st);
        const int phase = job.phase.load();
        std::wstring status, err, exePath;
        { std::lock_guard<std::mutex> lk(job.mtx); status = job.status; err = job.err; exePath = job.exePath; }

        gfx.beginDraw();
        if (gfx.dc()) {
            w.beginFrame(&gfx, &pal, &st, &inp);
            gfx.drawStudioBackdrop(kDipW, kDipH, pal, phase == 2, 0.f);
            gfx.drawSnapbackLogo({26.f, 24.f}, 9.5f, phase == 2 ? pal.statusOk : pal.accent);
            gfx.drawText(L"Snapback Setup", {44.f, 8.f, 200.f, 40.f}, 1, pal.textPrimary);
            gfx.drawRoundedRect({172.f, 15.f, 224.f, 33.f}, 5.f, pal.bgSurface, pal.borderSubtle, 1.0f);
            gfx.drawText(L"v0.1.0", {172.f, 15.f, 224.f, 33.f}, 6, pal.textMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
            if (w.iconButton(1, {kDipW - 40.f, 8.f, kDipW - 10.f, 38.f}, IconKind::Close, false, BtnStyle::Danger)) run = false;

            const D2D1_RECT_F card{18.f, 48.f, kDipW - 18.f, kDipH - 18.f};
            gfx.drawSurfaceCard(card, 10.f, pal);
            const float x = card.left + 18.f, r = card.right - 18.f;
            float y = card.top + 14.f;
            gfx.drawText(L"INSTALL LOCATION", {x, y, r, y + 15.f}, 4, pal.textMuted);
            y += 20.f;
            std::vector<std::wstring> dLabels;
            for (size_t i = 0; i < drives.size() && i < 4; ++i) dLabels.push_back(drives[i].label);
            if (dLabels.empty()) dLabels.push_back(L"C:");
            if (phase == 0 && w.segmented(10, {x, y, r, y + 32.f}, dLabels, driveIdx) && static_cast<size_t>(driveIdx) < drives.size()) {
                dir = defaultInstallDir(drives[static_cast<size_t>(driveIdx)].root);
            }
            y += 40.f;
            gfx.drawRoundedRect({x, y, r - 86.f, y + 32.f}, 7.f, pal.bgWell, pal.borderSubtle, 1.0f);
            gfx.drawText(dir, {x + 10.f, y, r - 94.f, y + 32.f}, 5, pal.textPrimary);
            if (w.button(11, {r - 78.f, y, r, y + 32.f}, L"Browse", BtnStyle::Secondary, phase == 0)) {
                std::wstring picked;
                if (settings::browseFolderDialog(hwnd, picked)) dir = picked + L"\\Snapback";
            }
            y += 44.f;
            w.toggle(12, {x, y, r, y + 30.f}, L"Boot up with Windows", L"", optStart, phase == 0);
            y += 34.f;
            w.toggle(13, {x, y, r, y + 30.f}, L"Create Desktop shortcut", L"", optDesk, phase == 0);

            // Dedicated non-colliding status/progress slot
            const float slotY = card.bottom - 94.f;
            if (phase == 1 || phase == 2) {
                gfx.drawText(status, {x, slotY, r, slotY + 18.f}, 3, phase == 2 ? pal.statusOk : pal.textPrimary);
                gfx.drawRoundedRect({x, slotY + 24.f, r, slotY + 32.f}, 4.f, pal.bgWell, pal.borderSubtle, 1.0f);
                const float p = std::clamp(job.prog.load(), 0.08f, 1.0f);
                gfx.drawRoundedRect({x, slotY + 24.f, x + (r - x) * p, slotY + 32.f}, 4.f, phase == 2 ? pal.statusOk : pal.accent, {0, 0, 0, 0}, 0.f);
            } else if (!err.empty()) {
                gfx.drawRoundedRect({x, slotY + 2.f, r, slotY + 32.f}, 7.f, theme::withAlpha(pal.statusDanger, 0.14f), theme::withAlpha(pal.statusDanger, 0.55f), 1.0f);
                gfx.drawText(err, {x + 10.f, slotY + 2.f, r - 10.f, slotY + 32.f}, 3, pal.statusDanger);
            }

            const float footY = card.bottom - 52.f;
            if (phase == 0) {
                const float split = x + (r - x) * 0.36f;
                if (w.button(22, {x, footY, split - 6.f, footY + 38.f}, L"Run Portable", BtnStyle::Secondary)) startPortable(job, dir);
                if (w.button(20, {split + 4.f, footY, r, footY + 38.f}, L"Install Snapback", BtnStyle::Primary)) startInstall(job, {dir, optStart, optDesk});
            } else if (phase == 1) {
                w.button(23, {x, footY, r, footY + 38.f}, L"Installing...", BtnStyle::Secondary, false);
            } else if (phase == 2) {
                const float split = x + (r - x) * 0.34f;
                if (w.button(24, {x, footY, split - 6.f, footY + 38.f}, L"Close", BtnStyle::Secondary)) run = false;
                if (w.button(21, {split + 4.f, footY, r, footY + 38.f}, L"Launch Snapback", BtnStyle::Primary)) { launchSnapback(exePath, false); run = false; }
            }

            gfx.drawRoundedRect({0.5f, 0.5f, kDipW - 0.5f, kDipH - 0.5f}, 12.f, {0, 0, 0, 0}, pal.borderDefault, 1.0f);
            w.endPopups();
            gfx.endDraw();
        }
        wi.cursor = inp.cursor;
        bg.present(true);
        dirty = w.hasActiveAnims() || phase == 1;
    }
    gfx.shutdown(); bg.shutdown(); CoUninitialize();
    return 0;
}
