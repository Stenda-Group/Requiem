// Silent Assassin, live: what the mission's rating would be if it ended now.
//
// The game keeps the counts of a mission in ZHM3LevelControl::m_stats (SLevelStats, a static
// block: its address is read out of the code that counts the bodies found) and only rates them
// at its end (ZHM3LevelControl, "Rate"): a noise score from the bodies, witnesses, cameras,
// cover blown, blood trails, and a violence score from the people killed or harmed who were not
// targets, each count weighed by the game's own table (1 for one, 1.5 for two, 2 for three…).
// Silent Assassin is both scores at zero: any one of those counts above zero loses it.
//
// Two counts are only written at the end: the witnesses (Awareness counts them live, the way
// the end of the mission does: the living ones of its table) and, on Professional, the suit
// and custom weapons left behind (47 can still pick them up: they are not shown).
#pragma once

namespace Rating
{
    bool Install();

    // Once per frame on the game's thread, after Awareness::Frame.
    void Frame();

    // What costs the rating, in the order it is shown.
    enum class Reason
    {
        InnocentsKilled,  // civilians
        PoliceKilled,
        GuardsKilled,
        InnocentsHarmed,
        PoliceHarmed,
        GuardsHarmed,
        Witnesses,
        BodiesFound,      // with the targets' own from Expert on, as the game rates them
        Camera,           // caught on a security camera (until the tape is taken)
        CoverBlown,
        BloodTrails,
        Spotted,          // the game's "ghost failed"
        Count
    };

    struct State
    {
        bool known = false;              // in a mission, the counts read
        int counts[int(Reason::Count)] = {};
        float noise = 0.f, violence = 0.f; // 0..100, as the game computes them
        bool silent = false;             // Silent Assassin, if the mission ended now
        int last = -1;                   // the Reason that rose last (-1: none yet)
        unsigned int lastAt = 0;         // when it rose (GetTickCount)
    };
    State Get();
}
