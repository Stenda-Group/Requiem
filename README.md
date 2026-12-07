<div align="center">

<img src="assets/banner.svg" alt="Requiem — remaster and mod SDK for Hitman: Blood Money" width="100%">

<br>

![Version](https://img.shields.io/badge/version-0.1.5-d7141e?style=for-the-badge&labelColor=111113)
![Game](https://img.shields.io/badge/Hitman-Blood%20Money-d7141e?style=for-the-badge&labelColor=111113)
![Platform](https://img.shields.io/badge/Windows-Steam%20%7C%20GOG-f2f2f2?style=for-the-badge&labelColor=111113)

**Hitman: Blood Money, made for today's PCs — without touching a single game file.**

</div>

<table>
<tr>
<td width="50%"><img src="assets/launcher.png" alt="The launcher"></td>
<td width="50%"><img src="assets/menu.png" alt="The in-game menu"></td>
</tr>
<tr>
<td align="center"><sub>The launcher</sub></td>
<td align="center"><sub>The in-game menu (F9)</sub></td>
</tr>
</table>

## What it does

- 🖥️ **Any screen** — up to 4K and 32:9, wider field of view, a bigger HUD, borderless window, fullscreen without the exclusive mode (other windows show over the game, black bars around a picture narrower than the screen).
- 🎨 **Sharper pictures** — HD textures enlarged by an AI upscaler (keeping the grain of skin and cloth), downloaded by the launcher, antialiasing, ambient occlusion (SSAO, at half size on slower cards), sharpening, a glow around light, softer light and livelier colours (each level's dull tint can be toned down), better shadows and filtering.
- 🏃 **High frame rates** — 47 no longer gets stuck in doorways above 60 fps, with no frame cap.
- 🎮 **Xbox controller**, menus included.
- 👁️ **Instinct** — hold the upper side button of the mouse (or a controller button, both can be changed): the world turns grey and muffled, and the people around 47 are outlined through the walls, moving live; targets in red, and a white dot over whoever can see through his disguise.
- 🔊 **3D sound** — the room echoes (EAX) and sound placement the game had on the sound cards of 2006, lost since Windows Vista, back through [DSOAL](https://github.com/kcat/dsoal) and [OpenAL Soft](https://github.com/kcat/openal-soft), with HRTF on headphones.
- 🚫 **Trespassing and suspicion**, as in the later games — shown over the health bar: trespassing, suspicious, spotted; while trespassing, Instinct marks the guards who would stop 47.
- 🥷 **Silent Assassin, live** — over the health bar while the rating holds, then what cost it (witnesses, bodies found, camera, people killed or hurt), counted as the game counts it at the end.
- 🎯 **The objectives on screen** — top right, the targets by name and the mission's other objectives, ticked off as the game ticks them off on its map (can be turned off).
- ⏩ **Straight to the main menu** — no copyright nor profile screen: the profile played last is loaded, or one is created under your Windows name (can be turned off).
- 🔓 **Every weapon and upgrade** — the briefing offers all the weapons 47 can bring home and every upgrade, free and from the first mission; nothing of it is written to the profile (can be turned off).
- 💾 **Save whenever you like** — no more save limit on Normal and Expert; Professional keeps its rule (can be turned off).
- 🚀 **A launcher** — install, update, settings and mods in one window, in five languages.
- 📸 **Photo mode** — the game stands still and the camera flies free: focal length, tilt, depth of field, filters, exposure, vignette, grain and cinema bars; a PNG without the interface.
- 🎛️ **An in-game menu** — player options, no clip that flies where you look and free camera (the view stays inside the level, never in the white void), every mission unlocked, places remembered per mission, and a Developer tab with the engine's wireframe view.
- 🔌 **Mods** as plain DLLs, with a [one-header SDK](sdk/RequiemMod.h): the game's events, its people and who they are, what they make of 47, how they die, photos of them, of the level's weapons and of the level itself, a HUD of their own, a tab in the F9 menu and a button in the game's main menu; the campaign too: start a mission (straight into it, without the briefing, if the mod likes), fail it with the game's own screen, write its objectives, choose what 47 brings and with which upgrades. For example [RouletteBM](https://github.com/Stenda-Group/RouletteBM), contracts drawn at random.

## Install

1. Download the [latest release](../../releases/latest) and unzip it into the game folder.
2. Start **`Requiem.exe`**, then **Play**.

The launcher finds the game in Steam and GOG (installer or Galaxy); otherwise, **Change** picks its folder.
Requiem is made on the Steam build (26089). Other builds, such as GOG's, are marked *untested*: they install
and play, and whatever Requiem cannot find in them is left out (`Requiem\requiem.log` says what). Their
executable's SHA-256 is written to `%LOCALAPPDATA%\Requiem\launcher.log`: please add it to an issue.

To uninstall, delete `Requiem.exe`, `nvCPL.dll`, `dsound.dll`, `dsoal-aldrv.dll`, `alsoft.ini` and the `Requiem` folder.

## Build

Visual Studio 2022 (C++), the .NET SDK, then `tools\build.cmd --install`.

## Credits

[ReHitman](https://github.com/ReGlacier/ReHitman) for the engine's reverse engineering ·
[Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN) · [MinHook](https://github.com/TsudaKageyu/minhook) · [Dear ImGui](https://github.com/ocornut/imgui) ·
[nlohmann/json](https://github.com/nlohmann/json) · [DSOAL](https://github.com/kcat/dsoal) and [OpenAL Soft](https://github.com/kcat/openal-soft) (LGPL 2.1, built unmodified from their sources) · [WebView2](https://developer.microsoft.com/microsoft-edge/webview2/)

<sub>A fan project, not affiliated with IO Interactive.</sub>
