// Mods: 32-bit DLLs in Requiem\mods, loaded at start-up, which receive the game's events
// through the C interface of sdk/RequiemMod.h (the only file a mod needs).
//
// Each mod exports RequiemModLoad(api, info, events). Requiem then calls the events it
// filled in from the Flip hook, on the game's thread: mission start and end (47 appears,
// disappears or changes), every frame, an actor dying or knocked out (a change of
// m_ActorState between two frames), 47 dying. Every call is guarded: a mod that faults is
// switched off and written to the log, the game goes on. Since version 3 a mod may also draw
// on the screen and have a tab in the F9 menu (Overlay.cpp gives it the drawing functions).
#pragma once

#include <string>
#include <vector>

namespace Mods
{
    // Loads every DLL of Requiem\mods.
    void Load();

    // Called by the Flip hook, after the player, camera and actor updates.
    void Frame();

    struct Entry
    {
        std::string file;
        std::string name, author, version;
        bool active = false;  // loaded and not switched off
        std::string problem;  // why it is not active
    };
    std::vector<Entry> List();

    // The mods with a tab of their own in the F9 menu (OnMenu), in loading order.
    int MenuCount();
    std::string MenuName(int index);
    std::string MenuAbout(int index); // the line under the tab's title
    void Menu(int index);             // draws the tab (inside the menu's window)

    // Some mod draws on the screen (OnHud); called while Requiem draws its own HUD.
    bool WantsHud();
    void Hud(float seconds);

    // Who an actor of the mission is ("Manuel Delgado", or a drawn name): what the SDK's
    // ActorIdentity gives, for the menu's own lists. path: his name in the level.
    std::string ActorName(void* actor, const char* path);

    // A mod's button of the main menu was clicked (owner: the mod's rank; MainMenu.cpp).
    void MainMenuClicked(int owner, int button);
}
