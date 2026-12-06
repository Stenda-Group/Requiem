#include "Arsenal.h"
#include "Game.h"
#include "Log.h"
#include "Missions.h"
#include "Pattern.h"
#include "Settings.h"

#include <MinHook.h>
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace
{
    // The profile (ZLevelLinking + 8, the bytes written to Profile.pro): its name, then four
    // difficulties of 0x16F0 bytes, then the difficulty being played.
    constexpr uint32_t DIFFICULTIES = 0x40, STRIDE = 0x16F0, CURRENT = 0x5C04;
    // In a difficulty: items in the suitcase, items available, the list of those items.
    constexpr uint32_t SUITCASE_COUNT = 0x2C, ITEM_COUNT = 0x30, ITEMS = 0xDE0;
    constexpr int MAX_ITEMS = 64;

    struct Item // sSuitcaseItem
    {
        int32_t type;
        int32_t ammo;
        uint64_t fitted;    // m_lUpgradeMask: the upgrades in use
        uint64_t bought;    // m_lUpgradesAvailable
        uint8_t inSuitcase;
        uint8_t spare[7];   // never read by the game (stack leftovers on disk): Requiem's mark
    };
    static_assert(sizeof(Item) == 0x20);

    // The mark: "RQM", then what Requiem did to the entry.
    constexpr uint8_t MARK[3] = {'R', 'Q', 'M'};
    constexpr uint8_t COMPLETED = 1, ADDED = 2;

    // The weapons the game lets 47 bring home (ZHM3LevelControl, RetainWeaponType): pistols,
    // rifles, sniper rifles and submachine guns found in the missions.
    constexpr int32_t BROUGHT_HOME[] = {11, 12, 13, 16, 17, 18, 19, 22, 23, 24, 25, 26, 27,
                                        29, 30, 31, 32, 33, 34, 35, 36};

    struct Grant
    {
        uint64_t bought = 0, fitted = 0;
    };

    // What the setting gives an item. The five custom weapons (and the dual pistol made from
    // the first): every upgrade bought (EUpgradeType 1 to 46), none fitted for the player. The
    // equipment (ZItemUpgrades): its upgrades bought and fitted, the best one where two
    // exclude each other (the Cratt-Schultz lock pick rather than the improved one).
    Grant GrantOf(int32_t type)
    {
        switch (type)
        {
        case 2: case 3: case 4: case 5: case 6: case 7: return {0x7FFFFFFFFFFEull, 0};
        case 265: return {0x001, 0x001};   // painkillers
        case 266: return {0x002, 0x002};   // binocular optics
        case 1:   return {0x104, 0x100};   // lock picks
        case 174: return {0x488, 0x488};   // kevlar, flak, flexible flak vests
        case 9:   return {0x010, 0x010};   // bomb remote
        case 267: return {0x020, 0x020};   // adrenaline
        case 8:   return {0x040, 0x040};   // extra bomb
        case 61:  return {0x200, 0x200};   // foil-padded suitcase
        default:  return {};
        }
    }

    // What a marked entry really held, kept aside (and in Requiem\arsenal.dat, since a saved
    // game brings back the profile as it was in memory).
    struct Record
    {
        uint8_t kind = 0;
        uint64_t bought = 0, fitted = 0;
        uint8_t spare[7] = {};
        // The player's choices with what was given, as they stood at the last save: the
        // upgrades fitted, an added weapon in the suitcase. Given back at the next start.
        uint64_t chosen = 0;
        uint8_t suitcase = 0;
    };
    std::map<std::string, Record> g_records;
    std::recursive_mutex g_lock;
    std::wstring g_file;
    bool g_dirty = false;
    DWORD g_writtenAt = 0;
    int g_added = -1;
    const char* g_unlockAllName = nullptr; // the game's "UnlockAllUpgrades" string

    std::string Key(const char* profile, int difficulty, int32_t type)
    {
        return std::string(profile) + '\t' + std::to_string(difficulty) + '\t' + std::to_string(type);
    }

    uint8_t KindOf(const Item& item)
    {
        if (std::memcmp(item.spare, MARK, 3) != 0)
            return 0;
        return item.spare[3] == COMPLETED || item.spare[3] == ADDED ? item.spare[3] : 0;
    }

    void Mark(Item& item, uint8_t kind)
    {
        std::memcpy(item.spare, MARK, 3);
        item.spare[3] = kind;
        item.spare[4] = item.spare[5] = item.spare[6] = 0;
    }

    // --- arsenal.dat: one line per record --------------------------------------------------
    void LoadRecords()
    {
        FILE* f = nullptr;
        if (_wfopen_s(&f, g_file.c_str(), L"rb") != 0 || !f)
            return;
        char line[512];
        while (fgets(line, sizeof(line), f))
        {
            char profile[128] = {}, spare[32] = {};
            int difficulty = 0, type = 0, kind = 0, suitcase = 0;
            unsigned long long bought = 0, fitted = 0, chosen = 0;
            if (sscanf_s(line, "%127[^\t]\t%d\t%d\t%d\t%llx\t%llx\t%31s\t%llx\t%d", profile, unsigned(sizeof(profile)),
                         &difficulty, &type, &kind, &bought, &fitted, spare, unsigned(sizeof(spare)), &chosen, &suitcase) < 7)
                continue;
            Record r;
            r.kind = uint8_t(kind);
            r.bought = bought;
            r.fitted = fitted;
            r.chosen = chosen;
            r.suitcase = uint8_t(suitcase != 0);
            for (int i = 0; i < 7 && spare[i * 2] && spare[i * 2 + 1]; ++i)
            {
                unsigned v = 0;
                sscanf_s(spare + i * 2, "%2x", &v);
                r.spare[i] = uint8_t(v);
            }
            g_records[Key(profile, difficulty, type)] = r;
        }
        fclose(f);
        Log::Write("Arsenal: %zu record(s) of what the profiles really hold", g_records.size());
    }

    void WriteRecords()
    {
        FILE* f = nullptr;
        if (_wfopen_s(&f, g_file.c_str(), L"wb") != 0 || !f)
            return;
        for (const auto& [key, r] : g_records)
        {
            char spare[15] = {};
            for (int i = 0; i < 7; ++i)
                sprintf_s(spare + i * 2, 3, "%02x", r.spare[i]);
            fprintf(f, "%s\t%d\t%llx\t%llx\t%s\t%llx\t%d\n", key.c_str(), r.kind, (unsigned long long)r.bought,
                    (unsigned long long)r.fitted, spare, (unsigned long long)r.chosen, r.suitcase);
        }
        fclose(f);
        g_dirty = false;
        g_writtenAt = GetTickCount();
    }

    // --- the profile in memory --------------------------------------------------------------
    struct Difficulty
    {
        int* suitcase;
        int* count;
        Item* items;
    };

    Difficulty DifficultyOf(uint8_t* profile, int d)
    {
        uint8_t* base = profile + DIFFICULTIES + d * STRIDE;
        return {reinterpret_cast<int*>(base + SUITCASE_COUNT), reinterpret_cast<int*>(base + ITEM_COUNT),
                reinterpret_cast<Item*>(base + ITEMS)};
    }

    bool Usable(const uint8_t* profile)
    {
        // A name (no profile loaded: empty) and counts that make sense.
        if (!profile || !profile[0] || std::memchr(profile, 0, 0x40) == nullptr)
            return false;
        for (int d = 0; d < 4; ++d)
        {
            const int count = *reinterpret_cast<const int*>(profile + DIFFICULTIES + d * STRIDE + ITEM_COUNT);
            if (count < 0 || count > MAX_ITEMS)
                return false;
        }
        return true;
    }

    // Completes one difficulty; returns what changed (upgrades and weapons).
    int Unlock(uint8_t* profile, int d)
    {
        const char* name = reinterpret_cast<const char*>(profile);
        Difficulty diff = DifficultyOf(profile, d);
        int changed = 0;
        for (int i = 0; i < *diff.count; ++i)
        {
            Item& item = diff.items[i];
            const Grant grant = GrantOf(item.type);
            const uint8_t kind = KindOf(item);
            if (kind == COMPLETED)
            {
                item.bought |= grant.bought;
                continue;
            }
            if (kind == ADDED || ((grant.bought & ~item.bought) == 0 && (grant.fitted & ~item.fitted) == 0))
                continue;
            // As the profile has it: kept aside, then completed. The upgrades fitted at the last
            // save come back if the profile has not changed since (same purchases, same fitting).
            Record& r = g_records[Key(name, d, item.type)];
            const bool same = r.kind == COMPLETED && r.bought == item.bought && r.fitted == item.fitted;
            const uint64_t chosen = same ? r.chosen : 0;
            r.kind = COMPLETED;
            r.bought = item.bought;
            r.fitted = item.fitted;
            r.chosen = chosen;
            std::memcpy(r.spare, item.spare, 7);
            item.bought |= grant.bought;
            item.fitted = chosen ? chosen : item.fitted | grant.fitted;
            Mark(item, COMPLETED);
            ++changed;
            g_dirty = true;
        }
        for (int32_t type : BROUGHT_HOME)
        {
            bool present = false;
            for (int i = 0; i < *diff.count && !present; ++i)
                present = diff.items[i].type == type;
            if (present || *diff.count >= MAX_ITEMS)
                continue;
            Item item{};
            item.type = type;
            Mark(item, ADDED);
            Record& r = g_records[Key(name, d, type)];
            if (r.kind != ADDED)
                r = Record{};
            r.kind = ADDED;
            // In the suitcase at the last save: put back in it.
            if (r.suitcase)
            {
                item.inSuitcase = 1;
                ++*diff.suitcase;
            }
            diff.items[(*diff.count)++] = item;
            ++changed;
            g_dirty = true;
        }
        return changed;
    }

    // The record of an entry; own: false when it is borrowed (the dual pistol, 3, is made at
    // the start of a mission from a copy of the pistol, 2, and has none of its own).
    Record* RecordOf(const char* name, int d, int32_t type, bool& own)
    {
        auto it = g_records.find(Key(name, d, type));
        own = it != g_records.end();
        if (!own && type == 3)
            it = g_records.find(Key(name, d, 2));
        return it == g_records.end() ? nullptr : &it->second;
    }

    // Puts one difficulty back as the profile really has it; returns the entries put back.
    // forget: the records are dropped (the setting turned off); otherwise (a save) they keep
    // the player's choices for the next start.
    int Restore(uint8_t* profile, int d, bool forget)
    {
        const char* name = reinterpret_cast<const char*>(profile);
        Difficulty diff = DifficultyOf(profile, d);
        std::vector<std::string> dropped;
        int kept = 0, restored = 0;
        for (int i = 0; i < *diff.count; ++i)
        {
            Item item = diff.items[i];
            const uint8_t kind = KindOf(item);
            bool own = false;
            Record* r = kind ? RecordOf(name, d, item.type, own) : nullptr;
            if (kind == ADDED)
            {
                if (item.inSuitcase && *diff.suitcase > 0)
                    --*diff.suitcase;
                if (forget)
                    dropped.push_back(Key(name, d, item.type));
                else if (r && own && r->suitcase != item.inSuitcase)
                {
                    r->suitcase = item.inSuitcase;
                    g_dirty = true;
                }
                ++restored;
                continue;
            }
            if (kind == COMPLETED)
            {
                if (r)
                {
                    const Grant grant = GrantOf(item.type);
                    const uint64_t given = (grant.bought & ~r->bought) | (grant.fitted & ~r->fitted);
                    // Fitted with something given: the profile's own fitting goes to the file,
                    // the player's is remembered for the next start.
                    const uint64_t chosen = (item.fitted & given) ? item.fitted : 0;
                    if (!forget && own && r->chosen != chosen)
                    {
                        r->chosen = chosen;
                        g_dirty = true;
                    }
                    item.bought = r->bought;
                    if (item.fitted & given)
                        item.fitted = r->fitted;
                    std::memcpy(item.spare, r->spare, 7);
                    if (forget && own)
                        dropped.push_back(Key(name, d, item.type));
                }
                else
                {
                    // Nothing kept aside (arsenal.dat removed): left as it is rather than
                    // taking away what may have been bought.
                    Log::Write("Arsenal: no record of item %d (%s, difficulty %d): left as it is", item.type, name, d);
                    std::memset(item.spare, 0, 7);
                }
                ++restored;
            }
            diff.items[kept++] = item;
        }
        for (int i = kept; i < *diff.count; ++i)
            diff.items[i] = Item{};
        *diff.count = kept;
        for (const std::string& key : dropped)
            g_records.erase(key);
        if (!dropped.empty())
            g_dirty = true;
        return restored;
    }

    bool Marked(uint8_t* profile)
    {
        for (int d = 0; d < 4; ++d)
        {
            Difficulty diff = DifficultyOf(profile, d);
            for (int i = 0; i < *diff.count; ++i)
                if (KindOf(diff.items[i]))
                    return true;
        }
        return false;
    }

    uint8_t* Profile()
    {
        uint8_t* linking = Missions::LevelLinking();
        return linking ? linking + 8 : nullptr;
    }

    // Read without trusting the pointers (the profile of a ZSavePC, the game data at start-up).
    bool SafeUsable(const uint8_t* profile)
    {
        __try
        {
            return Usable(profile);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    uint8_t* SafeProfileOfSave(void* save)
    {
        __try
        {
            return *reinterpret_cast<uint8_t**>(static_cast<uint8_t*>(save) + 0x20);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    // --- hooks ------------------------------------------------------------------------------

    // ZSavePC::SaveProfile(bool async): writes m_pProfileData (+0x20), the whole profile.
    using FnSaveProfile = int(__fastcall*)(void* save, void* edx, bool async);
    FnSaveProfile o_SaveProfile = nullptr;

    int __fastcall h_SaveProfile(void* save, void* edx, bool async)
    {
        std::lock_guard lock(g_lock);
        uint8_t* profile = SafeProfileOfSave(save);
        if (async || !SafeUsable(profile) || !Marked(profile))
            return o_SaveProfile(save, edx, async);
        std::vector<uint8_t> memory(profile + DIFFICULTIES, profile + DIFFICULTIES + 4 * STRIDE);
        int restored = 0;
        for (int d = 0; d < 4; ++d)
            restored += Restore(profile, d, false);
        const int result = o_SaveProfile(save, edx, async);
        std::memcpy(profile + DIFFICULTIES, memory.data(), memory.size());
        Log::Write("Arsenal: profile \"%s\" saved as it really is (%d entr%s left out of the file)",
                   reinterpret_cast<const char*>(profile), restored, restored == 1 ? "y" : "ies");
        return result;
    }

    // ZLevelLinking::AddAvailableItem(sSuitcaseItem, bool updateBought). A weapon brought
    // home at the end of a mission arrives with a fitted mask of 0xFFFFFFFF and updateBought
    // set (the hideout's weapon boxes, emptied, use the same mask with updateBought clear):
    // if Requiem had added it, it is now the player's own.
    using FnAddItem = bool(__fastcall*)(void* linking, void* edx, Item item, bool updateBought);
    FnAddItem o_AddItem = nullptr;

    bool __fastcall h_AddItem(void* linking, void* edx, Item item, bool updateBought)
    {
        const bool result = o_AddItem(linking, edx, item, updateBought);
        if (!updateBought || item.fitted != 0xFFFFFFFFull)
            return result;
        std::lock_guard lock(g_lock);
        uint8_t* profile = static_cast<uint8_t*>(linking) + 8;
        if (!SafeUsable(profile))
            return result;
        const int d = *reinterpret_cast<const int*>(profile + CURRENT);
        if (d < 0 || d > 3)
            return result;
        Difficulty diff = DifficultyOf(profile, d);
        for (int i = 0; i < *diff.count; ++i)
        {
            Item& entry = diff.items[i];
            if (entry.type != item.type || KindOf(entry) != ADDED)
                continue;
            std::memset(entry.spare, 0, 7);
            g_records.erase(Key(reinterpret_cast<const char*>(profile), d, item.type));
            g_dirty = true;
            Log::Write("Arsenal: weapon %d brought home: the profile's own now", item.type);
        }
        return result;
    }

    // ZSysInterface::GetOption(name, value*): the upgrade screens ask it for "UnlockAllUpgrades"
    // before refusing an upgrade of a tier the campaign has not reached.
    using FnGetOption = bool(__fastcall*)(void* sys, void* edx, const char* name, char** value);
    FnGetOption o_GetOption = nullptr;

    bool __fastcall h_GetOption(void* sys, void* edx, const char* name, char** value)
    {
        if (name == g_unlockAllName && !value && Config::Get().unlockWeapons)
            return true;
        return o_GetOption(sys, edx, name, value);
    }

    bool Hook(const uint8_t* target, void* detour, void** original, const char* name)
    {
        MH_STATUS s = MH_CreateHook(const_cast<uint8_t*>(target), detour, original);
        if (s == MH_OK)
            s = MH_EnableHook(const_cast<uint8_t*>(target));
        Log::Write("Hook %-34s %s (%s)", name, s == MH_OK ? "installed" : "FAILED", MH_StatusToString(s));
        return s == MH_OK;
    }
}

bool Arsenal::Install()
{
    g_file = Game::RequiemFolder() + L"\\arsenal.dat";
    LoadRecords();
    const Pattern::Region image = Pattern::GameImage();
    // ZSavePC::SaveProfile: if (async) return 0; SaveSettings(); ...
    const uint8_t* save = Pattern::Find(image,
        "64 A1 00 00 00 00 6A FF 68 ?? ?? ?? ?? 50 8A 44 24 10 64 89 25 00 00 00 00 83 EC 0C 84 C0 57 8B F9 74 14 "
        "33 C0 5F 8B 4C 24 0C 64 89 0D 00 00 00 00 83 C4 18 C2 04 00 8B 07 56 8B CF FF 90 80 00 00 00",
        "ZSavePC::SaveProfile");
    // ZLevelLinking::AddAvailableItem: if (count == 64) return false; ...
    const uint8_t* add = Pattern::Find(image,
        "53 55 8B E9 8B 85 ?? ?? ?? ?? 8D 5D 08 69 C0 F0 16 00 00 83 7C 18 70 40 75 07 5D 32 C0 5B C2 24 00",
        "ZLevelLinking::AddAvailableItem");
    // ZWeaponUpgrade::GetState: if (tier > GetCurrentTier() && !GetOption("UnlockAllUpgrades", 0)) return 4;
    const uint8_t* state = Pattern::Find(image,
        "8B 0D ?? ?? ?? ?? 6A 00 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 84 C0 75 ?? 5F 5E 5D B8 04 00 00 00",
        "ZWeaponUpgrade::GetState");
    if (!save || !add || !state)
        return false;
    g_unlockAllName = *reinterpret_cast<const char* const*>(state + 9);
    if (std::strcmp(g_unlockAllName, "UnlockAllUpgrades") != 0)
    {
        Log::Write("Arsenal: the upgrade screen does not ask for UnlockAllUpgrades: not installed");
        return false;
    }
    const uint8_t* option = Pattern::RelativeTarget(state + 13);
    // Each hook stands alone; the unlock itself needs the save to be guarded.
    const bool saved = Hook(save, reinterpret_cast<void*>(&h_SaveProfile), reinterpret_cast<void**>(&o_SaveProfile),
                            "ZSavePC::SaveProfile");
    Hook(add, reinterpret_cast<void*>(&h_AddItem), reinterpret_cast<void**>(&o_AddItem),
         "ZLevelLinking::AddAvailableItem");
    Hook(option, reinterpret_cast<void*>(&h_GetOption), reinterpret_cast<void**>(&o_GetOption),
         "ZSysInterface::GetOption");
    return saved;
}

void Arsenal::Frame()
{
    if (!o_SaveProfile)
        return;
    std::lock_guard lock(g_lock);
    uint8_t* profile = Profile();
    if (!SafeUsable(profile))
    {
        g_added = -1;
        return;
    }
    const bool on = Config::Get().unlockWeapons;
    int changed = 0;
    if (on || Marked(profile))
        for (int d = 0; d < 4; ++d)
            changed += on ? Unlock(profile, d) : Restore(profile, d, true);
    if (changed)
        Log::Write("Arsenal: profile \"%s\": %d entr%s %s", reinterpret_cast<const char*>(profile), changed,
                   changed == 1 ? "y" : "ies", on ? "unlocked (weapons added, upgrades bought)" : "put back as they really are");
    if (changed || g_added < 0)
    {
        int marked = 0;
        for (int d = 0; d < 4; ++d)
        {
            Difficulty diff = DifficultyOf(profile, d);
            for (int i = 0; i < *diff.count; ++i)
                marked += KindOf(diff.items[i]) ? 1 : 0;
        }
        g_added = marked;
    }
    if (g_dirty && GetTickCount() - g_writtenAt > 1000)
        WriteRecords();
}

int Arsenal::Added()
{
    return g_added;
}
