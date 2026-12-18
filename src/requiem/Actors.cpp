#include "Actors.h"
#include "Log.h"
#include "Pattern.h"
#include "Player.h"

#include <windows.h>
#include <MinHook.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

namespace
{
    // ZHM3Actor (ReHitman's layout, checked against this build's code).
    constexpr uint32_t BASE_GEOM = 0x4;          // ZGEOM::m_baseGeom
    constexpr uint32_t ACTOR_STATE = 0x5E2;      // ZActor::m_ActorState (int8), read by IsDead & co
    constexpr uint32_t CHARACTER_TYPE = 0x900;   // ZHM3Actor::m_eCharacterType
    constexpr uint32_t START_HITPOINTS = 0x924;  // ZHM3Actor::m_fStartingHitpoints
    constexpr uint32_t HITPOINTS = 0x928;        // ZHM3Actor::m_fHitpoints
    // ZBaseGeom. An actor's own geometry is its root bone, "Ground", at (0, 0, 0) in its
    // parent: the actor's name is the parent group's, its place comes from GetActorRootTM.
    constexpr uint32_t GEOM_PARENT = 0x50;       // ZBaseGeom*
    constexpr uint32_t GEOM_NAME = 0x6C;         // const char*
    // Virtual functions (byte offsets in the vtable), found in this build:
    constexpr uint32_t VT_MOVE_TO_MAT_POS = 0x2A4; // ZLNKOBJ::MoveToMatPos(const float* mat, const float* pos)
    constexpr uint32_t VT_GET_ROOT_TM = 0x550;     // ZActor::GetActorRootTM(float* mat, float* pos), 0x593910
    constexpr uint32_t VT_DIE_BY_FORCE = 0x5F4;    // ZHM3Actor::DieByForce(pos, dir, force, flags), 0x63C270
    constexpr uint32_t VT_KNOCKOUT = 0x5FC;        // ZActor::Knockout(), 0x502750

    using FnCtor = void*(__thiscall*)(void* self, const char* name, void* baseGeom);
    using FnDtor = void(__thiscall*)(void* self);
    using FnMoveToMatPos = void(__thiscall*)(void* self, const float* mat, const float* pos);
    using FnDieByForce = void(__thiscall*)(void* self, const float* pos, const float* dir, float force, uint32_t flags);
    using FnKnockout = void(__thiscall*)(void* self);
    using FnGetRootTM = void(__thiscall*)(void* self, float* mat, float* pos);

    FnCtor o_Ctor = nullptr;
    FnDtor o_Dtor = nullptr;
    bool g_available = false;

    std::mutex g_lock;
    std::vector<void*> g_actors;

    struct Pending
    {
        void* actor;
        Actors::Action action;
    };
    std::vector<Pending> g_pending;

    void* __fastcall h_Ctor(void* self, void* /*edx*/, const char* name, void* baseGeom)
    {
        void* result = o_Ctor(self, name, baseGeom);
        std::lock_guard lock(g_lock);
        g_actors.push_back(self);
        return result;
    }

    void __fastcall h_Dtor(void* self, void* /*edx*/)
    {
        {
            std::lock_guard lock(g_lock);
            for (size_t i = 0; i < g_actors.size(); ++i)
                if (g_actors[i] == self)
                {
                    g_actors[i] = g_actors.back();
                    g_actors.pop_back();
                    break;
                }
            for (Pending& p : g_pending)
                if (p.actor == self)
                    p.actor = nullptr;
        }
        o_Dtor(self);
    }

    template <typename Fn>
    Fn Virtual(void* object, uint32_t offset)
    {
        return *reinterpret_cast<Fn*>(*reinterpret_cast<uint8_t**>(object) + offset);
    }

    bool Hook(const uint8_t* target, void* detour, void** original, const char* name)
    {
        MH_STATUS s = MH_CreateHook(const_cast<uint8_t*>(target), detour, original);
        if (s == MH_OK)
            s = MH_EnableHook(const_cast<uint8_t*>(target));
        Log::Write("Hook %-34s %s (%s)", name, s == MH_OK ? "installed" : "FAILED", MH_StatusToString(s));
        return s == MH_OK;
    }

