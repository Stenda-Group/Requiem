// Who each person of a mission is. A target the briefing names keeps the game's own name, in the
// game's language ("Manuel Delgado"); everyone else is given a first and last name drawn from the
// people of the place (Chile, Paris, the United States, the sheikh's guard), the same every time
// the mission is played: drawn from the mission and the actor's own name in the level.
#pragma once
#include <string>

namespace Identity
{
    struct Info
    {
        std::string name;      // "Manuel Delgado", "Paula Riquelme"
        bool fromGame = false; // the game's own name (a target's briefing), not a drawn one
        bool female = false;   // read from the names of the model and its clothes: a guess
        int target = 0;        // the mission's own target: its number (1-6); 0 not one
    };

    // mission: "M01"; path: the actor's name in the level; suit: the level's name of his clothes
    // ("Clothbundles!HMAS_ChileanGuard_03", may be empty); target: his number among the
    // mission's targets (1-6), 0 if he is not one.
    Info Of(const std::string& mission, const std::string& path, const std::string& suit, int target);

    // The name the briefing gives the target of objective n of a mission ("Manuel Delgado"), in
    // the game's language; empty if that objective is no single target's.
    std::string TargetName(const std::string& mission, int n);
}
