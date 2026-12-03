<div align="center">

<img src="assets/banner.svg" alt="Requiem — mod SDK and remaster for Hitman: Blood Money" width="100%">

<br>

![Version](https://img.shields.io/badge/version-0.1.0-e01b2c?style=for-the-badge&labelColor=111113)
![Game](https://img.shields.io/badge/Hitman-Blood%20Money-e01b2c?style=for-the-badge&labelColor=111113)
![Platform](https://img.shields.io/badge/Windows-x86%20·%20Direct3D%209-f4f4f4?style=for-the-badge&labelColor=111113)
![Status](https://img.shields.io/badge/status-private%20·%20work%20in%20progress-9b9ba3?style=for-the-badge&labelColor=111113)

**A mod SDK and a remaster for Hitman: Blood Money on PC — every modern resolution, a widescreen field of view,
and an in-game menu, without touching a single game file.**

</div>

> [!NOTE]
> **Private, work in progress.** Requiem is built in the spirit of
> [ZHMModSDK](https://github.com/OrfeasZ/ZHMModSDK) for HITMAN World of Assassination, on the reverse-engineering
> work of [ReHitman](https://github.com/ReGlacier/ReHitman), used with its authors' permission.

---

## What it does today

- 🖥️ **Every modern resolution, in the game's own menu.** The 2006 engine only offers the sizes of its own table
  (four aspect ratios, often no 1920×1080). Requiem fills the *Options* menu with the modes your screen really
  offers — 1080p, 1440p, **4K**, **21:9** and **32:9** ultrawide — with the right label next to each.
- 📐 **Hor+ field of view.** The engine fixes the horizontal angle, so a wider screen crops the top and bottom of
  the image. Requiem keeps the original 4:3 vertical view and widens the sides instead.
- 🎛️ **An in-game menu (F9).** A bar of tabs along the top of the screen, as in ZHMModSDK, with the game running
  behind it — nothing is dimmed or blurred. The resolution can be changed and applied from there too.
- ⏭️ **Skip the videos** at start-up, all of them or by name.
- 🪟 **Keep running in the background** — the engine normally pauses as soon as it loses focus.
- 📸 **Screenshots (F12)** of the final image, menu included, in `Requiem\screenshots\`.
- 🧩 **No injector, no patched executable.** Requiem loads itself through a DLL the game already looks for.

<div align="center">
<img src="assets/menu.png" alt="Requiem's menu: a bar of tabs along the top of the screen, the Display tab open" width="100%">
</div>

## The menu

**F9** opens it, from the menus or in a mission. The tabs:

| Tab | What it shows |
|---|---|
| **Overview** | Game build (and whether Requiem knows it), graphics card, resolution and aspect ratio, display mode, field of view, frame rate with a frame-time graph |
| **Display** | Resolution (the same list as the game's Options menu) with an *Apply* button, and the Hor+ switch |
| **Videos** | Skip every video, or a list of the ones to skip |
| **Settings** | Menu and screenshot keys, frame counter, menu scale, background running |
| **Console** | Requiem's log, live |
| **About** | Credits and licences |

The game reads the mouse through DirectInput in exclusive mode, so for now the menu is driven with the keyboard:
**arrows** to move, **Space** to select, **Page Up / Page Down** to switch tabs. Mouse support will come with a
DirectInput hook.

## Installing

1. Build it (below), or take `nvCPL.dll` and `Requiem\Requiem.dll` from a build.
2. Put `nvCPL.dll` next to `HitmanBloodMoney.exe`, and the `Requiem` folder beside it.
3. Start the game **from Steam** as usual.

To uninstall, delete `nvCPL.dll` and the `Requiem` folder.

> [!TIP]
> The game's language is a Steam setting, not a game one: *Library → Hitman: Blood Money → Properties → General →
> Language*.

## Settings

Everything is in `Requiem\requiem.ini`, written by the *Settings* tab; the log is `Requiem\requiem.log`.

| Section | Key | Default | Meaning |
|---|---|---|---|
| `[Game]` | `run_in_background` | `0` | Keep the game running without focus |
| `[Display]` | `hor_plus` | `1` | Hor+ field of view on wide screens |
| `[Videos]` | `skip` | *(empty)* | `*` for every video, or names separated by commas |
| `[Overlay]` | `key` | `120` (F9) | Virtual-key code that opens the menu |
| `[Overlay]` | `show_fps` | `0` | Frame counter while the menu is closed |
| `[Overlay]` | `scale` | `0` | Menu size; `0` follows the screen height (1.0 at 1080p) |
| `[Screenshot]` | `key` | `123` (F12) | Virtual-key code of the screenshot |

The resolution itself stays where the game keeps it: `Resolution` in `HitmanBloodMoney.ini`.

## How it works

- **Loading.** When its renderer starts, the game probes `nvCPL.dll` (an old NVIDIA SLI check). Requiem's
  `nvCPL.dll` answers "no SLI", pins itself and loads `Requiem\Requiem.dll` — before Direct3D is even created.
- **Drawing.** Requiem hooks `Direct3DCreate9`, `CreateDevice` and `Reset`, and draws inside the engine's own
  `ZRenderWintelD3D::Flip`, *upstream* of `Present`: the Steam overlay already hooks `Present`, and the two must
  not fight over it.
- **No hard-coded address.** Every game function is found by byte pattern, so a different build fails cleanly
  (and says so in the log) instead of crashing.
- **Resolutions.** Requiem rewrites the engine's resolution table (20 entries) with the screen's modes, and
  replaces the instruction that picks the aspect-ratio label in the Options menu. *Apply* calls the engine's own
  `ChangeResolution`, after the frame has gone out.
- **Field of view.** A detour of `CreateFrustumFromCameraSpace` widens the horizontal angle by the screen's ratio
  to 4:3 — the 2D interface camera is left alone.

## Game build

The Steam executable is **`blood-build3-20060601-26089`**, packed on disk and unpacked at start-up. The last
official build is **`blood-build3-20060616-26123`** (retail patch 1.2), which ReHitman documents: its addresses do
not apply to the Steam build, which is why Requiem only works with byte patterns.

## Roadmap

1. **Foundation** — loader, hooks, menu, pattern scanner. ✅
2. **Widescreen and 4K** — every resolution ✅, Hor+ ✅, change from the menu ✅; next: HUD and menus scaled for
   high resolutions (the game draws them in fixed pixels), borderless window, raw mouse input, controllers.
3. **Graphics** — anti-aliasing, 16× anisotropic filtering, sharper shadows, draw distance and LOD, HD texture
   replacement, depth buffer exposed to ReShade.
4. **Ray tracing (experimental)** — RTX Remix targets fixed-function DirectX 8/9 games and Blood Money uses
   shaders: to be tried, not promised.
5. **Mod SDK** — mods as DLLs with engine events (mission start, frame, kill, detection), on ReHitman's engine
   types.

## Building

Visual Studio 2022 (Build Tools: C++ x86, CMake, Ninja). MinHook 1.3.3 and Dear ImGui 1.91.9 are fetched by CMake.

```
tools\build.cmd             build (Release, 32-bit)
tools\build.cmd --install   build and copy into the game folder (game closed)
```

`tools\test.ps1` starts the game through Steam, sends keys if asked, takes a screenshot, closes the game and prints
the log; both ini files are put back afterwards. The game must be started by Steam (its original DRM refuses a
direct launch): when Steam asks between *Play* and *Configuration*, choose *Play* and tick *Always use this option*
once.

## Credits

- [ReHitman](https://github.com/ReGlacier/ReHitman) — DronCode, crabovwik, Daniel Hunter, Notexe, RealMiamo,
  Pavledev — for the engine's reverse engineering, used with their permission.
- [MinHook](https://github.com/TsudaKageyu/minhook) (BSD-2-Clause), [Dear ImGui](https://github.com/ocornut/imgui)
  (MIT).

Requiem is a fan project, not affiliated with or endorsed by IO Interactive. *Hitman* is a trademark of
IO Interactive A/S; no game file is included or modified.
