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
- 🔍 **The game's interface at modern resolutions.** The 2006 engine draws its HUD, menus and texts in fixed
  pixels: tiny in 1440p, unreadable in 4K. Requiem enlarges every one of them — windows, texts, health and
  disguise bars, compass, crosshair, weapon — anchored where the game put them (health bottom left, compass top
  right, dialogs centred), and keeps the mouse clicks on target. Automatic (× 2 in 4K), or set by hand.
- 🖥️ **The screen's own resolution from the first start.** The game starts at 800×600 or 1024×768; with Requiem it
  switches once to your screen's resolution, as if you had chosen it in *Options*. Your later choices stand.
- 🧱 **Anisotropic filtering × 16.** Floors, walls and roads stay sharp in the distance instead of blurring.
- 📐 **Anti-aliasing.** FXAA smooths the jagged edges of the scene in missions, before the game draws its
  interface, which stays crisp. (Forcing MSAA does not work with this engine: it loses the projected shadows and
  blurs the whole image.)
- 🔭 **More detail at a distance.** The game swaps its models for simpler ones very early (the scenery from 3 m,
  characters from 6 m). Requiem pushes those distances back — twice as far by default, up to four times — so a
  guard across the courtyard keeps his fingers and the brim of his hat.
- 🌑 **Sharper character shadows.** The engine draws the shadows characters cast into 256×256 maps; Requiem
  makes them 1024×1024 (up to 2048), so they come out with clean edges instead of blocks. They show when shadows
  are on in the game's own options.
