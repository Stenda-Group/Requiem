// Player options, taken from the game's own developer cheat menu (ZCheatMenu).
//
// The release build still carries the cheat table that ZCheatMenu::Initialize builds
// (name, type, pointer): god mode, invisibility, infinite ammo and clip, the time
// multiplier, and the one-shot functions (give every weapon, complete the level,
// teleport where the camera looks). Requiem reads the pointers out of that function's
// code, by the name of each entry, so nothing depends on a fixed address.
//
//  - god mode: g_iPlayerGodMode, read by the Hitman's virtual IsGodMode;
//  - invisible: g_lInvisible, read by the guards' detection (nobody sees 47);
//  - infinite ammo: ZEngineData::m_bInfAmmo; infinite clip: g_bIsInfClip;
//  - time: ZSysInterface's time multiplier override, applied by the engine on the next
//    frame and reset to -1 (one write is enough);
//  - give all, complete level, teleport (BeamHere): called on the game's thread, at the
//    start of the next frame.
#pragma once

#include <string>
#include <vector>

namespace Player
{
    bool Install();

    // Called by the Flip hook at the start of every frame (game thread).
    void Frame();

    bool Available();         // the cheat table was found
    bool InMission();         // a Hitman exists (a mission is loaded)
    void* HitmanObject();     // ZHitman3 (gameData+0xA40), or nullptr outside a mission
    // 47's matrix and position as MoveToMatPos takes them (GetCenterSphere); false outside a mission.
    // halfHeight: half of his bounding box's height (the position is the centre of his body).
    bool HitmanPlacement(float mat[9], float pos[3], float* halfHeight = nullptr);

    unsigned char* GameData(); // ZHM3GameData, or nullptr before the first level
    unsigned char* SystemInterface(); // g_pSysInterface, or nullptr before the engine is up
    // The cheat menu's "Give some" (CCheat::GiveSome), read by Items; nullptr if not found.
    const unsigned char* GiveSomeCode();

    // Moves 47 so that his feet are at "feet", keeping his orientation (game thread).
    bool MoveHitman(const float feet[3]);

    enum class Action { GiveAll, CompleteLevel, Teleport };
    void Request(Action action);

    // Applies the time scale of the settings (1 = normal) on the next frame.
    void ApplyTimeScale();

    // The scene loaded, from the game's Scenes folder ("M01\M01_main.gms"); empty if unknown.
    std::string SceneName();

    // Places remembered in a scene (kept in Requiem\places.ini, per scene): where 47's feet were.
    struct Place
    {
        char name[32];
        float feet[3];
    };
    std::vector<Place> Places();
    bool RememberPlace();        // 47's feet now, named "Place n"
    void GoToPlace(int index);   // next frame
    void ForgetPlace(int index);
}
