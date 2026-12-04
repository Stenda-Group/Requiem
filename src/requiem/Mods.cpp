#include "Mods.h"
#include "Actors.h"
#include "Awareness.h"
#include "Game.h"
#include "Log.h"
#include "Overlay.h"
#include "Player.h"
#include "Settings.h"

#include "../../sdk/RequiemMod.h"

#include <windows.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace
{
    struct Mod
    {
        Mods::Entry entry;
        HMODULE module = nullptr;
        RequiemEvents events{};
    };

    std::mutex g_lock;          // the list, read by the menu
    std::vector<Mod> g_mods;
    Mod* g_calling = nullptr;   // the mod whose event runs (game thread): Log prefixes its name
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
            const int accepted = GuardedLoad(load, &info, &mod.events, &faulted);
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

    // Deaths and knock-outs: a change of state since the previous frame. The first frame of
    // a mission only records the states (the dead of the level's start are not news).
    if (!Wants(&RequiemEvents::OnActorDied) && !Wants(&RequiemEvents::OnActorKnockedOut))
        return;
    const bool first = g_states.empty();
    std::unordered_map<void*, int> states;
    for (const Actors::Info& info : Actors::Snapshot())
    {
        states[info.actor] = info.state;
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
