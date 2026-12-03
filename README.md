# Requiem

Mod SDK and remaster for **Hitman: Blood Money** (PC, Steam) — in the spirit of
[ZHMModSDK](https://github.com/OrfeasZ/ZHMModSDK) for HITMAN World of Assassination,
built on the reverse-engineering work of [ReHitman](https://github.com/ReGlacier/ReHitman)
(used with the authors' permission).

> Private, work in progress. Version 0.1.0 is the foundation: loader, Direct3D 9 hooks,
> in-game overlay. No game change yet.

## What it does today

- **Loads itself, no injector.** The game probes `nvCPL.dll` (an old NVIDIA SLI check) when
  its renderer starts; Requiem's `nvCPL.dll` answers "no SLI", pins itself and loads
  `Requiem\Requiem.dll`.
- **Hooks Direct3D 9** (`Direct3DCreate9` → `CreateDevice` → `Reset`) and the engine's own
  `ZRenderWintelD3D::Flip`, found by byte pattern. It draws there, upstream of
  `Present`, so it coexists with the Steam overlay (which hooks `Present` itself).
- **Background running and video skipping** (`[Jeu] arriere_plan`, `[Videos] passer`).
- **In-game overlay** (Dear ImGui, **F9**): game build, GPU, resolution, display mode,
  frame rate. Optional permanent frame counter.
- **Screenshots** (**F12**), BMP in `Requiem\captures\`.
- **Log** in `Requiem\requiem.log`, settings in `Requiem\requiem.ini`.

## Roadmap

1. **Foundation** — loader, hooks, overlay, pattern scanner *(0.1)*.
2. **Widescreen and 4K** — any resolution, Hor+ field of view (21:9, 32:9), HUD and menus
   scaled for high resolutions, borderless window, raw mouse input, XInput controllers.
3. **Graphics** — anti-aliasing, 16× anisotropic filtering, higher-resolution shadows, draw
   distance and LOD, HD texture replacement, DXVK, depth buffer exposed to ReShade.
4. **Ray tracing (experimental)** — RTX Remix targets fixed-function DirectX 8/9 games;
   Blood Money uses shaders. To be tried, not promised.
5. **Mod SDK** — mods as DLLs with engine events (mission start, frame, kill, detection),
   using ReHitman's engine types.

## Game build

The Steam executable is **`blood-build3-20060601-26089`**, packed on disk (it unpacks itself
at start-up). ReHitman targets **`blood-build3-20060616-26123`** (retail patch 1.2), so its
`PC 0x…` addresses do not apply: Requiem finds game functions **by byte pattern**, never by
hard-coded address.

## Building

Requirements: Visual Studio 2022 (Build Tools, C++ x86, CMake, Ninja). Dependencies
(MinHook 1.3.3, Dear ImGui 1.91.9) are fetched by CMake.

```
tools\compiler.cmd              (build, Release, 32-bit)
tools\compiler.cmd --installer  (build and install into the game folder — game closed)
```

Installed files: `nvCPL.dll` next to `HitmanBloodMoney.exe`, and `Requiem\Requiem.dll`.
Remove both to uninstall.

## Testing

`tools\essai.ps1` starts the game through Steam, waits for an automatic screenshot of frame
N, closes the game, prints the log and converts the capture to PNG (`essais\`).

The game must be started by Steam (its original Steam DRM refuses a direct launch with
"Failed to find Steam"). Steam offers two launch options: choose **Play** and tick
**Always use this option** once.

## Credits

- [ReHitman](https://github.com/ReGlacier/ReHitman) — DronCode, crabovwik, Daniel Hunter,
  Notexe, RealMiamo, Pavledev.
- [MinHook](https://github.com/TsudaKageyu/minhook) (BSD-2-Clause),
  [Dear ImGui](https://github.com/ocornut/imgui) (MIT).
