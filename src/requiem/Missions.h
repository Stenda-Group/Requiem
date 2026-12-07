// Every mission of the campaign in the game's mission list.
//
// The list (ZLevelList, opened from the main menu) shows the missions the profile has
// completed, plus the next one: ZLevelList::Begin counts them by asking
// ZLevelLinking::IsCompleted for each mission in turn. With unlock_missions on,
// Requiem lets Begin count as usual, then raises the count to all thirteen missions
// (plus the first row, the hideout). Nothing is written to the profile: completing a
// mission still records what the game records, and turning the setting off brings
// the list back to the profile's own progress.
//
// Free saving (free_saves): the pause menu's Save button no longer stops at the difficulty's
// limit on Normal (7) and Expert (3); its "saves used" counter is hidden. Professional keeps
// its rule: no saving at all.
#pragma once

namespace Missions
{
    bool Install();

    // True once the mission list has been opened with every mission shown.
    bool Applied();

    // The difficulty being played: 0 Rookie, 1 Normal, 2 Expert, 3 Professional; -1 unknown.
    int Difficulty();

    // ZLevelLinking in the game data (the profile is 8 bytes in); nullptr before it exists.
    unsigned char* LevelLinking();

    // The game's own ZLevelLinking::SetDifficulty (0 Rookie … 3 Professional).
    bool SetDifficulty(int difficulty);

    // A mod's save limit for the pause menu's Save button, over free_saves: -1 none, 0 no
    // saving, n saves; GAME_LIMIT gives the button back to the difficulty and the setting.
    constexpr int GAME_LIMIT = -2;
    void SetModSaveLimit(int limit);
    // The limit the Save button applies now (GAME_LIMIT if unknown), and the saves made in the
    // mission (-1 if unknown).
    int SaveLimit();
    int SavesUsed();
}
