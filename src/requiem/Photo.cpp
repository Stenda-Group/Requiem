#include "Photo.h"
#include "FreeCam.h"
#include "Input.h"
#include "Log.h"
#include "Overlay.h"
#include "Player.h"
#include "Render.h"
#include "Screenshot.h"
#include "Settings.h"
#include "Studio.h"

#include <windows.h>
#include <algorithm>
#include <cmath>

namespace
{
    bool g_active = false;
    volatile LONG g_toggle = 0;

    // What photo mode changed, put back when it ends.
    struct Before
    {
        bool freeCam = false;
        bool hideHud = false;
    } g_before;

    bool g_frozen = true; // the game stands still (P), on its own: the free camera's setting is untouched
    float g_zoom = 1.f;
    float g_roll = 0.f;
    bool g_panelHidden = false;
    bool g_cursor = false;
    volatile LONG g_capture = 0; // 1: the next frame drawn is the photo

    bool KeyEdge(int vk, bool& was)
    {
        const bool down = vk && Input::Held(vk) && !Overlay::CapturingKey();
        const bool edge = down && !was;
        was = down;
        return edge;
    }

    void Enter()
    {
        Settings& s = Config::Get();
        if (!FreeCam::Available() || !Player::InMission())
        {
            Overlay::Notify("Photo mode: only in a mission");
            return;
        }
        g_before = {s.freeCam, s.hideHud};
        s.freeCam = true;
        s.hideHud = true;
        g_frozen = true;
        g_zoom = 1.f;
        g_roll = 0.f;
        g_panelHidden = false;
        g_active = true;
        const auto& render = Render::Get();
        Input::PlaceMouse(render.width * 0.5f, render.height * 0.5f);
        Overlay::Notify("Photo mode");
        Log::Write("Photo mode on");
    }

    void Leave(const char* why)
    {
        Settings& s = Config::Get();
        g_active = false;
        g_cursor = false;
        Input::SetPhotoCursor(false);
        // The free camera stays if it was flying before; the rest as it was.
        s.freeCam = g_before.freeCam && Player::InMission();
        s.hideHud = g_before.hideHud;
        g_zoom = 1.f;
        g_roll = 0.f;
        Config::Save(); // the look chosen in the panel, kept for the next time
        Log::Write("Photo mode off%s", why);
    }
}

void Photo::Frame()
{
    Settings& s = Config::Get();
    static bool keyWas = false, hideWas = false;
    const bool key = KeyEdge(s.keyPhoto, keyWas);
    if (key || InterlockedExchange(&g_toggle, 0))
    {
        if (g_active)
            Leave("");
        else
            Enter();
    }
    if (g_active && (!Player::InMission() || !s.freeCam))
        Leave(!Player::InMission() ? " (end of the mission)" : " (free camera turned off)");
    if (!g_active)
        return;

    // H: the panel out of the way (a look at the picture alone).
    if (KeyEdge('H', hideWas) && !Overlay::IsOpen())
        g_panelHidden = !g_panelHidden;
    // The right button held turns the camera; otherwise the mouse is the panel's.
    g_cursor = !g_panelHidden && !Overlay::IsOpen() && !Input::MouseButton(1);
    Input::SetPhotoCursor(g_cursor);
}

bool Photo::Active()
{
    return g_active;
}

void Photo::Toggle()
{
    InterlockedExchange(&g_toggle, 1);
}

float Photo::Zoom()
{
    if (Studio::Shooting())
        return Studio::Zoom();
    return g_active ? g_zoom : 1.f;
}

void Photo::ZoomBy(float notches)
{
    g_zoom = std::clamp(g_zoom * std::pow(1.1f, notches), 0.5f, 8.f);
}

float Photo::Roll()
{
    return g_active ? g_roll : 0.f;
}

bool Photo::CursorShown()
{
    return g_active && g_cursor;
}

bool Photo::PanelShown()
{
    return g_active && !g_panelHidden && g_capture == 0;
}

bool Photo::Frozen()
{
    return g_frozen;
}

void Photo::SetFrozen(bool frozen)
{
    g_frozen = frozen;
}

void Photo::Capture()
{
    if (g_active)
        InterlockedExchange(&g_capture, 1);
}

bool Photo::TakeCaptureFrame()
{
    if (!InterlockedExchange(&g_capture, 0))
        return false;
    Screenshot::RequestPhoto();
    return true;
}

void Photo::SetZoom(float zoom)
{
    g_zoom = std::clamp(zoom, 0.5f, 8.f);
}

void Photo::SetRoll(float roll)
{
    g_roll = roll;
}
