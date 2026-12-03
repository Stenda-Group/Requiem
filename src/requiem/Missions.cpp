#include "Missions.h"
#include "Log.h"
#include "Pattern.h"
#include "Settings.h"

#include <MinHook.h>
#include <cstdint>

namespace
{
    // ZLevelList (8 bytes): its vtable, then m_iNumOfItems (+0x04) = the hideout row,
    // the missions shown, and one more row for the next mission when there is one.
    constexpr int LEVEL_COUNT = 13;
    constexpr int ALL_ROWS = LEVEL_COUNT + 1;

    // ZLevelList::Begin (__thiscall, no argument).
    using FnBegin = void(__fastcall*)(void* list, void* edx);
    FnBegin o_Begin = nullptr;
    bool g_applied = false;

    // ZSetDifficultyLevel::Click (__thiscall, 3 arguments): after a difficulty is chosen,
    // a profile that has not finished the tutorial is sent straight to it (M00); the
    // others get the mission list. The test reads one byte of the profile in place
    // (ZLevelLinking::IsCompleted(0), inlined): pointer to the game data, offset of
    // ZLevelLinking in it, offset of the byte, all three read from the code.
    using FnDifficultyClick = void(__fastcall*)(void* element, void* edx, int event, int subId, void* gui);
    FnDifficultyClick o_DifficultyClick = nullptr;
    uint8_t** g_gameData = nullptr;
    uint32_t g_levelLinking = 0, g_tutorialDone = 0;
    constexpr int EVENT_SELECT = 0x7F;

    void __fastcall h_DifficultyClick(void* element, void* edx, int event, int subId, void* gui)
    {
        uint8_t* flag = nullptr;
        if (event == EVENT_SELECT && Config::Get().unlockMissions && g_gameData && *g_gameData)
            flag = *g_gameData + g_levelLinking + g_tutorialDone;
        if (!flag || *flag)
        {
            o_DifficultyClick(element, edx, event, subId, gui);
            return;
        }
        // The tutorial counts as done for this call only: the mission list opens, and
        // the profile keeps its own value.
        *flag = 1;
        o_DifficultyClick(element, edx, event, subId, gui);
        *flag = 0;
        Log::Write("Difficulty chosen: tutorial not finished by the profile, mission list opened anyway");
    }

    bool Hook(const uint8_t* target, void* detour, void** original, const char* name)
    {
        MH_STATUS s = MH_CreateHook(const_cast<uint8_t*>(target), detour, original);
        if (s == MH_OK)
            s = MH_EnableHook(const_cast<uint8_t*>(target));
        Log::Write("Hook %-34s %s (%s)", name, s == MH_OK ? "installed" : "FAILED", MH_StatusToString(s));
        return s == MH_OK;
    }

    void __fastcall h_Begin(void* list, void* edx)
    {
        o_Begin(list, edx);
        if (!Config::Get().unlockMissions)
            return;
        int& rows = *reinterpret_cast<int*>(static_cast<uint8_t*>(list) + 0x04);
        if (rows < ALL_ROWS)
        {
            Log::Write("Mission list: %d mission(s) unlocked by the profile, all %d shown", rows - 1, LEVEL_COUNT);
            rows = ALL_ROWS;
        }
        g_applied = true;
    }
}

bool Missions::Install()
{
    const Pattern::Region image = Pattern::GameImage();
    // ZLevelList::Begin: m_iNumOfItems = 0, then while (n < 13 && IsCompleted(n)) ++n.
    const uint8_t* begin = Pattern::Find(image,
        "56 57 8B 3D ?? ?? ?? ?? 8B F1 81 C7 ?? ?? ?? ?? C7 46 04 00 00 00 00 8B 46 04 50 8B CF "
        "E8 ?? ?? ?? ?? 84 C0 74 ?? 8B 4E 04 41 8B C1 83 F8 0D",
        "ZLevelList::Begin");
    bool ok = begin && Hook(begin, reinterpret_cast<void*>(&h_Begin), reinterpret_cast<void**>(&o_Begin),
                            "ZLevelList::Begin");

    // ZSetDifficultyLevel::Click: if (event == SELECT) { SetDifficulty(...);
    // mov esi, [gameData]; add esi, levelLinking; ... mov al, [esi + tutorialDone]; test al, al; jne
    const uint8_t* click = Pattern::Find(image,
        "83 7C 24 04 7F 57 8B F9 75 ?? 8B 87 B8 00 00 00 56 8B 35 ?? ?? ?? ?? 81 C6 ?? ?? ?? ?? 50 8B CE "
        "E8 ?? ?? ?? ?? 8A 86 ?? ?? ?? ?? 84 C0 75",
        "ZSetDifficultyLevel::Click");
    if (click)
    {
        g_gameData = *reinterpret_cast<uint8_t** const*>(click + 19);
        g_levelLinking = *reinterpret_cast<const uint32_t*>(click + 25);
        g_tutorialDone = *reinterpret_cast<const uint32_t*>(click + 39);
        ok = Hook(click, reinterpret_cast<void*>(&h_DifficultyClick), reinterpret_cast<void**>(&o_DifficultyClick),
                  "ZSetDifficultyLevel::Click") && ok;
    }
    return ok && click;
}

bool Missions::Applied()
{
    return g_applied;
}
