<p align="center">
  <img src="assets/logo.png" width="92" alt="Snapback" />
</p>

<h1 align="center">Snapback</h1>

<p align="center">
  A lightweight, open-source game clipper for Windows.<br/>
  <b>2.4 MB idle RAM.</b> No account. No ads. No tracking.
</p>

<p align="center">
  <a href="https://github.com/pookiebirdy/snapback/actions/workflows/build.yml"><img src="https://img.shields.io/github/actions/workflow/status/pookiebirdy/snapback/build.yml?branch=main&label=build&style=flat-square" alt="Build status" /></a>
  <img src="https://img.shields.io/badge/platform-Windows%2010%2F11-2f81f7?style=flat-square" alt="Windows 10/11" />
  <img src="https://img.shields.io/badge/idle%20RAM-2.4%20MB-2ea043?style=flat-square" alt="2.4 MB idle RAM" />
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

- **2.4 MB idle** — tears down its UI when minimized (`30.8 MB` when open).
- **20-minute replays on disk** — keeps long buffers off your RAM.
- **No tracking, no login, no ads** — everything stays local on your PC.
- **Dual-track audio** — separate game & mic tracks for editing.

<p align="center">
  <img src="assets/ui-clip.png" width="49%" alt="Snapback Clip tab" />
  <img src="assets/ui-setup.png" width="49%" alt="Snapback Setup tab" />
</p>

## Controls

| Key | Action |
|---|---|
| `Alt + C` | Save clip |
| `F` or double-click video | Fullscreen player |
| `Space` | Play / Pause |
| `Esc` | Exit fullscreen or cancel rebind |

## Install

Download `SnapbackSetup.exe` from the latest [Actions artifact](https://github.com/pookiebirdy/snapback/actions/workflows/build.yml), pick your drive, and click **Install**.

---

<details>
<summary><b>Technical details & build instructions</b></summary>

- **Idle teardown:** Destroys the D3D11/DirectComposition UI stack when minimized or in tray and waits on `MsgWaitForMultipleObjects` (`0.48 MB WS / 2.36 MB private` measured on Windows 10 22H2 build `19045`; `0.61 ms` UI frame time).
- **Disk ring (`DiskRing`):** Writes IDR-aligned `SBG1` GOP segments to `%LOCALAPPDATA%\Snapback\ring` (switchable back to RAM ring).
- **Borderless capture:** Uses `IDXGIOutput1::DuplicateOutput` + GPU crop on Windows 10 where WGC lacks `IsBorderRequired`.
- **Hardware encoding:** Auto-selects sync `MFTEnumEx` hardware `AV1 -> HEVC -> H.264` with software H.264 fallback and `PeakConstrainedVBR`.
- **Extras:** 256-point luma idle-frame skip, lossless GOP-aligned stream-copy trim, `.moments` action-peak markers, `.wav` stem export, and an optional `10 MB` share exporter.

### Build from source

Requires Windows 10/11 x64, Visual Studio 2022/2026 (MSVC C++20), Windows SDK 10.0.22621+, and CMake 3.22+.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Outputs: `build\Release\Snapback.exe` and `build\Release\SnapbackSetup.exe`.

</details>

## License

MIT — see [LICENSE](LICENSE).