    // Reads an actor without trusting it: an entry the game freed without its destructor
    // (it never happened, but the menu must not take the game down if it does) is skipped.
    bool Read(void* actor, Actors::Info& info)
    {
        __try
        {
            const uint8_t* a = static_cast<const uint8_t*>(actor);
            const uint8_t* geom = *reinterpret_cast<uint8_t* const*>(a + BASE_GEOM);
            info.actor = actor;
            info.state = *reinterpret_cast<const int8_t*>(a + ACTOR_STATE);
            info.kind = *reinterpret_cast<const int32_t*>(a + CHARACTER_TYPE);
            const float start = *reinterpret_cast<const float*>(a + START_HITPOINTS);
            const float hp = *reinterpret_cast<const float*>(a + HITPOINTS);
            info.health = start > 0.f ? hp / start : 0.f;
            if (info.health < 0.f)
                info.health = 0.f;
            info.name[0] = 0;
            if (!geom)
                return false;
            const uint8_t* group = *reinterpret_cast<uint8_t* const*>(geom + GEOM_PARENT);
            if (!group)
                return false;
            float mat[9];
            Virtual<FnGetRootTM>(actor, VT_GET_ROOT_TM)(actor, mat, info.pos);
            // Characters look along -row 0.
            const float flat = std::sqrt(mat[0] * mat[0] + mat[2] * mat[2]);
            if (flat > 0.01f)
            {
                info.facing[0] = -mat[0] / flat;
                info.facing[1] = -mat[2] / flat;
            }
            const char* name = *reinterpret_cast<const char* const*>(group + GEOM_NAME);
            if (name)
            {
                size_t i = 0;
                for (; i + 1 < sizeof(info.name) && name[i]; ++i)
                    info.name[i] = name[i];
                info.name[i] = 0;
                for (size_t j = 0; j < i; ++j)
                    if (info.name[j] == '!')
                        info.shortStart = int(j + 1);
            }
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // One name of the level, readable: words split on "_" and on capitals ("MovieStarAgent"),
    // capital only on the first word (acronyms such as "TV" kept), numbers ("04") moved to the
    // end in brackets. "1_Sentries" (an ordering prefix) gives "Sentries".
    void Humanise(const char* in, size_t length, char* out, size_t size)
    {
        char words[16][32] = {};
        int count = 0;
        char number[8] = {};
        size_t i = 0;
        while (i < length && count < 16)
        {
            while (i < length && (in[i] == '_' || in[i] == ' ' || in[i] == '-'))
                ++i;
            if (i >= length)
                break;
            char word[32] = {};
            size_t w = 0;
            const bool digits = in[i] >= '0' && in[i] <= '9';
            while (i < length && in[i] != '_' && in[i] != ' ' && in[i] != '-' && w + 1 < sizeof(word))
            {
                const char c = in[i];
                const bool isDigit = c >= '0' && c <= '9';
                if (w && isDigit != digits)
                    break;
                // A capital after a lower-case letter starts a word ("MovieStar"), and so does
                // the last capital of a run followed by a lower-case one ("TVCrew").
                if (w && !digits && c >= 'A' && c <= 'Z')
                {
                    const char prev = in[i - 1];
                    const bool prevLower = prev >= 'a' && prev <= 'z';
                    const bool nextLower = i + 1 < length && in[i + 1] >= 'a' && in[i + 1] <= 'z';
                    if (prevLower || nextLower)
                        break;
                }
                word[w++] = c;
                ++i;
            }
            if (digits)
            {
                // Leading zeros off; only the first number is kept, the order prefix of a group
                // ("1_") dropped altogether.
                const char* d = word;
                while (d[0] == '0' && d[1])
                    ++d;
                if (count && !number[0])
                    strncpy_s(number, d, _TRUNCATE);
                continue;
            }
            strncpy_s(words[count++], word, _TRUNCATE);
        }
        out[0] = 0;
        for (int k = 0; k < count; ++k)
        {
            char* word = words[k];
            bool acronym = word[1] != 0;
            for (char* c = word; *c; ++c)
                if (*c < 'A' || *c > 'Z')
                    acronym = false;
            if (!acronym)
                for (char* c = word + (k == 0 ? 1 : 0); *c; ++c)
                    if (*c >= 'A' && *c <= 'Z')
                        *c = char(*c - 'A' + 'a');
            if (k == 0 && word[0] >= 'a' && word[0] <= 'z')
                word[0] = char(word[0] - 'a' + 'A');
            if (k)
                strncat_s(out, size, " ", _TRUNCATE);
            strncat_s(out, size, word, _TRUNCATE);
        }
        if (number[0])
        {
            strncat_s(out, size, " (", _TRUNCATE);
            strncat_s(out, size, number, _TRUNCATE);
            strncat_s(out, size, ")", _TRUNCATE);
        }
    }

    void MakeLabels(Actors::Info& info)
    {
        const char* name = info.name;
        Humanise(name + info.shortStart, std::strlen(name + info.shortStart), info.label, sizeof(info.label));
        if (!info.label[0])
            strncpy_s(info.label, "(no name)", _TRUNCATE);
        // The group: every part before the last one, "Characters" left out.
        info.group[0] = 0;
        const char* part = name;
        while (part < name + info.shortStart)
        {
            const char* end = std::strchr(part, '!');
            if (!end || end >= name + info.shortStart)
                break;
            if (!(end - part == 10 && std::strncmp(part, "Characters", 10) == 0))
            {
                char piece[48];
                Humanise(part, size_t(end - part), piece, sizeof(piece));
                if (piece[0])
                {
                    if (info.group[0])
                        strncat_s(info.group, " / ", _TRUNCATE);
                    strncat_s(info.group, piece, _TRUNCATE);
                }
            }
            part = end + 1;
        }
    }

    // Matrix and position of an actor, in the world.
    bool Placement(void* actor, float mat[9], float pos[3])
    {
        __try
        {
            const uint8_t* geom = *reinterpret_cast<uint8_t* const*>(static_cast<uint8_t*>(actor) + BASE_GEOM);
            if (!geom || !*reinterpret_cast<uint8_t* const*>(geom + GEOM_PARENT))
                return false;
            Virtual<FnGetRootTM>(actor, VT_GET_ROOT_TM)(actor, mat, pos);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // A body width, in the engine's units (centimetres: 47's box is 2 m high).
    constexpr float GAP = 80.f;

    bool Alive(void* actor)
    {
        std::lock_guard lock(g_lock);
        for (void* a : g_actors)
            if (a == actor)
                return true;
        return false;
    }

    // Walking and tension, read out of the script interface's wrappers (Zactor__Movetoposq,
    // Zactor__Stoppath, Zhm3Actor__Settension):
    //   MoveToPosition(const ZVector3* pos, const ZVector3* dir) -> 2 while a path is on its way
    //   SetMoveSpeedMultiplier(float)
    //   RemovePath(uint8_t, PATH_CANCEL_REASONS, bool), called by the script as (2, 3, false)
    //   ZActor::SyncMoveSet(int8_t set, int8_t state, bool force), not virtual: state 1 walks, 2 runs
    //   ZHM3Actor::SetTensionLevel(int level), not virtual
    uint32_t g_vtMoveTo = 0, g_vtSpeed = 0, g_vtRemovePath = 0;
    using FnMoveTo = int(__thiscall*)(void* self, const float* pos, const float* dir);
    using FnSpeed = void(__thiscall*)(void* self, float multiplier);
    using FnRemovePath = void(__thiscall*)(void* self, uint32_t which, uint32_t reason, uint32_t flag);
    using FnSyncMoveSet = void(__thiscall*)(void* self, int8_t set, int8_t state, bool force);
    using FnSetTensionLevel = void(__thiscall*)(void* self, int level);
    // ZHM3Actor's speech by its kind (eAudioType): the definition's sound, played from him.
    using FnSpeak = uint32_t(__thiscall*)(void* self, int type, int event, float a, float b, float c);
    FnSpeak g_speak = nullptr;
    // Zactor__Setscriptpaused: bit 0 of this byte holds the actor's script (his rounds, his post).
    uint32_t g_scriptPaused = 0;
    // Animations by name, as the scripts play them (Zlink__Getanim, Zlink__Playanimsegment,
    // Zhm3Actor__Playscriptubanim).
    using FnFindAnim = int(__thiscall*)(void* self, uint16_t* id, const char* name);
    using FnAnimOf = void*(__thiscall*)(void* self, int id);
    using FnPlayAnim = int(__thiscall*)(void* self, void* anim, int segment, float start, float end, float blend);
    using FnPlayUpper = int(__thiscall*)(void* self, void* anim, float speed, bool force);
    FnFindAnim g_findAnim = nullptr;
    FnAnimOf g_animOf = nullptr;
    FnPlayAnim g_playAnim = nullptr;
    FnPlayUpper g_playUpper = nullptr;
    constexpr size_t ANIM_FRAMES = 0x4;   // int16: frames + 1 (Zlink__Getnumberofframes)
    constexpr size_t ANIM_FLAGS = 0x34;   // 0x10: an upper-body animation
    constexpr size_t UB_FLAGS = 0x8DA;    // 0x20: the script's upper-body animation loops
    constexpr size_t MUTED = 0xB4A; // bit 2: the actor says nothing (Zhm3Actor__Playactorspeech)
    FnSyncMoveSet g_syncMoveSet = nullptr;
    FnSetTensionLevel g_setTensionLevel = nullptr;
    constexpr uint32_t TENSION = 0x92C;          // ZHM3Actor::m_fTension (0..100)
    constexpr uint32_t DECAY_TENSION = 0x930;    // ZHM3Actor::m_bDecayTension

    bool CallWalk(void* actor, const float* feet, bool run, int& result)
    {
        __try
        {
            result = Virtual<FnMoveTo>(actor, g_vtMoveTo)(actor, feet, nullptr);
            if (result == 2)
            {
                Virtual<FnSpeed>(actor, g_vtSpeed)(actor, 1.f);
                g_syncMoveSet(actor, 0, run ? 2 : 1, false);
            }
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool CallStop(void* actor)
    {
        __try
        {
            Virtual<FnRemovePath>(actor, g_vtRemovePath)(actor, 2, 3, 0);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool CallTensionLevel(void* actor, int level)
    {
        __try
        {
            g_setTensionLevel(actor, level);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool CallSpeak(void* actor, int type, float range)
    {
        __try
        {
            if (static_cast<const uint8_t*>(actor)[MUTED] & 2)
                return false;
            g_speak(actor, type, 0, 0.f, 0.f, range);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    bool CallGesture(void* actor, const char* name, int& frames, bool& upper)
    {
        __try
        {
            uint16_t id = 0xFFFF;
            if (g_findAnim(actor, &id, name) <= 0 || id == 0xFFFF)
                return false;
            void* anim = g_animOf(actor, id);
            if (!anim)
                return false;
            const auto* a = static_cast<const uint8_t*>(anim);
            frames = *reinterpret_cast<const int16_t*>(a + ANIM_FRAMES) - 1;
            upper = (a[ANIM_FLAGS] & 0x10) != 0;
            if (upper)
            {
                // As Zhm3Actor__Playscriptubanim: once, not looped.
                g_playUpper(actor, anim, 1.f, true);
                static_cast<uint8_t*>(actor)[UB_FLAGS] &= ~0x20;
            }
            else
                g_playAnim(actor, anim, 4, 0.f, -1.f, 1.f); // as the engine plays a whole animation
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    void InstallWalking(const Pattern::Region& image)
    {
        const uint8_t* find = Pattern::Find(image, "8B 44 24 10 50 8D 4C 24 08 51 8B CE 66 C7 44 24 0C FF FF E8",
                                            "Zlink__Getanim");
        const uint8_t* upper = Pattern::Find(image,
            "8B 44 24 0C 50 8B CE E8 ?? ?? ?? ?? 85 C0 74 20 8A 4C 24 10 84 C9 0F 95 C1 51 68 00 00 80 3F 50 8B CE E8 ?? ?? ?? ?? 80 A6 DA 08 00 00 DF",
            "Zhm3Actor__Playscriptubanim");
        const uint8_t* whole = Pattern::Find(image,
            "50 8B CE E8 ?? ?? ?? ?? 8B 4C 24 1C 8B 54 24 18 51 8B 4C 24 18 52 8B 54 24 18 51 52 50 8B CE E8",
            "Zlink__Playanimsegment");
        if (find && upper && whole)
        {
            g_findAnim = reinterpret_cast<FnFindAnim>(const_cast<uint8_t*>(Pattern::RelativeTarget(find + 19)));
            g_animOf = reinterpret_cast<FnAnimOf>(const_cast<uint8_t*>(Pattern::RelativeTarget(upper + 7)));
            g_playUpper = reinterpret_cast<FnPlayUpper>(const_cast<uint8_t*>(Pattern::RelativeTarget(upper + 34)));
            g_playAnim = reinterpret_cast<FnPlayAnim>(const_cast<uint8_t*>(Pattern::RelativeTarget(whole + 31)));
        }
        Log::Write("Actors: animations %p %p %p %p", reinterpret_cast<void*>(g_findAnim), reinterpret_cast<void*>(g_animOf),
                   reinterpret_cast<void*>(g_playUpper), reinterpret_cast<void*>(g_playAnim));
        // Zhm3Actor__Playactorspeech, its end: the speech with the values of its kind.
        const uint8_t* speak = Pattern::Find(image, "8B 44 24 0C 8B 4C 24 10 8B 54 24 14 50 51 52 6A 00 55 8B CE E8",
                                             "Zhm3Actor__Playactorspeech");
        if (speak)
            g_speak = reinterpret_cast<FnSpeak>(const_cast<uint8_t*>(Pattern::RelativeTarget(speak + 20)));
        Log::Write("Actors: speech %p", reinterpret_cast<void*>(g_speak));
        // Zactor__Setscriptpaused: mov dl,[esp+0Ch]; mov cl,[esi+8DCh]; test dl,dl; setne al. The
        // offset is part of the motif: three other wrappers set a flag the same way elsewhere.
        if (const uint8_t* paused = Pattern::Find(image, "8A 54 24 0C 8A 8E DC 08 00 00 84 D2 0F 95 C0 32 C1 24 01",
                                                  "Zactor__Setscriptpaused"))
        {
            std::memcpy(&g_scriptPaused, paused + 6, 4);
            if (g_scriptPaused < 0x400 || g_scriptPaused > 0x2000)
                g_scriptPaused = 0;
        }
        Log::Write("Actors: script pause +%X", g_scriptPaused);
        // Zactor__Movetoposq: MoveToPosition(&pos, 0); if 2: SetMoveSpeedMultiplier, SyncMoveSet.
        const uint8_t* move = Pattern::Find(image, "8B 06 53 6A 00 8D 4C 24 14 51 8B CE FF 90 ?? ?? ?? ?? 8B D8 83 FB 02 75",
                                            "Zactor__Movetoposq");
        // Zactor__Stoppath: RemovePath(2, 3, false).
        const uint8_t* stop = Pattern::Find(image, "8B 06 6A 00 6A 03 6A 02 8B CE FF 90 ?? ?? ?? ?? 5E C3",
                                            "Zactor__Stoppath");
        // Zhm3Actor__Settension: SetTensionLevel(level), then the HUD's meter.
        const uint8_t* tension = Pattern::Find(image,
            "57 8B 7C 24 10 57 8B CE E8 ?? ?? ?? ?? A1 ?? ?? ?? ?? 8B 88 4C 0A 00 00 85 C9 74 06 57 E8",
            "Zhm3Actor__Settension");
        if (!move || !stop || !tension)
            return;
        std::memcpy(&g_vtMoveTo, move + 14, 4);
        std::memcpy(&g_vtRemovePath, stop + 12, 4);
        // Further in Movetoposq: mov edx,[esi]; push eax; mov ecx,esi; call [edx+speed] … call SyncMoveSet.
        const uint8_t* p = move + 24;
        const uint8_t* end = move + 120;
        for (; p < end; ++p)
            if (p[0] == 0xFF && p[1] == 0x92 && p[6] == 0x8B)
            {
                std::memcpy(&g_vtSpeed, p + 2, 4);
                break;
            }
        for (; p < end; ++p)
            if (p[0] == 0x8B && p[1] == 0xCE && p[2] == 0xE8)
            {
                g_syncMoveSet = reinterpret_cast<FnSyncMoveSet>(const_cast<uint8_t*>(Pattern::RelativeTarget(p + 2)));
                break;
            }
        g_setTensionLevel = reinterpret_cast<FnSetTensionLevel>(const_cast<uint8_t*>(Pattern::RelativeTarget(tension + 8)));
        const bool sane = g_vtMoveTo && g_vtMoveTo < 0x1000 && !(g_vtMoveTo & 3) && g_vtSpeed && g_vtSpeed < 0x1000 &&
                          !(g_vtSpeed & 3) && g_vtRemovePath && g_vtRemovePath < 0x1000 && !(g_vtRemovePath & 3) &&
                          g_syncMoveSet && g_setTensionLevel;
        if (!sane)
            g_vtMoveTo = 0;
        Log::Write("Actors: walking MoveToPosition +%X, speed +%X, RemovePath +%X, SyncMoveSet %p, SetTensionLevel %p%s",
                   g_vtMoveTo, g_vtSpeed, g_vtRemovePath, reinterpret_cast<void*>(g_syncMoveSet),
                   reinterpret_cast<void*>(g_setTensionLevel), sane ? "" : " (not trusted: off)");
    }

    void Run(void* actor, Actors::Action action, Actors::Info& info)
    {
        float mat[9], pos[3];
        if (!Placement(actor, mat, pos))
            return;
        void* hitman = Player::HitmanObject();
        switch (action)
        {
        case Actors::Action::Kill:
        {
            if (info.state == int(Actors::State::Dead))
                return;
            // A small push from behind: the ragdoll falls forward, as after a silent shot.
            const float dir[3] = {mat[3], mat[4], mat[5]};
            Virtual<FnDieByForce>(actor, VT_DIE_BY_FORCE)(actor, pos, dir, 0.2f, 0);
            Log::Write("Actor %s (%p) killed", info.name, actor);
            break;
        }
        case Actors::Action::KnockOut:
            if (info.state != int(Actors::State::Awake) && info.state != int(Actors::State::Asleep))
                return;
            Virtual<FnKnockout>(actor, VT_KNOCKOUT)(actor);
            Log::Write("Actor %s (%p) knocked out", info.name, actor);
            break;
        case Actors::Action::Heal:
        {
            if (info.state == int(Actors::State::Dead))
                return;
            auto* a = static_cast<uint8_t*>(actor);
            *reinterpret_cast<float*>(a + HITPOINTS) = *reinterpret_cast<const float*>(a + START_HITPOINTS);
            Log::Write("Actor %s (%p) healed", info.name, actor);
            break;
        }
        case Actors::Action::BringToPlayer:
        case Actors::Action::GoTo:
        {
            if (!hitman)
                return;
            float hMat[9], hPos[3], half = 100.f;
            if (!Player::HitmanPlacement(hMat, hPos, &half))
                return;
            // 47's position is the centre of his body, an actor's is at his feet. Not inside each
            // other: one step in front (Y-up, left-handed: a character faces -row 0 of its matrix).
            const float gap = GAP;
            if (action == Actors::Action::BringToPlayer)
            {
                const float to[3] = {hPos[0] - hMat[0] * gap, hPos[1] - half, hPos[2] - hMat[2] * gap};
                Virtual<FnMoveToMatPos>(actor, VT_MOVE_TO_MAT_POS)(actor, mat, to);
                Log::Write("Actor %s (%p) brought to 47 (%.0f, %.0f, %.0f)", info.name, actor, to[0], to[1], to[2]);
            }
            else
            {
                // MoveToMatPos takes 47's feet, like the actor's position.
                const float to[3] = {pos[0] - mat[0] * gap, pos[1], pos[2] - mat[2] * gap};
                Virtual<FnMoveToMatPos>(hitman, VT_MOVE_TO_MAT_POS)(hitman, hMat, to);
                Log::Write("47 moved next to %s (%.0f, %.0f, %.0f)", info.name, to[0], to[1], to[2]);
            }
            break;
        }
        }
    }
}

bool Actors::Install()
{
    const Pattern::Region image = Pattern::GameImage();
    // ZHM3Actor::ZHM3Actor(const char* name, ZBaseGeom* baseGeom): SEH frame, ZActor's
    // constructor, then the vtable: mov dword ptr [esi], ZHM3Actor::vftable.
    const uint8_t* ctor = Pattern::Find(image,
        "6A FF 68 ?? ?? ?? ?? 64 A1 00 00 00 00 50 64 89 25 00 00 00 00 51 53 8B 5C 24 1C 55 8B 6C 24 1C "
        "56 57 53 8B F1 55 89 74 24 18 E8 ?? ?? ?? ?? C7 06",
        "ZHM3Actor::ZHM3Actor");
    if (!ctor)
        return false;
    const uint32_t vtable = *reinterpret_cast<const uint32_t*>(ctor + 0x31);
    // ZHM3Actor::~ZHM3Actor: mov dword ptr [ecx], vftable / mov byte ptr [static anims ready], 0 / jmp ~ZActor
    uint8_t dtorBytes[8] = {0xC7, 0x01};
    std::memcpy(dtorBytes + 2, &vtable, 4);
    dtorBytes[6] = 0xC6;
    dtorBytes[7] = 0x05;
    const uint8_t* dtor = Pattern::FindBytes(image, dtorBytes);
    Log::Write("ZHM3Actor: vtable %08X, constructor %p, destructor %p", vtable, static_cast<const void*>(ctor),
               static_cast<const void*>(dtor));
    if (!dtor)
        return false;
    g_available = Hook(ctor, reinterpret_cast<void*>(&h_Ctor), reinterpret_cast<void**>(&o_Ctor), "ZHM3Actor::ZHM3Actor") &&
                  Hook(dtor, reinterpret_cast<void*>(&h_Dtor), reinterpret_cast<void**>(&o_Dtor), "ZHM3Actor::~ZHM3Actor");
    if (g_available)
        InstallWalking(image);
    return g_available;
}

bool Actors::IsLive(void* actor)
{
    return actor && Alive(actor);
}

bool Actors::CanWalk()
{
    return g_vtMoveTo != 0;
}

int Actors::WalkTo(void* actor, const float feet[3], bool run)
{
    int result = 0;
    if (!g_vtMoveTo || !IsLive(actor) || !CallWalk(actor, feet, run, result))
        return 0;
    return result;
}

void Actors::StopWalking(void* actor)
{
    if (g_vtMoveTo && IsLive(actor))
        CallStop(actor);
}

void Actors::SetTensionLevel(void* actor, int level)
{
    if (g_setTensionLevel && IsLive(actor))
        CallTensionLevel(actor, level);
}

void Actors::HoldTension(void* actor, float tension)
{
    if (!IsLive(actor))
        return;
    auto* a = static_cast<uint8_t*>(actor);
    *reinterpret_cast<float*>(a + TENSION) = tension;
    a[DECAY_TENSION] = 0;
}

void Actors::ReleaseTension(void* actor)
{
    if (IsLive(actor))
        static_cast<uint8_t*>(actor)[DECAY_TENSION] = 1;
}

bool Actors::Speak(void* actor, int type)
{
    // The script's values for the trespass warnings (35 to 37): 5 for the last one.
    return g_speak && IsLive(actor) && CallSpeak(actor, type, 5.f);
}

float Actors::Gesture(void* actor, const char* name)
{
    if (!g_findAnim || !g_animOf || !g_playAnim || !g_playUpper || !IsLive(actor))
        return 0.f;
    int frames = 0;
    bool upper = false;
    if (!CallGesture(actor, name, frames, upper))
    {
        Log::Write("Actors: no animation %s for %p", name, actor);
        return 0.f;
    }
    // The game's animations run at 30 frames a second.
    const float seconds = std::clamp(frames / 30.f, 0.5f, 4.f);
    Log::Write("Actors: %p plays %s (%d frames, %s)", actor, name, frames, upper ? "upper body" : "whole body");
    return seconds;
}

bool Actors::PauseScript(void* actor, bool paused)
{
    if (!g_scriptPaused || !IsLive(actor))
        return false;
    uint8_t& flags = static_cast<uint8_t*>(actor)[g_scriptPaused];
    flags = paused ? uint8_t(flags | 1) : uint8_t(flags & ~1);
    return true;
}

bool Actors::Available()
{
    return g_available;
}

namespace
{
    // Separate from Groups: __try cannot share a function with objects to unwind.
    bool ReadGroup(void* actor, Actors::Group& g)
    {
        __try
        {
            const uint8_t* a = static_cast<const uint8_t*>(actor);
            const uint8_t* geom = *reinterpret_cast<uint8_t* const*>(a + BASE_GEOM);
            const uint8_t* group = geom ? *reinterpret_cast<uint8_t* const*>(geom + GEOM_PARENT) : nullptr;
            if (!group)
                return false;
            g.geom = group;
            g.base = geom;
            g.actor = actor;
            g.kind = *reinterpret_cast<const int32_t*>(a + CHARACTER_TYPE);
            g.state = *reinterpret_cast<const int8_t*>(a + ACTOR_STATE);
            Virtual<FnGetRootTM>(actor, VT_GET_ROOT_TM)(actor, g.mat, g.pos);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }
}

std::vector<Actors::Group> Actors::Groups()
{
    std::vector<void*> actors;
    {
        std::lock_guard lock(g_lock);
        actors = g_actors;
    }
    std::vector<Group> groups;
    groups.reserve(actors.size());
    for (void* actor : actors)
    {
        Group g;
        if (ReadGroup(actor, g))
            groups.push_back(g);
    }
    return groups;
}

std::vector<Actors::Info> Actors::Snapshot()
{
    std::vector<void*> actors;
    {
        std::lock_guard lock(g_lock);
        actors = g_actors;
    }
    float hMat[9], hPos[3], half = 0.f;
    void* hitman = Player::HitmanObject();
    const bool here = hitman && Player::HitmanPlacement(hMat, hPos, &half);
    hPos[1] -= half;
    std::vector<Info> list;
    list.reserve(actors.size());
    for (void* actor : actors)
    {
        Info info;
        if (!Read(actor, info) || actor == hitman)
            continue;
        MakeLabels(info);
        if (here)
        {
            const float dx = info.pos[0] - hPos[0], dy = info.pos[1] - hPos[1], dz = info.pos[2] - hPos[2];
            info.distance = std::sqrt(dx * dx + dy * dy + dz * dz) / 100.f; // centimetres -> metres
        }
        list.push_back(info);
    }
    return list;
}

void Actors::Request(void* actor, Action action)
{
    std::lock_guard lock(g_lock);
    g_pending.push_back({actor, action});
}

void Actors::Frame()
{
    // Once per mission: 47's geometry, to read the engine's units in the log.
    static void* logged = nullptr;
    if (void* hitman = Player::HitmanObject(); hitman && hitman != logged)
    {
        logged = hitman;
        float mat[9], pos[3];
        if (Player::HitmanPlacement(mat, pos))
        {
            size_t count = 0;
            {
                std::lock_guard lock(g_lock);
                count = g_actors.size();
            }
            Log::Write("Actors: %zu in the mission; 47 at (%.1f, %.1f, %.1f), forward (%.2f, %.2f, %.2f)", count,
                       pos[0], pos[1], pos[2], mat[3], mat[4], mat[5]);
            std::vector<Info> list = Snapshot();
            for (size_t i = 0; i < list.size() && i < 4; ++i)
                Log::Write("  %s (%s): (%.1f, %.1f, %.1f), %.0f away", list[i].name, KindName(list[i].kind),
                           list[i].pos[0], list[i].pos[1], list[i].pos[2], list[i].distance);
        }
    }
    else if (!hitman)
        logged = nullptr;

    std::vector<Pending> pending;
    {
        std::lock_guard lock(g_lock);
        pending.swap(g_pending);
    }
    for (const Pending& p : pending)
    {
        Info info;
        if (!p.actor || !Alive(p.actor) || !Read(p.actor, info))
            continue;
        Run(p.actor, p.action, info);
    }
}

const char* Actors::KindName(int kind)
{
    switch (kind)
    {
    case 0: return "Civilian";
    case 1: return "Guard";
    case 2: return "VIP";
    case 3: return "Target";
    case 4: return "Animal";
    case 5: return "Police";
    case 6: return "Optional target";
    case 7: return "Mission's target"; // under a mod's contract (Instinct::ShownKind)
    default: return "?";
    }
}

const char* Actors::StateName(int state)
{
    switch (state)
    {
    case 0: return "Dead";
    case 1: return "Awake";
    case 2: return "Unconscious";
    case 3: return "Asleep";
    default: return "?";
    }
}

bool Actors::ReadOne(void* actor, Info& info)
{
    if (!actor || !Read(actor, info))
        return false;
    MakeLabels(info);
    return true;
}

bool Actors::GroupOf(void* actor, Group& group)
{
    return actor && ReadGroup(actor, group);
}

void Actors::Readable(const char* name, size_t length, char* out, size_t size)
{
    Humanise(name, length, out, size);
}
