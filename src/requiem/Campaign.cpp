#include "Campaign.h"
#include "GameText.h"
#include "Identity.h"
#include "Log.h"
#include "Missions.h"
#include "Pattern.h"
#include "Player.h"
#include "Profiles.h"

#include <MinHook.h>
#include <intrin.h>
#include <windows.h>
#include <map>
#include <algorithm>
#include <vector>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace
{
    constexpr int LEVEL_COUNT = 13;
    constexpr uint32_t LEVEL_STRIDE = 0x20; // the level table: its id ("M01") first

    // ZLevelLinking::GetLevelName(int): "M01" for a level's index, from the table.
    const uint8_t* g_levelTable = nullptr;
    // ZLevelList::Select(int row) (__thiscall, "this" unused): row 0 is the hideout, row n the
    // level of index n - 1.
    using FnSelect = void(__fastcall*)(void* list, void* edx, int row);
    FnSelect g_select = nullptr;
    constexpr int SLOT_SELECT = 3;

    // ZHM3LevelControl (every level's own class shares both): MissionFailed(const char* reason)
    // and CompleteLevel().
    using FnFailed = void(__fastcall*)(void* level, void* edx, const char* reason);
    using FnComplete = void(__fastcall*)(void* level, void* edx);
    FnFailed o_Failed = nullptr;
    FnComplete o_Complete = nullptr;
    const void* g_failedCode = nullptr;
    constexpr int SLOT_FAILED = 0xF0 / 4, SLOT_COMPLETE = 0xFC / 4;
    constexpr uint32_t LEVEL_CONTROL = 0xA48; // ZHM3GameData::m_LevelControl

    // ZHM3BriefingControl in the game data: which objectives are hidden, which ticked off.
    uint32_t g_briefing = 0;
    constexpr uint32_t BRIEFING_HIDDEN = 0x71, BRIEFING_DONE = 0x72;

    // ResourceCollection::GetResourceText(base, key), hooked once the table exists.
    using FnText = const char*(__fastcall*)(void* table, void* edx, const char* base, const char* key);
    FnText o_Text = nullptr;
    bool g_textHooked = false;

    // The profile (ZLevelLinking + 8): four difficulties, the one played, the suitcase.
    constexpr uint32_t PROFILE = 8, DIFFICULTIES = 0x40, STRIDE = 0x16F0, CURRENT = 0x5C04;
    constexpr uint32_t SUITCASE_COUNT = 0x2C, ITEM_COUNT = 0x30, ITEMS = 0xDE0, ITEM_SIZE = 0x20;
    constexpr uint32_t ITEM_IN_SUITCASE = 0x18;
    constexpr int MAX_ITEMS = 64;

    // 47's equipment, which a loadout leaves as the player chose it: lock picks, the bomb's
    // and the suitcase's upgrades' holders, vests, painkillers, binocular optics, adrenaline.
    bool Equipment(int type)
    {
        return type == 1 || type == 61 || type == 174 || type == 265 || type == 266 || type == 267;
    }

    // Straight into the mission (StartMission without the briefing): the briefing's first window
    // is replaced by the weapon selection, never drawn, whose "Start mission" button
    // (ZCheckForNonConcealableWeapons) is caught as the game builds it, then pressed by Requiem
    // past its "weapons that cannot be hidden" question: what the button does after it (the
    // selected weapons' hashes stored, then the NextScene loaded, ZLoadScene) is the game's own.
    // Requiem's loading screen covers the whole way, the game's loading sequence included.
    using FnConstruct = void*(__fastcall*)(void* self, void* edx);
    using FnLaunch = void(__fastcall*)(void* self, void* edx, int event, int a, int b);
    FnConstruct o_LaunchConstruct = nullptr;
    FnLaunch g_launch = nullptr;              // the button's press, the question left out
    void* const* g_launchVtable = nullptr;
    std::atomic<void*> g_launchButton{nullptr};
    constexpr uint32_t BUTTON_EVENT = 0x6C;   // the event the button answers to
    enum class Direct
    {
        Off,
        Briefing, // the briefing scene is loading: its first window becomes the weapon selection
        Button,   // the weapon selection opened: waiting for its button
        Loading,  // pressed: the mission loads
    };
    std::atomic<Direct> g_direct{Direct::Off};
    ULONGLONG g_directSince = 0;
    // The weapon selection must run a moment before its button is pressed: it is what builds
    // the custom weapons' models (the Silverballer and its upgrades). Pressed as soon as it
    // existed, the Silverballer came into the mission invisible, in the hand as in the
    // inventory. 2 s, measured enough, under Requiem's loading screen.
    constexpr ULONGLONG WEAPONS_SETTLE_MS = 2000;
    ULONGLONG g_buttonSince = 0;            // the weapon selection opened
    ULONGLONG g_directInMission = 0;          // the mission's first frame, the cover lifted a moment later

    std::mutex g_lock;
    std::string g_startId;
    int g_startDifficulty = -1;
    bool g_startBriefing = true;
    bool g_starting = false;
    std::string g_failReason; // the game's encoding
    bool g_failing = false;
    std::vector<Campaign::Outcome> g_outcomes;

    // A mod's objective, in both encodings the game's texts may use: the text lookup hands the
    // game one of these buffers, which never move (a std::string would, when changed).
    struct Objective
    {
        char utf8[128] = {};   // empty: the game's own
        char legacy[128] = {}; // Windows-1252, else 1251, else the UTF-8 again
        int state = -1;
    };
    std::string g_objectiveMission; // the mission they belong to ("M01"); empty: none
    Objective g_objectives[6];
    std::atomic<bool> g_anyText{false};

    // The encoding of the game's texts, read in its own objectives (they hold accents in every
    // language but English): 1 UTF-8, 0 a code page, -1 not known yet. Measured on the French
    // version: the briefing decodes UTF-8 (a Windows-1252 "é" swallowed the two bytes after it,
    // the end of the string included). Unknown, UTF-8 it is: English is plain ASCII either way.
    std::atomic<int> g_utf8{-1};

    // 1: some multibyte UTF-8 and nothing broken; 0: a byte above 127 that is not UTF-8; -1 ASCII only.
    int Utf8Kind(const char* s)
    {
        __try
        {
            int kind = -1;
            for (const unsigned char* b = reinterpret_cast<const unsigned char*>(s); b && *b; ++b)
            {
                if (*b < 0x80)
                    continue;
                const int follow = (*b & 0xE0) == 0xC0 ? 1 : (*b & 0xF0) == 0xE0 ? 2 : (*b & 0xF8) == 0xF0 ? 3 : -1;
                if (follow < 0)
                    return 0;
                for (int i = 1; i <= follow; ++i)
                    if ((b[i] & 0xC0) != 0x80)
                        return 0;
                b += follow;
                kind = 1;
            }
            return kind;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    // UTF-8 cut to at most size bytes, never inside a character.
    void PutUtf8(const std::string& text, char* out, size_t size)
    {
        size_t n = std::min(text.size(), size - 1);
        while (n > 0 && n < text.size() && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80)
            --n;
        std::memcpy(out, text.data(), n);
        out[n] = 0;
    }

    std::vector<int> g_loadout;
    bool g_loadoutOn = false;
    std::string g_loadoutScene; // the briefing the loadout was last reported for

    // A mod's upgrades for some of 47's weapons (type -> fitted mask), and what the profile had
    // before they were written: its fitted mask, and the bits written that it had not bought.
    std::map<int, uint64_t> g_upgrades;
    struct UpgradeSaved
    {
        int difficulty;
        int type;
        uint64_t fitted;
        uint64_t added;
    };
    std::vector<UpgradeSaved> g_upgradesSaved;
    constexpr uint32_t ITEM_FITTED = 8, ITEM_BOUGHT = 0x10;

    template <typename T>
    bool Read(const void* address, T& out)
    {
        __try
        {
            out = *static_cast<const T*>(address);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // UTF-8 to a code page: Windows-1252 (the western versions), else Windows-1251 (the
    // Russian one), when every character has a place in it; for a game whose texts are not UTF-8.
    std::string GameEncoding(const std::string& utf8)
    {
        const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
        if (size <= 1)
            return utf8;
        std::wstring wide(size_t(size), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, wide.data(), size);
        for (UINT page : {1252u, 1251u})
        {
            BOOL lost = FALSE;
            const int out = WideCharToMultiByte(page, WC_NO_BEST_FIT_CHARS, wide.c_str(), -1, nullptr, 0, nullptr, &lost);
            if (lost || out <= 1)
                continue;
            std::string text(size_t(out - 1), '\0');
            WideCharToMultiByte(page, WC_NO_BEST_FIT_CHARS, wide.c_str(), -1, text.data(), out, nullptr, nullptr);
            return text;
        }
        return utf8;
    }

    bool CopyString(const char* text, char* out, size_t size)
    {
        out[0] = 0;
        if (!text)
            return false;
        __try
        {
            size_t i = 0;
            for (; i + 1 < size && text[i]; ++i)
                out[i] = text[i];
            out[i] = 0;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            out[0] = 0;
            return false;
        }
    }

    std::string LevelId(int index)
    {
        const char* id = nullptr;
        char copy[8];
        if (!g_levelTable || index < 0 || index >= LEVEL_COUNT ||
            !Read(g_levelTable + index * LEVEL_STRIDE, id) || !CopyString(id, copy, sizeof(copy)))
            return {};
        return copy;
    }

    int LevelIndex(const char* id)
    {
        for (int i = 0; i < LEVEL_COUNT; ++i)
            if (_stricmp(LevelId(i).c_str(), id) == 0)
                return i;
        return -1;
    }

    // "M01\M01_main.gms" and "M01\M01_Premission.gms" give "M01"; the menus give "".
    std::string SceneMission(const std::string& scene)
    {
        const size_t slash = scene.find_first_of("\\/");
        if (slash == std::string::npos || slash < 2 || (scene[0] != 'M' && scene[0] != 'm'))
            return {};
        const std::string id = scene.substr(0, slash);
        return LevelIndex(id.c_str()) >= 0 ? id : std::string();
    }

    bool IsBriefing(const std::string& scene)
    {
        std::string lower = scene;
        for (char& c : lower)
            c = char(tolower(static_cast<unsigned char>(c)));
        return lower.find("premission") != std::string::npos;
    }

    uint8_t* LevelControl()
    {
        const uint8_t* game = Player::GameData();
        uint8_t* level = nullptr;
        return game && Read(game + LEVEL_CONTROL, level) ? level : nullptr;
    }

    // --- Hooks ----------------------------------------------------------------------------

    void* __fastcall h_LaunchConstruct(void* self, void* edx)
    {
        void* made = o_LaunchConstruct(self, edx);
        // The briefing's windows may all be built with its scene, before the first one opens.
        const Direct step = g_direct.load();
        if (step == Direct::Briefing || step == Direct::Button)
        {
            g_launchButton = self;
            Log::Write("Campaign: the weapon selection's button made (%s)", step == Direct::Briefing ? "with the scene" : "with its window");
        }
        return made;
    }

    bool CallLaunch(void* button)
    {
        __try
        {
            if (*static_cast<void* const* const*>(button) != g_launchVtable)
                return false;
            const int event = *reinterpret_cast<const int*>(static_cast<const uint8_t*>(button) + BUTTON_EVENT);
            g_launch(button, nullptr, event, 0, 0);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    void DirectOff(const char* why)
    {
        if (g_direct.load() == Direct::Off)
            return;
        g_direct = Direct::Off;
        g_launchButton = nullptr;
        Log::Write("Campaign: straight into the mission: %s", why);
    }

    // Each frame: the button pressed once caught (the loadout is written by then), the cover
    // lifted once the mission runs; never more than 60 s, whatever happens.
    void FollowDirect(const std::string& scene)
    {
        const Direct step = g_direct.load();
        if (step == Direct::Off)
            return;
        const ULONGLONG now = GetTickCount64();
        if (now - g_directSince > 60000)
        {
            DirectOff("still not in the mission after 60 s, the game's screens are shown again");
            return;
        }
        if (step == Direct::Button && IsBriefing(scene) && now - g_buttonSince >= WEAPONS_SETTLE_MS)
            if (void* button = g_launchButton.load())
            {
                g_launchButton = nullptr;
                if (CallLaunch(button))
                {
                    g_direct = Direct::Loading;
                    Log::Write("Campaign: the mission loads, the briefing skipped (%llu ms)", now - g_directSince);
                }
                else
                    DirectOff("the weapon selection's button could not be pressed");
            }
        if (step == Direct::Loading && Player::InMission() && !IsBriefing(scene))
        {
            if (!g_directInMission)
                g_directInMission = now;
            else if (now - g_directInMission > 700)
            {
                g_directInMission = 0;
                DirectOff("in the mission");
            }
        }
    }

    void __fastcall h_Failed(void* level, void* edx, const char* reason)
    {
        Campaign::Outcome outcome;
        outcome.completed = false;
        std::string text;
        if (reason && GameText::Get("", reason, text))
            outcome.reason = text;
        else if (char copy[256]; reason && CopyString(reason, copy, sizeof(copy)))
            outcome.reason = copy;
        Log::Write("Campaign: mission failed (%s)", reason ? outcome.reason.c_str() : "no reason");
        {
            std::lock_guard lock(g_lock);
            if (g_outcomes.size() < 8)
                g_outcomes.push_back(outcome);
        }
        o_Failed(level, edx, reason);
    }

    void __fastcall h_Complete(void* level, void* edx)
    {
        Log::Write("Campaign: mission completed");
        {
            std::lock_guard lock(g_lock);
            if (g_outcomes.size() < 8)
                g_outcomes.push_back({true, {}});
        }
        o_Complete(level, edx);
    }

    // "/M01/MissionObjectives/2/Objective": the mod's text for objective 2 of M01.
    const char* ObjectiveText(const char* key)
    {
        if (!key || key[0] != '/')
            return nullptr;
        const char* rest = std::strstr(key, "/MissionObjectives/");
        if (!rest)
            return nullptr;
        const int number = rest[19] - '0';
        if (number < 1 || number > 6 || std::strcmp(rest + 20, "/Objective") != 0)
            return nullptr;
        std::lock_guard lock(g_lock);
        const size_t length = size_t(rest - key - 1);
        if (g_objectiveMission.size() != length || _strnicmp(key + 1, g_objectiveMission.c_str(), length) != 0)
            return nullptr;
        const Objective& o = g_objectives[number - 1];
        if (!o.utf8[0])
            return nullptr;
        return g_utf8.load() == 0 ? o.legacy : o.utf8;
    }

    bool EmptyBase(const char* base)
    {
        __try
        {
            return !base || !base[0];
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    const char* __fastcall h_Text(void* table, void* edx, const char* base, const char* key)
    {
        char copy[200];
        if (g_anyText.load(std::memory_order_relaxed) && EmptyBase(base) && CopyString(key, copy, sizeof(copy)))
            if (const char* text = ObjectiveText(copy))
            {
                // The game's own text for that row tells its encoding, once.
                if (g_utf8.load() < 0)
                {
                    const int kind = Utf8Kind(o_Text(table, edx, base, key));
                    if (kind >= 0)
                    {
                        g_utf8 = kind;
                        Log::Write("Campaign: the game's texts are %s", kind ? "UTF-8" : "in a code page");
                    }
                    text = ObjectiveText(copy);
                }
                return text;
            }
        // The profiles' path, in English (Profiles.h): the same function, hooked once.
        return Profiles::FilterLookup(o_Text, table, edx, base, key, _ReturnAddress());
    }

    bool Hook(const void* target, void* detour, void** original, const char* name)
    {
        MH_STATUS s = MH_CreateHook(const_cast<void*>(target), detour, original);
        if (s == MH_OK)
            s = MH_EnableHook(const_cast<void*>(target));
        Log::Write("Hook %-34s %s (%s)", name, s == MH_OK ? "installed" : "FAILED", MH_StatusToString(s));
        return s == MH_OK;
    }

    // After a completed mission the game loads, one after the other, the mission's statistics
    // (Mxx_postmission), its newspaper (Mxx_News), then the next briefing, saving the profile on
    // the way (ZLevelLinking::GetNextSceneName). A mod may want its player back in the main menu
    // right after the statistics: every scene is loaded through the engine data's LoadScene
    // (slot read from the podium's own call, LoadScene("HitmanBloodmoney") after the credits),
    // and the newspaper's name is swapped there for the main menu's, as the podium does.
    using FnLoadScene = int(__fastcall*)(void* engine, void* edx, const char* name);
    FnLoadScene o_LoadScene = nullptr;
    uint32_t g_loadSceneSlot = 0;
    const char* g_mainMenuScene = nullptr; // "HitmanBloodmoney", the game's own string
    std::atomic<bool> g_menuAfterMission{false};
    bool g_loadSceneHooked = false;

    bool EndsWith(const char* text, const char* end)
    {
        const size_t a = strlen(text), b = strlen(end);
        return a >= b && _stricmp(text + a - b, end) == 0;
    }

    int __fastcall h_LoadScene(void* engine, void* edx, const char* name)
    {
        if (name && g_menuAfterMission.load() && EndsWith(name, "_News"))
        {
            g_menuAfterMission = false;
            Log::Write("Campaign: \"%s\" replaced by the main menu (asked by a mod)", name);
            name = g_mainMenuScene;
        }
        return o_LoadScene(engine, edx, name);
    }

    // --- The game thread's part ---------------------------------------------------------

    bool CallSelect(int row)
    {
        __try
        {
            g_select(nullptr, nullptr, row);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool CallFailed(void* level, const char* reason)
    {
        __try
        {
            const auto fn = reinterpret_cast<FnFailed>((*static_cast<void***>(level))[SLOT_FAILED]);
            if (fn != g_failedCode)
                return false;
            fn(level, nullptr, reason);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    void Start()
    {
        std::string id;
        int difficulty;
        {
            std::lock_guard lock(g_lock);
            if (!g_starting)
                return;
            g_starting = false;
            id = g_startId;
            difficulty = g_startDifficulty;
        }
        const int index = LevelIndex(id.c_str());
        if (Player::InMission() || index < 0 || !g_select || !Missions::LevelLinking())
        {
            Log::Write("Campaign: %s not started (%s)", id.c_str(),
                       Player::InMission() ? "a mission is loaded" : "no profile loaded");
            return;
        }
        if (difficulty >= 0 && difficulty <= 3 && !Missions::SetDifficulty(difficulty))
            Log::Write("Campaign: difficulty %d not set", difficulty);
        bool briefing;
        {
            std::lock_guard lock(g_lock);
            briefing = g_startBriefing;
        }
        if (!briefing && (!g_launch || !o_LaunchConstruct))
        {
            briefing = true;
            Log::Write("Campaign: the briefing cannot be skipped (weapon selection's button not found)");
        }
        Log::Write("Campaign: starting %s (difficulty %d%s)", id.c_str(), Missions::Difficulty(),
                   briefing ? "" : ", straight into the mission");
        if (!briefing)
        {
            g_launchButton = nullptr;
            g_directSince = GetTickCount64();
            g_directInMission = 0;
            g_direct = Direct::Briefing;
        }
        if (!CallSelect(index + 1))
        {
            Log::Write("Campaign: starting %s faulted", id.c_str());
            DirectOff("the mission did not start");
        }
    }

    void Fail()
    {
        std::string reason;
        {
            std::lock_guard lock(g_lock);
            if (!g_failing)
                return;
            g_failing = false;
            reason = g_utf8.load() == 0 ? GameEncoding(g_failReason) : g_failReason;
        }
        void* level = LevelControl();
        if (!Player::InMission() || !level || !CallFailed(level, reason.c_str()))
            Log::Write("Campaign: the mission could not be failed");
    }

    void WriteObjectiveBits(uint8_t* briefing, const int* states)
    {
        __try
        {
            uint8_t& hidden = briefing[BRIEFING_HIDDEN];
            uint8_t& done = briefing[BRIEFING_DONE];
            for (int i = 0; i < 6; ++i)
            {
                if (states[i] < 0)
                    continue;
                const uint8_t bit = uint8_t(1u << i);
                hidden = states[i] == 2 ? uint8_t(hidden | bit) : uint8_t(hidden & ~bit);
                done = states[i] == 1 ? uint8_t(done | bit) : uint8_t(done & ~bit);
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    // The mod's ticked and hidden objectives, over what the level's scripts set.
    void ApplyObjectives(const std::string& mission)
    {
        uint8_t* game = Player::GameData();
        if (!game || !g_briefing || mission.empty())
            return;
        int states[6];
        {
            std::lock_guard lock(g_lock);
            if (_stricmp(mission.c_str(), g_objectiveMission.c_str()) != 0)
                return;
            for (int i = 0; i < 6; ++i)
                states[i] = g_objectives[i].state;
        }
        WriteObjectiveBits(game + g_briefing, states);
    }

    uint8_t* PlayedDifficulty()
    {
        uint8_t* linking = Missions::LevelLinking();
        int current = -1;
        if (!linking || !Read(linking + PROFILE + CURRENT, current) || current < 0 || current > 3)
            return nullptr;
        return linking + PROFILE + DIFFICULTIES + current * STRIDE;
    }

    // Puts exactly those types in the suitcase; returns how many are in it (-1 on a fault).
    int WriteSuitcase(uint8_t* diff, const int* types, int typeCount, int& count)
    {
        __try
        {
            count = *reinterpret_cast<const int*>(diff + ITEM_COUNT);
            if (count < 0 || count > MAX_ITEMS)
                return -1;
            int inSuitcase = 0;
            for (int i = 0; i < count; ++i)
            {
                uint8_t* item = diff + ITEMS + i * ITEM_SIZE;
                const int type = *reinterpret_cast<const int*>(item);
                bool wanted = false;
                for (int t = 0; t < typeCount; ++t)
                    wanted = wanted || types[t] == type;
                if (!wanted && Equipment(type))
                    wanted = item[ITEM_IN_SUITCASE] != 0;
                item[ITEM_IN_SUITCASE] = wanted ? 1 : 0;
                inSuitcase += wanted ? 1 : 0;
            }
            *reinterpret_cast<int*>(diff + SUITCASE_COUNT) = inSuitcase;
            return inSuitcase;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    uint8_t* FindItem(uint8_t* diff, int type)
    {
        __try
        {
            const int count = *reinterpret_cast<const int*>(diff + ITEM_COUNT);
            for (int i = 0; i >= 0 && i < count && i < MAX_ITEMS; ++i)
            {
                uint8_t* item = diff + ITEMS + i * ITEM_SIZE;
                if (*reinterpret_cast<const int*>(item) == type)
                    return item;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        return nullptr;
    }

    bool WriteMasks(uint8_t* item, uint64_t fitted, uint64_t bought)
    {
        __try
        {
            *reinterpret_cast<uint64_t*>(item + ITEM_FITTED) = fitted;
            *reinterpret_cast<uint64_t*>(item + ITEM_BOUGHT) = bought;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // The mod's upgrades on the weapons of the loadout, the profile's own kept aside once.
    void ApplyUpgrades(uint8_t* diff, const std::vector<int>& loadout)
    {
        const int difficulty = Missions::Difficulty();
        std::map<int, uint64_t> upgrades;
        {
            std::lock_guard lock(g_lock);
            upgrades = g_upgrades;
        }
        for (const auto& [type, fitted] : upgrades)
        {
            if (std::find(loadout.begin(), loadout.end(), type) == loadout.end())
                continue;
            uint8_t* item = FindItem(diff, type);
            uint64_t was = 0, bought = 0;
            if (!item || !Read(item + ITEM_FITTED, was) || !Read(item + ITEM_BOUGHT, bought))
                continue;
            if (was == fitted && (bought & fitted) == fitted)
                continue;
            const bool kept = std::any_of(g_upgradesSaved.begin(), g_upgradesSaved.end(), [&](const UpgradeSaved& s)
                                          { return s.type == type && s.difficulty == difficulty; });
            if (!kept)
                g_upgradesSaved.push_back({difficulty, type, was, fitted & ~bought});
            else
                for (UpgradeSaved& s : g_upgradesSaved)
                    if (s.type == type && s.difficulty == difficulty)
                        s.added |= fitted & ~bought;
            if (WriteMasks(item, fitted, bought | fitted) && !kept)
                Log::Write("Campaign: item %d brought with upgrades %llx (the player's %llx kept aside)", type,
                           (unsigned long long)fitted, (unsigned long long)was);
        }
    }

    // Out of the briefing and of the mission: the player's own upgrades back in the profile.
    void GiveUpgradesBack()
    {
        if (g_upgradesSaved.empty())
            return;
        uint8_t* linking = Missions::LevelLinking();
        if (!linking)
            return;
        for (const UpgradeSaved& s : g_upgradesSaved)
        {
            uint8_t* item = FindItem(linking + PROFILE + DIFFICULTIES + s.difficulty * STRIDE, s.type);
            uint64_t bought = 0;
            if (item && Read(item + ITEM_BOUGHT, bought) && WriteMasks(item, s.fitted, bought & ~s.added))
                Log::Write("Campaign: item %d has the player's upgrades again", s.type);
        }
        g_upgradesSaved.clear();
    }

    // Every briefing frame: exactly the loadout's items in the suitcase.
    void ApplyLoadout(const std::string& scene)
    {
        uint8_t* diff = PlayedDifficulty();
        if (!diff)
            return;
        std::vector<int> loadout;
        {
            std::lock_guard lock(g_lock);
            if (!g_loadoutOn)
                return;
            loadout = g_loadout;
        }
        int count = 0;
        const int inSuitcase = WriteSuitcase(diff, loadout.data(), int(loadout.size()), count);
        if (inSuitcase < 0)
            return;
        ApplyUpgrades(diff, loadout);
        if (scene != g_loadoutScene)
        {
            g_loadoutScene = scene;
            Log::Write("Campaign: loadout of %d item(s) imposed in the briefing (%d of %d in the suitcase)",
                       int(loadout.size()), inSuitcase, count);
        }
    }
}

bool Campaign::Install()
{
    const Pattern::Region image = Pattern::GameImage();
    // The podium: mov eax, [g_pSysInterface] / mov ecx, [eax+engine] / mov edx, [ecx] /
    // push "HitmanBloodmoney" / call [edx+LoadScene] / mov eax, [g_pGameData] /
    // mov ecx, [eax+A40h] (47) / mov ecx, [ecx+B50h] (his camera control)
    if (const uint8_t* podium = Pattern::Find(image,
            "A1 ?? ?? ?? ?? 8B 88 B8 00 00 00 8B 11 68 ?? ?? ?? ?? FF 92 ?? ?? 00 00 A1 ?? ?? ?? ?? 8B 88 40 0A 00 00 "
            "8B 89 50 0B 00 00", "the podium's LoadScene"))
    {
        g_mainMenuScene = *reinterpret_cast<const char* const*>(podium + 14);
        g_loadSceneSlot = *reinterpret_cast<const uint32_t*>(podium + 20);
    }
    // ZLevelLinking::GetLevelName: if (0 <= i < 13) return table[i].name.
    const uint8_t* name = Pattern::Find(image, "8B 44 24 04 85 C0 7C ?? 83 F8 0D 7D ?? C1 E0 05 8B 80 ?? ?? ?? ?? C2 04 00",
                                        "ZLevelLinking::GetLevelName");
    if (name)
        g_levelTable = *reinterpret_cast<const uint8_t* const*>(name + 18);

    if (void* const* list = Pattern::Vtable(image, "ZLevelList"))
        g_select = reinterpret_cast<FnSelect>(list[SLOT_SELECT]);
    Log::Write("Campaign: level table %p (%s), ZLevelList::Select %p", static_cast<const void*>(g_levelTable),
               LevelId(1).c_str(), reinterpret_cast<void*>(g_select));

    bool ok = g_levelTable && g_select;

    // The weapon selection's "Start mission" button: its constructor (the only code that writes
    // its table) and, in its press, the call that follows the question about weapons that cannot
    // be hidden: mov ecx, edi / call <press> / pop edi / pop esi / pop ebp.
    if (void* const* button = Pattern::Vtable(image, "ZCheckForNonConcealableWeapons"))
    {
        g_launchVtable = button;
        const uint8_t* press = static_cast<const uint8_t*>(button[3]);
        for (int i = 0; press && i < 0x90 && !g_launch; ++i)
            if (press[i] == 0x8B && press[i + 1] == 0xCF && press[i + 2] == 0xE8 && press[i + 7] == 0x5F &&
                press[i + 8] == 0x5E && press[i + 9] == 0x5D)
                g_launch = reinterpret_cast<FnLaunch>(const_cast<uint8_t*>(Pattern::RelativeTarget(press + i + 2)));
        uint8_t store[6] = {0xC7, 0x06};
        std::memcpy(store + 2, &button, 4);
        if (const uint8_t* at = Pattern::FindBytes(image, store))
            for (const uint8_t* p = at; p > at - 0x60; --p)
                if (p[0] == 0x6A && p[1] == 0xFF && p[2] == 0x68)
                {
                    Hook(p, reinterpret_cast<void*>(&h_LaunchConstruct), reinterpret_cast<void**>(&o_LaunchConstruct),
                         "ZCheckForNonConcealableWeapons ctor");
                    break;
                }
    }
    if (!g_launch || !o_LaunchConstruct)
        Log::Write("Campaign: the weapon selection's button not found: missions start on their briefing");
    if (void* const* level = Pattern::Vtable(image, "ZHM3LevelControl"))
    {
        g_failedCode = level[SLOT_FAILED];
        // MissionFailed starts with "m_iSomething = 0" (mov [ecx+30h], 0).
        const auto* code = static_cast<const uint8_t*>(g_failedCode);
        if (code && code[0] == 0xC7 && code[1] == 0x41)
            ok = Hook(g_failedCode, reinterpret_cast<void*>(&h_Failed), reinterpret_cast<void**>(&o_Failed),
                      "ZHM3LevelControl::MissionFailed") && ok;
        else
            ok = false, g_failedCode = nullptr;
        ok = Hook(level[SLOT_COMPLETE], reinterpret_cast<void*>(&h_Complete), reinterpret_cast<void**>(&o_Complete),
                  "ZHM3LevelControl::CompleteLevel") && ok;
    }
    else
        ok = false;

    // ZHM3Objectives::Setup: lea ebp, [game + LevelLinking]; lea esi, [game + BriefingControl].
    const uint8_t* setup = Pattern::Find(image, "8B F9 8D 4C 24 2C 89 7C 24 14 8D A8 ?? ?? ?? ?? 8D B0 ?? ?? ?? ??",
                                         "ZHM3Objectives::Setup");
    if (setup)
    {
        const uint32_t offset = *reinterpret_cast<const uint32_t*>(setup + 18);
        if (offset > 0x1000 && offset < 0x10000)
            g_briefing = offset;
    }
    return ok && g_briefing;
}

void Campaign::Frame()
{
    // The engine data's LoadScene, hooked once the engine data exists.
    if (!g_loadSceneHooked && g_loadSceneSlot)
        if (uint8_t* sys = Player::SystemInterface())
            if (void* engine = *reinterpret_cast<void**>(sys + 0xB8))
            {
                g_loadSceneHooked = true;
                Hook((*reinterpret_cast<void* const* const*>(engine))[g_loadSceneSlot / 4],
                     reinterpret_cast<void*>(&h_LoadScene), reinterpret_cast<void**>(&o_LoadScene),
                     "ZEngineData::LoadScene");
            }
    // The text lookup is a function of the game's, but its table exists only once the engine
    // has started.
    if (!g_textHooked)
        if (void* code = GameText::LookupCode())
        {
            g_textHooked = true;
            Hook(code, reinterpret_cast<void*>(&h_Text), reinterpret_cast<void**>(&o_Text),
                 "ResourceCollection::GetResourceText");
        }
    Start();
    Fail();
    const std::string scene = Player::SceneName();
    FollowDirect(scene);
    const std::string mission = SceneMission(scene);
    if (Player::InMission())
        ApplyObjectives(mission);
    static std::string listed; // the briefing whose suitcase was written to the log
    if (IsBriefing(scene))
    {
        ApplyLoadout(scene);
        if (scene != listed)
        {
            listed = scene;
            std::string items;
            for (const SuitcaseItem& item : Suitcase())
                items += " " + std::to_string(item.type) + (item.inSuitcase ? "*" : "");
            Log::Write("Campaign: briefing %s, difficulty %d, 47's items (* in the suitcase):%s", scene.c_str(),
                       Missions::Difficulty(), items.c_str());
        }
    }
    else
    {
        g_loadoutScene.clear();
        listed.clear();
        // In the menus, or as soon as the mission is over (its debriefing scene, before the game
        // writes the profile): a restart keeps them, it reloads the mission's own scene.
        std::string lower = scene;
        for (char& c : lower)
            c = char(tolower(static_cast<unsigned char>(c)));
        if ((!scene.empty() && mission.empty()) || lower.find("postmission") != std::string::npos)
            GiveUpgradesBack();
    }
}

std::vector<std::string> Campaign::MissionIds()
{
    std::vector<std::string> ids;
    for (int i = 0; i < LEVEL_COUNT; ++i)
        if (std::string id = LevelId(i); !id.empty())
            ids.push_back(id);
    return ids;
}

bool Campaign::StartMission(const char* id, int difficulty, bool briefing)
{
    if (!id || LevelIndex(id) < 0 || Player::InMission() || !g_select)
        return false;
    std::lock_guard lock(g_lock);
    g_startId = id;
    g_startDifficulty = difficulty;
    g_startBriefing = briefing;
    g_starting = true;
    return true;
}

const char* Campaign::WindowInstead(const char* name)
{
    if (g_direct.load() != Direct::Briefing || !name)
        return nullptr;
    if (_stricmp(name, "MissionBriefing") != 0 && _stricmp(name, "BriefingStandalone") != 0)
        return nullptr;
    g_direct = Direct::Button;
    g_buttonSince = GetTickCount64();
    Log::Write("Campaign: \"%s\" replaced by the weapon selection, unseen", name);
    return "WeaponSelectMenu";
}

bool Campaign::Hiding()
{
    return g_direct.load() != Direct::Off;
}

bool Campaign::MainMenuAfterMission(bool on)
{
    if (!o_LoadScene || !g_mainMenuScene)
        return false;
    if (g_menuAfterMission.exchange(on) != on)
        Log::Write("Campaign: after this mission, %s", on ? "the main menu once its statistics are read" : "the game's own way");
    return true;
}

bool Campaign::FailMission(const char* reason)
{
    if (!Player::InMission() || !g_failedCode)
        return false;
    std::lock_guard lock(g_lock);
    // MissionFailed joins it to an empty base: 190 bytes, not cut inside a character.
    char cut[191];
    PutUtf8(reason ? reason : "", cut, sizeof(cut));
    g_failReason = cut;
    g_failing = true;
    return true;
}

bool Campaign::TakeOutcome(Outcome& out)
{
    std::lock_guard lock(g_lock);
    if (g_outcomes.empty())
        return false;
    out = g_outcomes.front();
    g_outcomes.erase(g_outcomes.begin());
    return true;
}

bool Campaign::SetObjective(const std::string& mission, int number, const std::string& text, int state)
{
    std::lock_guard lock(g_lock);
    if (mission.empty())
    {
        g_objectiveMission.clear();
        for (Objective& o : g_objectives)
            o = Objective{};
        g_anyText = false;
        return true;
    }
    if (number < 1 || number > 6 || state < -1 || state > 2 || LevelIndex(mission.c_str()) < 0)
        return false;
    if (_stricmp(mission.c_str(), g_objectiveMission.c_str()) != 0)
    {
        g_objectiveMission = mission;
        for (Objective& o : g_objectives)
            o = Objective{};
    }
    // The game's buffer for a changed objective holds 128: 120 bytes at most.
    Objective& o = g_objectives[number - 1];
    PutUtf8(text, o.utf8, 121);
    PutUtf8(GameEncoding(o.utf8), o.legacy, 121);
    o.state = state;
    bool any = false;
    for (const Objective& each : g_objectives)
        any = any || each.utf8[0];
    g_anyText = any;
    return true;
}

int Campaign::ObjectiveCount()
{
    const std::string mission = SceneMission(Player::SceneName());
    if (mission.empty())
        return 0;
    int count = 0;
    std::string text;
    for (int n = 1; n <= 6; ++n)
        if (GameText::Get("", ("/" + mission + "/MissionObjectives/" + std::to_string(n) + "/Type").c_str(), text))
            count = n;
    return count;
}

std::vector<Campaign::ShownObjective> Campaign::Objectives()
{
    std::vector<ShownObjective> shown;
    const std::string mission = Player::InMission() ? SceneMission(Player::SceneName()) : std::string();
    uint8_t* game = Player::GameData();
    if (mission.empty() || !game || !g_briefing || !GameText::Available())
        return shown;
    {
        std::lock_guard lock(g_lock);
        if (_stricmp(mission.c_str(), g_objectiveMission.c_str()) == 0)
            return shown;
    }
    uint8_t hidden = 0, done = 0;
    if (!Read(game + g_briefing + BRIEFING_HIDDEN, hidden) || !Read(game + g_briefing + BRIEFING_DONE, done))
        return shown;
    for (int n = 1; n <= 6; ++n)
    {
        const std::string base = mission + "/MissionObjectives/" + std::to_string(n);
        std::string type;
        if ((hidden >> (n - 1)) & 1 || !GameText::Get(base.c_str(), "Type", type))
            continue;
        ShownObjective o;
        o.target = type == "T";
        o.done = ((done >> (n - 1)) & 1) != 0;
        if (o.target)
            o.text = Identity::TargetName(mission, n);
        if (o.text.empty())
        {
            o.target = false;
            GameText::Get(base.c_str(), "Objective", o.text);
        }
        if (!o.text.empty())
            shown.push_back(std::move(o));
    }
    return shown;
}

bool Campaign::SetUpgrades(int type, uint64_t fitted)
{
    if (type < 2 || type > 7) // the custom weapons: Silverballer, SMG, shotgun, rifle, sniper rifle, (the sixth)
        return false;
    std::lock_guard lock(g_lock);
    if (fitted == ~0ull)
        g_upgrades.erase(type);
    else
        g_upgrades[type] = fitted;
    return true;
}

void Campaign::SetLoadout(const int* types, int count)
{
    std::lock_guard lock(g_lock);
    g_loadout.clear();
    g_loadoutOn = count >= 0;
    for (int i = 0; types && i < count && i < MAX_ITEMS; ++i)
        g_loadout.push_back(types[i]);
    g_loadoutScene.clear();
}

std::vector<Campaign::SuitcaseItem> Campaign::Suitcase()
{
    std::vector<SuitcaseItem> items;
    const uint8_t* diff = PlayedDifficulty();
    int count = 0;
    if (!diff || !Read(diff + ITEM_COUNT, count) || count < 0 || count > MAX_ITEMS)
        return items;
    for (int i = 0; i < count; ++i)
    {
        SuitcaseItem item;
        uint8_t in = 0;
        if (!Read(diff + ITEMS + i * ITEM_SIZE, item.type) || !Read(diff + ITEMS + i * ITEM_SIZE + ITEM_IN_SUITCASE, in))
            break;
        item.inSuitcase = in != 0;
        items.push_back(item);
    }
    return items;
}
