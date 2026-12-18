#include "Studio.h"
#include "Pattern.h"
#include "FreeCam.h"
#include "Mods.h"
#include "Actors.h"
#include "Awareness.h"
#include "Campaign.h"
#include "Game.h"
#include "GameText.h"
#include "Identity.h"
#include "Input.h"
#include "Instinct.h"
#include "Log.h"
#include "MainMenu.h"
#include "Missions.h"
#include "Overlay.h"
#include "Player.h"
#include "Rating.h"
#include "Render.h"
#include "Settings.h"
#include "Sound.h"

#include "../../sdk/RequiemMod.h"

#include <windows.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace
{
    struct Mod
    {
        Mods::Entry entry;
        HMODULE module = nullptr;
        RequiemEvents events{};
        std::wstring folder;  // Requiem\mods\<the DLL's name>
        std::string folderUtf8;
        int buttons = 0;      // its buttons of the main menu
    };

    std::mutex g_lock;          // the list, read by the menu
    std::vector<Mod> g_mods;
    Mod* g_calling = nullptr;   // the mod whose event runs (game thread): Log prefixes its name
    int g_loading = -1;         // the rank of the mod being loaded (RequiemModLoad)
    RequiemApi g_api{};

    // --- RequiemApi ---------------------------------------------------------------

    void ApiLog(const char* format, ...)
    {
        char text[1024];
        va_list args;
        va_start(args, format);
        vsnprintf(text, sizeof(text), format, args);
        va_end(args);
        Log::Write("[%s] %s", g_calling ? g_calling->entry.name.c_str() : "mod", text);
    }

    int ApiMainMenuButton(const char* label)
    {
        if (!g_calling || g_loading < 0)
            return -1; // only from RequiemModLoad
        const int button = g_calling->buttons;
        if (!MainMenu::AddButton(label, g_loading, button))
            return -1;
        ++g_calling->buttons;
        return button;
    }

    int ApiOpenGameWindow(const char* name)
    {
        if (Player::InMission())
            return 0;
        MainMenu::Open(name);
        return 1;
    }

    void* ApiGameWindow()
    {
        return Render::Get().window;
    }


    void ApiNotify(const char* text)
    {
        if (text)
            Overlay::Notify(text);
    }

    int ApiInMission()
    {
        return Player::InMission() ? 1 : 0;
    }

    int ApiHitmanPosition(float feet[3])
    {
        float mat[9], centre[3], half = 0.f;
        if (!feet || !Player::HitmanPlacement(mat, centre, &half))
            return 0;
        feet[0] = centre[0];
        feet[1] = centre[1] - half;
        feet[2] = centre[2];
        return 1;
    }

    int ApiMoveHitman(const float feet[3])
    {
        return feet && Player::MoveHitman(feet) ? 1 : 0;
    }

    void Copy(const Actors::Info& from, RequiemActor& to)
    {
        std::memset(&to, 0, sizeof(to));
        to.handle = from.actor;
        strncpy_s(to.label, from.label, _TRUNCATE);
        strncpy_s(to.group, from.group, _TRUNCATE);
        strncpy_s(to.path, from.name, _TRUNCATE);
        to.kind = from.kind;
        to.state = from.state;
        to.health = from.health;
        std::memcpy(to.pos, from.pos, sizeof(to.pos));
        to.distance = from.distance;
    }

    int ApiActors(RequiemActor* out, int max)
    {
        const std::vector<Actors::Info> all = Actors::Snapshot();
        for (int i = 0; out && i < max && i < int(all.size()); ++i)
            Copy(all[i], out[i]);
        return int(all.size());
    }

    void ApiActorAction(void* handle, int action)
    {
        if (handle && action >= REQUIEM_KILL && action <= REQUIEM_HEAL)
            Actors::Request(handle, static_cast<Actors::Action>(action));
    }

    void ApiSetTimeScale(float scale)
    {
        Config::Get().timeScale = std::clamp(scale, 0.1f, 2.f);
        Player::ApplyTimeScale();
    }

    float ApiSuspicion()
    {
        return Awareness::State().suspicion;
    }

    int ApiTrespassing()
    {
        return int(Awareness::State().trespass);
    }

    int ApiDisguised()
    {
        return Awareness::State().disguised ? 1 : 0;
    }

    int ApiWitnesses()
    {
        return Awareness::State().witnesses;
    }

    // A mod's handle is only read if it is one of the actors listed this frame.
    float ApiActorTension(void* handle)
    {
        Awareness::Watcher w;
        return handle && Awareness::Find(handle, w) ? w.tension : -1.f;
    }

    int ApiActorSeesHitman(void* handle)
    {
        Awareness::Watcher w;
        return handle && Awareness::Find(handle, w) && w.seeing ? 1 : 0;
    }

    int ApiActorCanUnmask(void* handle)
    {
        Awareness::Watcher w;
        return handle && Awareness::Find(handle, w) && w.canUnmask ? 1 : 0;
    }

    // --- Version 3: the mission, its targets, clothes and deaths ----------------------

    // ZHM3GameData and ZHM3LevelControl (ReHitman's names, checked in this build).
    constexpr uint32_t LEVEL_CONTROL = 0xA48;     // ZHM3GameData::m_pLevelControl
    constexpr uint32_t LEVEL_TARGETS = 0x1BC;     // ZREF m_arTargets[6]
    constexpr uint32_t LEVEL_KILLED_WITH = 0x1D4; // ZREF m_arTargetsKilledWith[6]: the weapon template used on each
    // ZHM3Actor.
    constexpr uint32_t ACTOR_SUIT = 0x904;        // ZREF m_rHitmanAs: the suit 47 would take from him
    constexpr uint32_t ACTOR_LAST_WEAPON = 0x914; // ZHM3ItemWeapon* m_pLastDamageFromWeapon
    constexpr uint32_t ACTOR_FLAGS = 0xA3C;       // m_Flags
    constexpr uint32_t FLAG_REPORTED = 1u << 8;   // m_bBodyReported: someone found the body
    constexpr uint32_t FLAG_ACCIDENT = 1u << 27;  // m_bAccidentKilled
    constexpr uint32_t ACTOR_EXTRA_FLAGS = 0xB48; // m_ExtraFlags
    constexpr uint32_t EXTRA_IN_CONTAINER = 1u << 17; // m_bInContainer: 47 hid the body
    constexpr uint32_t FLAG_BY_HITMAN = 1u << 31; // the last damage came from 47
    // Items. The type is the template's: ZHM3ItemTemplateWeapon::m_eHM3ItemType is at +0x160 in
    // this build (its getter, vtable slot 192, reads it there; ReHitman has +0x164).
    constexpr uint32_t ITEM_TEMPLATE = 0x50;      // ZItem::m_rItemTemplate
    constexpr uint32_t ITEM_OWNER = 0x58;         // ZItem::m_rItemOwner
    constexpr int SLOT_ITEM_TYPE = 192;           // ZHM3ItemTemplateWeapon::GetHM3ItemType
    // An object's own geometry (+4) carries its name ("Clothbundles!HMAS_ChileanGuard_03").
    constexpr uint32_t BASE_GEOM = 0x4;
    constexpr uint32_t GEOM_NAME = 0x6C;
    // ZHM3HmAs::ExtraOptionName, a ZRTString ("/ClothNames/M01_ChileanGuard"): the key of the
    // clothes' name in the game's texts, as "Take clothes" shows it. Its object holds the text
    // after a header of 12 bytes.
    constexpr uint32_t SUIT_TITLE_KEY = 0x9C;
    constexpr uint32_t RTSTRING_TEXT = 0xC;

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

    bool CopyName(const void* geom, char* out, size_t size)
    {
        out[0] = 0;
        const char* name = nullptr;
        if (!geom || !Read(static_cast<const uint8_t*>(geom) + GEOM_NAME, name) || !name)
            return false;
        __try
        {
            size_t i = 0;
            for (; i + 1 < size && name[i]; ++i)
                out[i] = name[i];
            out[i] = 0;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            out[0] = 0;
            return false;
        }
    }

    bool CopyText(const char* text, char* out, size_t size)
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

    // The clothes' name in the game's own words ("Garde"), from the key they carry.
    void SuitTitle(const void* suit, char* out, size_t size)
    {
        out[0] = 0;
        const uint8_t* object = nullptr;
        char key[160];
        if (!Read(static_cast<const uint8_t*>(suit) + SUIT_TITLE_KEY, object) || !object ||
            !CopyText(reinterpret_cast<const char*>(object + RTSTRING_TEXT), key, sizeof(key)) ||
            !std::strstr(key, "ClothNames"))
            return;
        std::string title;
        if (GameText::Get("AllLevels", key, title))
            strncpy_s(out, size, title.c_str(), _TRUNCATE);
    }

    // A mod's handle is only read if it is one of the mission's actors (the list of this frame).
    bool KnownActor(void* handle)
    {
        static std::unordered_set<void*> known;
        static LARGE_INTEGER at{};
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        if (now.QuadPart - at.QuadPart > 100000) // about 10 ms: once a frame
        {
            at = now;
            known.clear();
            for (const Actors::Info& info : Actors::Snapshot())
                known.insert(info.actor);
        }
        return handle && known.count(handle);
    }

    uint8_t* LevelControl()
    {
        const uint8_t* game = Player::GameData();
        uint8_t* level = nullptr;
        return game && Read(game + LEVEL_CONTROL, level) ? level : nullptr;
    }

    // The game's EHM3ItemType values (ReHitman's list) behind each RequiemWeapon.
    int WeaponOfType(int type)
    {
        switch (type)
        {
        case 38: return REQUIEM_WEAPON_FIBER_WIRE;
        case 2: case 3: return REQUIEM_WEAPON_SILVERBALLER; // the custom Hardballer
        case 10: case 11: case 12: case 13: case 14: case 15: case 16: case 17: case 18: case 19: case 20:
            return REQUIEM_WEAPON_PISTOL;
        case 5: case 32: case 33: case 34: case 35: case 36: return REQUIEM_WEAPON_SMG;
        case 7: case 26: return REQUIEM_WEAPON_SHOTGUN;
        case 6: case 23: case 24: case 25: case 27: return REQUIEM_WEAPON_ASSAULT_RIFLE;
        case 4: case 28: case 29: case 30: case 31: return REQUIEM_WEAPON_SNIPER;
        case 37: case 39: case 40: case 41: case 42: case 43: case 44: case 45: case 46: case 48: case 49: case 50:
        case 55: case 56: case 57: case 59: case 60:
            return REQUIEM_WEAPON_MELEE;
        case 52: case 54: case 85: return REQUIEM_WEAPON_POISON; // heart attack and poison syringes, poison vial
        case 8: case 9: return REQUIEM_WEAPON_EXPLOSIVE;         // remote bomb, its detonator
        default: return REQUIEM_WEAPON_UNKNOWN;
        }
    }

    // The item type of a weapon template, through its own getter: slot 192 must be a plain
    // "mov eax, [ecx + offset]; ret" (it is for weapons; other items answer -1).
    int TemplateType(const void* tpl)
    {
        const uint8_t* const* vt = nullptr;
        const uint8_t* code = nullptr;
        uint64_t raw = 0;
        if (!tpl || !Read(tpl, vt) || !vt || !Read(vt + SLOT_ITEM_TYPE, code) || !code || !Read(code, raw))
            return -1;
        uint8_t b[8];
        std::memcpy(b, &raw, 8);
        uint32_t offset = 0;
        if (b[0] == 0x8B && b[1] == 0x41 && b[3] == 0xC3)
            offset = b[2];
        else if (b[0] == 0x8B && b[1] == 0x81 && b[6] == 0xC3)
            std::memcpy(&offset, b + 2, 4);
        else
            return -1;
        int type = -1;
        if (offset > 0x400 || !Read(static_cast<const uint8_t*>(tpl) + offset, type) || type <= 0 || type > 400)
            return -1;
        return type;
    }

    bool KnownActor(void* handle);

    // --- Version 4: photos ---------------------------------------------------------------

    int ActorPhotoAt(void* handle, int framing, float yaw, int width, int height, const char* path, float pitch = 0.f)
    {
        if (!path || !path[0] || (framing != REQUIEM_PHOTO_FACE && framing != REQUIEM_PHOTO_BODY))
            return 0;
        if (handle && !KnownActor(handle))
            return 0;
        const int length = MultiByteToWideChar(CP_UTF8, 0, path, -1, nullptr, 0);
        if (length <= 1)
            return 0;
        std::wstring wide(size_t(length - 1), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, path, -1, wide.data(), length);
        return Studio::Request(handle, Studio::Framing(framing), width, height, wide, 0.f, yaw, pitch);
    }

    int ApiActorPhoto(void* handle, int framing, int width, int height, const char* path)
    {
        return ActorPhotoAt(handle, framing, std::numeric_limits<float>::quiet_NaN(), width, height, path);
    }

    int ApiActorPhotoFrom(void* handle, int framing, float yaw, int width, int height, const char* path)
    {
        if (!std::isfinite(yaw) || std::fabs(yaw) > 3.2f)
            return 0;
        return ActorPhotoAt(handle, framing, yaw, width, height, path);
    }

    int ApiActorPhotoAngle(void* handle, int framing, float yaw, float pitch, int width, int height, const char* path)
    {
        if (!std::isfinite(yaw) || std::fabs(yaw) > 3.2f || !std::isfinite(pitch) || std::fabs(pitch) > 1.2f)
            return 0;
        return ActorPhotoAt(handle, framing, yaw, width, height, path, pitch);
    }

    int ApiScenePhoto(const float eye[3], const float at[3], int width, int height, const char* path)
    {
        if (!path || !path[0])
            return 0;
        const int length = MultiByteToWideChar(CP_UTF8, 0, path, -1, nullptr, 0);
        if (length <= 1)
            return 0;
        std::wstring wide(size_t(length - 1), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, path, -1, wide.data(), length);
        return Studio::RequestScene(eye, at, width, height, wide);
    }

    int ApiPhotoState(int ticket)
    {
        return Studio::State(ticket);
    }

    // The length a weapon of each RequiemWeapon is photographed for, in cm.
    float WeaponLength(int weapon)
    {
        switch (weapon)
        {
        case REQUIEM_WEAPON_SHOTGUN: case REQUIEM_WEAPON_ASSAULT_RIFLE: return 110.f;
        case REQUIEM_WEAPON_SNIPER: return 130.f;
        case REQUIEM_WEAPON_SMG: return 70.f;
        case REQUIEM_WEAPON_MELEE: return 65.f;
        default: return 45.f;
        }
    }

    // A weapon of that kind in the level: every ZHM3ItemWeapon among its objects (known by the
    // vtable its RTTI names), of that kind, placed somewhere. One lying around if there is one,
    // else one someone holds; never 47's, which wait in his inventory out of sight.
    void* FindWeapon(int weapon)
    {
        static void* const* table = nullptr;
        static bool looked = false;
        if (!looked)
        {
            looked = true;
            table = Pattern::Vtable(Pattern::GameImage(), "ZHM3ItemWeapon");
        }
        if (!table)
            return nullptr;
        void* held = nullptr;
        void* lyingPoor = nullptr;
        void* hitman = Player::HitmanObject();
        unsigned empty = 0;
        for (uint32_t ref = 1; ref < 0x40000 && empty < 0x4000; ++ref)
        {
            void* object = Awareness::Object(ref);
            if (!object)
            {
                ++empty;
                continue;
            }
            empty = 0;
            const void* vt = nullptr;
            uint32_t tpl = 0;
            if (!Read(object, vt) || vt != table || !Read(static_cast<const uint8_t*>(object) + ITEM_TEMPLATE, tpl) ||
                WeaponOfType(TemplateType(Awareness::Object(tpl))) != weapon)
                continue;
            float mat[9], pos[3];
            if (!FreeCam::RootTM(object, mat, pos) || (pos[0] == 0.f && pos[1] == 0.f && pos[2] == 0.f))
                continue;
            uint32_t owner = 0;
            Read(static_cast<const uint8_t*>(object) + ITEM_OWNER, owner);
            // A fire extinguisher is a melee weapon too, but a poor picture of one.
            const uint8_t* base = nullptr;
            char name[128] = {};
            if (Read(static_cast<const uint8_t*>(object) + BASE_GEOM, base))
                CopyName(base, name, sizeof(name));
            const bool poor = std::strstr(name, "Extinguisher") != nullptr;
            if (!owner && !poor)
                return object;
            if (!owner && !lyingPoor)
                lyingPoor = object;
            else if (owner && Awareness::Object(owner) != hitman && !held)
                held = object;
        }
        return lyingPoor ? lyingPoor : held;
    }

    int ApiWeaponPhoto(int weapon, int width, int height, const char* path)
    {
        if (!path || !path[0] || weapon <= REQUIEM_WEAPON_UNKNOWN || weapon > REQUIEM_WEAPON_EXPLOSIVE ||
            !Player::InMission())
            return 0;
        void* object = FindWeapon(weapon);
        if (!object)
            return 0;
        const int length = MultiByteToWideChar(CP_UTF8, 0, path, -1, nullptr, 0);
        if (length <= 1)
            return 0;
        std::wstring wide(size_t(length - 1), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, path, -1, wide.data(), length);
        return Studio::Request(object, Studio::Framing::Item, width, height, wide, WeaponLength(weapon));
    }

    // "Clothbundles!HMAS_ChileanGuard_03" gives "ChileanGuard": every variant of a uniform is one disguise.
    bool Suit(const void* suit, RequiemSuit* out)
    {
        std::memset(out, 0, sizeof(*out));
        const uint8_t* base = nullptr;
        char name[128];
        if (!suit || !Read(static_cast<const uint8_t*>(suit) + BASE_GEOM, base) || !CopyName(base, name, sizeof(name)) || !name[0])
            return false;
        if (std::strpbrk(name, "/\\.")) // a file of the level ("M10/M10_CHARACTERS.zip"), not clothes
            return false;
        strncpy_s(out->name, name, _TRUNCATE);
        std::string full = name;
        if (const size_t bang = full.rfind('!'); bang != std::string::npos)
            full.erase(0, bang + 1);
        // The prefix of a suit ("HMAS_", "HM3AS_", or glued on: "HMASTherapist").
        for (const char* prefix : {"HM3AS_", "HMAS_", "HM3AS", "HMAS"})
            if (full.rfind(prefix, 0) == 0 && full.size() > std::strlen(prefix))
            {
                full.erase(0, std::strlen(prefix));
                break;
            }
        // Its variants: the numbered parts go, with what a number drags after it
        // ("OperaActor_02-Mauser", "OperaActor_01#"); "GuestMale_04_VIP" stays a VIP guest.
        std::string key;
        size_t start = 0;
        while (start <= full.size())
        {
            const size_t end = std::min(full.find('_', start), full.size());
            std::string part = full.substr(start, end - start);
            if (const size_t cut = part.find_first_of("-#"); cut != std::string::npos)
                part.erase(cut);
            const bool number = !part.empty() &&
                                std::all_of(part.begin(), part.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
            if (!part.empty() && !number)
                key += (key.empty() ? "" : "_") + part;
            start = end + 1;
        }
        while (!key.empty() && std::isdigit(static_cast<unsigned char>(key.back())))
            key.pop_back();
        if (key.empty())
            return false;
        strncpy_s(out->key, key.c_str(), _TRUNCATE);
        Actors::Readable(key.c_str(), key.size(), out->label, sizeof(out->label));
        if (!out->label[0])
            strncpy_s(out->label, key.c_str(), _TRUNCATE);
        SuitTitle(suit, out->title, sizeof(out->title));
        return true;
    }

    // "M01\\M01_main.gms" gives "M01".
    std::string MissionOfScene(const std::string& scene)
    {
        if (scene.size() >= 3 && (scene[0] == 'M' || scene[0] == 'm') && std::isdigit(static_cast<unsigned char>(scene[1])) &&
            std::isdigit(static_cast<unsigned char>(scene[2])))
            return "M" + scene.substr(1, 2);
        return {};
    }

    int ApiLevelTargets(void** out, int max)
    {
        const uint8_t* level = Player::InMission() ? LevelControl() : nullptr;
        int count = 0;
        for (int i = 0; level && i < 6; ++i)
        {
            uint32_t ref = 0;
            void* target = Read(level + LEVEL_TARGETS + i * 4, ref) && ref ? Awareness::Object(ref) : nullptr;
            if (!target)
                continue;
            if (out && count < max)
                out[count] = target;
            ++count;
        }
        return count;
    }

    // Who an actor is, from his name in the level (the caller knows the actor is one of the mission's).
    Identity::Info IdentityOf(void* handle, const std::string& path)
    {
        char suitName[128] = {};
        uint32_t ref = 0;
        if (Read(static_cast<const uint8_t*>(handle) + ACTOR_SUIT, ref) && ref)
            if (const void* suit = Awareness::Object(ref))
            {
                const uint8_t* base = nullptr;
                if (Read(static_cast<const uint8_t*>(suit) + BASE_GEOM, base))
                    CopyName(base, suitName, sizeof(suitName));
            }
        int target = 0;
        if (const uint8_t* level = LevelControl())
            for (int i = 0; i < 6 && !target; ++i)
            {
                uint32_t slot = 0;
                if (Read(level + LEVEL_TARGETS + i * 4, slot) && slot && Awareness::Object(slot) == handle)
                    target = i + 1;
            }
        return Identity::Of(MissionOfScene(Player::SceneName()), path, suitName, target);
    }

    int ApiActorIdentity(void* handle, RequiemIdentity* out)
    {
        if (!out)
            return 0;
        std::memset(out, 0, sizeof(*out));
        if (!KnownActor(handle) || !Player::InMission())
            return 0;
        std::string path;
        for (const Actors::Info& info : Actors::Snapshot())
            if (info.actor == handle)
            {
                path = info.name;
                break;
            }
        if (path.empty())
            return 0;
        const Identity::Info who = IdentityOf(handle, path);
        strncpy_s(out->name, who.name.c_str(), _TRUNCATE);
        out->fromGame = who.fromGame ? 1 : 0;
        out->female = who.female ? 1 : 0;
        out->target = who.target;
        return 1;
    }

    int ApiGameText(const char* base, const char* key, char* out, int size)
    {
        if (!out || size <= 0)
            return 0;
        out[0] = 0;
        std::string text;
        if (!GameText::Get(base, key, text))
            return 0;
        strncpy_s(out, size_t(size), text.c_str(), _TRUNCATE);
        return 1;
    }

    int ApiHitmanSuit(RequiemSuit* out)
    {
        if (!out)
            return 0;
        std::memset(out, 0, sizeof(*out));
        const Awareness::Hitman h = Awareness::State();
        return h.known && h.disguised && Suit(h.suit, out) ? 1 : 0;
    }

    int ApiActorSuit(void* handle, RequiemSuit* out)
    {
        if (!out)
            return 0;
        std::memset(out, 0, sizeof(*out));
        uint32_t ref = 0;
        if (!KnownActor(handle) || !Read(static_cast<const uint8_t*>(handle) + ACTOR_SUIT, ref) || !ref)
            return 0;
        return Suit(Awareness::Object(ref), out) ? 1 : 0;
    }

    int ApiActorDeath(void* handle, RequiemDeath* out)
    {
        if (!out)
            return 0;
        *out = RequiemDeath{0, -1, REQUIEM_WEAPON_UNKNOWN, -1};
        if (!KnownActor(handle))
            return 0;
        const uint8_t* actor = static_cast<const uint8_t*>(handle);
        uint32_t flags = 0;
        Read(actor + ACTOR_FLAGS, flags);
        out->accident = flags & FLAG_ACCIDENT ? 1 : 0;
        // A target's weapon as the level recorded it, else the last that harmed him.
        int type = -1;
        if (const uint8_t* level = LevelControl())
            for (int i = 0; i < 6 && type <= 0; ++i)
            {
                uint32_t ref = 0, with = 0;
                if (Read(level + LEVEL_TARGETS + i * 4, ref) && ref && Awareness::Object(ref) == handle &&
                    Read(level + LEVEL_KILLED_WITH + i * 4, with) && with)
                    type = TemplateType(Awareness::Object(with));
            }
        const uint8_t* weapon = nullptr;
        Read(actor + ACTOR_LAST_WEAPON, weapon);
        if (type <= 0 && weapon)
        {
            uint32_t tpl = 0;
            type = Read(weapon + ITEM_TEMPLATE, tpl) ? TemplateType(Awareness::Object(tpl)) : -1;
        }
        out->weaponType = type;
        out->weapon = WeaponOfType(type);
        if (flags & FLAG_BY_HITMAN)
            out->byHitman = 1;
        else if (uint32_t owner = 0; weapon && Read(weapon + ITEM_OWNER, owner) && owner)
            out->byHitman = Awareness::Object(owner) == Player::HitmanObject() ? 1 : 0;
        return 1;
    }

    int ApiRating(RequiemRating* out)
    {
        if (!out)
            return 0;
        std::memset(out, 0, sizeof(*out));
        const Rating::State r = Rating::Get();
        if (!Player::InMission() || !r.known)
            return 0;
        out->silentAssassin = r.silent ? 1 : 0;
        for (int i = 0; i < REQUIEM_RATING_COUNTS && i < int(Rating::Reason::Count); ++i)
            out->counts[i] = r.counts[i];
        return 1;
    }

    const char* ApiModFolder()
    {
        if (!g_calling)
            return "";
        CreateDirectoryW(g_calling->folder.c_str(), nullptr);
        return g_calling->folderUtf8.c_str();
    }

    // --- Calls into a mod, guarded ----------------------------------------------------

    // The SEH frame cannot share a function with C++ objects: one small function per call shape.
    bool Guarded0(void (*fn)())
    {
        __try
        {
            fn();
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool GuardedFloat(void (*fn)(float), float value)
    {
        __try
        {
            fn(value);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool GuardedActor(void (*fn)(const RequiemActor*), const RequiemActor* actor)
    {
        __try
        {
            fn(actor);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool GuardedInt(void (*fn)(int), int value)
    {
        __try
        {
            fn(value);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool GuardedOutcome(void (*fn)(int, const char*), int completed, const char* reason)
    {
        __try
        {
            fn(completed, reason);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // OnHud, OnMenu: inside ImGui's frame; a fault leaves its stack as it was, which ImGui
    // tolerates at the end of the frame (the mod is switched off at once).
    int GuardedLoad(RequiemModLoadFn load, RequiemModInfo* info, RequiemEvents* events, bool* faulted)
    {
        __try
        {
            return load(&g_api, info, events);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            *faulted = true;
            return 0;
        }
    }

    void SwitchOff(Mod& mod, const char* event)
    {
        std::lock_guard lock(g_lock);
        mod.entry.active = false;
        mod.entry.problem = std::string("faulted in ") + event;
        Log::Write("Mod %s faulted in %s: switched off", mod.entry.name.c_str(), event);
        Overlay::Notify(("Mod switched off: " + mod.entry.name).c_str());
    }

    // Calls one event on every active mod that has it.
    template <typename Fn, typename Call>
    void Each(Fn RequiemEvents::*member, const char* event, Call call)
    {
        for (Mod& mod : g_mods)
        {
            Fn fn = mod.events.*member;
            if (!mod.entry.active || !fn)
                continue;
            g_calling = &mod;
            const bool ok = call(fn);
            g_calling = nullptr;
            if (!ok)
                SwitchOff(mod, event);
        }
    }

    // --- What happens between two frames --------------------------------------------

    void* g_hitman = nullptr;          // 47 of the previous frame
    bool g_hitmanDead = false;
    bool g_hitmanAlive = false; // seen alive in this mission (his state reads "dead" while the level loads)
    std::unordered_map<void*, int> g_states; // actor -> state of the previous frame
    // What the people make of 47, as the previous frame left it.
    struct Mood
    {
        bool suspicious = false;
        bool alerted = false;
    };
    std::unordered_map<void*, Mood> g_moods;
    int g_witnesses = 0, g_zone = 0, g_disguised = 0;
    bool g_aware = false; // the values above belong to this mission
    std::unordered_map<void*, uint32_t> g_bodies; // actor -> found (1) and hidden (2), as the previous frame left it
    int g_saves = -1;      // saves made in the mission, as the previous frame left it
    LARGE_INTEGER g_last{};

    template <typename Fn>
    bool Wants(Fn RequiemEvents::*member)
    {
        for (const Mod& mod : g_mods)
            if (mod.entry.active && mod.events.*member)
                return true;
        return false;
    }

    std::string Narrow(const std::wstring& text)
    {
        const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string out(size > 0 ? size - 1 : 0, '\0');
        if (size > 1)
            WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, out.data(), size, nullptr, nullptr);
        return out;
    }
}

namespace
{
    // --- RequiemApi, version 5 ---------------------------------------------------------

    std::wstring Wide(const char* text)
    {
        if (!text)
            return {};
        const int size = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
        std::wstring out(size_t(size > 1 ? size - 1 : 0), L'\0');
        if (size > 1)
            MultiByteToWideChar(CP_UTF8, 0, text, -1, out.data(), size);
        return out;
    }

    // The rank of the mod calling (loading or in one of its events); -1 from elsewhere.
    int CallingRank()
    {
        if (g_loading >= 0)
            return g_loading;
        if (g_calling && !g_mods.empty() && g_calling >= g_mods.data() && g_calling < g_mods.data() + g_mods.size())
            return int(g_calling - g_mods.data());
        return -1;
    }

    int ApiStartMission(const char* id, int difficulty, int briefing)
    {
        return Campaign::StartMission(id, difficulty, briefing != 0) ? 1 : 0;
    }

    int ApiFailMission(const char* reason)
    {
        return Campaign::FailMission(reason) ? 1 : 0;
    }

    int ApiCompleteMission()
    {
        if (!Player::InMission())
            return 0;
        Player::Request(Player::Action::CompleteLevel);
        return 1;
    }

    int ApiExitPoints(float* out, int max)
    {
        return Instinct::ExitPoints(out, max);
    }

    int ApiHitmanAtExit()
    {
        return Instinct::HitmanAtExit(50.f);
    }

    int ApiMainMenuAfterMission(int on)
    {
        return Campaign::MainMenuAfterMission(on != 0) ? 1 : 0;
    }

    int ApiDifficulty()
    {
        return Missions::Difficulty();
    }

    void ApiSetSaveLimit(int limit)
    {
        // Logged when it changes only: a mod may set it again each time its rules are applied.
        static int last = REQUIEM_SAVES_GAME;
        Missions::SetModSaveLimit(limit);
        if (limit != last)
            Log::Write("[%s] save limit %d", g_calling ? g_calling->entry.name.c_str() : "mod", limit);
        last = limit;
    }

    int ApiSavesUsed()
    {
        return Player::InMission() ? Missions::SavesUsed() : -1;
    }

    int ApiSetObjective(const char* mission, int number, const char* text, int state)
    {
        return Campaign::SetObjective(mission ? mission : "", number, text ? text : "", state) ? 1 : 0;
    }

    int ApiObjectiveCount()
    {
        return Campaign::ObjectiveCount();
    }

    void ApiSetLoadout(const int* types, int count)
    {
        Campaign::SetLoadout(types, count);
    }

    int ApiSetUpgrades(int type, unsigned long long fitted)
    {
        return Campaign::SetUpgrades(type, fitted) ? 1 : 0;
    }

    int ApiSuitcase(RequiemSuitcaseItem* out, int max)
    {
        const std::vector<Campaign::SuitcaseItem> items = Campaign::Suitcase();
        for (int i = 0; out && i < max && i < int(items.size()); ++i)
        {
            out[i].type = items[i].type;
            out[i].weapon = WeaponOfType(items[i].type);
            out[i].inSuitcase = items[i].inSuitcase ? 1 : 0;
        }
        return int(items.size());
    }

    // Every ZHM3ItemWeapon of the level that is somewhere: placed, or held.
    int ApiItems(RequiemItem* out, int max)
    {
        static void* const* table = Pattern::Vtable(Pattern::GameImage(), "ZHM3ItemWeapon");
        if (!table || !Player::InMission())
            return 0;
        void* hitman = Player::HitmanObject();
        int count = 0;
        unsigned empty = 0;
        for (uint32_t ref = 1; ref < 0x40000 && empty < 0x4000; ++ref)
        {
            void* object = Awareness::Object(ref);
            if (!object)
            {
                ++empty;
                continue;
            }
            empty = 0;
            const void* vt = nullptr;
            uint32_t tpl = 0, owner = 0;
            if (!Read(object, vt) || vt != table || !Read(static_cast<const uint8_t*>(object) + ITEM_TEMPLATE, tpl))
                continue;
            const int type = TemplateType(Awareness::Object(tpl));
            if (type < 0)
                continue;
            Read(static_cast<const uint8_t*>(object) + ITEM_OWNER, owner);
            void* holder = owner ? Awareness::Object(owner) : nullptr;
            float mat[9], pos[3] = {};
            const bool placed = FreeCam::RootTM(object, mat, pos) && (pos[0] != 0.f || pos[1] != 0.f || pos[2] != 0.f);
            if (!placed && !holder)
                continue; // a template's copy, nowhere in the level
            if (out && count < max)
            {
                RequiemItem& item = out[count];
                std::memset(&item, 0, sizeof(item));
                item.handle = object;
                item.type = type;
                item.weapon = WeaponOfType(type);
                item.holder = !holder ? REQUIEM_ITEM_LYING : holder == hitman ? REQUIEM_ITEM_HITMAN : REQUIEM_ITEM_ACTOR;
                item.actor = item.holder == REQUIEM_ITEM_ACTOR ? holder : nullptr;
                std::memcpy(item.pos, pos, sizeof(pos));
                const uint8_t* base = nullptr;
                if (Read(static_cast<const uint8_t*>(object) + BASE_GEOM, base))
                    CopyName(base, item.name, sizeof(item.name));
            }
            ++count;
        }
        return count;
    }

    // A mod's sounds: clips read once and kept (a voice plays from them), four voices.
    std::mutex g_soundLock;
    std::map<std::wstring, std::unique_ptr<Sound::Clip>> g_clips;
    std::unique_ptr<Sound::Voice> g_voices[4];
    int g_nextVoice = 0;

    std::wstring ModPath(const char* path)
    {
        std::wstring wide = Wide(path);
        const bool absolute = wide.size() > 2 && (wide[1] == L':' || (wide[0] == L'\\' && wide[1] == L'\\'));
        if (absolute || !g_calling)
            return wide;
        return g_calling->folder + L"\\" + wide;
    }

    int ApiPlaySound(const char* path, float volume)
    {
        if (!path || !path[0])
            return 0;
        const std::wstring file = ModPath(path);
        std::lock_guard lock(g_soundLock);
        auto it = g_clips.find(file);
        if (it == g_clips.end())
        {
            auto clip = std::make_unique<Sound::Clip>();
            if (!Sound::FromFile(file, *clip))
            {
                Log::Write("[%s] sound not read: %s", g_calling ? g_calling->entry.name.c_str() : "mod", path);
                clip.reset();
            }
            it = g_clips.emplace(file, std::move(clip)).first;
        }
        if (!it->second)
            return 0;
        int chosen = -1;
        for (int i = 0; i < 4 && chosen < 0; ++i)
            if (!g_voices[i] || !g_voices[i]->Playing())
                chosen = i;
        if (chosen < 0)
            chosen = g_nextVoice++ % 4; // all four busy: the oldest call's voice
        if (!g_voices[chosen])
            g_voices[chosen] = std::make_unique<Sound::Voice>();
        g_voices[chosen]->Play(it->second.get(), 0, std::clamp(volume, 0.f, 1.f));
        return 1;
    }

    int ApiKeyHeld(int vk)
    {
        return vk > 0 && vk < 256 && Input::Held(vk) ? 1 : 0;
    }

    // The keys the mods keep: (mod's rank, key), and whether each was held the previous frame.
    struct Reserved
    {
        int rank = -1, vk = 0;
        bool held = false;
    };
    std::vector<Reserved> g_reserved;

    int ApiReserveKey(int vk, int reserved)
    {
        const int rank = CallingRank();
        if (vk <= 0 || vk >= 256 || rank < 0)
            return 0;
        auto it = std::find_if(g_reserved.begin(), g_reserved.end(),
                               [&](const Reserved& r) { return r.rank == rank && r.vk == vk; });
        if (!reserved)
        {
            if (it != g_reserved.end())
                g_reserved.erase(it);
            // Still kept by another mod?
            const bool others = std::any_of(g_reserved.begin(), g_reserved.end(), [&](const Reserved& r) { return r.vk == vk; });
            if (!others)
                Input::Reserve(vk, false);
            return 1;
        }
        if (!Input::Reserve(vk, true))
            return 0;
        if (it == g_reserved.end())
            g_reserved.push_back({rank, vk, Input::Held(vk)});
        return 1;
    }

    std::wstring SettingsFile()
    {
        if (!g_calling)
            return {};
        CreateDirectoryW(g_calling->folder.c_str(), nullptr);
        return g_calling->folder + L"\\settings.ini";
    }

    int ApiGetSetting(const char* key, char* out, int size)
    {
        if (!out || size <= 0)
            return 0;
        out[0] = 0;
        const std::wstring file = SettingsFile();
        if (!key || !key[0] || file.empty())
            return 0;
        wchar_t value[2048] = {};
        const DWORD length = GetPrivateProfileStringW(L"settings", Wide(key).c_str(), L"", value, 2048, file.c_str());
        if (!length)
            return 0;
        WideCharToMultiByte(CP_UTF8, 0, value, -1, out, size, nullptr, nullptr);
        out[size - 1] = 0;
        return 1;
    }

    int ApiSetSetting(const char* key, const char* value)
    {
        const std::wstring file = SettingsFile();
        if (!key || !key[0] || file.empty())
            return 0;
        // The file is written in UTF-16 the first time, so that any text survives.
        if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES)
        {
            HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
            if (h != INVALID_HANDLE_VALUE)
            {
                const wchar_t bom = 0xFEFF;
                DWORD written = 0;
                WriteFile(h, &bom, sizeof(bom), &written, nullptr);
                CloseHandle(h);
            }
        }
        return WritePrivateProfileStringW(L"settings", Wide(key).c_str(), value ? Wide(value).c_str() : nullptr,
                                          file.c_str()) ? 1 : 0;
    }

    // Calls one event of one mod (the reserved keys go to the mod that keeps them).
    void KeyEvents()
    {
        for (Reserved& r : g_reserved)
        {
            const bool held = Input::Held(r.vk);
            const bool pressed = held && !r.held;
            r.held = held;
            if (!pressed || r.rank < 0 || r.rank >= int(g_mods.size()))
                continue;
            Mod& mod = g_mods[size_t(r.rank)];
            if (!mod.entry.active || !mod.events.OnKeyPressed)
                continue;
            g_calling = &mod;
            const bool ok = GuardedInt(mod.events.OnKeyPressed, r.vk);
            g_calling = nullptr;
            if (!ok)
                SwitchOff(mod, "OnKeyPressed");
        }
    }

    // Bodies found and hidden: a flag of the actor that rose since the previous frame.
    void BodyEvents(const Actors::Info& info, bool first)
    {
        uint32_t flags = 0, extra = 0;
        Read(static_cast<const uint8_t*>(info.actor) + ACTOR_FLAGS, flags);
        Read(static_cast<const uint8_t*>(info.actor) + ACTOR_EXTRA_FLAGS, extra);
        const uint32_t now = (flags & FLAG_REPORTED ? 1u : 0u) | (extra & EXTRA_IN_CONTAINER ? 2u : 0u);
        uint32_t& before = g_bodies[info.actor];
        const uint32_t rose = first ? 0u : now & ~before;
        before = now;
        if (!rose)
            return;
        RequiemActor actor;
        Copy(info, actor);
        if (rose & 1u)
        {
            Log::Write("Mods: body found (%s)", info.name);
            Each(&RequiemEvents::OnBodyFound, "OnBodyFound", [&actor](auto fn) { return GuardedActor(fn, &actor); });
        }
        if (rose & 2u)
        {
            Log::Write("Mods: body hidden (%s)", info.name);
            Each(&RequiemEvents::OnBodyHidden, "OnBodyHidden", [&actor](auto fn) { return GuardedActor(fn, &actor); });
        }
    }
}

std::string Mods::ActorName(void* actor, const char* path)
{
    if (!actor || !path || !path[0] || !Player::InMission())
        return {};
    return IdentityOf(actor, path).name;
}

void Mods::Load()
{
    g_api.version = REQUIEM_API_VERSION;
    g_api.size = sizeof(RequiemApi);
    g_api.requiemVersion = REQUIEM_VERSION;
    g_api.Log = &ApiLog;
    g_api.Notify = &ApiNotify;
    g_api.InMission = &ApiInMission;
    g_api.HitmanPosition = &ApiHitmanPosition;
    g_api.MoveHitman = &ApiMoveHitman;
    g_api.Actors = &ApiActors;
    g_api.ActorAction = &ApiActorAction;
    g_api.SetTimeScale = &ApiSetTimeScale;
    g_api.Suspicion = &ApiSuspicion;
    g_api.Trespassing = &ApiTrespassing;
    g_api.Disguised = &ApiDisguised;
    g_api.Witnesses = &ApiWitnesses;
    g_api.ActorTension = &ApiActorTension;
    g_api.ActorSeesHitman = &ApiActorSeesHitman;
    g_api.ActorCanUnmask = &ApiActorCanUnmask;
    g_api.ModFolder = &ApiModFolder;
    g_api.LevelTargets = &ApiLevelTargets;
    g_api.HitmanSuit = &ApiHitmanSuit;
    g_api.ActorSuit = &ApiActorSuit;
    g_api.ActorDeath = &ApiActorDeath;
    g_api.Rating = &ApiRating;
    g_api.ActorIdentity = &ApiActorIdentity;
    g_api.GameText = &ApiGameText;
    g_api.InstinctTargets = &Instinct::SetTargets;
    g_api.MainMenuButton = &ApiMainMenuButton;
    g_api.OpenGameWindow = &ApiOpenGameWindow;
    g_api.GameWindow = &ApiGameWindow;
    g_api.ActorPhoto = &ApiActorPhoto;
    g_api.PhotoState = &ApiPhotoState;
    g_api.WeaponPhoto = &ApiWeaponPhoto;
    g_api.ActorPhotoFrom = &ApiActorPhotoFrom;
    g_api.StartMission = &ApiStartMission;
    g_api.FailMission = &ApiFailMission;
    g_api.Difficulty = &ApiDifficulty;
    g_api.SetSaveLimit = &ApiSetSaveLimit;
    g_api.SavesUsed = &ApiSavesUsed;
    g_api.SetObjective = &ApiSetObjective;
    g_api.ObjectiveCount = &ApiObjectiveCount;
    g_api.SetLoadout = &ApiSetLoadout;
    g_api.Suitcase = &ApiSuitcase;
    g_api.Items = &ApiItems;
    g_api.PlaySound = &ApiPlaySound;
    g_api.KeyHeld = &ApiKeyHeld;
    g_api.ReserveKey = &ApiReserveKey;
    g_api.GetSetting = &ApiGetSetting;
    g_api.SetSetting = &ApiSetSetting;
    g_api.SetUpgrades = &ApiSetUpgrades;
    g_api.ScenePhoto = &ApiScenePhoto;
    g_api.ActorPhotoAngle = &ApiActorPhotoAngle;
    g_api.SetPauseMenu = &MainMenu::HidePauseButtons;
    g_api.CompleteMission = &ApiCompleteMission;
    g_api.ExitPoints = &ApiExitPoints;
    g_api.HitmanAtExit = &ApiHitmanAtExit;
    g_api.MainMenuAfterMission = &ApiMainMenuAfterMission;
    Overlay::ModApi(g_api); // scene, language, drawing and menu

    const std::wstring folder = Game::RequiemFolder() + L"\\mods";
    CreateDirectoryW(folder.c_str(), nullptr);
    WIN32_FIND_DATAW found{};
    HANDLE search = FindFirstFileW((folder + L"\\*.dll").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE)
    {
        Log::Write("Mods: none in Requiem\\mods");
        return;
    }
    std::vector<Mod> mods;
    do
    {
        Mod mod;
        mod.entry.file = Narrow(found.cFileName);
        mod.entry.name = mod.entry.file;
        std::wstring stem = found.cFileName;
        stem = stem.substr(0, stem.size() - 4); // ".dll"
        mod.folder = folder + L"\\" + stem;
        mod.folderUtf8 = Narrow(mod.folder);
        mod.module = LoadLibraryW((folder + L"\\" + found.cFileName).c_str());
        if (!mod.module)
        {
            mod.entry.problem = "could not be loaded (error " + std::to_string(GetLastError()) + ")";
        }
        else if (auto load = reinterpret_cast<RequiemModLoadFn>(GetProcAddress(mod.module, "RequiemModLoad")); !load)
        {
            mod.entry.problem = "no RequiemModLoad export";
        }
        else
        {
            RequiemModInfo info{};
            bool faulted = false;
            g_calling = &mod;
            g_loading = int(mods.size());
            const int accepted = GuardedLoad(load, &info, &mod.events, &faulted);
            g_loading = -1;
            g_calling = nullptr;
            info.name[sizeof(info.name) - 1] = info.author[sizeof(info.author) - 1] = info.version[sizeof(info.version) - 1] = 0;
            if (info.name[0])
                mod.entry.name = info.name;
            mod.entry.author = info.author;
            mod.entry.version = info.version;
            if (faulted)
                mod.entry.problem = "faulted while loading";
            else if (!accepted)
                mod.entry.problem = "declined to load";
            else
                mod.entry.active = true;
        }
        if (mod.entry.active)
            Log::Write("Mod %s %s (%s) loaded from %s", mod.entry.name.c_str(), mod.entry.version.c_str(),
                       mod.entry.author.empty() ? "unknown author" : mod.entry.author.c_str(), mod.entry.file.c_str());
        else
            Log::Write("Mod %s not loaded: %s", mod.entry.file.c_str(), mod.entry.problem.c_str());
        mods.push_back(std::move(mod));
    } while (FindNextFileW(search, &found));
    FindClose(search);
    std::lock_guard lock(g_lock);
    g_mods = std::move(mods);
}

namespace
{
    // Zone, disguise and witnesses: a change since the previous frame (the first frame of a
    // mission only records them). An actor is suspicious when his tension goes past half,
    // alerted when it reaches the top; he has to calm down (below 0.4, 0.9) to be so again.
    void AwarenessEvents()
    {
        const Awareness::Hitman h = Awareness::State();
        if (!h.known)
            return;
        const int zone = int(h.trespass), disguised = h.disguised ? 1 : 0;
        if (g_aware)
        {
            if (zone != g_zone)
                Each(&RequiemEvents::OnTrespassing, "OnTrespassing", [zone](auto fn) { return GuardedInt(fn, zone); });
            if (disguised != g_disguised)
                Each(&RequiemEvents::OnDisguise, "OnDisguise", [disguised](auto fn) { return GuardedInt(fn, disguised); });
            if (h.witnesses > g_witnesses)
            {
                const int count = h.witnesses;
                Each(&RequiemEvents::OnWitness, "OnWitness", [count](auto fn) { return GuardedInt(fn, count); });
            }
        }
        g_zone = zone;
        g_disguised = disguised;
        g_witnesses = h.witnesses;

        if (!Wants(&RequiemEvents::OnActorSuspicious) && !Wants(&RequiemEvents::OnActorAlerted))
        {
            g_aware = true;
            return;
        }
        std::unordered_map<void*, Mood> moods;
        for (const Awareness::Watcher& w : Awareness::Watchers())
        {
            Mood& mood = moods[w.actor];
            const auto before = g_moods.find(w.actor);
            const Mood was = before != g_moods.end() ? before->second : Mood{};
            mood.suspicious = w.tension > 0.5f || (was.suspicious && w.tension >= 0.4f);
            mood.alerted = w.tension >= 0.99f || (was.alerted && w.tension >= 0.9f);
            if (!g_aware || w.state != int(Actors::State::Awake) || (mood.suspicious == was.suspicious && mood.alerted == was.alerted))
                continue;
            Actors::Info info;
            if (!Actors::ReadOne(w.actor, info))
                continue;
            info.distance = w.distance;
            RequiemActor actor;
            Copy(info, actor);
            if (mood.suspicious && !was.suspicious)
                Each(&RequiemEvents::OnActorSuspicious, "OnActorSuspicious",
                     [&actor](auto fn) { return GuardedActor(fn, &actor); });
            if (mood.alerted && !was.alerted)
                Each(&RequiemEvents::OnActorAlerted, "OnActorAlerted", [&actor](auto fn) { return GuardedActor(fn, &actor); });
        }
        g_moods = std::move(moods);
        g_aware = true;
    }
}

void Mods::Frame()
{
    if (g_mods.empty())
        return;
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    const float seconds = g_last.QuadPart ? float(now.QuadPart - g_last.QuadPart) / float(frequency.QuadPart) : 0.f;
    g_last = now;

    KeyEvents();

    // How the mission ended (the level's own MissionFailed or CompleteLevel), before its end.
    Campaign::Outcome outcome;
    while (Campaign::TakeOutcome(outcome))
    {
        const int completed = outcome.completed ? 1 : 0;
        const char* reason = outcome.reason.c_str();
        Each(&RequiemEvents::OnMissionOutcome, "OnMissionOutcome",
             [completed, reason](auto fn) { return GuardedOutcome(fn, completed, reason); });
    }

    // Mission start and end: 47 appears, disappears, or another 47 replaces him.
    void* hitman = Player::InMission() ? Player::HitmanObject() : nullptr;
    if (hitman != g_hitman)
    {
        if (g_hitman)
        {
            Log::Write("Mods: mission end");
            Each(&RequiemEvents::OnMissionEnd, "OnMissionEnd", [](auto fn) { return Guarded0(fn); });
        }
        g_hitman = hitman;
        g_hitmanDead = false;
        g_hitmanAlive = false;
        g_states.clear();
        g_moods.clear();
        g_bodies.clear();
        g_saves = -1;
        g_aware = false;
        if (hitman)
        {
            Log::Write("Mods: mission start");
            Each(&RequiemEvents::OnMissionStart, "OnMissionStart", [](auto fn) { return Guarded0(fn); });
        }
    }
    if (!hitman)
        return;

    Each(&RequiemEvents::OnFrame, "OnFrame", [seconds](auto fn) { return GuardedFloat(fn, seconds); });

    // 47's death. His actor state is no guide (it reads 0, "dead", from the start of the
    // level): his hit points are. Only a 47 seen with some can die.
    Actors::Info self;
    if (Actors::ReadOne(hitman, self))
    {
        if (self.health > 0.f && !g_hitmanAlive)
        {
            g_hitmanAlive = true;
            Log::Write("Mods: 47 alive (%.0f %% health)", self.health * 100.f);
        }
        const bool dead = g_hitmanAlive && self.health <= 0.f;
        if (dead && !g_hitmanDead)
        {
            Log::Write("Mods: 47 died");
            Each(&RequiemEvents::OnHitmanDied, "OnHitmanDied", [](auto fn) { return Guarded0(fn); });
        }
        g_hitmanDead = dead;
    }

    AwarenessEvents();

    // A save: the mission's count of saves went up.
    const int saves = Missions::SavesUsed();
    if (saves > g_saves && g_saves >= 0)
    {
        Log::Write("Mods: game saved (%d in the mission)", saves);
        Each(&RequiemEvents::OnGameSaved, "OnGameSaved", [saves](auto fn) { return GuardedInt(fn, saves); });
    }
    if (saves >= 0)
        g_saves = saves;

    // Deaths and knock-outs: a change of state since the previous frame. The first frame of
    // a mission only records the states (the dead of the level's start are not news).
    const bool bodies = Wants(&RequiemEvents::OnBodyFound) || Wants(&RequiemEvents::OnBodyHidden);
    if (!Wants(&RequiemEvents::OnActorDied) && !Wants(&RequiemEvents::OnActorKnockedOut) && !bodies)
        return;
    const bool first = g_states.empty();
    std::unordered_map<void*, int> states;
    for (const Actors::Info& info : Actors::Snapshot())
    {
        states[info.actor] = info.state;
        if (bodies)
            BodyEvents(info, first);
        const auto before = g_states.find(info.actor);
        if (first || before == g_states.end() || before->second == info.state)
            continue;
        RequiemActor actor;
        Copy(info, actor);
        if (info.state == int(Actors::State::Dead))
            Each(&RequiemEvents::OnActorDied, "OnActorDied", [&actor](auto fn) { return GuardedActor(fn, &actor); });
        else if (info.state == int(Actors::State::Unconscious))
            Each(&RequiemEvents::OnActorKnockedOut, "OnActorKnockedOut",
                 [&actor](auto fn) { return GuardedActor(fn, &actor); });
    }
    g_states = std::move(states);
}

std::vector<Mods::Entry> Mods::List()
{
    std::lock_guard lock(g_lock);
    std::vector<Entry> list;
    for (const Mod& mod : g_mods)
        list.push_back(mod.entry);
    return list;
}

int Mods::MenuCount()
{
    int count = 0;
    for (const Mod& mod : g_mods)
        if (mod.entry.active && mod.events.OnMenu)
            ++count;
    return count;
}

namespace
{
    Mod* MenuMod(int index)
    {
        for (Mod& mod : g_mods)
            if (mod.entry.active && mod.events.OnMenu && index-- == 0)
                return &mod;
        return nullptr;
    }
}

std::string Mods::MenuName(int index)
{
    const Mod* mod = MenuMod(index);
    return mod ? mod->entry.name : std::string("Mod");
}

std::string Mods::MenuAbout(int index)
{
    const Mod* mod = MenuMod(index);
    if (!mod)
        return {};
    std::string about = "A mod";
    if (!mod->entry.version.empty())
        about += ", version " + mod->entry.version;
    if (!mod->entry.author.empty())
        about += ", by " + mod->entry.author;
    return about + " (" + mod->entry.file + ").";
}

void Mods::Menu(int index)
{
    Mod* mod = MenuMod(index);
    if (!mod)
        return;
    g_calling = mod;
    const bool ok = Guarded0(mod->events.OnMenu);
    g_calling = nullptr;
    if (!ok)
        SwitchOff(*mod, "OnMenu");
}

bool Mods::WantsHud()
{
    return Wants(&RequiemEvents::OnHud);
}

void Mods::Hud(float seconds)
{
    Each(&RequiemEvents::OnHud, "OnHud", [seconds](auto fn) { return GuardedFloat(fn, seconds); });
}

void Mods::MainMenuClicked(int owner, int button)
{
    if (owner < 0 || owner >= int(g_mods.size()))
        return;
    Mod& mod = g_mods[owner];
    if (!mod.entry.active || !mod.events.OnMainMenuButton)
        return;
    g_calling = &mod;
    const bool ok = GuardedInt(mod.events.OnMainMenuButton, button);
    g_calling = nullptr;
    if (!ok)
        SwitchOff(mod, "OnMainMenuButton");
}
