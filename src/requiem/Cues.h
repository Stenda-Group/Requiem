// Requiem's interface sounds, as the later games give them: 47 suspected, spotted, walking
// into a place his clothes do not allow (a hostile one sounds rougher), an objective ticked
// off. Built into Requiem.dll (assets/sounds, made by tools/ui_sounds.py), played beside the
// game's own sound like Instinct's. Off with [Game] ui_sounds=0; ui_volume from 0 to 1.
#pragma once

namespace Cues
{
    enum class Cue
    {
        Suspicious,
        Spotted,
        Trespass,
        Hostile,
        Objective,
        Count
    };

    // Plays the cue unless the sounds are off, or the same cue was heard less than "gap"
    // seconds ago (a border walked along, a meter hovering on its threshold). From the game's
    // thread (the overlay's frame).
    void Play(Cue cue, float gap = 2.5f);
}
