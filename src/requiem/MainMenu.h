// Buttons of the mods in the game's main menu.
//
// The game builds its menus from menu\frontend.xml (in Scenes\HitmanBloodMoney.ZIP): the file is
// read whole into memory, then handed to the engine's XML reader, the one function that turns a
// file's text into the menus' windows. Requiem hooks that function. When the text is
// frontend.xml's (it holds the window "MainMenu"), the reader is handed a copy instead, with one
// more line per button right under "Start game", in the template of the game's own buttons, and
// one empty window per button for that line to open. The file itself is never touched.
//
// A click on such a button opens its window by name through ZGuiManager::OpenWindow, which
// Profiles.cpp hooks: the name is recognised there, the window is not opened (the main menu stays
// as it is) and the mod that added the button is told (RequiemEvents::OnMainMenuButton).
#pragma once

namespace MainMenu
{
    bool Install();

    // A button for a mod (owner: its rank among the mods, button: its own number for it). Only
    // before the menus are read, that is while the mods load. label in UTF-8.
    bool AddButton(const char* label, int owner, int button);

    // Called by the OpenWindow hook: true if the name is one of the buttons' windows (the mod
    // has been told; the window must not be opened).
    bool Clicked(const char* name);

    // A window of the menus to open by its name in frontend.xml, from any thread: opened on the
    // game's thread at the next frame, as a button of the menus would open it.
    void Open(const char* name);

    // Called by the Flip hook.
    void Frame();

    // Buttons of the pause menu (menu\ingame.xml, read as each mission loads) left out of it,
    // from the next mission loaded: a mod's rules forbid them. 0 gives them back.
    enum PauseButton : int { PAUSE_RESTART = 1, PAUSE_LOAD = 2, PAUSE_SAVE = 4 };
    void HidePauseButtons(int hidden);
}
