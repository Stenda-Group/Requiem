// Every mission of the campaign in the game's mission list.
//
// The list (ZLevelList, opened from the main menu) shows the missions the profile has
// completed, plus the next one: ZLevelList::Begin counts them by asking
// ZLevelLinking::IsCompleted for each mission in turn. With unlock_missions on,
// Requiem lets Begin count as usual, then raises the count to all thirteen missions
// (plus the first row, the hideout). Nothing is written to the profile: completing a
// mission still records what the game records, and turning the setting off brings
// the list back to the profile's own progress.
#pragma once

namespace Missions
{
    bool Install();

    // True once the mission list has been opened with every mission shown.
    bool Applied();
}
