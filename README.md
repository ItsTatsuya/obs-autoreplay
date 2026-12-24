# OBS AutoReplay

Game clipping for [OBS Studio](https://obsproject.com/) on Windows. Something good happens, you press a key, and the last few minutes are saved as a video named after your game.

- **Ready when OBS opens.** No scenes to build. It captures your game, or the desktop when no game is running.
- **Instant pop-up.** A picture of the moment appears as you press the key. It never shows up in your clips or stream.
- **Save by voice.** Say "OBS clip that". It works offline, and nothing you say leaves your PC.
- **Light on your PC.** Your graphics card does the encoding, and nothing is written to disk until you save.
- **Separate audio tracks.** Keep game, microphone and apps like Discord apart, on up to 6 tracks.
- **Tidy files.** Clips are named like `Deadlock 2026.12.04 - 19.22.56.mp4`, with a folder per game or month if you want.

## Install

You need Windows 11, or Windows 10 version 2004 or newer, and OBS Studio 33 or newer (64-bit). A graphics card with a hardware video encoder (NVIDIA, AMD or Intel) is recommended.

1. Close OBS, including its tray icon.
2. Download the setup from [Releases](https://github.com/ItsTatsuya/obs-autoreplay/releases/latest) and run it.
3. Open OBS.

Setup can also start OBS in the tray when you sign in to Windows. That runs OBS as administrator, which helps keep clips smooth when a game uses all of your graphics card.

To uninstall, go to **Settings → Apps → Installed apps → OBS AutoReplay** in Windows.

## Use

| | Default keys |
|---|---|
| Save a clip | **Alt+F10** |
| Turn instant replay on or off | **Alt+Shift+F10** |

A clip is the last 5 minutes, saved in `Videos\AutoReplay`. You can change both, and the keys, in **Tools → AutoReplay Settings…**

> [!IMPORTANT]
> NVIDIA's overlay uses the same keys. Turn off its Instant Replay or change the keys in one of the two, or both will react.

**The dock.** Turn on **Docks → AutoReplay** to see whether the replay is on, save a clip with the mouse or open your clips folder. It also warns you when something needs attention, such as a nearly full disk.

**Voice.** Turn it on in the **Voice** tab. Say "OBS clip that" in one go, then pause. You can use your own English phrase instead; three words or more works best. **Try it** shows what it heard.

## Settings

Most people only need **Basics**.

| Tab | What you can change |
|---|---|
| **Basics** | When the replay turns on, clip length, clips folder, what to capture and which monitor |
| **Quality** | Picture quality and resolution |
| **Audio** | What is recorded, and on which tracks |
| **Hotkeys** | The two keys above |
| **Voice** | The phrase, the microphone and how easily it reacts |
| **Alerts** | The pop-up's style, position and duration, and the sound |
| **File names** | How clips and folders are named |
| **Advanced** | Your own scenes, apps that are not games, encoder, memory limit and version |

### Using your own scenes

By default the plugin makes a scene called **AutoReplay** and switches to it. To clip your own scenes instead, set **Scenes** to **My own scenes** in **Advanced**. It then saves whatever OBS is showing and leaves your scenes and audio alone. Your scenes need a **Game Capture** source for clips to be named after the game.

## Problems

- **The key does nothing.** Another program may be using it. Try a different one in **Hotkeys**.
- **It saves the desktop instead of my game.** Run the game fullscreen or borderless, on the monitor chosen in **Basics**. Check that it isn't listed under **Apps that are not games** in **Advanced**. Some anti-cheat systems block game capture.
- **Clips are shorter than I set.** The replay may have reached its memory limit. Raise the limit in **Advanced**, or lower the quality.
- **Clips stutter when the graphics card is at 100 %.** Run OBS as administrator.
- **Voice misses me, or saves by accident.** Change **Recognition** in **Voice**.

Still stuck? [Open an issue](https://github.com/ItsTatsuya/obs-autoreplay/issues) and attach OBS's log (**Help → Log Files**). Check it for anything private first.

## Build it yourself

You need Visual Studio 2022 or newer with C++, CMake 3.20 or newer, Ninja, Git, PowerShell 7, OBS Studio 33 and [Inno Setup 6](https://jrsoftware.org/isinfo.php).

```powershell
pwsh scripts\setup-deps.ps1     # once: downloads Qt, the OBS headers and the voice model
plugin\build.cmd                # builds the plugin
tools\tests\build.cmd           # builds and runs the tests
installer\build-installer.cmd   # makes the setup in installer\Output
```

The version number is set in `plugin/CMakeLists.txt`.

## License

[GPL-2.0-or-later](LICENSE), like OBS Studio. The voice trigger uses [sherpa-onnx](https://github.com/k2-fsa/sherpa-onnx); see [its licenses](plugin/data/voice/LICENSES.txt).
