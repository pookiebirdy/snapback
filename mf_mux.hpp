// mf_mux.hpp — C++20, Windows 10/11 x64. Codec-aware MP4 muxer, .moments sidecar, storage pruner.
#pragma once

#include "app_state.hpp"
#include "clip_ring.hpp"

#include <string>
#include <vector>

namespace snapback::mux {

std::wstring buildClipFilePath(const ClipConfig& cfg, const std::wstring& gameExe, int durationSec);
bool saveSnapshotToMp4(const ClipSnapshot& snap, const std::wstring& outPath);
void saveMomentSidecar(const std::wstring& mp4Path, const std::vector<float>& peaks);
std::vector<float> loadMomentSidecar(const std::wstring& mp4Path);
void enforceStorageCap(const std::wstring& rootFolder, int maxGb);

} // namespace snapback::mux
