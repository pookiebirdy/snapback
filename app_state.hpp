// app_state.hpp — C++20, Windows 10/11 x64. Core capture, codec, disk-ring, keybind, audio, editor, and runtime state.
#pragma once

#include "ui_anim.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace snapback {

struct Rgba { float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f; };

enum class AppTab { Library = 0, Editor = 1, Settings = 2, Clips = Library, Setup = Settings, Clip = Settings };
enum class VideoCodec { Auto = 0, Av1, Hevc, H264 };
enum class AppCategory : uint8_t { Other = 0, Game, Emulator, App };

struct HotkeyBind {
    uint32_t mods = 0x0001; // MOD_ALT
    uint32_t vk = 'C';      // Virtual key or VK_XBUTTON1/2
};

struct ClipConfig {
    int durationSec = 30;          // 5..1200 (up to 20 min with disk ring)
    int durationPreset = 1;        // 0=15s, 1=30s, 2=60s, 3=5m, 4=Custom
    int fps = 60;                  // 30 or 60
    int resPreset = 1;             // 0=Native, 1=1080p, 2=720p
    int bitrateMbps = 20;          // VBR target/peak cap 6..60 Mbps
    int codecPref = 0;             // 0=Auto(AV1>HEVC>H264), 1=AV1, 2=HEVC, 3=H264
    int qualityPreset = 2;         // 0=Compact(76), 1=Balanced(86), 2=Crisp(94)
    bool useDiskRing = true;       // Disk-backed GOP ring keeps RAM low at long durations
    bool adaptiveIdleSkip = false; // Opt-in throttle for static menus; off by default for locked 60fps
    HotkeyBind hotkey{};
    bool onlySelectedWindows = true;
    bool autoDetectGame = false;
    bool onlyWhenFocused = false;
    bool openClipsFullscreen = false;
    bool captureCursor = true;
    bool hideCaptureBorder = true;
    bool organizeByGame = true;
    bool organizeByDate = true;
    int maxStorageGb = 0;
    std::wstring outputFolder;
    std::vector<std::wstring> pinnedExes;
};

struct AudioConfig {
    bool captureGameAudio = true;
    bool processLoopbackOnly = false;
    bool captureMic = false;
    bool separateAudioTracks = false;
    float gameVolume = 1.0f;
    float micVolume = 1.0f;
    bool clipChime = true;
    std::wstring micDeviceId;
};

struct StartupConfig {
    bool runOnStartup = true;
    bool startMinimized = true;
    bool minimizeToTray = true;
    bool closeToTray = true;
};

struct StyleConfig {
    int accentIdx = 0;
    bool useCustomAccent = false;
    Rgba customAccent{0.961f, 0.961f, 0.969f, 1.0f};
    float laserIntensity = 0.0f;
    float staticAmount = 0.0f;
    float bloomIntensity = 0.0f;
    float parallaxStrength = 0.0f;
    float cornerRadius = 14.0f;
    bool smoothAnims = true;
};

struct AppSettings {
    ClipConfig clip{};
    AudioConfig audio{};
    StartupConfig startup{};
    StyleConfig style{};
};

struct WindowEntry {
    uint64_t hwndValue = 0;
    uint32_t pid = 0;
    int width = 0, height = 0;
    std::wstring title, exeName, exePath, displayName;
    bool selected = false, pinned = false, foreground = false, likelyGame = false;
    AppCategory category = AppCategory::Other;
    uint32_t brandRgb = 0x5B9DF9;
};

struct ClipRecord {
    std::wstring fullPath, fileName, gameFolder, displayGame, dateLabel;
    std::wstring durLabel, sizeLabel, metaLabel;
    uint32_t brandRgb = 0x5B9DF9;
    double durationSec = 0.0;
    uint64_t sizeBytes = 0;
    uint32_t width = 0, height = 0;
    int audioTracks = 0;
    int64_t mtimeEpoch = 0;
    bool favorite = false;
    std::vector<float> momentPeaks;
};

struct ToastState { std::wstring text; float timer = 0.0f, duration = 2.2f; };

struct EngineTelemetry {
    bool capturing = false, armed = false, pausedOccluded = false, usingProcessAudio = false, diskRingActive = false, hasMicActive = false;
    uint64_t armedHwnd = 0;
    uint32_t armedPid = 0;
    std::wstring armedTitle = L"No window selected", armedExe, armedDisplay, statusLine = L"Idle";
    std::wstring codecLabel = L"Auto";
    double bufferedSec = 0.0, ringMegabytes = 0.0, processWsMb = 0.0, lastClipSaveMs = 0.0;
    float gameAudioPeak = 0.0f, micAudioPeak = 0.0f;
    uint64_t clipsSaved = 0;
    uint32_t encodeW = 0, encodeH = 0;
};

struct AppRuntime {
    AppTab activeTab = AppTab::Library;
    double elapsedSec = 0.0;
    float tabAnim = 1.0f, openAnim = 0.0f, clipPulse = 0.0f;
    ToastState toast{};
    EngineTelemetry engine{};
    anim::UiMotion motion{};

    // Library / Theater / Grid / Drawer state
    std::wstring selectedClipPath, activeGameFilter = L"All", confirmDeletePath, librarySearch;
    bool libraryGridMode = true, libraryDrawerOpen = false, libraryFavFilter = false, searchFocused = false;
    float clipsScroll = 0.0f, drawerScroll = 0.0f, settingsScroll = 0.0f;
    int clipsSortMode = 0;

    // Top bar quick-capture popover & saved pill confirmation
    bool targetPopoverOpen = false;
    float savedToastTimer = 0.0f;
    int selectedWinDrop = 0;

    // Settings category rail (0=Capture, 1=Audio, 2=Clips & Storage, 3=System)
    int settingsCategory = 0;
    float gamePeakHold = 0.0f, micPeakHold = 0.0f;

    // Playback, Fullscreen & Multi-Track Audio Editor state
    float trimInNorm = 0.0f, trimOutNorm = 1.0f;
    float editorGameGain = 1.0f, editorMicGain = 1.0f;
    bool editorGameMute = false, editorMicMute = false, editorGameSolo = false, editorMicSolo = false;
    bool preserveStemsOnMix = true;
    int playerAudioMode = 0, playerSpeedIdx = 1; // Speed presets: {0.5, 1.0, 1.5, 2.0}
    int shuttleDir = 0;
    double lastPlaybackPosSec = 0.0;
    float fsIdleSec = 0.0f, lastMouseX = -1.0f, lastMouseY = -1.0f, savedVolume = 0.85f;
    bool clipEditorOpen = false, playerFullscreen = false, playerMuted = false, windowMaximized = false;
    bool isWin11 = false, wasPlayingBeforeScrub = false, capturingHotkey = false, exportingShare = false;
    bool savePopoverOpen = false;
    std::wstring pendingSelectSavedClip;
};

} // namespace snapback
