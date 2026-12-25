<p align="center">
  <img src="assets/logo.png" width="92" alt="Snapback" />
</p>

<h1 align="center">Snapback</h1>

<p align="center">
  A lightweight, open-source game clipper for Windows.<br/>
  <b>2.4 MB idle RAM.</b> No account. No ads. No tracking.
</p>

<p align="center">
  <a href="https://github.com/pookiebirdy/snapback/releases/latest"><img src="https://img.shields.io/github/v/release/pookiebirdy/snapback?label=download&color=2ea043&style=flat-square" alt="Latest release" /></a>
  <a href="https://github.com/pookiebirdy/snapback/actions/workflows/build.yml"><img src="https://img.shields.io/github/actions/workflow/status/pookiebirdy/snapback/build.yml?branch=main&label=build&style=flat-square" alt="Build status" /></a>
  <img src="https://img.shields.io/badge/platform-Windows%2010%2F11-2f81f7?style=flat-square" alt="Windows 10/11" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-8b949e?style=flat-square" alt="MIT License" /></a>
</p>

<br/>

| | <img src="assets/logo.png" width="18" align="absmiddle" /> **Snapback** | <img src="assets/medal-badge.png" width="18" align="absmiddle" /> **Medal** |
|---|---|---|
| **Idle RAM** | `2.4 MB` | Heavy (Electron) |
| **Account / Ads / Tracking** | None | Required / Ads |
| **Replay Buffer** | Disk (up to 20 min) | Background app |
| **Open Source** | Yes (MIT) | No |

<br/>

## Why Snapback

RAM costs real money and games need all of it. Snapback shuts down its UI when minimized so it stays out of your way until you hit your hotkey.

- **2.4 MB idle** — tears down its UI when minimized (`0.46 MB` working set / `2.38 MB` private commit, `0%` idle CPU).
- **Zero-copy GPU capture & encoding** — zero DLL injection (100% anti-cheat safe), VRAM-only `VideoProcessor` NV12 -> `IMFDXGIDeviceManager` H.264 / HEVC / AV1 hardware encoding, hybrid WGC / DXGI exclusive-fullscreen failover, and 20-minute disk replay buffers.
- **Automatic detection for every Steam, Epic, Xbox, Riot, GOG & Ubisoft game** — indexes your installed game libraries live + detects Unity/Unreal/Godot/Steamworks engines + 550+ curated built-in titles with real window logos and per-game folders.
- **Native Direct2D Studio UI & Clip Editor** — DPI-aware resizable frameless window, responsive 16:9 gallery, draggable trim handles with clickable dual-track audio lanes, slow-mo/fast playback (`0.25x–2x`), async 10 MB share & WAV stems export, and fullscreen cinema playback.
- **No tracking, no login, no ads** — everything stays local on your PC.

<p align="center">
  <img src="assets/ui-clip.png" width="49%" alt="Snapback Capture view" />
  <img src="assets/ui-setup.png" width="49%" alt="Snapback Settings view" />
</p>

## Controls

| Key | Action |
|---|---|
| `Alt + C` | Save clip |
| `F` or double-click video | Fullscreen player |
| `Space` | Play / Pause |
| `M` | Mute / Unmute |
| `Left` / `Right` | Seek ±1s (or step frame when paused) |
| `I` / `O` | Set trim In / Out at playhead |
| `Esc` | Exit fullscreen, close editor, or cancel rebind |

## Install

Download **`SnapbackSetup.exe`** from [Releases](https://github.com/pookiebirdy/snapback/releases/latest), pick your drive, and click **Install Snapback** (or **Run Portable** for zero-install use).

## License

MIT — see [LICENSE](LICENSE).
