<p align="center"><img src="assets/logo/variants/gamut-horizontal-mono-86b7a3.svg" alt="Gamut" width="360"></p>

**Gamut** applies your own screen colors only while a chosen game is in front, and restores the original colors when you leave. It is a small native Windows tool written in C++ with Direct3D 11 and Dear ImGui.

## Features

- One profile per game, matched by executable name and optionally window class
- Brightness, contrast, gamma, color temperature and separate red, green and blue gains
- Draggable 7 point tone curve
- Saturation through the GPU driver (NVIDIA digital vibrance or AMD color saturation) when available
- Presets as starting points, known games added automatically
- Tray icon with pause and exit, optional start with Windows
- Original colors are restored when you leave the game, close the app, or after a crash

## How it works

Gamut listens to Windows foreground window events and reads only the executable name from the system process list. It does not inject into games and does not open handles to game processes. Colors are applied through the Windows gamma ramp, and saturation through the NVIDIA or AMD driver.

NVIDIA digital vibrance is reached through undocumented NVAPI function ids, so it can stop working after a driver update. Check the rules of your game and its anti cheat before using any tool that changes display settings. Use at your own risk.

## Requirements

Windows 10 or 11, x64. Saturation control needs an NVIDIA or AMD GPU with its driver installed.

## Build

1. Visual Studio 2022 or newer with the C++ desktop workload.
2. Download [Dear ImGui](https://github.com/ocornut/imgui) and put `imgui.cpp`, `imgui_draw.cpp`, `imgui_tables.cpp`, `imgui_widgets.cpp`, the headers, and `backends/imgui_impl_dx11.*` and `backends/imgui_impl_win32.*` next to `Main.cpp`.
3. Open `Project1.vcxproj` and build `Release | x64`. The output is `Gamut.exe`.

An optional installer script for Inno Setup is in `installer/setup.iss`. Copy `Gamut.exe` and `vc_redist.x64.exe` next to it before compiling.

## Design

The logo and the interface guidelines are in [`design/DESIGN.md`](design/DESIGN.md).

## License

MIT, see [`LICENSE`](LICENSE). Dear ImGui is a separate project under its own MIT License, see [`THIRD_PARTY.md`](THIRD_PARTY.md).

Settings are stored in `%APPDATA%\GameColors`. Gamut is not affiliated with any game publisher, and game names belong to their owners.
