// No profile screen: the game starts on its main menu.
//
// The game asks for a profile before its main menu (its "Profile manager": New, Load,
// Delete), because the progress, the settings and the saves are kept per profile, in
// Documents\Hitman Blood Money\Profiles\<name>. With auto_profile on (the default), Requiem
// walks that screen for the player, through the game's own windows (frontend.xml):
//
//  - the copyright screen (LegalScreenMenu), or the profile screen if it comes first, is
//    replaced by the profile search (LoadEnumerateProfilesMenu); until the main menu opens,
//    none of the game's windows is drawn and Requiem's emblem turns in the middle;
//  - when the game has found profiles, the one played last (its Profile.pro written last)
//    is chosen as a click in the list would, and the loading window opens: the game loads
//    it and goes on to the main menu;
//  - when there is none, a profile is created under the Windows user name (capitals,
//    letters and figures, 20 at most, as the game's own name box allows), as the "Create
//    profile" button would, and the game saves it and goes on to the main menu.
//
// Only once per start: "Exit profile" in the main menu brings the game's profile screen
// back, to load, create or delete another one. Any error window of the game is left as it is.
#pragma once
#include <string>

namespace Profiles
{
    bool Install();

    // The profile Requiem loaded or created at start-up ("" if none: setting off, or not yet).
    std::string Chosen();

    // True while the profile is being found and loaded (or created) at start-up: the game's
    // windows of that moment (search, loading, "loaded") are not drawn (UiScale's ZWINOBJ::Draw).
    bool Hiding();

    // A window of the menus is laid out for the resolution it was opened at: after Requiem
    // changes the resolution, the one shown is opened again (as the game's own Options pages
    // are, being closed by Accept). Not the windows that act when they open (load, save…).
    void ReopenWindow();

    // Opens a window of the menus by its name in frontend.xml, as a button would (game thread).
    // False if no window of the menus has been shown yet.
    bool OpenNamed(const char* name);

    // The game's text lookup (ZLocalizer::Get, the same function as GameText's
    // ResourceCollection::GetResourceText) is hooked once, by Campaign, which hands every call
    // it does not answer itself to this filter: the lookups that build the profiles' path get
    // the English folder and file names, unless only the translated folder holds profiles.
    using TextLookup = const char*(__fastcall*)(void* table, void* edx, const char* category, const char* key);
    const char* FilterLookup(TextLookup original, void* table, void* edx, const char* category, const char* key,
                             const void* returnAddress);
}
