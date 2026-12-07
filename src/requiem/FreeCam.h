// A free camera: the view leaves 47 and flies anywhere, through walls.
//
// The game's camera controller, ZHM3Camera, places the camera geometry once per frame in
// its FrameUpdate (the base ZBaseCamera then the active sub-camera: third person, first
// person, scope…). Requiem hooks that function and, while the free camera is on, places the
// camera geometry itself, through the geometry's virtual SetRootTM, after deactivating the
// game's camera so that its sub-cameras stop moving it — what the developers' free camera
// (still in the release build, but bound to no key) does too.
//
// While flying, the game receives neither keyboard nor mouse (Input): 47 stands still,
// the mouse turns the camera, the keys move it.
//
//  - W/Z, S, A/Q, D: forward, back, left, right; Space / C: up, down;
//  - Shift: four times faster, Alt: four times slower; mouse wheel: speed;
//  - P freezes the game or lets it go on (in photo mode, its own freeze: see Photo.h);
//    in photo mode the wheel zooms instead;
//  - the teleport key puts 47 where the camera is.
#pragma once
#include "Fxaa.h"

namespace FreeCam
{
    bool Install();

    bool Available();
    bool Active();

    // Called by the Flip hook (game thread): keys, and the end of the free camera when the
    // mission ends.
    void Frame();

    // Puts 47 under the camera (next frame).
    void BringHitman();

    // Turns the free camera on, a few metres from "target" and looking at it: on the side
    // "side" points to (x, z on the ground), or on the way from the current camera.
    void LookAt(const float target[3], const float* side = nullptr);

    // Where the game's camera is (free or not): rows forward, up, right; game thread only.
    bool View(float mat[9], float pos[3]);
    // Any geometry's place in the world (ZGEOM::GetRootTM); false if it cannot be read.
    bool RootTM(const void* geom, float mat[9], float pos[3]);

    // The view never leaves the level while flying (free camera, or no clip: Player says so
    // each frame). The game draws the rooms seen from the room the camera is in; out of every
    // room (above the level, behind a cliff, in the waterfall at the back of the vineyard) it
    // draws nothing but its background colour and a few sprites: the screen went white. Then
    // the camera is held where it last was inside, in the room it was in.
    void SetNoclipView(bool flying);

    // True when the view was held at the edge of the level on the last frame drawn.
    bool ViewHeld();

    // The white screen inside a room. A room can hold the camera and still show nothing but
    // the background (above the sky of the first level, for one): the rooms do not tell.
    // While flying, the picture itself is looked at, on the game's first copy of the frame:
    // a frame almost entirely of the colour the scene was cleared with shows the last good
    // frame instead, and the view goes back to where that frame was taken. 47 is moved by the
    // same amount (TakePushBack), so that the third-person view follows.
    void BeforeCopy(IDirect3DDevice9* device, IDirect3DSurface9* source, unsigned long long frame,
                    const Fxaa::Originals& originals);
    void OnClear(IDirect3DDevice9* device, DWORD rects, DWORD flags, D3DCOLOR colour);
    void BeforeReset();
    // How far the no clip must move 47 back, once (game thread).
    bool TakePushBack(float delta[3]);
}
