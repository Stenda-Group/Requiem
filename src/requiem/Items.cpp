#include "Items.h"
#include "GameText.h"
#include "Log.h"
#include "Pattern.h"
#include "Player.h"

#include <MinHook.h>
#include <windows.h>
#include <map>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace
{
    // What CCheat::GiveSome and CCheat::AddItemToPlayerInventoryByName say, read at Install.
    using FnSceneCom = void*(__thiscall*)(void* engine);
    using FnGetVal = int(__thiscall*)(void* sceneCom, const char* name, int32_t* value);
    using FnRefToPtr = void*(__cdecl*)(int32_t ref);
    using FnClass = uint32_t(__thiscall*)(void* geom);
    using FnNext = void(__thiscall*)(void* group, void** base);
    // CInventory::GiveItem(name): the item made from its template, then put in 47's inventory
    // with its ammunition, searched in the level's weapons, items and equipment groups. The cheat
    // menu's AddGeomToInventory only sends 47 MSG_ADDITEMTOINVENTORY with the template, which
    // he ignores: that message takes an item that exists (one picked up), so nothing came.
    using FnGiveItem = void(__thiscall*)(void* inventory, const char* name);
    constexpr uint32_t SLOT_GIVE_ITEM = 36;
    constexpr const char* GROUPS[] = {"WeaponsGroup", "ItemsGroup", "EquipmentsGroup"};

    struct Code
    {
        void** sysInterface = nullptr; // where g_pSysInterface is kept
        uint32_t engineOffset = 0;     // its engine data
        FnSceneCom sceneCom = nullptr;
        uint32_t getValSlot = 0;
        const char* groupName = nullptr; // "WeaponsGroup"
        FnRefToPtr refToPtr = nullptr;
        uint32_t firstOffset = 0, geomOffset = 0, nameOffset = 0, classSlot = 0, nextSlot = 0;
        const uint32_t* classId = nullptr;   // ZItemTemplate's class id
        const uint32_t* classMask = nullptr; // and the mask its test applies
        void* const* inventoryTable = nullptr; // CInventory's vtable: 47's inventory event
        FnGiveItem giveItem = nullptr;
    } c;
    bool g_available = false;

    struct Entry
    {
        void* geom;
        const char* name;
        Items::Kind kind;
    };

    // The template's class, by its RTTI (the vtable's complete object locator, its type
    // descriptor's name ".?AVZHM3ItemTemplateWeapon@@"): weapons, ammunition (custom ones
    // included), the rest. Inside Walk's __try.
    Items::Kind KindOf(void* geom)
    {
        const auto* table = *static_cast<void* const* const*>(geom);
        const auto* locator = static_cast<const uint8_t*>(table[-1]);
        const char* name = reinterpret_cast<const char*>(*reinterpret_cast<const uint8_t* const*>(locator + 12) + 8);
        if (std::strstr(name, "Ammo"))
            return Items::Kind::Ammo;
        if (std::strstr(name, "Weapon"))
            return Items::Kind::Weapon;
        return Items::Kind::Other;
    }

    // ZEngineDataBase's weapon purge: as a scene loads, every weapon model (weapons.zip) that no
    // item of the level uses, nor 47's suitcase ("WeaponHashes"), is freed. A weapon given
    // afterwards had no model: invisible in 47's hand and in his inventory. Skipped: they stay
    // as the main menu has them all.
    using FnPurge = void(__fastcall*)(void* engine, void* edx);
    FnPurge o_Purge = nullptr;
    void __fastcall h_Purge(void*, void*)
    {
        Log::Write("Items: every weapon's model kept for this level (the engine's purge skipped)");
    }
    constexpr int MAX_ENTRIES = 1024;

    std::mutex g_lock;
    std::vector<Items::Item> g_list;      // for the menu
    std::map<std::string, std::string> g_labels; // name -> the game's name for it
    std::vector<std::string> g_wanted;    // asked by the menu, given at the next frame

    // No object to unwind here: __try cannot sit in a function that has one.
    int Walk(const char* groupName, Entry* out, int max)
    {
        __try
        {
            auto* sys = static_cast<uint8_t*>(*c.sysInterface);
            void* engine = sys ? *reinterpret_cast<void**>(sys + c.engineOffset) : nullptr;
            void* scene = engine ? c.sceneCom(engine) : nullptr;
            if (!scene)
                return 0;
            int32_t ref = 0;
            reinterpret_cast<FnGetVal>((*reinterpret_cast<void***>(scene))[c.getValSlot / 4])(scene, groupName, &ref);
            auto* group = static_cast<uint8_t*>(ref ? c.refToPtr(ref) : nullptr);
            if (!group)
                return 0;
            const auto next = reinterpret_cast<FnNext>((*reinterpret_cast<void***>(group))[c.nextSlot / 4]);
            int found = 0;
            void* base = *reinterpret_cast<void**>(group + c.firstOffset);
            for (int steps = 0; base && steps < 8192 && found < max; ++steps)
            {
                auto* b = static_cast<uint8_t*>(base);
                void* geom = *reinterpret_cast<void**>(b + c.geomOffset);
                if (geom)
                {
                    const uint32_t cls =
                        reinterpret_cast<FnClass>((*reinterpret_cast<void***>(geom))[c.classSlot / 4])(geom);
                    const char* name = *reinterpret_cast<const char**>(b + c.nameOffset);
                    if ((cls & *c.classMask) == *c.classId && name && name[0])
                        out[found++] = {geom, name, KindOf(geom)};
                }
                next(group, &base);
            }
            return found;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    // The vtable of the object p points to, 0 if p points nowhere.
    void* const* TableOf(void* p)
    {
        __try
        {
            return *static_cast<void* const* const*>(p);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    // 47's inventory event: ZHitman3 keeps a pointer to it (m_pInventoryEvent, in a base class
    // whose offset varies with the build), found by its vtable.
    void* InventoryOf(void* hitman)
    {
        static void* s_hitman = nullptr;
        static void* s_inventory = nullptr;
        if (hitman == s_hitman && s_inventory && TableOf(s_inventory) == c.inventoryTable)
            return s_inventory;
        s_hitman = hitman;
        s_inventory = nullptr;
        for (uint32_t at = 0; at < 0x4000 && !s_inventory; at += 4)
        {
            void* p = nullptr;
            __try
            {
                p = *reinterpret_cast<void**>(static_cast<uint8_t*>(hitman) + at);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                break;
            }
            if (reinterpret_cast<uintptr_t>(p) > 0x10000 && (reinterpret_cast<uintptr_t>(p) & 3) == 0 &&
                TableOf(p) == c.inventoryTable)
                s_inventory = p;
        }
        Log::Write(s_inventory ? "Items: 47's inventory %p" : "Items: 47's inventory not found", s_inventory);
        return s_inventory;
    }

    bool TryGive(void* inventory, const char* name)
    {
        __try
        {
            c.giveItem(inventory, name);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // The name safely copied (the level's own string).
    void CopyName(const char* name, char* copy, size_t size)
    {
        __try
        {
            for (size_t i = 0; i + 1 < size && name[i]; ++i)
                copy[i] = name[i];
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    std::string NameOf(const char* name)
    {
        char copy[64] = {};
        CopyName(name, copy, sizeof(copy));
        return copy;
    }

    bool Same(const std::string& a, const std::string& b)
    {
        return _stricmp(a.c_str(), b.c_str()) == 0;
    }

    // The game's name for an item, as its inventory and weapon selection show it.
    std::string LabelOf(const std::string& name, Items::Kind kind)
    {
        auto at = g_labels.find(name);
        if (at != g_labels.end())
            return at->second;
        std::string label;
        const std::string base = "AllLevels/Items/" + name;
        if (!GameText::Get(base.c_str(), "Longname", label) && !GameText::Get(base.c_str(), "Shortname", label))
            label = name;
        static const char* const kinds[] = {"weapon", "ammo", "other"};
        Log::Write("Items: %s (%s) \"%s\"", name.c_str(), kinds[int(kind)], label.c_str());
        // Not kept before the texts exist: asked again later.
        if (label != name || GameText::LookupCode())
            g_labels[name] = label;
        return label;
    }
}

bool Items::Install()
{
    const uint8_t* gs = Player::GiveSomeCode();
    // GiveSome: push ecx / mov eax, [g_pSysInterface] / mov ecx, [eax+engine] / push esi /
    // call GetSceneCom / ... / push "WeaponsGroup" / mov ecx, eax / call [edx+GetVal] /
    // ... / call RefToPtr / ... / push "spas" / push esi / call AddItemToPlayerInventoryByName
    if (!gs || gs[0] != 0x51 || gs[1] != 0xA1 || gs[6] != 0x8B || gs[7] != 0x88 || gs[12] != 0x56 ||
        gs[13] != 0xE8 || gs[0x21] != 0x68 || gs[0x28] != 0xFF || gs[0x29] != 0x52 || gs[0x30] != 0xE8 ||
        gs[0x44] != 0xE8)
    {
        Log::Write("Items: the cheat menu's \"Give some\" not recognised: no Items tab");
        return false;
    }
    c.sysInterface = *reinterpret_cast<void** const*>(gs + 2);
    c.engineOffset = *reinterpret_cast<const uint32_t*>(gs + 8);
    c.sceneCom = reinterpret_cast<FnSceneCom>(const_cast<uint8_t*>(Pattern::RelativeTarget(gs + 13)));
    c.groupName = *reinterpret_cast<const char* const*>(gs + 0x22);
    c.getValSlot = gs[0x2A];
    c.refToPtr = reinterpret_cast<FnRefToPtr>(const_cast<uint8_t*>(Pattern::RelativeTarget(gs + 0x30)));
    const uint8_t* ab = Pattern::RelativeTarget(gs + 0x44);
    // AddItemToPlayerInventoryByName: push esi / mov esi, [esp+8] (group) / mov eax, [esi+first] /
    // ... / mov ecx, [eax+geom] / ... / mov ecx, [class id] / ... / call [edx+class] /
    // mov edx, [mask] / ... / mov ecx, [eax+name] / ... / call AddGeomToInventory / ... /
    // call [eax+next]
    if (ab[5] != 0x8B || ab[6] != 0x46 || ab[0x18] != 0x8B || ab[0x19] != 0x48 || ab[0x1F] != 0x8B ||
        ab[0x20] != 0x0D || ab[0x31] != 0xFF || ab[0x32] != 0x52 || ab[0x34] != 0x8B || ab[0x35] != 0x15 ||
        ab[0x4F] != 0x8B || ab[0x50] != 0x48 || ab[0x6E] != 0xE8 || ab[0x80] != 0xFF || ab[0x81] != 0x90)
    {
        Log::Write("Items: AddItemToPlayerInventoryByName not recognised: no Items tab");
        return false;
    }
    c.firstOffset = ab[7];
    c.geomOffset = ab[0x1A];
    c.classId = *reinterpret_cast<const uint32_t* const*>(ab + 0x21);
    c.classSlot = ab[0x33];
    c.classMask = *reinterpret_cast<const uint32_t* const*>(ab + 0x36);
    c.nameOffset = ab[0x51];
    c.nextSlot = *reinterpret_cast<const uint32_t*>(ab + 0x82);
    // GiveItem: sub esp, 28h / ... / mov esi, "WeaponsGroup" in its first bytes.
    c.inventoryTable = Pattern::Vtable(Pattern::GameImage(), "CInventory");
    if (c.inventoryTable)
    {
        const auto* give = static_cast<const uint8_t*>(c.inventoryTable[SLOT_GIVE_ITEM]);
        for (int i = 0; i + 5 <= 0x40 && !c.giveItem; ++i)
            if (give[i] == 0xBE && *reinterpret_cast<const char* const*>(give + i + 1) == c.groupName)
                c.giveItem = reinterpret_cast<FnGiveItem>(const_cast<uint8_t*>(give));
    }
    if (!c.giveItem)
    {
        Log::Write("Items: CInventory::GiveItem not recognised: no Items tab");
        return false;
    }
    g_available = true;
    Log::Write("Items: given by CInventory::GiveItem %p", reinterpret_cast<void*>(c.giveItem));
    // The purge: sub esp, 818h / mov ecx, [g_pEngineData] / mov eax, [ecx] / push ebx, ebp, esi,
    // edi / call [eax+5Ch] (the total weapon prims) / ... / [eax+64h] (their count)
    if (const uint8_t* purge = Pattern::Find(Pattern::GameImage(),
            "81 EC 18 08 00 00 8B 0D ?? ?? ?? ?? 8B 01 53 55 56 57 FF 50 5C 8B 0D ?? ?? ?? ?? 8B 11 8B F0 "
            "89 74 24 14 FF 52 64", "the engine's weapon purge"))
    {
        MH_STATUS st = MH_CreateHook(const_cast<uint8_t*>(purge), reinterpret_cast<void*>(&h_Purge),
                                     reinterpret_cast<void**>(&o_Purge));
        if (st == MH_OK)
            st = MH_EnableHook(const_cast<uint8_t*>(purge));
        Log::Write("Hook %-34s %s (%s)", "ZEngineDataBase::PurgeWeaponPrims", st == MH_OK ? "installed" : "FAILED",
                   MH_StatusToString(st));
    }
    return true;
}

bool Items::Available()
{
    return g_available;
}

void Items::Frame()
{
    if (!g_available)
        return;
    static void* s_hitman = nullptr;
    static DWORD s_read = 0;
    void* hitman = Player::InMission() ? Player::HitmanObject() : nullptr;
    std::vector<std::string> wanted;
    {
        std::lock_guard lock(g_lock);
        wanted.swap(g_wanted);
        if (!hitman)
            g_list.clear();
    }
    if (!hitman)
    {
        s_hitman = nullptr;
        return;
    }
    // The list read again now and then: a level may add to its group after it starts.
    const DWORD now = GetTickCount();
    if (hitman == s_hitman && wanted.empty() && now - s_read < 3000)
        return;
    const bool fresh = hitman != s_hitman;
    s_hitman = hitman;
    s_read = now;

    static Entry entries[MAX_ENTRIES];
    int n = 0;
    for (const char* group : GROUPS)
    {
        const int got = Walk(group, entries + (n < 0 ? 0 : n), MAX_ENTRIES - (n < 0 ? 0 : n));
        n = got < 0 ? -1 : n < 0 ? n : n + got;
    }
    std::vector<Items::Item> list;
    for (int i = 0; i < n; ++i)
    {
        std::string name = NameOf(entries[i].name);
        if (!name.empty() && std::none_of(list.begin(), list.end(), [&](const Items::Item& it) { return Same(it.name, name); }))
            list.push_back({name, LabelOf(name, entries[i].kind), entries[i].kind});
    }
    std::sort(list.begin(), list.end(), [](const Items::Item& a, const Items::Item& b) { return _stricmp(a.label.c_str(), b.label.c_str()) < 0; });
    if (fresh || n < 0)
        Log::Write(n < 0 ? "Items: reading the level's items faulted" : "Items: %d item(s) in the level's groups", int(list.size()));

    void* inventory = wanted.empty() ? nullptr : InventoryOf(hitman);
    for (const std::string& name : wanted)
    {
        const bool given = inventory && TryGive(inventory, name.c_str());
        Log::Write("Items: %s %s", name.c_str(), given ? "given to 47" : inventory ? "could not be given (fault)" : "not given: no inventory");
    }
    std::lock_guard lock(g_lock);
    g_list = std::move(list);
}

std::vector<Items::Item> Items::List()
{
    std::lock_guard lock(g_lock);
    return g_list;
}

void Items::Give(const std::string& name)
{
    std::lock_guard lock(g_lock);
    g_wanted.push_back(name);
}
