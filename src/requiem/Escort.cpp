#include "Escort.h"
#include "Actors.h"
#include "Awareness.h"
#include "Log.h"
#include "Player.h"
#include "Settings.h"
#include "UiScale.h"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

namespace
{
    // The engine's units are centimetres.
    constexpr float STEP = 60.f;            // 47's way is kept one point every 60 cm
    constexpr size_t TRAIL = 160;           // and as far back as 160 points
    constexpr float INSIDE = 150.f;         // the guard leads him this far back inside the allowed part
    constexpr float NOTICE = 1200.f;        // a guard this close who sees 47 takes him in hand
    constexpr float TENSION_FROM = 0.25f;   // once his tension has risen this far (0..1)
    constexpr float TENSION_HUNTING = 0.99f; // not a guard already after 47 (alerted)
    constexpr float REACHED = 250.f;        // close enough to take him along
    constexpr float WAIT = 550.f;           // 47 further than this: the guard waits for him
    constexpr float RESUME = 420.f;         // closer than this again: he walks on (between the two,
                                            // a guard who waits keeps counting 47's lag)
    constexpr float BROKEN = 1000.f;        // further than this: he turns on 47 at once
    constexpr float LAG_LIMIT = 6.f;        // seconds behind before he turns on 47
    constexpr float APPROACH_LIMIT = 12.f;  // seconds to reach 47 before giving up the escort
    constexpr float ESCORT_LIMIT = 150.f;   // the longest escort
    constexpr float AT_EXIT = 250.f;        // the guard has reached the place: he stands there
    constexpr float AT_EXIT_LIMIT = 15.f;   // and waits this long for 47 to step out, then turns
    constexpr float PROGRESS = 50.f;        // leading, he must get this much closer to the place
    constexpr float PROGRESS_LIMIT = 10.f;  // within this long, or he is not obeying (his own
                                            // routine leads him): the escort is given up
    constexpr float HELD_TENSION = 30.f;    // the guard's tension while he leads 47: "strange"
    constexpr float ALLOWED_FOR = 0.5f;     // 47 allowed this long: he is out
    constexpr float AGAIN_AFTER = 20.f;     // a guard who walked 47 out can do it again after this
    constexpr float WARN_SECOND = 2.f;      // seconds behind: his second warning
    constexpr float WARN_LAST = 4.5f;       // then his last one, before he turns (LAG_LIMIT)
    constexpr float HOLD = 60.f;            // waiting, he is walked back if his script moves him further

    enum class Phase { Idle, Approach, Lead };

    struct Point
    {
        float p[3];
    };

    struct State
    {
        void* hitman = nullptr;
        std::vector<Point> trail;
        Phase phase = Phase::Idle;
        void* guard = nullptr;
        float exit[3] = {};
        bool walking = false;
        float clock = 0.f;      // seconds in this escort
        float lag = 0.f;        // seconds 47 has been left behind
        float allowed = 0.f;    // seconds 47 has been allowed where he stands
        float reissue = 0.f;    // seconds since the guard was last sent on his way
        float stuck = 0.f;      // seconds he has been walking without moving
        float stuckClock = 0.f; // his progress is measured once a second, not per frame
        float last[3] = {};     // where the guard was a moment ago
        bool waiting = false;   // he stopped for 47
        float waitAt[3] = {};   // where
        float holdClock = 0.f;
        int warned = 0;         // his warnings so far (1 to 3)
        bool arrived = false;   // he has reached the place, and stands there
        float gesture = 0.f;    // seconds left of his "stop" sign, made when he reaches 47
        bool gestured = false;
        float arrivedClock = 0.f;
        float bestToExit = 0.f; // the closest he has come to the place
        float progressClock = 0.f;
        std::vector<void*> unruly; // guards who would not be led: never asked again
        bool hunted = false;    // an escort broke: no other until 47 is out of the forbidden part
        float logClock = 0.f;
        std::vector<void*> turned;                // guards who turned on 47: never again
        std::vector<std::pair<void*, float>> done; // guards who walked him out, and when
        float time = 0.f;       // seconds of play in this mission
        float testClock = 0.f;
        bool testSent = false;
    };
    State g;

    std::mutex g_viewLock;
    Escort::View g_view;

