// startup.hpp — C++20, Windows 10/11 x64. HKCU Run startup toggle, Explorer opener, tray icon.
#pragma once

#include <windows.h>
#include <shellapi.h>
#include <string>

namespace snapback::startup {

enum class TrayCommand { None = 0, ShowWindow, ClipNow, OpenFolder, Quit };

bool isRunOnStartupEnabled();
bool setRunOnStartup(bool enable, bool startMinimized);
void openFolderInExplorer(const std::wstring& folderPath, const std::wstring& selectFile = {});

class TrayIcon {
public:
    bool init(HWND hwnd, HINSTANCE inst, const std::wstring& tip);
    void updateTip(const std::wstring& tip);
    void showBalloon(const std::wstring& title, const std::wstring& body);
    TrayCommand handleMessage(HWND hwnd, LPARAM lp);
    void shutdown();

private:
    NOTIFYICONDATAW nid_{};
    bool added_ = false;
};

} // namespace snapback::startup
