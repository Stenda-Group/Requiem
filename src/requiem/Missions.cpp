#include "Missions.h"
#include "Log.h"
#include "Pattern.h"
#include "Settings.h"

#include <MinHook.h>
#include <intrin.h>
#include <cstdint>

#pragma intrinsic(_ReturnAddress)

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

    // Free saving. The pause menu's Save button (ZLimitSaves::Click) asks
    // ZLevelLinking::GetSaveLimit for the difficulty's limit - none (-1) on Rookie, 7 on
    // Normal, 3 on Expert, 0 on Professional - and opens the "limit reached" box once the
    // mission's saves reach it. With free_saves on, the button is told there is none. The
    // counter of the pause menu ("saves used / limit", Normal and Expert only, drawn by
    // ZSaveGameCountTextBlock::SetText) is emptied rather than showing "-1".
    using FnSaveLimit = int(__fastcall*)(void* linking, void* edx);
    using FnCountText = void(__fastcall*)(void* block, void* edx);
    using FnSetText = void(__fastcall*)(void* group, void* edx, const char* text);
    FnSaveLimit o_SaveLimit = nullptr;
    FnCountText o_CountText = nullptr;
    const void* g_clickReturn = nullptr; // where GetSaveLimit returns to in the Save button's test
    constexpr uint32_t DIFFICULTY = 0x5C0C;  // in ZLevelLinking: 0 Rookie … 3 Professional
    constexpr uint32_t BLOCK_GROUP = 0x68;   // the text block's ZWINGROUP
    constexpr uint32_t VT_SET_TEXT = 0x260;  // ZWINGROUP::SetText(const char*)

    int __fastcall h_SaveLimit(void* linking, void* edx)
    {
        const int limit = o_SaveLimit(linking, edx);
        // Professional's 0 stays: no saving at all is what that difficulty is.
        if (Config::Get().freeSaves && limit > 0 && _ReturnAddress() == g_clickReturn)
            return -1;
        return limit;
    }

    void __fastcall h_CountText(void* block, void* edx)
    {
        o_CountText(block, edx);
        if (!Config::Get().freeSaves || !g_gameData || !*g_gameData)
            return;
        const int difficulty = *reinterpret_cast<const int*>(*g_gameData + g_levelLinking + DIFFICULTY);
        void* group = *reinterpret_cast<void**>(static_cast<uint8_t*>(block) + BLOCK_GROUP);
        if ((difficulty == 1 || difficulty == 2) && group)
            (*reinterpret_cast<FnSetText*>(*static_cast<uint8_t**>(group) + VT_SET_TEXT))(group, nullptr, "");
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

    // ZLevelLinking::GetSaveLimit: { -1, 7, 3, 0 }[difficulty], built on the stack.
    const uint8_t* limit = Pattern::Find(image,
        "83 EC 10 8B 81 ?? ?? ?? ?? C7 04 24 FF FF FF FF C7 44 24 04 07 00 00 00 C7 44 24 08 03 00 00 00",
        "ZLevelLinking::GetSaveLimit");
    // ZLimitSaves::Click: if (event == activate) { limit = GetSaveLimit(); ...
    const uint8_t* saveClick = Pattern::Find(image,
        "53 8B 5C 24 08 56 8B F1 3B 5E 6C 0F 85 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 57 81 C1 ?? ?? ?? ?? E8",
        "ZLimitSaves::Click");
    // ZSaveGameCountTextBlock::SetText: Rookie and Professional show nothing.
    const uint8_t* count = Pattern::Find(image,
        "6A FF 68 ?? ?? ?? ?? 64 A1 00 00 00 00 50 64 89 25 00 00 00 00 83 EC 10 A1 ?? ?? ?? ?? 57 8B F9 "
        "8D 88 ?? ?? ?? ?? 89 4C 24 04 8B 89 ?? ?? ?? ?? 85 C9 0F 84",
        "ZSaveGameCountTextBlock::SetText");
    if (limit && saveClick && count && click)
    {
        g_clickReturn = saveClick + 0x23;
        ok = Hook(limit, reinterpret_cast<void*>(&h_SaveLimit), reinterpret_cast<void**>(&o_SaveLimit),
                  "ZLevelLinking::GetSaveLimit") &&
             Hook(count, reinterpret_cast<void*>(&h_CountText), reinterpret_cast<void**>(&o_CountText),
                  "ZSaveGameCountTextBlock::SetText") && ok;
    }
    else
        ok = false;
    return ok && click;
}

bool Missions::Applied()
{
    return g_applied;
}

int Missions::Difficulty()
{
    if (!g_gameData || !g_levelLinking)
        return -1;
    __try
    {
        const uint8_t* game = *g_gameData;
        const int difficulty = game ? *reinterpret_cast<const int*>(game + g_levelLinking + DIFFICULTY) : -1;
        return difficulty >= 0 && difficulty <= 3 ? difficulty : -1;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return -1;
    }
}

unsigned char* Missions::LevelLinking()
{
    if (!g_gameData || !g_levelLinking)
        return nullptr;
    __try
    {
        uint8_t* game = *g_gameData;
        return game ? game + g_levelLinking : nullptr;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return nullptr;
    }
}
