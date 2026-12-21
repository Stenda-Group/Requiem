#pragma once
#include <d3d9.h>

#include "Fxaa.h"

// Requiem's own finish on the game's picture: ambient occlusion, softer light, colour grading.
//
//  - The depth of the scene: the engine draws its scene into a texture of its own with a
//    D24S8 depth buffer as large as the screen (CreateDepthStencilSurface). That one is created
//    as an INTZ texture instead (the same 24-bit depth and 8-bit stencil, which the card can
//    also read), so the passes below can see how far each pixel is.
//  - Ambient occlusion (SSAO): where two surfaces meet (a wall and the floor, a cupboard and
//    the wall, the folds of a curtain), less of the room's light reaches; the engine of 2006
//    lights each surface on its own and does not darken them. Each pixel looks at the depth
//    around it, in a world radius (60 cm), and is darkened by how much stands in front of its
//    surface; then blurred without crossing edges.
//  - Softer light and colour: the darkest shadows lifted a little, the brightest highlights
//    rolled off instead of clipped, the shadows a touch cooler and the lights a touch warmer.
//
// The occlusion and grading run where FXAA runs, on the finished scene before the game's own effects and its HUD:
// at the first copy the engine makes of it in a frame. Missions only.
//
// After the engine's own post filter (its colour curves, its blur of the distance, its glow and
// trail, ZPostFilterWintelD3D::Update) comes Requiem's finish: a glow around bright light, and
// contrast adaptive sharpening, which nothing after it softens again (FXAA and the engine's
// blurs come before). Missions only.
namespace Post
{
    bool Install();    // hooks the engine's post filter (found by its run-time type information)
    void AfterFilter(); // the finish, right after the engine's post filter
    // Called after every StretchRect hook of the game (after FXAA and Instinct): keeps the scene as
    // the engine's filter receives it, so that the level's colour filter can be dosed at the end.
    void AfterCopies(IDirect3DDevice9* device, IDirect3DSurface9* source, unsigned long long frame,
                     const Fxaa::Originals& originals);

    // From CreateDepthStencilSurface: true if the scene's depth buffer was made readable (out set).
    bool CreateSceneDepth(IDirect3DDevice9* device, UINT width, UINT height, D3DFORMAT format,
                          D3DMULTISAMPLE_TYPE multisample, IDirect3DSurface9** out);

    // Called before every StretchRect of the game, before FXAA; acts once per frame.
    void BeforeCopy(IDirect3DDevice9* device, IDirect3DSurface9* source, unsigned long long frame,
                    const Fxaa::Originals& originals);
    void BeforeReset(); // releases what lives in video memory
    // From SetDepthStencilSurface: remembers the readable depth buffer the scene is drawn into,
    // since the engine may have bound another one (or none) by the time it copies the scene.
    void DepthBound(IDirect3DSurface9* surface, unsigned long long frame);
    void Drawn(); // from DrawIndexedPrimitive: counts what is drawn into the bound depth buffer

    void Frame();           // each frame, before it is shown: notices a mission without the engine's filter
    bool EngineFilterOff(); // in a mission where the engine's post filter does not run (the game's option at Off)
    bool DepthReadable(); // the scene's depth buffer was made readable
    bool Active();        // applied during the last frames
    bool Occluding();     // with ambient occlusion, during the last frames
    bool OcclusionHalf(); // the occlusion is drawn at half size (asked, or chosen for a slow card)
}
