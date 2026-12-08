// Escorted out, as in the later games: a guard who catches 47 where his clothes do not allow
// him does not leave him to find the way out alone, then shoot. He comes to him, an exit sign
// over his head, and walks him back to where he was allowed; 47 follows, and nothing more
// happens. If 47 stays behind or goes his own way, the guard turns hostile at once.
//
//  - Where to: the way 47 came. While he is allowed where he stands, his steps are kept; the
//    guard leads him back to the last of them, a little inside, so the place is one 47 really
//    walked through, reachable by the pathfinder.
//  - Who: a guard or a policeman, awake, who sees 47 and whose tension has risen, close by.
//    Not in a hostile area (zone 128): there the game's guards shoot on sight, as before.
//  - How: the guard walks by the engine's own pathfinder (Actors::WalkTo); his tension is held
//    below what makes him draw; 47 is made "public" the way a mission script would do it
//    (Awareness::ImposeZone), so the other guards leave him to his escort.
//  - What he says: the game's own warnings to a trespasser (Actors::Speak), the first when he
//    takes 47 in hand, the second and the last as 47 lags behind; over his head, a white exit
//    sign whose arrow goes out through its door (Overlay). Waiting for 47, he is kept where he stopped: his script
//    would take him back to his post.
//  - At the way out the guard stands still until 47 joins him (15 s at most, then he turns).
//    A guard who does not come closer to it for 10 s is not obeying (some routines go on
//    whatever he is told): the escort is given up and he is never asked again.
//  - Then: 47 back where his clothes allow him, the guard is released to his script. Too far
//    behind for too long, or away from him, and the zone is given back and the guard alerted;
//    no other guard offers an escort until 47 has left the forbidden part.
//
// [Game] escort=1 (on unless turned off, in the in-game menu and in the launcher).
#pragma once

namespace Escort
{
    // Once per frame on the game's thread, after Awareness::Frame.
    void Frame();

    // What the HUD shows, read from the overlay.
    struct View
    {
        bool active = false;
        void* guard = nullptr;
        bool leading = false;   // walking to the exit (false: coming to 47 first)
        float lagging = 0.f;    // 0 while 47 follows, up to 1 when the guard is about to turn
        bool hasHead = false;
        float head[3] = {};     // the base of the guard's skull, in the world
    };
    View Current();
}