    float Distance(const float a[3], const float b[3])
    {
        const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    bool HitmanFeet(float feet[3])
    {
        float mat[9], centre[3], half = 0.f;
        if (!Player::HitmanPlacement(mat, centre, &half))
            return false;
        feet[0] = centre[0];
        feet[1] = centre[1] - half;
        feet[2] = centre[2];
        return true;
    }

    bool GuardFeet(void* guard, float feet[3], int* state = nullptr)
    {
        Actors::Info info;
        if (!Actors::IsLive(guard) || !Actors::ReadOne(guard, info))
            return false;
        std::memcpy(feet, info.pos, sizeof(info.pos));
        if (state)
            *state = info.state;
        return true;
    }

    bool Listed(const std::vector<void*>& list, void* actor)
    {
        return std::find(list.begin(), list.end(), actor) != list.end();
    }

    bool RecentlyDone(void* actor)
    {
        for (const auto& [a, when] : g.done)
            if (a == actor && g.time - when < AGAIN_AFTER)
                return true;
        return false;
    }

    // A fight is on: a guard or a policeman (other than ours) after 47, seen or not. No escort
    // then, and one under way ends: being walked out does not happen to a man being shot at.
    bool Hunted(void* except)
    {
        for (const Awareness::Watcher& w : Awareness::Watchers())
            if (w.actor != except && (w.kind == int(Actors::Kind::Guard) || w.kind == int(Actors::Kind::Police)) &&
                w.state == int(Actors::State::Awake) && w.tension >= TENSION_HUNTING)
                return true;
        return false;
    }

    // The place to lead him to: the last point of his way, then back along it until INSIDE.
    bool ExitPoint(float out[3])
    {
        if (g.trail.empty())
            return false;
        std::memcpy(out, g.trail.back().p, sizeof(Point));
        float walked = 0.f;
        for (size_t i = g.trail.size() - 1; i > 0 && walked < INSIDE; --i)
        {
            walked += Distance(g.trail[i].p, g.trail[i - 1].p);
            std::memcpy(out, g.trail[i - 1].p, sizeof(Point));
        }
        return true;
    }

    void Publish()
    {
        Escort::View v;
        if (g.phase != Phase::Idle && g.guard)
        {
            v.active = true;
            v.guard = g.guard;
            v.leading = g.phase == Phase::Lead;
            v.lagging = std::clamp(g.lag / LAG_LIMIT, 0.f, 1.f);
            v.hasHead = Awareness::Head(g.guard, v.head);
        }
        std::lock_guard lock(g_viewLock);
        g_view = v;
    }

    // The guard's warnings, the game's own lines for a trespasser (eAudioType TRESPASS1 to 3).
    void Warn(int level)
    {
        if (level <= g.warned)
            return;
        g.warned = level;
        const int line = level == 1 ? Actors::Trespass1 : level == 2 ? Actors::Trespass2 : Actors::Trespass3;
        const bool said = Actors::Speak(g.guard, line);
        Log::Write("Escort: warning %d%s", level, said ? "" : " (not said)");
    }

    void Send(const float to[3], const char* why);

    // Face to face with 47, the first time: he stops and holds up his hand (the guards' "access
    // denied", /AI/Deny_Access_01), then leads him away.
    constexpr const char* STOP_SIGN = "/AI/Deny_Access_01";

    void StopSign()
    {
        if (g.gestured)
            return;
        g.gestured = true;
        Actors::StopWalking(g.guard);
        g.walking = false;
        g.gesture = Actors::Gesture(g.guard, STOP_SIGN);
        if (g.gesture <= 0.f)
            Send(g.exit, "to the exit");
    }

    void Send(const float to[3], const char* why)
    {
        const int result = Actors::WalkTo(g.guard, to, false);
        g.walking = result == 2;
        g.reissue = 0.f;
        g.stuck = 0.f;
        Log::Write("Escort: guard %p sent to (%.0f, %.0f, %.0f) (%s): %d", g.guard, to[0], to[1], to[2], why, result);
    }

    // The escort ends: 47 out (released quietly), broken (the guard turns on him) or lost (the
    // guard dead, the mission over: nothing to do but give the zone back).
    enum class End { Out, Broken, Lost };

    void Finish(End how, const char* why)
    {
        Awareness::LiftZone();
        void* guard = g.guard;
        if (Actors::IsLive(guard))
        {
            Actors::StopWalking(guard);
            Actors::PauseScript(guard, false);
            if (how == End::Broken)
            {
                Actors::SetTensionLevel(guard, 4);
                g.turned.push_back(guard);
                g.hunted = true;
            }
            else
                Actors::ReleaseTension(guard);
        }
        if (how == End::Out)
            g.done.emplace_back(guard, g.time);
        Log::Write("Escort: %s after %.1f s (%s)", how == End::Out ? "47 walked out" : how == End::Broken ? "broken" : "ended",
                   g.clock, why);
        g.phase = Phase::Idle;
        g.guard = nullptr;
        g.walking = false;
    }

    void Begin(void* guard, const float exit[3], float distance)
    {
        g.phase = distance <= REACHED ? Phase::Lead : Phase::Approach;
        g.guard = guard;
        std::memcpy(g.exit, exit, sizeof(g.exit));
        g.clock = g.lag = g.allowed = g.reissue = g.stuck = g.stuckClock = g.logClock = g.holdClock = 0.f;
        g.waiting = false;
        g.warned = 0;
        g.arrived = false;
        g.gesture = 0.f;
        g.gestured = false;
        g.arrivedClock = g.progressClock = 0.f;
        g.bestToExit = 1e9f;
        GuardFeet(guard, g.last);
        Awareness::ImposeZone(1);
        // His rounds would take him away from 47 (a patrolling guard walked his round with the
        // sign over his head): his script waits until the escort is over.
        const bool held = Actors::PauseScript(guard, true);
        Actors::SetTensionLevel(guard, 2);
        Actors::HoldTension(guard, HELD_TENSION);
        Actors::Info info;
        Actors::ReadOne(guard, info);
        Log::Write("Escort: %s (%p), %.1f m away, takes 47 to (%.0f, %.0f, %.0f), %zu steps kept%s", info.ShortName(), guard,
                   distance / 100.f, exit[0], exit[1], exit[2], g.trail.size(), held ? "" : ", his script not held");
        float feet[3];
        if (g.phase == Phase::Approach && HitmanFeet(feet))
            Send(feet, "to 47");
        else
            StopSign();
        if (!g.walking && g.gesture <= 0.f && g.phase == Phase::Approach)
        {
            g.unruly.push_back(guard);
            Finish(End::Lost, "no way to 47");
        }
        else
            Warn(1);
    }

    // The test ([Test] escort=1): a few seconds into the mission, 47 is put right in front of
    // a guard of a guardhouse, where his suit does not allow him.
    void Test(float dt)
    {
        if (!Config::Get().escortTest || g.testSent)
            return;
        g.testClock += dt;
        if (g.testClock < 4.f)
            return;
        g.testSent = true;
        for (const Actors::Info& a : Actors::Snapshot())
        {
            if (a.kind != int(Actors::Kind::Guard) || a.state != int(Actors::State::Awake))
                continue;
            if (!std::strstr(a.name, "Guardhouse") && !std::strstr(a.name, "guardhouse"))
                continue;
            Log::Write("Escort test: 47 sent to %s", a.name);
            Actors::Request(a.actor, Actors::Action::GoTo);
            return;
        }
        Log::Write("Escort test: no guardhouse guard in this mission");
    }
}

void Escort::Frame()
{
    void* hitman = Player::InMission() ? Player::HitmanObject() : nullptr;
    if (hitman != g.hitman)
    {
        // A new mission (or none): nothing carries over.
        Awareness::LiftZone();
        g = State();
        g.hitman = hitman;
        Publish();
        return;
    }
    if (!hitman)
        return;

    // Real time, stopped while the game's HUD is away (pause menu, map, cutscenes).
    static ULONGLONG previous = GetTickCount64();
    const ULONGLONG now = GetTickCount64();
    float dt = std::min(float(now - previous) / 1000.f, 0.1f);
    previous = now;
    if (!UiScale::HudShown())
        dt = 0.f;
    g.time += dt;
    Test(dt);

    const Settings& settings = Config::Get();
    float feet[3];
    if (!HitmanFeet(feet))
        return;
    const Awareness::Hitman h = Awareness::State();

    if (g.phase == Phase::Idle)
    {
        // His way, while he is allowed where he stands.
        if (h.known && h.zone > 0 && h.trespass == Awareness::Zone::None &&
            (g.trail.empty() || Distance(g.trail.back().p, feet) >= STEP))
        {
            if (g.trail.size() >= TRAIL)
                g.trail.erase(g.trail.begin());
            g.trail.push_back({{feet[0], feet[1], feet[2]}});
        }
        if (h.trespass == Awareness::Zone::None)
            g.hunted = false;
        if (!settings.escort || !Actors::CanWalk() || g.hunted || h.trespass != Awareness::Zone::Trespassing ||
            h.alert == Awareness::Hitman::Alert::Detected || Hunted(nullptr))
        {
            Publish();
            return;
        }
        // The guard who has noticed him: the closest of those who see him, suspicious but
        // not after him yet.
        void* best = nullptr;
        float bestDistance = NOTICE;
        for (const Awareness::Watcher& w : Awareness::Watchers())
        {
            if ((w.kind != int(Actors::Kind::Guard) && w.kind != int(Actors::Kind::Police)) ||
                w.state != int(Actors::State::Awake) || !w.seeing || w.tension < TENSION_FROM ||
                w.tension >= TENSION_HUNTING || Listed(g.turned, w.actor) || Listed(g.unruly, w.actor) ||
                RecentlyDone(w.actor))
                continue;
            const float d = w.distance * 100.f;
            if (d < bestDistance)
            {
                best = w.actor;
                bestDistance = d;
            }
        }
        float exit[3];
        if (best && ExitPoint(exit))
            Begin(best, exit, bestDistance);
        Publish();
        return;
    }

    // An escort under way.
    g.clock += dt;
    g.reissue += dt;
    int guardState = 0;
    float guard[3];
    if (!settings.escort)
    {
        Finish(End::Lost, "turned off");
        Publish();
        return;
    }
    if (!GuardFeet(g.guard, guard, &guardState) || guardState != int(Actors::State::Awake))
    {
        Finish(End::Lost, "the guard is down");
        Publish();
        return;
    }
    if (Hunted(g.guard))
    {
        Finish(End::Lost, "47 is being hunted");
        g.hunted = true;
        Publish();
        return;
    }
    Awareness::ImposeZone(1);
    Actors::HoldTension(g.guard, HELD_TENSION);

    const float d = Distance(feet, guard);
    const bool out = Awareness::ZoneAllowed(Awareness::RoomZone());
    g.allowed = out ? g.allowed + dt : 0.f;
    // Stuck: walking, yet less than 20 cm in a second (per frame, at 180 frames a second, a
    // walking guard moves under 2 cm: he was thought stuck and sent again and again).
    g.stuckClock += dt;
    if (g.stuckClock >= 1.f)
    {
        const float moved = Distance(guard, g.last);
        g.stuck = g.walking && moved < 20.f ? g.stuck + g.stuckClock : 0.f;
        g.stuckClock = 0.f;
        std::memcpy(g.last, guard, sizeof(g.last));
    }

    g.logClock += dt;
    if (g.logClock >= 1.f)
    {
        g.logClock = 0.f;
        Log::Write("Escort: %s, 47 %.1f m from the guard, guard at (%.0f, %.0f, %.0f) %.1f m from the exit, %s, lag %.1f s, "
                   "room zone %d (%s)",
                   g.phase == Phase::Lead ? "leading" : "coming", d / 100.f, guard[0], guard[1], guard[2],
                   Distance(guard, g.exit) / 100.f, g.walking ? "walking" : "standing", g.lag, Awareness::RoomZone(),
                   out ? "allowed" : "forbidden");
    }

    if (g.allowed >= ALLOWED_FOR)
    {
        Finish(End::Out, "47 is allowed where he stands");
        Publish();
        return;
    }
    if (g.clock > ESCORT_LIMIT)
    {
        Finish(End::Broken, "too long");
        Publish();
        return;
    }

    if (g.phase == Phase::Approach)
    {
        if (d <= REACHED)
        {
            g.phase = Phase::Lead;
            StopSign();
            Warn(1);
        }
        else if (g.clock > APPROACH_LIMIT)
        {
            g.unruly.push_back(g.guard);
            Finish(End::Lost, "could not reach 47");
        }
        else if (g.reissue >= 1.f)
            Send(feet, "to 47"); // he moves: the guard follows where he is now
        Publish();
        return;
    }

    // Leading him out.
    if (d > BROKEN)
    {
        Finish(End::Broken, "47 went away");
        Publish();
        return;
    }
    if (g.gesture > 0.f)
    {
        // His hand up: nothing else until it is down.
        g.gesture -= dt;
        if (g.gesture <= 0.f)
            Send(g.exit, "after his sign");
        Publish();
        return;
    }
    const float toExit = Distance(guard, g.exit);
    if (!g.arrived && toExit <= AT_EXIT)
    {
        // There: he stops and stands, facing nowhere in particular, until 47 steps out. Sent
        // on to the exact point, he went round and round it.
        g.arrived = true;
        Actors::StopWalking(g.guard);
        g.walking = false;
        g.waiting = true;
        g.holdClock = 0.f;
        std::memcpy(g.waitAt, guard, sizeof(g.waitAt));
        Log::Write("Escort: the guard stands at the way out (%.1f m from the place)", toExit / 100.f);
    }

    if (d > WAIT || (g.waiting && !g.arrived && d > RESUME))
    {
        g.lag += dt;
        if (!g.waiting)
        {
            Actors::StopWalking(g.guard);
            g.walking = false;
            g.waiting = true;
            g.holdClock = 0.f;
            std::memcpy(g.waitAt, guard, sizeof(g.waitAt));
            Log::Write("Escort: the guard waits for 47 (%.1f m behind)", d / 100.f);
        }
    }
    else
        g.lag = std::max(0.f, g.lag - dt * 2.f);
    if (g.arrived)
    {
        // At the way out, 47 near him but not stepping out: the same warnings, then he turns.
        g.arrivedClock += dt;
        if (g.arrivedClock >= AT_EXIT_LIMIT)
        {
            Finish(End::Broken, "47 did not step out");
            Publish();
            return;
        }
        g.lag = std::max(g.lag, (g.arrivedClock - (AT_EXIT_LIMIT - LAG_LIMIT)));
    }
    if (g.lag >= WARN_SECOND)
        Warn(2);
    if (g.lag >= WARN_LAST)
        Warn(3);
    if (g.lag >= LAG_LIMIT)
    {
        Finish(End::Broken, g.arrived ? "47 did not step out" : "47 did not follow");
        Publish();
        return;
    }

    // Leading, he must come closer to the place; a guard whose own routine keeps him on his
    // rounds whatever he is told would walk with the sign over his head for ever.
    if (g.walking && !g.waiting)
    {
        if (toExit < g.bestToExit - PROGRESS)
        {
            g.bestToExit = toExit;
            g.progressClock = 0.f;
        }
        else if ((g.progressClock += dt) >= PROGRESS_LIMIT)
        {
            g.unruly.push_back(g.guard);
            Finish(End::Lost, "the guard does not obey");
            Publish();
            return;
        }
    }

    if (g.waiting)
    {
        if (d <= RESUME && !g.arrived)
        {
            g.waiting = false;
            Send(g.exit, "47 follows");
        }
        else if ((g.holdClock += dt) >= 1.f)
        {
            // His own script would take him back to his post: he stays where he stopped.
            g.holdClock = 0.f;
            if (Distance(guard, g.waitAt) > HOLD)
            {
                Actors::WalkTo(g.guard, g.waitAt, false);
                Log::Write("Escort: the guard is kept where he waits (%.1f m off)", Distance(guard, g.waitAt) / 100.f);
            }
        }
    }
    else if ((!g.walking && d <= RESUME) || (g.walking && g.stuck >= 2.f))
        Send(g.exit, g.walking ? "stopped on the way" : "on his way again");

    // [Test] escort=2: 47 follows the guard by himself, at a walk, a body and a half behind.
    if (settings.escortTest == 2 && d > 150.f && dt > 0.f)
    {
        const float step = std::min(d - 150.f, 160.f * dt) / d;
        const float to[3] = {feet[0] + (guard[0] - feet[0]) * step, feet[1] + (guard[1] - feet[1]) * step,
                             feet[2] + (guard[2] - feet[2]) * step};
        Player::MoveHitman(to);
    }
    Publish();
}

Escort::View Escort::Current()
{
    std::lock_guard lock(g_viewLock);
    return g_view;
}
