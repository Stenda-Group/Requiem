// Photo mode: one key, and the game stands still for a picture.
//
// It is built on the free camera (FreeCam): the camera leaves 47 where the view was, the game
// is frozen (time almost stopped) and its HUD hidden; leaving puts all three back as they were.
// A panel on the right of the screen sets the picture:
//
//  - the camera: zoom (the projection's angle, shown as the focal length of a 35 mm camera),
//    tilt (a roll around the line of sight), speed;
//  - depth of field: the focus at the centre of the picture or at a distance, and how much what
//    is out of focus blurs (Post, from the scene's depth);
//  - the picture: a filter (black and white, sepia, red alone…), exposure, contrast,
//    saturation, temperature, vignette, film grain, cinema bars, and a rule-of-thirds grid
//    that only the panel shows;
//  - the photo itself: a PNG in Requiem\photos, at the screen's resolution, without the panel.
//
// The mouse moves a cursor over the panel; the right button held turns the camera instead and
// the wheel then zooms. W/Z S A/Q D, Space and C move the camera as in the free camera; H hides
// the panel; the screenshot key takes the photo.
#pragma once

namespace Photo
{
    // Called by the Flip hook (game thread): the key, and the end of the photo mode with the
    // mission or the free camera.
    void Frame();

    bool Active();
    void Toggle();

    // The projection: the game's angle divided by this (1 = the game's own; 2 = twice as narrow).
    float Zoom();
    void ZoomBy(float notches); // the wheel, while the camera turns
    void SetZoom(float zoom);   // 0.5 to 8
    float Roll();               // radians, around the line of sight
    void SetRoll(float roll);

    // The game stands still (on entering; P lets it go on).
    bool Frozen();
    void SetFrozen(bool frozen);

    // The panel is on the screen and takes the mouse (right button up).
    bool CursorShown();
    bool PanelShown();

    // The photo: the next frame is drawn without the panel and written to Requiem\photos.
    void Capture();
    // Called by the overlay while it draws a frame: true once, on the frame the photo is taken of
    // (nothing of Requiem's is drawn on it).
    bool TakeCaptureFrame();
}
