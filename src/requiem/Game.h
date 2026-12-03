// What Requiem knows about the running game: its build, its folder.
#pragma once
#include <string>

namespace Game
{
    // Reads the build string in the unpacked image ("blood-build3-20060601-26089"
    // for the Steam version). Empty when not found.
    void Identify();
    const std::string& Build();

    // Build on which Requiem's patterns were taken.
    constexpr const char* STEAM_BUILD = "blood-build3-20060601-26089";
    bool IsKnownBuild();

    // Glacier::g_lRunOutOfFocus: at 0 (default) the engine pauses as soon as its window
    // loses focus. At 1 it keeps running (sound, input and rendering).
    bool RunInBackground(bool enabled);

    const std::wstring& Folder();          // game folder
    const std::wstring& RequiemFolder();   // <game>\Requiem
}
