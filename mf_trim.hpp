// mf_trim.hpp — C++20, Windows 10/11 x64. Lossless trim, HW NV12 10 MB export, streaming WAV stems, async ClipExporter.
#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

namespace snapback::trim {

bool trimMp4Clip(const std::wstring& srcPath, const std::wstring& dstPath, double inSec, double outSec);
bool exportTargetSizeMp4(const std::wstring& srcPath, const std::wstring& dstPath, double targetMb = 9.2,
                         double inSec = 0.0, double outSec = -1.0);
int exportAudioStemsWav(const std::wstring& mp4Path, double inSec = 0.0, double outSec = -1.0);
void playSnapChime();

enum class ExportKind { None = 0, Trim, Share10Mb, Stems };

class ClipExporter {
public:
    ~ClipExporter() { shutdown(); }
    bool startTrim(const std::wstring& srcPath, double inSec, double outSec);
    bool startShare10Mb(const std::wstring& srcPath, double targetMb, double inSec, double outSec);
    bool startStems(const std::wstring& srcPath, double inSec, double outSec);
    bool isBusy() const { return busy_.load(std::memory_order_relaxed); }
    ExportKind activeKind() const { return kind_.load(std::memory_order_relaxed); }
    bool consumeResult(std::wstring& outMessage, bool& outRefreshClips);
    void shutdown();

private:
    void launch(ExportKind kind, std::wstring src, double a, double b, double c);

    std::atomic<bool> busy_{false};
    std::atomic<ExportKind> kind_{ExportKind::None};
    std::mutex mtx_;
    bool hasResult_ = false, refreshClips_ = false;
    std::wstring resultMsg_;
    std::thread worker_;
};

} // namespace snapback::trim
