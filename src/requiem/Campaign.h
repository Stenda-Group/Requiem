// The campaign as a mod drives it: start a mission, fail it, read how it ended, write its
// objectives, choose what 47 brings.
//
//  - Starting a mission does what the mission list does when a row is clicked (ZLevelList's
//    Select: ZLevelLinking::SetCurrentLevel, then the mission's briefing scene), after
//    ZLevelLinking::SetDifficulty when a difficulty is given. Only from the game's menus.
//  - Failing a mission calls the level's own ZHM3LevelControl::MissionFailed, which shows the
//    game's "Mission failed" screen with a reason under it. The reason is a key of the game's
//    texts, or any text: the game shows the key itself when it has no such text.
//  - How it ended: MissionFailed (a reason) and CompleteLevel (the exit reached) are hooked.
//  - Objectives: the map and the briefing ask the game's texts for
//    "/<mission>/MissionObjectives/<n>/Objective"; the text lookup answers a mod's text instead.
//    Ticked and hidden objectives are bits of ZHM3BriefingControl, set every frame while a
//    mod decides them (the level's scripts tick its own targets off otherwise).
//  - The suitcase: the briefing's weapon selection lists the profile's items of the difficulty
//    (sSuitcaseItem, see Arsenal.h), each in the suitcase or not. While a mod imposes a
//    loadout, every briefing frame puts exactly its items in the suitcase.
#pragma once

#include <string>
#include <vector>

namespace Campaign
{
    bool Install();

    // Once per frame on the game's thread (the Flip hook), in a mission or in the menus.
    void Frame();

    // The campaign's missions in the game's order ("M00", "M01", "M03"... "M13"), from its table.
    std::vector<std::string> MissionIds();

    // Queued for the next frame; false if refused now (unknown mission, a mission loaded).
    // difficulty 0 Rookie … 3 Professional, -1 keeps the profile's. briefing false: straight
    // into the mission, the briefing and the weapon selection never shown, Requiem's loading
    // screen in place of the game's (the loadout set by SetLoadout goes with 47).
    bool StartMission(const char* id, int difficulty, bool briefing);
    // The window the game opens instead of this one (ZGuiManager::OpenWindow), nullptr: itself.
    const char* WindowInstead(const char* name);
    // True from a start straight into the mission until it runs: the game's windows are not
    // drawn, Requiem's loading screen covers everything.
    bool Hiding();
    // Queued for the next frame; false outside a mission. reason: UTF-8, a key or a text.
    bool FailMission(const char* reason);
    // After the next completed mission, its statistics lead to the main menu: no newspaper, no
    // briefing of the next mission, no profile saved on the way. false: the game's own way.
    bool MainMenuAfterMission(bool on);

    // How the mission ended, once: false when nothing happened since the previous call.
    // completed: the exit was reached; otherwise reason holds what the failure screen shows.
    struct Outcome
    {
        bool completed = false;
        std::string reason; // UTF-8
    };
    bool TakeOutcome(Outcome& out);

    // Objectives of a mission ("M01"): text (UTF-8, "" for the game's own), state -1 the game's
    // own, 0 open, 1 ticked off, 2 hidden. mission empty: every objective back to the game.
    bool SetObjective(const std::string& mission, int number, const std::string& text, int state);
    // The rows the loaded mission's objectives have (briefing or level); 0 if none is loaded.
    int ObjectiveCount();
    // The loaded mission's objectives as its map lists them, the hidden ones left out: a target
    // by the name the briefing gives him, anything else by its own text (UTF-8). Empty in the
    // menus, and when a mod wrote this mission's objectives (it shows them its own way).
    struct ShownObjective
    {
        std::string text;
        bool target = false;
        bool done = false;
    };
    std::vector<ShownObjective> Objectives();

    // The suitcase: the game's item types, exactly those in it while the briefing is shown (the
    // equipment, lock picks, vests and the like, stays as the player chose it unless listed).
    // count < 0: the player chooses again.
    void SetLoadout(const int* types, int count);
    // With the loadout: that weapon brought with exactly these upgrades fitted (~0: the
    // player's). Written to the profile in the briefing, the player's own put back once the
    // mission is over (its debriefing scene) or in the menus.
    bool SetUpgrades(int type, uint64_t fitted);
    struct SuitcaseItem
    {
        int type = 0;
        bool inSuitcase = false;
    };
    // The profile's items on the difficulty being played (empty before a profile is loaded).
    std::vector<SuitcaseItem> Suitcase();
}
