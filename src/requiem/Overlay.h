// Requiem's in-game menu (Dear ImGui), opened with F9.
//
// A bar along the top of the screen with tabs (Overview, Display, Videos, Settings,
// Console, About) and the current tab's panel under it; animated on opening and
// when switching tabs. The game stays visible around them.
//
// The game reads mouse and keyboard through DirectInput, the mouse in exclusive
// mode: Input.cpp takes the mouse's moves while the menu is open and the menu draws
// its own cursor. The keyboard still works (arrows, Space, Page Up / Page Down for
// the tabs).
#pragma once
#include <d3d9.h>

struct RequiemApi; // sdk/RequiemMod.h

namespace Overlay
{
    void Draw(IDirect3DDevice9* device);
    void BeforeReset();
    void AfterReset();
    bool IsOpen();

    // A short message at the top of the screen, menu open or closed.
    void Notify(const char* text);

    // A key binding of the Settings tab is waiting for its key.
    bool CapturingKey();

    // The language Requiem shows its texts in: "en", "fr", "es", "it" or "ru".
    const char* Language();

    // Fills in the parts of a mod's interface that draw: the HUD (OnHud) and its menu tab (OnMenu).
    void ModApi(RequiemApi& api);
}
