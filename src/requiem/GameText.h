// The game's own texts, in the language it is installed in: the scene's .LOC, through the
// engine's locale table (ZEngineData::m_pLocaleResources, ResourceCollection::GetResourceText).
// What the briefing names ("M01/MissionObjectives/2" "WhoOrWhat": "Manuel Delgado"), what the
// clothes are called ("AllLevels" "/ClothNames/M01_ChileanGuard": "Garde"), the actions
// ("AllLevels/Actions" "ActionKill": "Tuer").
#pragma once
#include <string>

namespace GameText
{
    // Finds the table and its lookup in the game's code.
    bool Install();
    bool Available();

    // The lookup function itself (ResourceCollection::GetResourceText), once the engine has
    // made its table; nullptr before.
    void* LookupCode();

    // The text of base + key, as UTF-8; false if the game has no such text. The game writes
    // some texts in UTF-8 and others in Windows-1252: both come out as UTF-8.
    bool Get(const char* base, const char* key, std::string& out);
}
