// mf_trim.hpp — C++20, Windows 10/11 x64. Lossless stream-copy trim, 10 MB fit export, WAV stems, chime.
#pragma once

#include <string>

namespace snapback::trim {

bool trimMp4Clip(const std::wstring& srcPath, const std::wstring& dstPath, double inSec, double outSec);
bool exportTargetSizeMp4(const std::wstring& srcPath, const std::wstring& dstPath, double targetMb = 9.2,
                         double inSec = 0.0, double outSec = -1.0);
int exportAudioStemsWav(const std::wstring& mp4Path);
void playSnapChime();

} // namespace snapback::trim
