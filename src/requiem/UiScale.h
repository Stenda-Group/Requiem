// The game's own interface at high resolutions.
//
// The engine draws its windows, menus and texts as objects seen by a camera of
// their own, one unit per screen pixel: they keep the same size in pixels at any
// resolution, and become tiny in 1440p or 4K. Every one of them goes through
// ZWINOBJ::CalcPosScale (screen position in pixels -> camera space), which
// Requiem hooks to enlarge them.
#pragma once

namespace UiScale
{
    bool Install();

    // The scale applied to the interface (1 = original size).
    float Current();

    // Logs the interface elements drawn during the next frames (ui_probe setting).
    void Probe();

    // Called by the Flip hook once the frame has gone out.
    void EndFrame();

    // Whether the game drew its HUD (its health bar) in the last frames: not in its pause
    // menu, its map or its cutscenes.
    bool HudShown();
}