- 🖼️ **HD textures.** Requiem can dump every texture the game draws and load a replacement for each, by a hash of
  its content. `tools\textures_hd.py` makes the replacements: Real-ESRGAN × 4 on colour *and* alpha, with the
  original colours kept, the fine grain (grass, gravel, plaster) that the model smooths away put back, seamless
  tiling, sharp cut-outs that do not thin out in the distance, full mip chains, and its own DXT encoder (about
  2 dB better than Pillow's on colour, 8 dB on alpha, at the same size and the same cost in game). Up to
  **2048 px**: they live in video memory only, so they take nothing from the 2 GB the 32-bit game has.
- 🔓 **Every mission from the list**, whatever the profile's progress — nothing is written to the profile.
- 🕴️ **Player options** — god mode, invisibility, infinite ammo, no reloading, **no clip**, game speed and slow
  motion, every weapon, teleport where the camera looks, complete the mission — each on a key you choose; places
  remembered in the mission, to send 47 back there in one click.
- 👥 **Actors** — everyone in the mission, listed by a readable name ("Reception tourist female (1)" rather than
  `Characters!Civilians!…`) with group, kind, state, health and distance: kill, knock out, heal, bring to 47, go
  to them, watch them with the free camera, or knock out or kill everyone listed; the one selected is marked in
  the world, and every name can be shown over their heads.
- 🎥 **Free camera** — the view leaves 47 and flies anywhere, through walls: mouse to look, keys to move, wheel
  for the speed; P freezes the game (photo mode, with *Hide the HUD*); 47 waits, and the teleport key puts him
  under the camera.
- 📐 **Hor+ field of view.** The engine fixes the horizontal angle, so a wider screen crops the top and bottom of
  the image. Requiem keeps the original 4:3 vertical view and widens the sides instead.
- 🎛️ **An in-game menu (F9), driven with the mouse.** A bar of tabs along the top of the screen, as in ZHMModSDK,
  with the game running behind it — nothing is dimmed or blurred, and Hitman stays still while it is open.
- 🎮 **Play with an Xbox controller** (or any XInput controller): left stick to walk (all the way to run), right
  stick to look, triggers to fire, the buttons on the game's own actions — and the d-pad, A and B in the menus,
  from the profile screen to the mission. Look speed and inverted look in the *Settings* tab, the layout shown
  there.
- ⏭️ **Skip the videos** at start-up, all of them or by name.
- 🖥️ **Borderless window** — in windowed mode the title bar and frame go, the window is centred on its screen:
  at the screen's resolution it covers it exactly, with no display mode change and an instant Alt+Tab.
- 🪟 **Keep running in the background** — the engine normally pauses as soon as it loses focus.
- 📸 **Screenshots (F12)** of the final image, menu included, in `Requiem\screenshots\`.
- 🔄 **Updates itself** from the GitHub releases, from the menu, with each file checked against its SHA-256.
- 🧩 **No injector, no patched executable.** Requiem loads itself through a DLL the game already looks for.
- 🔌 **Mods as DLLs.** Every DLL of `Requiem\mods` is loaded at start-up and receives the game's events (mission
  start and end, every frame, an actor killed or knocked out, 47's death) through one plain C header,
  `sdk/RequiemMod.h`, with functions to read and act on the mission (actors, 47's position, game speed, messages
  on screen). A mod that faults is switched off, the game goes on. `sdk/example/ExampleMod.c` is a working one.

<div align="center">
<img src="assets/menu.png" alt="Requiem's menu: a bar of tabs along the top of the screen, the Display tab open" width="100%">
</div>

## The menu

**F9** opens it, from the menus or in a mission. The tabs:

| Tab | What it shows |
|---|---|
| **Overview** | Game build (and whether Requiem knows it), graphics card, resolution and aspect ratio, display mode, field of view, texture filtering, HD textures, interface size, frame rate with a frame-time graph |
| **Player** | God mode, invisible, infinite ammo, no reloading, no clip and its speed, 47's position and remembered places, game speed and the slow-motion key, give every weapon, teleport where the camera looks, complete the mission, the free camera with its speed and mouse sensitivity |
| **Actors** | Everyone in the mission by a readable name (search by name or group, filter by kind, hide the dead), sorted by distance; for the one selected: kill, knock out, heal, bring to 47, go to them, watch with the free camera; knock out or kill the whole list; names in the world and their range |
| **Display** | Resolution (the same list as the game's Options menu) with an *Apply* button, the Hor+ switch, anisotropic filtering, HD textures and their dump, and the size of the game's interface (applied at once) |
| **Videos** | Skip every video, or a list of the ones to skip |
| **Settings** | Every shortcut key (click, then press the new key), frame counter, menu scale, background running, the update check, the controller (on or off, look speed, inverted look, button layout) |
| **Console** | Requiem's log, live |
| **About** | Updates (check, install, release page), credits and licences |

Point and click with the **mouse**, scroll with the **wheel**; **Page Up / Page Down** switch tabs, and the arrows and
**Space** still work. While the menu is open the game receives neither the mouse nor the keyboard.

## Installing

1. Take `requiem-v….zip` from the latest release (or build it, below).
2. Unzip it into the game folder: `nvCPL.dll` next to `HitmanBloodMoney.exe`, the `Requiem` folder beside it.
3. Start the game **from Steam** as usual.

Requiem then keeps itself up to date: a few seconds after the game starts it reads the latest release; a newer one
is shown in *Overview* and installed from *About* — its two DLLs, each checked against the SHA-256 in the release
notes, running from the next start. Turn the check off in *Settings*.

To uninstall, delete `nvCPL.dll` and the `Requiem` folder.

## Settings

Everything is in `Requiem\requiem.ini`, written by the *Settings* tab; the log is `Requiem\requiem.log`.

| Section | Key | Default | Meaning |
|---|---|---|---|
| `[Game]` | `run_in_background` | `0` | Keep the game running without focus |
| `[Game]` | `unlock_missions` | `0` | Every mission in the list, whatever the profile's progress |
| `[Display]` | `borderless` | `1` | In a window: no title bar nor frame, centred on the screen |
| `[Textures]` | `replace` | `1` | Load the HD textures of `Requiem\textures\replace` |
| `[Textures]` | `dump` | `0` | Write every texture the game draws to `Requiem\textures\dump` |
| `[Textures]` | `video_budget_mb` | `2048` | Most video memory given to HD textures; past it, the ones unused longest make room |
| `[Player]` | `god_mode`, `invisible`, `infinite_ammo`, `infinite_clip` | `0` | Player options, as left in the menu |
| `[Player]` | `time_scale` | `1` | Game speed |
| `[Player]` | `slow_motion` | `0.3` | Speed of the slow-motion key |
| `[Player]` | `noclip_speed` | `400` | No clip speed (Shift: × 3); no clip itself is off at every start |
| `[Player]` | `free_camera_speed` | `500` | Free camera speed in cm/s (Shift: × 4, Alt: ÷ 4, the wheel changes it) |
| `[Player]` | `free_camera_sensitivity` | `0.1` | Degrees per mouse count |
| `[Player]` | `free_camera_freeze` | `0` | The game stands still while the free camera flies (P switches it) |
| `[Actors]` | `labels`, `label_range` | `0`, `40` | Every actor's name over his head, up to this distance in metres |
| `[Keys]` | `god_mode` … `free_camera` | numpad 1 to 9 | Shortcut keys of the player options, the HUD and the free camera; `0` for none |
| `[Display]` | `hor_plus` | `1` | Hor+ field of view on wide screens |
| `[Display]` | `ui_scale` | `0` | Size of the game's interface; `0` follows the screen height (× 1 up to 1080p, × 2 in 4K), otherwise 0.5 to 4 |
| `[Display]` | `native_resolution_set` | `0` | Set to `1` once the screen's resolution has been given to the game; back to `0` to do it again |
| `[Graphics]` | `anisotropy` | `16` | Anisotropic filtering level (2, 4, 8, 16); `0` keeps the game's own filtering |
| `[Graphics]` | `antialiasing` | `1` | FXAA on the scene in missions; `0` to turn it off |
| `[Graphics]` | `detail_distance_percent` | `200` | Level-of-detail distances in percent of the game's (`100` to `400`) |
| `[Graphics]` | `shadow_resolution` | `1024` | Size of the character shadow maps: `256` (the game's), `512`, `1024`, `2048` |
| `[Update]` | `check` | `1` | Read the latest release at start-up (nothing is sent) |
| `[Gamepad]` | `enabled` | `1` | Play with an XInput controller (Xbox and the like) |
| `[Gamepad]` | `look_speed_percent` | `100` | Speed of the right stick (`10` to `400`) |
| `[Gamepad]` | `invert_y` | `0` | Push the right stick up to look down |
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
- **Interface.** Every window, text and picture goes through `ZWINOBJ::CalcPosScale`, which turns a position in
  screen pixels into the interface camera's space. Requiem enlarges each element around an anchor taken from its
  window's place on screen (left, centre or right; top, centre or bottom), and moves the mouse's hit tests by the
  inverse transform so that a click lands on what is drawn. The HUD's own sprites (`ZOSD`) keep their size in each
  sprite, not in a matrix: Requiem enlarges that, and the draw buffer, which renders later, sees it.
- **Mouse and keyboard.** `IDirectInputDevice8::GetDeviceState` and `GetDeviceData` are hooked: while the menu is
  open, the mouse's moves drive Requiem's cursor and the game gets an empty state.
- **Controller.** The PC version keeps an option for a game controller (`UseGameController`), but binds only the
  two sticks to it and swaps the PC menus for the console ones, which do not work on PC. Requiem leaves it off
  and reads the controller through XInput once a frame, then plays it as the keyboard and mouse the PC version is
  built for: the keys it holds are added to the keyboard's buffered events (`GetDeviceData`, which the game and
  its menus read through their key bindings), the right stick and the triggers to the mouse's state. dinput8
  gives the keyboard its own implementation of those functions, so the keyboard's are hooked apart from the
  mouse's.
- **Textures.** `IDirect3DDevice9::SetSamplerState` turns every linear minification filter into an anisotropic
  one. `SetTexture` hashes each texture the first time it is bound (its size, format and first level) and, when
  `replace\<hash>.dds` exists, binds a replacement built from it instead. Replacements are kept once per hash,
  in video memory only (`D3DPOOL_DEFAULT`, filled through a system-memory copy and `UpdateTexture`): a managed
  texture would keep a copy in the game's own address space, which a 32-bit program cannot spare. They are
  released before a `Reset` and loaded again when next bound, and released after a minute unused. Measured in
  the first mission: 187 MB of HD textures cost the game 16 MB of address space.
- **Anti-aliasing.** The engine draws its scene into a texture of its own, then copies it with `StretchRect`
  for its effects and draws the interface on top. Requiem runs FXAA (a pixel shader compiled at start-up with
  `d3dcompiler_47.dll`) on that scene just before its first copy in the frame.
- **Shadows.** `CreateTexture` and `CreateDepthStencilSurface` give the four shadow maps (256×256 R16F, with a
  D16 depth buffer; `g_texShadowMapColor` in ReHitman) a larger size. The shaders read them in 0–1 coordinates and
  do not mind; the scissor rectangle that keeps a one-texel border, `(1, 1)-(254, 254)`, is scaled with them.
- **Level of detail.** The engine picks each model's level in two 256-entry tables indexed by the distance in
  metres (`ZRender::m_aLODLookupTable` at +0x10, 7 levels, and the characters' at +0x110, 6 levels), which it
  builds once. Requiem keeps a copy of each, writes it stretched by the factor, and takes the engine's table as
  the new original whenever it finds it rebuilt.
- **Missions.** `ZLevelList::Begin` is hooked to show all 13 missions; the difficulty screen opens the list even
  on a profile that never did the tutorial.
- **Player.** The release build still holds the cheat table of the developers' `ZCheatMenu`: Requiem reads its
  pointers by the name of each entry. No clip puts 47 back where the keys move him, every frame, through his own
  `MoveToMatPos`.
- **Actors.** The constructor and the destructor of `ZHM3Actor` are hooked to keep the set of live actors; the menu
  reads each one (name, kind, state, health, position) and acts through its own virtual functions
  (`DieByForce`, `Knockout`, `MoveToMatPos`). The readable name is made from the level's path
  (`Characters!Guards!Outside!1_Sentries!Guard_Guardhouse_04_Floorsitter` → "Guard guardhouse floorsitter (4)",
  group "Guards / Outside / Sentries").
- **Free camera.** `ZHM3Camera::FrameUpdate` is hooked. While it flies, the game's camera is deactivated (as the
  developers' own free camera, still in the build but bound to no key, does) and Requiem places the camera
  geometry itself with its virtual `SetRootTM`; DirectInput gives the game nothing and the mouse turns the view.

## Writing a mod

A mod is a 32-bit DLL that exports one function. It includes `sdk/RequiemMod.h` and nothing else — plain C,
so any compiler that makes 32-bit Windows DLLs will do:

```c
#include "RequiemMod.h"

static const RequiemApi* api;

static void OnActorDied(const RequiemActor* actor)
{
    if (actor->kind == REQUIEM_TARGET)
        api->Notify("Target down");
}

REQUIEM_EXPORT int RequiemModLoad(const RequiemApi* a, RequiemModInfo* info, RequiemEvents* events)
{
    api = a;
    strcpy_s(info->name, sizeof(info->name), "My mod");
    events->OnActorDied = OnActorDied;
    return 1;
}
```

Put the DLL in `<game>\Requiem\mods\` and start the game: *Settings › Mods* lists it, `requiem.log` shows what it
writes with `api->Log`. Every event comes on the game's thread, outside Direct3D's drawing. The example,
`sdk/example/ExampleMod.c` ("Mission tally"), is built and installed with Requiem: it announces each target that
goes down and sums the mission up in the log; delete `Requiem\mods\ExampleMod.dll` to remove it.

## Game build

The Steam executable is **`blood-build3-20060601-26089`**, packed on disk and unpacked at start-up. The last
official build is **`blood-build3-20060616-26123`** (retail patch 1.2), which ReHitman documents: its addresses do
not apply to the Steam build, which is why Requiem only works with byte patterns.

## Roadmap

1. **Foundation** — loader, hooks, menu, pattern scanner ✅, updates from the GitHub releases ✅.
2. **Widescreen and 4K** — every resolution ✅, Hor+ ✅, change from the menu ✅, HUD and menus scaled ✅, the
   screen's resolution on first start ✅, mouse in the menu ✅, borderless window ✅, Xbox controller ✅.
3. **Graphics** — 16× anisotropic filtering ✅, HD texture replacement (dump, upscale, reload) ✅, anti-aliasing
   (FXAA) ✅, sharper character shadows ✅, level of detail kept farther ✅, 2048 px textures in video memory ✅.
4. **Ray tracing (experimental)** — RTX Remix targets fixed-function DirectX 8/9 games and Blood Money uses
   shaders: to be tried, not promised.
5. **Mod SDK** — player options ✅, actors ✅, free camera ✅, configurable keys ✅, mods as DLLs with engine
   events ✅ (mission start and end, frame, kill, knock-out, 47's death); next: detection and alarms, mods drawing
   in the menu, on ReHitman's engine types.

## Building

Visual Studio 2022 (Build Tools: C++ x86, CMake, Ninja). MinHook 1.3.3, Dear ImGui 1.91.9 and nlohmann/json 3.11.3
are fetched by CMake.

```
tools\build.cmd             build (Release, 32-bit)
tools\build.cmd --install   build and copy into the game folder (game closed)
```

`tools\test.ps1` starts the game through Steam, sends keys if asked, takes a screenshot, closes the game and prints
the log; both ini files are put back afterwards. The game must be started by Steam (its original DRM refuses a
direct launch): when Steam asks between *Play* and *Configuration*, choose *Play* and tick *Always use this option*
once.

`tools\publish.py --notes-file notes.md` publishes a release (VERSION gives the tag; push first): the two DLLs on
their own for the in-game update, the zip for a first install, their SHA-256 at the end of the notes, and only the
three latest releases kept. `--dry-run` builds the zip and prints the notes.

## Credits

- [ReHitman](https://github.com/ReGlacier/ReHitman) — DronCode, crabovwik, Daniel Hunter, Notexe, RealMiamo,
  Pavledev — for the engine's reverse engineering, used with their permission.
- [MinHook](https://github.com/TsudaKageyu/minhook) (BSD-2-Clause), [Dear ImGui](https://github.com/ocornut/imgui)
  (MIT), [nlohmann/json](https://github.com/nlohmann/json) (MIT).

Requiem is a fan project, not affiliated with or endorsed by IO Interactive. *Hitman* is a trademark of
IO Interactive A/S; no game file is included or modified.
