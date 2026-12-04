# OBS AutoReplay

A ShadowPlay-style instant replay plugin for OBS Studio 33 (Windows, x64).

- Always-on instant replay that records the game when one is fullscreen and the desktop otherwise. It switches by toggling source visibility, so the encoder never restarts.
- One shared hardware encoder (NVENC, AMF, QuickSync or x264 fallback) feeds the 5-minute replay, a 30-second quick clip and full recording, so each extra output costs about nothing.
- Clips are named after the game: `Deadlock 2026.12.04 - 19.22.56.mp4`. Per-game folders are optional.
- Three audio tracks: full mix, game only (captured from the game process) and mic only.
- Recording is crash-safe (hybrid MP4). Screenshots are supported.
- The only on-screen notification is a small "replay saved" toast, which is hidden from capture.
- Settings live under **Tools → AutoReplay Settings…** and apply live, with no OBS restart.

| Hotkey | Action |
|---|---|
| Alt+F10 | Save instant replay |
| Alt+F8 | Save quick clip (last 30 s) |
| Alt+Shift+F10 | Instant replay on/off |
| Alt+F9 | Start/stop recording |
| Alt+F1 | Screenshot |

Turn off NVIDIA ShadowPlay's Instant Replay and overlay first, since it uses the same hotkeys.

## Layout

```
plugin/      C++/Qt plugin source (CMake) + build.cmd
installer/   Inno Setup 6 script + build-installer.cmd
scripts/     env.cmd (MSVC/CMake/Ninja), setup-deps.ps1 (OBS headers, import libs, Qt)
deps/        hand-written obsconfig.h
test/        testgame.cpp - fullscreen D3D11 window for game-capture tests
legacy/      original Lua prototype
```

## Build

Requirements: Visual Studio 2022+ Build Tools (C++), CMake, Ninja, Git, OBS Studio 33.0.3 installed, and Inno Setup 6 for the installer.

```powershell
pwsh scripts\setup-deps.ps1          # once; downloads Qt (obs-deps) + OBS headers, builds import libs
plugin\build.cmd                     # -> plugin\build\obs-autoreplay.dll
installer\build-installer.cmd        # -> installer\Output\obs-autoreplay-<ver>-setup.exe
```

The plugin installs to `C:\ProgramData\obs-studio\plugins\obs-autoreplay\` and keeps its settings in `%APPDATA%\obs-studio\plugin_config\obs-autoreplay\config.json`.
