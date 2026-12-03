// Requiem's in-game menu (Dear ImGui), opened with F9.
//
// A bar along the top of the screen with tabs (Overview, Display, Videos, Settings,
// Console, About) and the current tab's panel under it; animated on opening and
// when switching tabs. The game stays visible around them.
//
// The game reads mouse and keyboard through DirectInput, the mouse in exclusive
// mode: for now the menu is driven with the keyboard (arrows, Space, Page Up /
// Page Down for the tabs); the mouse will come with a DirectInput hook.
#pragma once
#include <d3d9.h>

namespace Overlay
{
    void Draw(IDirect3DDevice9* device);
    void BeforeReset();
    void AfterReset();
    bool IsOpen();
}
