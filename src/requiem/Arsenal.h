// Every weapon and every upgrade, without earning them (unlock_weapons).
//
// What 47 owns lives in the profile, per difficulty: a list of up to 64 items (ZLevelLinking,
// sSuitcaseItem), each with two masks, the upgrades bought and the upgrades fitted. The
// briefing lists the items of that list; a weapon picked up in a mission is added to it at the
// end of the mission; an upgrade is bought with the money of the contracts, and only from the
// tier the campaign has reached.
//
// With the setting on, Requiem completes that list in memory on every difficulty: the
// twenty-one weapons the game lets 47 bring home, every upgrade of the five custom weapons
// bought (fitting them stays the player's choice, free of charge), and the equipment upgrades
// (lock picks, vests, binocular optics, painkillers, adrenaline, bomb, suitcase) bought and
// fitted. The tier lock is lifted through the game's own developer option, "UnlockAllUpgrades".
//
// Nothing of it is written to the profile on disk. Every entry Requiem adds or completes is
// marked (spare bytes of the entry) and what it really held is kept aside (Requiem\arsenal.dat);
// just before the game writes Profile.pro, the marked entries are put back as they really are,
// then completed again once the file is written. A weapon really brought home at the end of a
// mission becomes the player's own. Turning the setting off puts everything back in memory.
#pragma once

namespace Arsenal
{
    bool Install();

    // Once per frame on the game's thread.
    void Frame();

    // Weapons added and upgrades unlocked in the profile loaded (for the menu); -1 if none loaded.
    int Added();
}
