#include "Rating.h"
#include "Awareness.h"
#include "Log.h"
#include "Missions.h"
#include "Pattern.h"
#include "Player.h"
#include "Settings.h"

#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace
{
    // SLevelStats (ReHitman's names), offsets checked against the code that writes them.
    constexpr uint32_t CIVILIANS_KILLED = 0x58, CIVILIANS_HARMED = 0x5C;
    constexpr uint32_t GUARDS_KILLED = 0x40, GUARDS_HARMED = 0x48;
    constexpr uint32_t POLICE_KILLED = 0x50, POLICE_HARMED = 0x54;
    constexpr uint32_t GHOST_FAILED = 0xC8, BODIES_FOUND = 0xD0, TARGET_BODIES_FOUND = 0xD4;
    constexpr uint32_t SEDATED_FOUND = 0xD8, COVER_BLOWN = 0xDC, BLOOD_TRAILS = 0xE0, CAUGHT_ON_TAPE = 0xEC;

    // The game's weights (its table, 34 entries): how much n of a thing count.
    constexpr float SEVERITY[] = {0.0f, 1.0f, 1.5f, 2.0f, 2.5f, 3.0f, 3.25f, 3.5f, 3.75f, 4.0f, 4.13f, 4.25f,
                                  4.38f, 4.5f, 4.63f, 4.75f, 4.88f, 5.0f, 5.06f, 5.13f, 5.19f, 5.25f, 5.31f, 5.38f,
                                  5.44f, 5.5f, 5.56f, 5.63f, 5.69f, 5.75f, 5.81f, 5.88f, 5.94f, 6.0f};

    float Weight(int count)
    {
        return SEVERITY[std::clamp(count, 0, 33)];
    }

    const char* const NAMES[] = {"innocents killed", "police killed", "guards killed", "innocents harmed",
                                 "police harmed", "guards harmed", "witnesses", "bodies found", "caught on camera",
                                 "cover blown", "blood trails", "spotted"};
    static_assert(std::size(NAMES) == size_t(Rating::Reason::Count));

    const uint8_t* g_stats = nullptr;
    std::mutex g_lock;
    Rating::State g_state;
    bool g_fresh = true; // the first counts of a mission are not news (a saved game brings its own)
    unsigned int g_since = 0; // when the mission's counts were first read

    // [Game] test_rating="<seconds>:<reason>:<count>": the automated tests see a cost on the
    // screen without playing for it. Only what is shown changes; the game's counts are not touched.
    void TestCost(int counts[])
    {
        unsigned int seconds = 0;
        int reason = -1, count = 0;
        const std::string& test = Config::Get().ratingTest;
        if (test.empty() || sscanf_s(test.c_str(), "%u:%d:%d", &seconds, &reason, &count) != 3 ||
            reason < 0 || reason >= int(Rating::Reason::Count) || GetTickCount() - g_since < seconds * 1000)
            return;
        counts[reason] = std::max(counts[reason], count);
    }

    bool ReadStats(int out[0x40])
    {
        __try
        {
            std::memcpy(out, g_stats, 0x100);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }
}

bool Rating::Install()
{
    const auto image = Pattern::GameImage();
    // IncBodiesFound: a target's body (actor type 3 or 6) counts apart from the others.
    const uint8_t* bodies = Pattern::Find(image,
        "8B 80 00 09 00 00 83 F8 03 74 0E 83 F8 06 74 09 FF 05 ?? ?? ?? ?? C2 04 00 FF 05", "SLevelStats (bodies found)");
    // A sedated body or a blood trail found (same code, one after the other), only once the
    // level control exists: a check of the address.
    const uint8_t* blood = Pattern::Find(image, "A1 ?? ?? ?? ?? 8B 88 48 0A 00 00 85 C9 74 06 FF 05 ?? ?? ?? ?? C3",
                                         "SLevelStats (blood trails)");
    if (!bodies)
        return false;
    uint32_t address = 0, check = 0, target = 0;
    std::memcpy(&address, bodies + 18, 4);
    std::memcpy(&target, bodies + 27, 4);
    if (blood)
        std::memcpy(&check, blood + 17, 4);
    address -= BODIES_FOUND;
    if (target != address + TARGET_BODIES_FOUND || (blood && check != address + SEDATED_FOUND && check != address + BLOOD_TRAILS))
    {
        Log::Write("Rating: the mission's counts do not line up (bodies %X, targets %X, blood %X): not shown",
                   address + BODIES_FOUND, target, check);
        return false;
    }
    g_stats = reinterpret_cast<const uint8_t*>(uintptr_t(address));
    Log::Write("Rating: mission counts at %p", g_stats);
    return true;
}

void Rating::Frame()
{
    State state;
    int stats[0x40] = {};
    if (!g_stats || !Player::InMission() || !ReadStats(stats))
    {
        std::lock_guard lock(g_lock);
        g_state = state;
        g_fresh = true;
        return;
    }
    const auto at = [&](uint32_t offset) { return std::max(stats[offset / 4], 0); };
    const int difficulty = Missions::Difficulty();
    const Awareness::Hitman hitman = Awareness::State();

    int* c = state.counts;
    c[int(Reason::InnocentsKilled)] = at(CIVILIANS_KILLED);
    c[int(Reason::PoliceKilled)] = at(POLICE_KILLED);
    c[int(Reason::GuardsKilled)] = at(GUARDS_KILLED);
    c[int(Reason::InnocentsHarmed)] = at(CIVILIANS_HARMED);
    c[int(Reason::PoliceHarmed)] = at(POLICE_HARMED);
    c[int(Reason::GuardsHarmed)] = at(GUARDS_HARMED);
    c[int(Reason::Witnesses)] = hitman.witnesses;
    c[int(Reason::BodiesFound)] = at(BODIES_FOUND) + (difficulty > 1 ? at(TARGET_BODIES_FOUND) : 0);
    const int tape = at(CAUGHT_ON_TAPE); // 1 disguised, 2 in his own suit, 0 none or the tape taken
    c[int(Reason::Camera)] = tape ? 1 : 0;
    c[int(Reason::CoverBlown)] = at(COVER_BLOWN);
    c[int(Reason::BloodTrails)] = at(BLOOD_TRAILS);
    c[int(Reason::Spotted)] = at(GHOST_FAILED);
    if (g_fresh)
        g_since = GetTickCount();
    TestCost(c);

    // ZHM3LevelControl's rating, as it is done at the end of the mission.
    state.noise = std::min(100.f, Weight(c[int(Reason::Spotted)]) * 6.f + Weight(c[int(Reason::BloodTrails)]) * 6.f +
                                      Weight(c[int(Reason::BodiesFound)]) * 6.f + Weight(c[int(Reason::CoverBlown)]) * 6.f +
                                      Weight(c[int(Reason::Witnesses)]) * 8.f + Weight(c[int(Reason::Camera)] ? std::max(tape, 1) : 0) * 10.f);
    state.violence = std::min(100.f, Weight(c[int(Reason::InnocentsKilled)]) * 12.f + Weight(c[int(Reason::InnocentsHarmed)]) * 6.f +
                                         Weight(c[int(Reason::GuardsKilled)]) * 6.f + Weight(c[int(Reason::GuardsHarmed)]) * 3.f +
                                         Weight(c[int(Reason::PoliceKilled)]) * 9.f + Weight(c[int(Reason::PoliceHarmed)]) * 5.f);
    state.silent = state.noise <= 0.f && state.violence <= 0.f;
    state.known = true;

    std::lock_guard lock(g_lock);
    state.last = g_state.last;
    state.lastAt = g_state.lastAt;
    for (int i = 0; i < int(Reason::Count); ++i)
    {
        const int before = g_fresh ? c[i] : g_state.counts[i];
        if (c[i] == before)
            continue;
        Log::Write("Rating: %s %d -> %d (noise %.0f, violence %.0f%s)", NAMES[i], before, c[i], state.noise,
                   state.violence, state.silent ? ", Silent Assassin" : "");
        if (c[i] > before)
        {
            state.last = i;
            state.lastAt = GetTickCount();
        }
    }
    if (g_fresh)
        Log::Write("Rating: mission counts read (noise %.0f, violence %.0f, difficulty %d)", state.noise,
                   state.violence, difficulty);
    g_fresh = false;
    g_state = state;
}

Rating::State Rating::Get()
{
    std::lock_guard lock(g_lock);
    return g_state;
}
