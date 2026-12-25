// app_state.hpp — C++20, Windows 10/11 x64. Core capture, codec, disk-ring, keybind, audio, and runtime state.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace snapback {

struct Rgba { float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f; };

enum class AppTab { Clip = 0, Clips, Setup };
enum class VideoCodec { Auto = 0, Av1, Hevc, H264 };
enum class AppCategory : uint8_t { Other = 0, Game, Emulator, App };

struct HotkeyBind {
    uint32_t mods = 0x0001; // MOD_ALT
    uint32_t vk = 'C';      // Virtual key or VK_XBUTTON1/2
};

struct ClipConfig {
    int durationSec = 30;       // 5..1200 (up to 20 min with disk ring)
    int durationPreset = 1;     // 0=15s, 1=30s, 2=60s, 3=5m, 4=Custom
    int fps = 60;               // 30 or 60
    int resPreset = 1;          // 0=Native, 1=1080p, 2=720p
    int bitrateMbps = 20;       // VBR target/peak cap 6..60 Mbps
    int codecPref = 0;          // 0=Auto(AV1>HEVC>H264), 1=AV1, 2=HEVC, 3=H264
    int qualityPreset = 2;      // 0=Compact(76), 1=Balanced(86), 2=Crisp(94)
    bool useDiskRing = true;    // Disk-backed GOP ring keeps RAM low at long durations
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
    Rgba customAccent{0.38f, 0.66f, 1.0f, 1.0f};
    float laserIntensity = 0.96f;
    float staticAmount = 0.85f;
    float bloomIntensity = 0.85f;
    float parallaxStrength = 0.42f;
    float cornerRadius = 16.0f;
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
    uint32_t brandRgb = 0x60A5FA;
};

struct ClipRecord {
    std::wstring fullPath, fileName, gameFolder, displayGame, dateLabel;
    uint32_t brandRgb = 0x60A5FA;
    double durationSec = 0.0;
    uint64_t sizeBytes = 0;
    uint32_t width = 0, height = 0;
    int audioTracks = 0;
    int64_t mtimeEpoch = 0;
    std::vector<float> momentPeaks; // 0..1 action energy timestamps
};

struct ToastState { std::wstring text; float timer = 0.0f, duration = 2.4f; };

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
    AppTab activeTab = AppTab::Clip;
    double elapsedSec = 0.0;
    float tabAnim = 1.0f, openAnim = 0.0f, clipPulse = 0.0f;
    ToastState toast{};
    EngineTelemetry engine{};
    std::wstring selectedClipPath, activeGameFilter = L"All", confirmDeletePath;
    float clipsScroll = 0.0f, settingsScroll = 0.0f, trimInNorm = 0.0f, trimOutNorm = 1.0f;
    float fsIdleSec = 0.0f, lastMouseX = -1.0f, lastMouseY = -1.0f, savedVolume = 0.85f;
    int selectedWinDrop = 0, playerAudioMode = 0, clipsSortMode = 0, playerSpeedIdx = 2;
    bool clipEditorOpen = false, playerFullscreen = false, playerMuted = false, windowMaximized = false;
    bool wasPlayingBeforeScrub = false, capturingHotkey = false, exportingShare = false;
};

} // namespace snapback
