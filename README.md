# OBS AutoReplay

A ShadowPlay-style instant replay plugin for [OBS Studio](https://obsproject.com/) on Windows.

Start OBS, play, and press a hotkey when something happens: the last few minutes are saved as a clip named after the game you are playing. No scene setup and no buttons to remember, and OBS does not need a restart when you change a setting.

<p align="center">
  <img src="docs/toast-clip.png" alt="The 'clip saved' notification" width="560">
</p>

## Features

- **Always-on instant replay.** Its own replay buffer, separate from OBS's built-in one, starts with OBS, when a game launches, or only by hotkey.
- **Game or desktop, automatically.** It records the fullscreen game while one is running and the desktop otherwise. Switching hides or shows a source, so the encoder never restarts and the buffer is never cut.
- **Clips named the way you like,** by default after the game, e.g. `Deadlock 2026.12.04 - 19.22.56.mp4`, with optional subfolders (per game, per month, ...).
- **Quick clip.** A second, shorter buffer (30 s by default) with its own hotkey.
- **One encoder for everything.** One hardware encoder (NVENC, AMF or Quick Sync, with x264 as a fallback) feeds the replay, the quick clip and full recordings, so extra outputs cost almost nothing.
- **Recording and screenshots.** Recordings are crash-safe (hybrid MP4). Screenshots are named and filed like clips.
- **Audio tracks.** Up to 6 named tracks; the names show up as track titles in the saved files. Any number of inputs can each go to any set of tracks: OBS desktop audio, OBS microphone, game audio (captured from the game process), any output or input device, or a single app such as Spotify or Discord.
- **A quiet notification.** A small "clip saved" pop-up with an optional sound. The pop-up is hidden from screen capture, so it never shows up in your clips or stream.
- **AutoReplay dock.** Buttons to start or stop the instant replay, save a replay or quick clip, start or stop a recording, and take a screenshot. Saves are confirmed in OBS's status bar, like OBS's own recordings.
- **Settings inside OBS.** An **AutoReplay** page in OBS's own Settings window, including hotkey boxes that can record combinations other programs already use.

<p align="center">
  <img src="docs/settings.png" alt="The AutoReplay page in OBS Settings" width="720">
</p>

## Requirements

- Windows 10 version 2004 or newer, or Windows 11 (64-bit)
- OBS Studio 33 or newer (64-bit)
- Recommended: an NVIDIA, AMD or Intel GPU with a hardware video encoder

## Installation

1. Close OBS.
2. Download `obs-autoreplay-<version>-setup.exe` from the [Releases](https://github.com/ItsTatsuya/obs-autoreplay/releases) page and run it.
3. Optional: keep **Start OBS automatically at Windows sign-in** checked. Setup then registers a scheduled task named "OBS AutoReplay" that starts OBS minimized to the tray, with administrator rights. An elevated OBS gets GPU scheduling priority, which keeps capture smooth when a game uses all of the GPU.
4. Start OBS.

The plugin is installed to `C:\ProgramData\obs-studio\plugins\obs-autoreplay\`. To uninstall it, use **Settings → Apps → Installed apps → OBS AutoReplay**, which also removes the autostart task.

<details>
<summary>Manual installation (without the installer)</summary>

Copy the files so that you end up with:

```
C:\ProgramData\obs-studio\plugins\obs-autoreplay\bin\64bit\obs-autoreplay.dll
C:\ProgramData\obs-studio\plugins\obs-autoreplay\data\locale\en-US.ini
```
</details>

## Getting started

On first start the plugin creates a scene named **AutoReplay** with two sources, *AR Game* (game capture of any fullscreen application) and *AR Desktop* (display capture). It switches OBS to that scene and starts the instant replay. The status line at the top of the settings page shows what is being captured.

Press **Alt+F10** to save the last 5 minutes. A pop-up and a chime confirm the save, and the clip lands in `Videos\AutoReplay` (change the folder in the settings).

To control it with the mouse, turn on **Docks → AutoReplay** and place the dock wherever you like, for example next to **Controls**.

### Using your own scenes

Already have scenes set up with overlays, cameras and audio? Set **Scenes** to **My own scenes** on the settings page. AutoReplay then records whatever OBS is showing and leaves your scenes, sources and audio track settings alone:

- Games are detected through the **Game Capture** sources in your scenes, so a game counts while a scene containing its Game Capture is live. Clips are still named after the game, and *When a game launches* still works. Without any Game Capture source, clips are named `Desktop …`.
- Audio comes from the sources in your scenes, on the tracks set in OBS's **Edit → Advanced Audio Properties**. The *Desktop (OBS)*, *Mic (OBS)* and *Game* audio inputs are ignored; device and application inputs still work.
- *Capture mode*, *Desktop monitor* and *Switch to the AutoReplay scene* do not apply. You can delete the AutoReplay scene; it is only recreated if you switch back.

Open the settings from **Tools → AutoReplay Settings…** or **File → Settings → AutoReplay**. Changes take effect with **Apply** or **OK**.

## Hotkeys

| Action | Default |
|---|---|
| Save replay | Alt+F10 |
| Save quick clip | Alt+F8 |
| Instant replay on/off | Alt+Shift+F10 |
| Start/stop recording | Alt+F9 |
| Take screenshot | Alt+F1 |

To change one, click its box on the AutoReplay settings page and press the new combination. Esc cancels; Backspace or ✕ clears it. The boxes read the physical keys, so combinations that another program (ShadowPlay, Discord, …) has already claimed can still be recorded. Hotkeys are also read by a low-level keyboard listener, so quick taps are never missed and a hotkey still works while you hold an extra modifier in game (e.g. Shift to sprint), as long as no other hotkey uses that exact combination. The same hotkeys also appear on OBS's own **Hotkeys** page under "AutoReplay: …".

> [!IMPORTANT]
> The defaults are the same as NVIDIA ShadowPlay's. If you still use the NVIDIA overlay, turn off its Instant Replay or change its hotkeys, otherwise both programs react to the same keys.

## Settings

The main page shows what most people need. Everything technical sits under **Advanced settings**.

| Setting | What it does |
|---|---|
| **Scenes** | *AutoReplay scene* (set up automatically, switches between game and desktop) or *My own scenes* (see [Using your own scenes](#using-your-own-scenes)). |
| **Start instant replay** | *When OBS starts*, *When a game launches* or *Manual only* (use the on/off hotkey). |
| **Capture mode** | AutoReplay scene only. *Game and desktop* switches automatically. *Game only* runs the replay only while a game is running. *Desktop only* never captures games. |
| **Desktop monitor** | Which monitor the desktop capture records (shown only with more than one monitor). |
| **Replay length** | How much is kept, e.g. `5 min` or `90 s`. You can type `4:30`, `5` (minutes) or `2 min 15 s`. |
| **Stop when the game exits** | Stops the replay a set time after the game closes (shown when replay starts with a game). |
| **Quick clip** | Enables the second, shorter buffer and sets its length. |
| **Output folder** | Where clips, recordings and screenshots go. |
| **Naming** | A preset (*Game and date*, *One folder per game*, *Folder per month, then per game*, *Same as OBS*) that fills in **Subfolder** and **File name**. Both fields mix normal text with tokens (game, replay/clip, date and time parts, FPS, resolution, clip length): click an **Insert** button or drag it into a field, click a token in a field to change its case, or hover it and press the red **×** to remove it. Press **Add subfolder** to go one folder deeper (up to four levels, each in its own **Subfolder** row). **Saves as** shows an example path. |
| **Quality** | *Balanced*, *High*, *Ultra* or *Custom*. Custom shows rate control (CQP or VBR), quality or bitrates, and the NVENC preset. The quality value is on the H.264 scale; with NVENC HEVC or AV1 it is converted so that the same value gives about the same picture quality. |
| **Voice trigger** | Saves a replay when you say one of your phrases (default "obs clip that"). Uses Windows' offline speech recognition; nothing is sent anywhere. The phrase is picked up even mid-sentence, and "obs" (or any word written in capitals, like "GG") is listened for as letters. You can choose the microphone, the sensitivity and a cooldown between saves. The dock shows whether it is listening yet, and the OBS log notes each phrase it heard but did not act on, and why. |
| **Notifications** | Pop-up on/off and its screen corner; sound (*Chime*, *Pop*, *Windows sound* or *Off*) and volume; a button to try it out. |
| **Hotkeys** | See [Hotkeys](#hotkeys). |
| *Advanced:* **Encoding** | Encoder, output resolution, a button that sets OBS's canvas to your monitor's resolution, and the memory limit for the buffer. |
| *Advanced:* **Audio** | Audio bitrate, the number of tracks and their names. |
| *Advanced:* **Audio inputs** | Which sources are recorded, and on which tracks. |
| *Advanced:* **Other** | OBS process priority (*High* can take CPU time away from your game; *Normal* leaves OBS's own setting alone), whether to switch to the AutoReplay scene on startup, whether to finish recordings and skip OBS's safe mode prompt when Windows shuts down (on by default: Windows ends OBS before it can close normally, which OBS otherwise reports as a crash), apps that never count as a game (browsers, Discord, video players, … are listed by default), and live performance numbers. |

## Files

| What | Where / name |
|---|---|
| Replay clips | `<output folder>\<Game> 2026.12.04 - 19.22.56.mp4` (with the default naming) |
| Quick clips, recordings | Same naming; the *Replay / Clip* token says which it is (`Replay`, `Clip`, `Recording`) |
| Screenshots | Same naming, as `.png` |
| Settings | `%APPDATA%\obs-studio\plugin_config\obs-autoreplay\config.json` |
| Log | OBS's log (**Help → Log Files**); plugin lines start with `[AutoReplay]` |

Clips without a game in them are named `Desktop …`.

## Troubleshooting

- **A hotkey does nothing.** Another program probably uses the same combination. Check the NVIDIA overlay, Discord and Steam, or pick a different combination on the settings page.
- **A game is not detected.** The game must run fullscreen or borderless-fullscreen on the captured monitor. Make sure it is not on the excluded-apps list. Some anti-cheat systems block game capture; *Game and desktop* mode then records the desktop instead.
- **The pop-up is missing from my clip.** That is intended: it is hidden from all screen capture.
- **Stuttering clips while the GPU is at 100%.** Run OBS as administrator; the installer's autostart option does this for you.

## Building from source

You need Visual Studio 2022 or newer (the "Desktop development with C++" workload), CMake 3.20+, Ninja, Git, PowerShell 7, OBS Studio 33 installed in its default location, and [Inno Setup 6](https://jrsoftware.org/isinfo.php) for the installer.

```powershell
pwsh scripts\setup-deps.ps1     # once: downloads obs-deps Qt and the OBS headers, builds the import libraries
plugin\build.cmd                # -> plugin\build\obs-autoreplay.dll
installer\build-installer.cmd   # -> installer\Output\obs-autoreplay-<version>-setup.exe
```

`setup-deps.ps1` targets OBS 33.0.3 by default; for another OBS release pass `-ObsVersion` and the matching obs-deps `-DepsVersion` (from that release's `CMakePresets.json`). The version number of the plugin is set once, in `plugin/CMakeLists.txt`.

### Project layout

```
plugin/      the plugin (C++20, Qt 6, CMake)
  src/
    plugin.cpp          module entry points
    controller.*        outputs, encoders, sources, game detection, hotkeys
    config.*            settings model and JSON load/save
    settings_page.*     the AutoReplay page in OBS Settings
    dock.*              the AutoReplay dock (manual controls)
    naming.*            clip naming patterns: parsing and expansion
    token_edit.*        the pattern fields with token pills (TokenEdit, TokenButton, FlowLayout)
    overlay.*           the "clip saved" toast
    sound.*             notification sounds (synthesised, no files shipped)
  data/locale/          strings
installer/   Inno Setup script and autostart-task script
scripts/     build environment and dependency setup
deps/        obsconfig.h for building against the OBS headers
tools/       developer test programs (not shipped)
docs/        images for this README
```

### Developer tools

- `tools\build.cmd` builds `ar_testgame.exe <seconds>`, a fullscreen D3D11 window to test game capture, and `ar_bench.exe`, an uncapped benchmark that stamps every frame with a timestamp barcode for frame-time and quality comparisons.
- `tools\toast\build.cmd` builds `toast_preview.exe [out_dir]`, which shows each pop-up over a neutral backdrop and saves screenshots of it (no OBS needed).
- `tools\sound\build.cmd` builds `sound_test.exe`, which plays every notification sound.
- `tools\tests\build.cmd` builds and runs the unit tests: clip naming (checked against a frozen copy of the 1.3.0 code), the HEVC/AV1 quality mapping, the hotkey listener (sends real F13/F14 key presses) and the voice trigger (speaks test phrases with Windows text-to-speech). `tools\tests\build.cmd bench` runs the clip-naming microbenchmark instead.

## License

[GPL-2.0-or-later](LICENSE). OBS Studio and libobs are GPL-2.0-or-later, and plugins that link against them are distributed under the same terms.
