// mf_trim.hpp — C++20, Windows 10/11 x64. Lossless trim, mixed Game+Mic MP4 export, 10 MB share, WAV stems.
#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

namespace snapback::trim {

struct MixSettings {
    float gameVol = 1.0f;
    float micVol = 1.0f;
    bool gameMute = false;
    bool micMute = false;
    bool preserveStems = false;
};

bool trimMp4Clip(const std::wstring& srcPath, const std::wstring& dstPath, double inSec, double outSec);
bool exportTargetSizeMp4(const std::wstring& srcPath, const std::wstring& dstPath, double targetMb = 9.2,
                         double inSec = 0.0, double outSec = -1.0);
bool exportMixedMp4(const std::wstring& srcPath, const std::wstring& dstPath,
                    double inSec, double outSec,
                    float gameVol, float micVol,
                    bool gameMute, bool micMute,
                    double targetMb = 0.0,
                    bool preserveStems = false,
                    std::atomic<float>* progressOut = nullptr);
int exportAudioStemsWav(const std::wstring& mp4Path, double inSec = 0.0, double outSec = -1.0);
void playSnapChime();

enum class ExportKind { None = 0, Trim, Share10Mb, Stems, MixedExport };

class ClipExporter {
public:
    ~ClipExporter() { shutdown(); }
    bool startTrim(const std::wstring& srcPath, double inSec, double outSec);
    bool startShare10Mb(const std::wstring& srcPath, double targetMb, double inSec, double outSec,
                        const MixSettings& mix = {});
    bool startMixedExport(const std::wstring& srcPath, double inSec, double outSec,
                          const MixSettings& mix, double targetMb = 0.0);
    bool startStems(const std::wstring& srcPath, double inSec, double outSec);
    bool isBusy() const { return busy_.load(std::memory_order_relaxed); }
    ExportKind activeKind() const { return kind_.load(std::memory_order_relaxed); }
    float progress() const { return progress_.load(std::memory_order_relaxed); }
    bool consumeResult(std::wstring& outMessage, bool& outRefreshClips, std::wstring* outSavedPath = nullptr);
    void shutdown();

private:
    void launch(ExportKind kind, std::wstring src, double a, double b, double c, MixSettings mix);

    std::atomic<bool> busy_{false};
    std::atomic<ExportKind> kind_{ExportKind::None};
    std::atomic<float> progress_{0.0f};
    std::mutex mtx_;
    bool hasResult_ = false, refreshClips_ = false;
    std::wstring resultMsg_, resultPath_;
    std::thread worker_;
};

} // namespace snapback::trim
