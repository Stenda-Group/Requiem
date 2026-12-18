// Items: anything the level carries, given to 47 one by one, as the WOA SDK's item spawner.
//
// Every level keeps the templates of its items in a group of the scene, "WeaponsGroup": the
// weapons, their ammunition, the tools. The developer cheat menu's "Give some" gives four of
// them by name (CCheat::GiveSome: the scene's WeaponsGroup, then
// CCheat::AddItemToPlayerInventoryByName for "spas", "mp9", "cue" and "wa2000"); Requiem reads,
// out of those two functions' code, the way to the group, the walk through it, the test that
// keeps the item templates, and CCheat::AddGeomToInventory. The Items tab lists the group's
// templates by the name the game shows (AllLevels/Items/<name>/Longname), sorted into weapons,
// ammunition and the rest by their class, and gives the one chosen through 47's inventory
// (CInventory::GiveItem). The engine frees, as a mission loads, the models of the weapons
// neither the level nor 47's suitcase uses: Requiem keeps them all, or a weapon given would
// come invisible, in the hand as in the inventory.
#pragma once

#include <string>
#include <vector>

namespace Items
{
    bool Install();

    // Once per frame on the game's thread: reads the level's list, gives what was asked.
    void Frame();

    bool Available();

    enum class Kind
    {
        Weapon,
        Ammo,
        Other,
    };

    struct Item
    {
        std::string name;  // the template's, what Give takes
        std::string label; // the game's own name for it, in its language (the name if none)
        Kind kind;
    };

    // The level's item templates (sorted by label, without repeats); empty outside a mission.
    std::vector<Item> List();

    // Gives 47 the item of that name, at the next frame.
    void Give(const std::string& name);
}
