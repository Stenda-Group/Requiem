<div align="center">

<img src="assets/banner.svg" alt="Requiem — mod SDK and remaster for Hitman: Blood Money" width="100%">

<br>

![Version](https://img.shields.io/badge/version-0.1.0-e01b2c?style=for-the-badge&labelColor=111113)
![Game](https://img.shields.io/badge/Hitman-Blood%20Money-e01b2c?style=for-the-badge&labelColor=111113)
![Platform](https://img.shields.io/badge/Windows-x86%20·%20Direct3D%209-f4f4f4?style=for-the-badge&labelColor=111113)

**A remaster and a mod SDK for Hitman: Blood Money on PC (Steam), without touching a single game file.**

</div>

<div align="center">
<img src="assets/menu.png" alt="Requiem's in-game menu" width="100%">
</div>

## Features

- 🖥️ **Modern screens** — every resolution up to 4K and 32:9, Hor+ field of view, HUD and menus scaled up, borderless window.
- 🎨 **Better graphics** — HD textures up to 2048 px, FXAA, 16× anisotropic filtering, sharper shadows, more detail at a distance.
- 🎮 **Xbox controller** support, menus included.
- 🎛️ **In-game menu (F9)** — player options, actors, free camera, every mission unlocked, configurable keys.
- 🔌 **Mods as DLLs** through one plain C header, [`sdk/RequiemMod.h`](sdk/RequiemMod.h).
- 🚀 **Launcher** (`Requiem.exe`) — install, update, settings, mods and HD textures, in five languages.
- 🔄 **Updates itself** from the GitHub releases.

## Installing

1. Download `requiem-v….zip` from the [latest release](../../releases/latest).
2. Unzip it into the game folder (`nvCPL.dll` next to `HitmanBloodMoney.exe`).
3. Start **`Requiem.exe`**: it finds the game, downloads the HD textures and starts it. In the game, press **F9**.

To uninstall, delete `Requiem.exe`, `nvCPL.dll` and the `Requiem` folder.

## Building

Visual Studio 2022 (C++ x86, CMake, Ninja) and the .NET SDK, then `tools\build.cmd --install`. Dependencies are fetched by CMake and NuGet.

## Credits

- [ReHitman](https://github.com/ReGlacier/ReHitman) for the engine's reverse engineering.
- [MinHook](https://github.com/TsudaKageyu/minhook), [Dear ImGui](https://github.com/ocornut/imgui), [nlohmann/json](https://github.com/nlohmann/json), [WebView2](https://developer.microsoft.com/microsoft-edge/webview2/).

Requiem is a fan project, not affiliated with IO Interactive. No game file is included or modified.
