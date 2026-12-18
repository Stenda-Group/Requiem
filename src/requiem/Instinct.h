// Instinct, as in the later Hitman games: while its button is held the picture turns grey, the
// game's sound is muffled (Muffle.h), and the people around 47 are outlined - through the walls
// too, moving as they move. Targets are all in red (or those a mod chose: SetTargets).
//
//  - The engine only draws what the portals of the rooms in view reach: two to seven of the
//    seventy actors of the first mission. While Instinct is on, the actors within range are
//    added to what the camera draws (ZRenderDraw::CreateRenderEntries, with the volume the
//    engine itself gives a visible actor), so they are animated and drawn like the others,
//    hidden by the walls in front of them. Only into the world's camera: the UI windows' one is
//    drawn after the picture has turned grey.
//  - Each of their meshes is drawn a second time into a mask the size of the screen, against
//    the scene's depth buffer: red where a wall hides it, green where it is seen, blue for
//    what the person is (civilian, armed, target). 47 goes into its alpha, so that nobody behind
//    him is drawn over him.
//  - At the first copy the engine makes of its scene, a full-screen pass turns the picture
//    grey and draws the people from the mask: an outline round each of them, a faint fill
//    behind the walls, red for the targets. The HUD, drawn later, keeps its colours.
//
// Its sound (assets/sounds/instinct.wav, built into the DLL) plays when it starts, and
// backwards when it ends, from where the first one had got to.
#pragma once
#include "Fxaa.h"
#include <d3d9.h>

namespace Instinct
{
    bool Install();

    // Once per frame, on the game's thread: the button, the fade, the sound, the actors in range.
    void Frame();

    // Device::StretchRect, after FXAA: the first copy of a frame comes from the scene's
    // target, which then gets the full-screen pass.
    void BeforeCopy(IDirect3DDevice9* device, IDirect3DSurface9* source, unsigned long long frame,
                    const Fxaa::Originals& originals);
    void BeforeReset(); // releases what lives in video memory

    // True while an actor's mesh is being drawn and goes into the mask.
    bool Tinting();

    using FnDrawIndexed = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
    // After the game's own DrawIndexedPrimitive of such a mesh: the same geometry again, into
    // the mask.
    void AfterDraw(IDirect3DDevice9* device, FnDrawIndexed draw, D3DPRIMITIVETYPE type, INT base, UINT minIndex,
                   UINT vertices, UINT start, UINT count);

    // 0 (off) to 1 (fully on): the fade in and out of the button.
    float Strength();

    // A mod's own targets (RequiemApi::InstinctTargets): only they are red, the mission's targets
    // are drawn as what they otherwise are. Cleared with the mission; count < 0 clears it too.
    void SetTargets(void* const* handles, int count);

    // The kind shown for an actor (Actors tab): with a mod's own targets, those it ever listed
    // in this mission are targets (3) and the mission's own ones are "the mission's" (7).
    int ShownKind(const void* actor, int kind);

    // The level's exits, as its map marks them (its ExitPoint icons): up to max
    // positions (x, y, z each, the level's coordinates). 0 outside a mission.
    int ExitPoints(float* out, int max);
    // The exit 47 stands in (1 for the first), 0 if none: inside its trigger box, grown by margin
    // (centimetres) on every side, or near its point when the exit is not a box.
    int HitmanAtExit(float margin);
}
