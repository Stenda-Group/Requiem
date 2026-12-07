// Photos of the mission's people, for the mods (RequiemApi::ActorPhoto).
//
// A mod asks for a photo of someone: his face, or him from head to foot. Requiem takes them
// one after the other, over the next frames, with the game's own camera: it is placed in front
// of the person (where he looks), narrowed like a portrait lens, and left a few frames for the
// level to settle around it; the middle of the frame drawn is then cut out, scaled and written
// as a JPEG. Meanwhile the game stands still (time almost stopped), its HUD is hidden, and the
// screen keeps the last picture it showed before the first photo: the player sees a still
// image, not the camera jumping from person to person.
#pragma once
#include <d3d9.h>
#include <limits>
#include <string>

namespace Studio
{
    enum class Framing
    {
        Face = 0, // head and shoulders
        Body = 1, // from head to foot: his clothes
        Item = 2, // an object of the level (a weapon), seen from above at an angle
        Scene = 3, // a view of the level, from a point towards another (RequestScene)
    };

    // A photo of "actor" (nullptr: 47), or for Framing::Item of an object of the level, "size"
    // cm long; "width" x "height" pixels, written to "path" (folders made). Returns a ticket
    // (> 0), 0 if refused (outside a mission, a size out of 16..1024).
    // "yaw": a single try from that side (radians around the person); NaN, the default, tries
    // from the front then from either side and keeps the best. "pitch": radians, the camera
    // lower and looking up (positive) or higher and looking down (negative); 0, level.
    int Request(void* actor, Framing framing, int width, int height, const std::wstring& path, float size = 0.f,
                float yaw = std::numeric_limits<float>::quiet_NaN(), float pitch = 0.f);
    // A view of the level: the camera at "eye", looking at "at" (the level's coordinates, cm),
    // with the game's own field of view a little widened. Same ticket as Request.
    int RequestScene(const float eye[3], const float at[3], int width, int height, const std::wstring& path);
    // 0 waiting, 1 written, -1 failed (the person gone, the mission over, the file not written).
    int State(int ticket);

    // While photos are being taken: the game stands still and its HUD is hidden.
    bool Shooting();
    // The projection narrowed for the photo being taken (1 when none).
    float Zoom();
    // Where the game's camera goes this frame: true while a photo is being taken (game thread,
    // from the camera's update).
    bool Pose(float mat[9], float pos[3]);

    // Each frame, on the game's thread, once the game has drawn it and before Requiem draws
    // over it: takes the photo, and puts the still picture back on the screen.
    void AfterScene(IDirect3DDevice9* device, IDirect3DSurface9* backBuffer);
    void BeforeReset();
}
