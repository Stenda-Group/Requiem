#include "Awareness.h"
#include "Actors.h"
#include "Instinct.h"
#include "Log.h"
#include "Pattern.h"
#include "Player.h"
#include "Settings.h"

#include <windows.h>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace
{
    // ZHitman3 fields, read out of UpdateClearance.
    uint32_t g_roomZone = 0, g_customZone = 0, g_clear = 0, g_suit = 0;
    bool g_zones = false;

    using FnRefToPtr = void*(__thiscall*)(void* buffer, uint32_t ref);
    FnRefToPtr g_refToPtr = nullptr;
    void** g_buffer = nullptr;

    // Fields of the release build (ReHitman's names, offsets read in its code).
    constexpr uint32_t OSD = 0xA4C;              // ZHM3GameData::m_pOSD
    constexpr uint32_t OSD_SHOWN = 0x164;        // the suspicion meter as drawn, 0..100
    constexpr uint32_t OSD_TENSION = 0x168;      // the suspicion meter's target, 0..100
    constexpr uint32_t LEVEL_CONTROL = 0xA48;    // ZHM3GameData::m_pLevelControl
    constexpr uint32_t WITNESSES = 0x488;        // its witnesses' REFTAB32 count (dead ones too)
    constexpr uint32_t ACTOR_OUTFIT = 0x904;     // ZREF to the actor's own outfit
    constexpr uint32_t ACTOR_TENSION = 0x92C;    // m_fTension, 0..100
    constexpr uint32_t ACTOR_SEEING = 0x99C;     // m_tBeganSeeingHitman, non-zero while he sees 47
    constexpr uint32_t SUIT_GROUP = 0x94;        // ZHM3HmAs: disguise group

    // ZHM3Actor's virtual functions (the order ReHitman gives, checked in the code).
    constexpr int SLOT_BONE_POS = 206;           // GetIKBonePos(int bone, ZVector3&)
    constexpr int SLOT_HEAD_BONE = 209;          // HeadBoneIndex()

    // The witnesses the end of the mission counts (ZHM3LevelControl, the loop over its
    // m_rtWitnesses): every one of the table who is not dead. The table's offset, its two
    // walking functions and the actor's "is dead" are read out of that loop.
    uint32_t g_witnessTable = 0, g_runFirst = 0, g_runNext = 0, g_isDead = 0;
    using FnWitnessRef = void*(__cdecl*)(uint32_t ref); // the game's own ZGEOM::RefToPtr
    FnWitnessRef g_witnessRef = nullptr;

    int LiveWitnesses(uint8_t* level)
    {
        using FnRun = uint32_t(__thiscall*)(void* table, uint32_t* run);
        using FnDead = bool(__thiscall*)(void* actor);
        if (!g_witnessTable || !g_witnessRef)
            return -1;
        __try
        {
            void* table = level + g_witnessTable;
            void** functions = *static_cast<void***>(table);
            uint32_t run[8] = {};
            reinterpret_cast<FnRun>(functions[g_runFirst / 4])(table, run);
            uint32_t ref = reinterpret_cast<FnRun>(functions[g_runNext / 4])(table, run);
            int count = 0;
            for (int guard = 0; run[0] && guard < 1000; ++guard)
            {
                if (void* actor = g_witnessRef(ref))
                    if (!reinterpret_cast<FnDead>((*static_cast<void***>(actor))[g_isDead / 4])(actor))
                        ++count;
                ref = reinterpret_cast<FnRun>(functions[g_runNext / 4])(table, run);
            }
            return count;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    std::mutex g_lock;
    Awareness::Hitman g_state;
    std::vector<Awareness::Watcher> g_watchers;
    std::unordered_map<const void*, bool> g_tables; // actor vtable -> its head functions look right

    template <typename T>
    bool Read(const void* address, T& value)
    {
        __try
        {
            std::memcpy(&value, address, sizeof(T));
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    void* Deref(const uint8_t* base, uint32_t offset)
    {
        uint32_t value = 0;
        return base && Read(base + offset, value) ? reinterpret_cast<void*>(uintptr_t(value)) : nullptr;
    }

    void* RefToPtr(uint32_t ref)
    {
        if (!g_refToPtr || !g_buffer || !ref)
            return nullptr;
        __try
        {
            return *g_buffer ? g_refToPtr(*g_buffer, ref) : nullptr;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    int GroupOfSuit(const void* suit)
    {
        int group = -1;
        if (!suit || !Read(static_cast<const uint8_t*>(suit) + SUIT_GROUP, group))
            return -1;
        return group;
    }

    bool Starts(const void* code, const char* bytes, size_t n)
    {
        char have[16] = {};
        return n <= sizeof(have) && Read(code, have) && !std::memcmp(have, bytes, n);
    }

    // The actor's vtable carries the functions where they are expected: HeadBoneIndex pushes
    // the head's id (7) to the bone lookup, GetIKBonePos keeps a 3x3 matrix of its own.
    bool HeadFunctions(void* const* table)
    {
        const auto found = g_tables.find(table);
        if (found != g_tables.end())
            return found->second;
        void* head = nullptr;
        void* pos = nullptr;
        const bool ok = Read(table + SLOT_HEAD_BONE, head) && Read(table + SLOT_BONE_POS, pos) &&
                        Starts(head, "\x8B\x01\x6A\x07\xFF\x90", 6) &&
                        Starts(pos, "\x8B\x44\x24\x04\x8B\x54\x24\x08\x83\xEC\x24", 11);
        g_tables[table] = ok;
        if (!ok)
            Log::Write("Awareness: actor table %p has no head functions where expected", table);
        return ok;
    }

    bool CallHead(void* actor, void* const* table, float out[3])
    {
        using FnIndex = int(__thiscall*)(void*);
        using FnPos = void(__thiscall*)(void*, int, float*);
        __try
        {
            const int bone = reinterpret_cast<FnIndex>(table[SLOT_HEAD_BONE])(actor);
            if (bone < 0 || bone > 200)
                return false;
            reinterpret_cast<FnPos>(table[SLOT_BONE_POS])(actor, bone, out);
            return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool HeadOf(void* actor, float out[3])
    {
        void* const* table = nullptr;
        if (!Read(actor, table) || !table || !HeadFunctions(table))
            return false;
        return CallHead(actor, table, out);
    }
}

bool Awareness::Install()
{
    const auto image = Pattern::GameImage();
    // ZHitman3::UpdateClearance: the custom zone wins over the room's, then the request to
    // validate it; a little further, the suit's IsZoneAllowed written to m_bZoneClear.
    const uint8_t* zones = Pattern::Find(image,
        "8B BE ?? ?? ?? ?? 85 FF 75 06 8B BE ?? ?? ?? ?? 3B FB 75 0A 8A 86 ?? ?? ?? ?? 84 C0 74 ?? C6 86",
        "ZHitman3::UpdateClearance (zones)");
    const uint8_t* suit = Pattern::Find(image,
        "8B 8E ?? ?? ?? ?? 85 C9 74 ?? 8B 01 57 FF 90 50 02 00 00 84 C0 88 86", "ZHitman3::UpdateClearance (suit)");
    if (zones && suit)
    {
        std::memcpy(&g_customZone, zones + 2, 4);
        std::memcpy(&g_roomZone, zones + 12, 4);
        std::memcpy(&g_suit, suit + 2, 4);
        std::memcpy(&g_clear, suit + 23, 4);
        g_zones = g_roomZone < 0x4000 && g_customZone < 0x4000 && g_suit < 0x4000 && g_clear < 0x4000;
        Log::Write("Awareness: zone +%X, custom zone +%X, clear +%X, suit +%X", g_roomZone, g_customZone, g_clear, g_suit);
    }

    // ZGeomBuffer::GeomRefToPtr, and the buffer its callers hand it.
    if (const uint8_t* f = Pattern::Find(image,
            "8B 44 24 04 50 E8 ?? ?? ?? ?? 85 C0 74 0B 8B 40 60 85 C0 75 06 CC C2 04 00 33 C0 C2 04 00",
            "ZGeomBuffer::GeomRefToPtr"))
    {
        for (const uint8_t* p = image.start; p + 12 < image.start + image.size; ++p)
            if (p[0] == 0x8B && p[1] == 0x0D && p[6] == 0x50 && p[7] == 0xE8 && Pattern::RelativeTarget(p + 7) == f)
            {
                g_buffer = *reinterpret_cast<void** const*>(p + 2);
                break;
            }
        g_refToPtr = reinterpret_cast<FnRefToPtr>(const_cast<uint8_t*>(f));
    }
    // ZHM3LevelControl's end of mission: lea edi, [esi + table]; RunInitNxtRef; RunNxtRef;
    // then for each: GeomRefToPtr, IsDead, inc witnesses.
    if (const uint8_t* w = Pattern::Find(image,
            "8D BE ?? ?? 00 00 3B FB 74 ?? 8B 17 8D 44 24 ?? 50 8B CF FF 52 ?? 8B 17 8D 44 24 ?? 50 8B CF FF 52 ?? "
            "39 5C 24 ?? 74 ?? EB ?? 8D 49 00 50 E8 ?? ?? ?? ?? 83 C4 04 3B C3 75 01 CC 8B 10 8B C8 FF 92 ?? ?? 00 00 "
            "84 C0 75 06 FF 05",
            "ZHM3LevelControl witnesses"))
    {
        std::memcpy(&g_witnessTable, w + 2, 4);
        g_runFirst = w[21];
        g_runNext = w[33];
        std::memcpy(&g_isDead, w + 65, 4);
        g_witnessRef = reinterpret_cast<FnWitnessRef>(const_cast<uint8_t*>(Pattern::RelativeTarget(w + 46)));
        if (g_witnessTable > 0x4000 || g_isDead > 0x1000 || (g_runFirst & 3) || (g_runNext & 3) || (g_isDead & 3))
            g_witnessTable = 0;
        Log::Write("Awareness: witnesses +%X (walk %X/%X, dead %X)", g_witnessTable, g_runFirst, g_runNext, g_isDead);
    }
    if (!g_buffer)
        Log::Write("Awareness: no geometry buffer: nobody will be shown as able to unmask 47");
    return g_zones;
}

void Awareness::Frame()
{
    Hitman state;
    std::vector<Watcher> watchers;
    auto* hitman = static_cast<uint8_t*>(Player::InMission() ? Player::HitmanObject() : nullptr);
    if (!hitman)
    {
        std::lock_guard lock(g_lock);
        g_state = state;
        g_watchers.clear();
        g_tables.clear();
        return;
    }

    uint32_t suit = 0, own = 0;
    if (g_zones)
    {
        uint32_t room = 0, custom = 0;
        uint8_t clear = 1;
        if (Read(hitman + g_roomZone, room) && Read(hitman + g_customZone, custom) && Read(hitman + g_clear, clear) &&
            Read(hitman + g_suit, suit) && Read(hitman + g_suit + 4, own)) // his own suit follows the current one
        {
            state.known = true;
            state.zone = int(custom ? custom : room);
            if (!clear && state.zone > 1)
                state.trespass = state.zone >= 128 ? Zone::Hostile : Zone::Trespassing;
            state.disguised = suit && own && suit != own;
            state.suitGroup = state.disguised ? GroupOfSuit(reinterpret_cast<void*>(uintptr_t(suit))) : -1;
            state.suit = reinterpret_cast<void*>(uintptr_t(suit));
        }
    }
    if (const uint8_t* game = Player::GameData())
    {
        const auto unit = [](float v) { return std::isfinite(v) ? std::fmin(std::fmax(v / 100.f, 0.f), 1.f) : 0.f; };
        float tension = 0.f, shown = 0.f;
        if (const auto* osd = static_cast<const uint8_t*>(Deref(game, OSD)); osd && Read(osd + OSD_TENSION, tension) &&
                                                                              Read(osd + OSD_SHOWN, shown))
        {
            state.suspicion = unit(tension);
            state.shown = unit(shown);
            state.alert = state.shown >= 0.99f ? Hitman::Alert::Detected
                        : state.shown >= 0.29f ? Hitman::Alert::Suspicious
                                               : Hitman::Alert::None;
        }
        int count = 0;
        if (auto* level = static_cast<uint8_t*>(Deref(game, LEVEL_CONTROL)))
        {
            count = LiveWitnesses(level);
            if (count < 0 && !Read(level + WITNESSES, count))
                count = 0;
            state.witnesses = count >= 0 && count < 1000 ? count : 0;
        }
    }

    float mat[9], centre[3], half = 0.f;
    const bool here = Player::HitmanPlacement(mat, centre, &half);
    const bool heads = Instinct::Strength() > 0.f && (state.suitGroup >= 0 || state.trespass != Zone::None);
    const float range = Config::Get().instinctRange;
    for (const Actors::Group& g : Actors::Groups())
    {
        if (g.actor == hitman)
            continue;
        const auto* actor = static_cast<const uint8_t*>(g.actor);
        Watcher w;
        w.actor = g.actor;
        w.kind = g.kind;
        w.state = g.state;
        float tension = 0.f;
        uint32_t seeing = 0;
        if (Read(actor + ACTOR_TENSION, tension) && std::isfinite(tension))
            w.tension = std::fmin(std::fmax(tension / 100.f, 0.f), 1.f);
        w.seeing = Read(actor + ACTOR_SEEING, seeing) && seeing != 0;
        if (here)
        {
            const float dx = g.pos[0] - centre[0], dy = g.pos[1] - (centre[1] - half), dz = g.pos[2] - centre[2];
            w.distance = std::sqrt(dx * dx + dy * dy + dz * dz) / 100.f;
        }
        if (state.suitGroup >= 0 && g.state == int(Actors::State::Awake))
        {
            uint32_t ref = 0;
            if (Read(actor + ACTOR_OUTFIT, ref))
                w.canUnmask = GroupOfSuit(RefToPtr(ref)) == state.suitGroup;
        }
        // Where his clothes do not allow him, guards and police react to him whatever he
        // wears: they are marked too.
        if (state.trespass != Zone::None && g.state == int(Actors::State::Awake) &&
            (g.kind == int(Actors::Kind::Guard) || g.kind == int(Actors::Kind::Police)))
            w.canUnmask = true;
        float local[3];
        if (w.canUnmask && heads && w.distance <= range && HeadOf(g.actor, local))
        {
            // GetIKBonePos answers in the actor's own space (a standing head at y 160, a
            // seated one at 63): his root matrix, rows x, y, z, takes it into the world.
            for (int i = 0; i < 3; ++i)
                w.head[i] = g.pos[i] + local[0] * g.mat[i] + local[1] * g.mat[3 + i] + local[2] * g.mat[6 + i];
            w.hasHead = true;
        }
        watchers.push_back(w);
    }

    std::lock_guard lock(g_lock);
    g_state = state;
    g_watchers = std::move(watchers);
}

Awareness::Hitman Awareness::State()
{
    std::lock_guard lock(g_lock);
    return g_state;
}

std::vector<Awareness::Watcher> Awareness::Watchers()
{
    std::lock_guard lock(g_lock);
    return g_watchers;
}

bool Awareness::Head(void* actor, float world[3])
{
    Actors::Group g;
    float local[3];
    if (!actor || !Actors::GroupOf(actor, g) || !HeadOf(actor, local))
        return false;
    for (int i = 0; i < 3; ++i)
        world[i] = g.pos[i] + local[0] * g.mat[i] + local[1] * g.mat[3 + i] + local[2] * g.mat[6 + i];
    return true;
}

bool Awareness::Find(void* actor, Watcher& watcher)
{
    std::lock_guard lock(g_lock);
    for (const Watcher& w : g_watchers)
        if (w.actor == actor)
        {
            watcher = w;
            return true;
        }
    return false;
}

void* Awareness::Object(uint32_t ref)
{
    return RefToPtr(ref);
}

namespace
{
    constexpr uint32_t ZONE_REVALIDATE = 1;   // the byte after m_bZoneClear: judge the zone again
    constexpr uint32_t VT_ZONE_ALLOWED = 0x250; // ZHM3HmAs::IsZoneAllowed(int zone), read in UpdateClearance
    bool g_imposed = false;
    uint32_t g_imposedWas = 0;

    bool CallZoneAllowed(void* suit, int zone, bool& allowed)
    {
        using FnAllowed = bool(__thiscall*)(void* self, int zone);
        __try
        {
            allowed = (*reinterpret_cast<FnAllowed**>(suit))[VT_ZONE_ALLOWED / 4](suit, zone);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }
}

int Awareness::RoomZone()
{
    auto* hitman = static_cast<uint8_t*>(Player::InMission() ? Player::HitmanObject() : nullptr);
    uint32_t room = 0;
    return hitman && g_zones && Read(hitman + g_roomZone, room) ? int(room) : 0;
}

bool Awareness::ZoneAllowed(int zone)
{
    if (zone <= 1)
        return true;
    auto* hitman = static_cast<uint8_t*>(Player::InMission() ? Player::HitmanObject() : nullptr);
    uint32_t suit = 0;
    if (!hitman || !g_zones || !Read(hitman + g_suit, suit) || !suit)
        return false;
    bool allowed = false;
    return CallZoneAllowed(reinterpret_cast<void*>(uintptr_t(suit)), zone, allowed) && allowed;
}

void Awareness::ImposeZone(int zone)
{
    auto* hitman = static_cast<uint8_t*>(Player::InMission() ? Player::HitmanObject() : nullptr);
    if (!hitman || !g_zones)
        return;
    if (!g_imposed)
    {
        Read(hitman + g_customZone, g_imposedWas);
        g_imposed = true;
    }
    uint32_t now = 0;
    if (Read(hitman + g_customZone, now) && now == uint32_t(zone))
        return;
    *reinterpret_cast<uint32_t*>(hitman + g_customZone) = uint32_t(zone);
    hitman[g_clear + ZONE_REVALIDATE] = 1;
}

void Awareness::LiftZone()
{
    if (!g_imposed)
        return;
    g_imposed = false;
    auto* hitman = static_cast<uint8_t*>(Player::InMission() ? Player::HitmanObject() : nullptr);
    if (!hitman || !g_zones)
        return;
    *reinterpret_cast<uint32_t*>(hitman + g_customZone) = g_imposedWas;
    hitman[g_clear + ZONE_REVALIDATE] = 1;
}
