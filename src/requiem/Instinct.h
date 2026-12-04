// Instinct, as in the later Hitman games: while its button is held, the people of the
// mission are seen through the walls, coloured by what they are (civilians, guards,
// targets).
//
// The engine only draws the actors near the camera (two to seven of the seventy of the
// first mission, frame after frame), so Instinct works in two halves:
//
//  - an actor the engine draws: each of his skinned meshes (ZRenderObjectInstance-
//    StandardMeshWeightedD3D::Draw) is drawn a second time, in one flat colour, where the
//    depth buffer says it is hidden, and faintly where it is seen;
//  - an actor it does not draw: a silhouette is drawn by the overlay at his place, as far
//    as [Instinct] range.
//
// Only the draws into the scene's own target count (the target the engine copies first in
// each frame): the same meshes are drawn into a second target of the screen's size, for an
// effect, and colouring that one would leak the colour elsewhere.
#pragma once
#include <d3d9.h>
#include <vector>

namespace Instinct
{
    bool Install();

    // Once per frame, on the game's thread, before the overlay: the button, the fade, the
    // list of actors.
    void Frame();

    // Device::StretchRect: the first copy of a frame comes from the scene's target.
    void SceneCopied(IDirect3DSurface9* source);

    // True while an actor's mesh is being drawn and has to be coloured.
    bool Tinting();

    using FnDrawIndexed = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
    // After the game's own DrawIndexedPrimitive of a mesh to colour: the same geometry again,
    // through Requiem's flat-colour pixel shader.
    void AfterDraw(IDirect3DDevice9* device, FnDrawIndexed draw, D3DPRIMITIVETYPE type, INT base, UINT minIndex,
                   UINT vertices, UINT start, UINT count);

    // 0 (off) to 1 (fully on): the fade in and out of the button.
    float Strength();

    // The actors the engine did not draw in the last frame, within range: drawn by the overlay.
    struct Figure
    {
        float pos[3];      // feet
        float colour[4];
        float distance;    // metres
    };
    std::vector<Figure> Unseen();
}
