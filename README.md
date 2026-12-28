<p align="center">
  <img src="assets/logo.png" width="68" alt="Snapback logo" />
</p>

<h1 align="center">Snapback</h1>

<p align="center">
  A native, open-source game clipper for Windows.<br/>
  <strong>2.4 MB idle RAM.</strong> Built-in dual-track waveform editor. Zero bloat.
</p>

<p align="center">
  <a href="https://github.com/pookiebirdy/snapback/releases/latest"><img src="https://img.shields.io/github/v/release/pookiebirdy/snapback?label=release&color=2ea043&style=flat-square" alt="Latest release" /></a>
  <a href="https://github.com/pookiebirdy/snapback/actions/workflows/build.yml"><img src="https://img.shields.io/github/actions/workflow/status/pookiebirdy/snapback/build.yml?branch=main&label=build&style=flat-square" alt="Build status" /></a>
  <img src="https://img.shields.io/badge/platform-Windows%2010%2F11-2f81f7?style=flat-square" alt="Windows 10/11" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-8b949e?style=flat-square" alt="MIT License" /></a>
</p>

<p align="center">
  <a href="https://github.com/pookiebirdy/snapback/releases/latest"><strong>Download SnapbackSetup.exe</strong></a>
  &nbsp;&middot;&nbsp;
  <a href="#editor--audio">Editor</a>
  &nbsp;&middot;&nbsp;
  <a href="#controls">Controls</a>
  &nbsp;&middot;&nbsp;
  <a href="#architecture">Architecture</a>
</p>

<p align="center">
  <img src="assets/hero-library.png" width="100%" alt="Snapback Library view showing the rounded matte-obsidian window, 3-tab top bar, edge-to-edge video stage, and frosted transport pill" />
</p>

## Why switch

Most game clippers wrap a Chromium runtime that idles between **600 MB and 1,000 MB** of RAM while you play. Snapback is native C++20 on Win32 and Direct2D — when minimized to the tray, it tears down its entire UI, GPU render target, and swapchain, leaving **2.4 MB private commit** and **0% idle CPU** until you hit your hotkey.

<p align="center">
  <img src="assets/ram-compare.png" width="100%" alt="Idle memory comparison: Snapback at 2.4 MB versus typical Electron clippers at 600 to 1,000 MB" />
</p>

## Install

1. Download **`SnapbackSetup.exe`** (`~1.6 MB`, wraps the `~1.2 MB` `Snapback.exe`) from [Releases](https://github.com/pookiebirdy/snapback/releases/latest).
2. Choose a drive and click **Install Snapback** — or click **Run Portable** for zero-install use.
3. Launch Snapback, pick a hotkey if you want something other than `Alt + C`, and play.

## Editor & Audio

<p align="center">
  <img src="assets/hero-editor.png" width="49%" alt="Snapback dual-track waveform clip editor with independent Game and Mic controls" />
  <img src="assets/hero-settings.png" width="49%" alt="Snapback Audio settings view with per-process loopback and 3-track recording" />
</p>

- **Dual-track waveform editor** — instant smooth scrubbing with live hover filmstrip previews, independent Game and Mic gain sliders, Mute/Solo toggles, drag trim handles, lossless **Export Mix** (bakes your adjusted balance into Track 1), one-click **10 MB** Discord share export, and WAV **Stems** export.
- **3-track Pro Audio** — records `Track 1 = Full Mix`, `Track 2 = Game`, and `Track 3 = Mic` simultaneously with 7.1-aware WASAPI folddown, optional per-process game audio isolation (excluding Discord and browsers), and silent virtual-mic failover.
- **Matte-obsidian studio UI** — rounded frameless window with edge-to-edge video playback, frosted floating transport pill, and borderless cinema fullscreen (`F`, `F11`, or double-click).
- **Zero-copy GPU encoding** — VRAM-only NV12 `VideoProcessor` pipeline into hardware AV1 / HEVC / H.264 (`20 Mbps` default), hybrid WGC / DXGI exclusive-fullscreen failover, up to a 20-minute disk replay buffer, and automatic Steam, Epic, Xbox, Riot, GOG, and Ubisoft library detection.
- **Local and open-source** — MIT licensed, zero DLL injection (anti-cheat safe), no accounts, no ads, no telemetry.

## Controls

| Key | Action |
|---|---|
| `Alt + C` | Save clip (global hotkey, rebindable) |
| `Space` / `K` | Play / Pause |
| `J` / `L` | Seek &minus;5s / +5s (`Shift` for &plusmn;10s) |
| `&larr;` / `&rarr;` | Frame step when paused, seek &plusmn;1s when playing (`Shift` for 5&times;) |
| `I` / `O` | Set trim In / Out at playhead |
| `F` / `F11` | Borderless cinema fullscreen (or double-click video) |
| `M` | Mute / Unmute |
| `Esc` | Exit fullscreen, close editor, or cancel rebind |

<a id="architecture"></a>

<details>
<summary><strong>Architecture &amp; build from source</strong></summary>

<br/>

Built with C++20, MSVC (`/W4 /permissive-`, static CRT), Win32, Direct3D 11, Direct2D / DirectWrite, Windows Graphics Capture, DXGI Desktop Duplication, WASAPI, and Media Foundation.

| Component | Files | Responsibility |
|---|---|---|
| **Capture** | `wgc_capture.cpp`, `dxgi_dup.cpp`, `gpu_nv12.cpp` | Hybrid WGC + DXGI exclusive-fullscreen capture and VRAM NV12 conversion |
| **Audio** | `audio_loopback.cpp`, `audio_tools.cpp`, `audio_waveform.cpp` | 7.1-aware WASAPI loopback, per-process isolation, mic failover, waveform peaks |
| **Encoding &amp; Mux** | `mf_codec_select.cpp`, `mf_encode.cpp`, `mf_audio_encode.cpp`, `mf_mux.cpp` | Hardware AV1 / HEVC / H.264 video, AAC audio, 3-track MP4 muxing |
| **Replay Buffer** | `clip_ring.cpp`, `disk_ring.cpp`, `clip_engine.cpp`, `clip_worker.cpp` | Bounded ring buffer and up to 20-minute disk-backed clip saving |
| **Editing &amp; Export** | `clip_player.cpp`, `mf_trim.cpp`, `mf_share.cpp`, `thumb_strip.cpp` | Frame-accurate playback, lossless `Export Mix`, `10 MB` share encode, WAV stems, hover filmstrips |
| **Game Detection** | `game_libraries.cpp`, `game_catalog.cpp`, `game_catalog_data.hpp`, `window_enum.cpp` | Steam/Epic/Xbox/Riot/GOG/Ubisoft manifest scanning and foreground window tracking |
| **Studio UI** | `gfx_d2d.cpp`, `gfx_icons.cpp`, `widgets*.cpp`, `ui*.cpp`, `main.cpp` | Custom Direct2D UI, rounded frameless window, tray lifecycle &amp; full UI teardown |
| **Installer &amp; Tests** | `installer/installer_*.cpp`, `tests_main.cpp` | Self-contained `SnapbackSetup.exe` (`~1.6 MB`) with portable mode and `snapback_tests` |

**Prerequisites:** Visual Studio 2022 (Desktop development with C++), Windows 10/11 SDK, CMake 3.20+.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Outputs in `build/Release/` (or `build/` with single-config generators like Ninja):
- `Snapback.exe` — `1.24 MB` standalone binary
- `SnapbackSetup.exe` — `1.63 MB` installer embedding `Snapback.exe`
- `snapback_tests.exe` — unit test suite

</details>

## License

MIT &mdash; see [LICENSE](LICENSE).
