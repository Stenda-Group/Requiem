// 47's walking above 60 frames per second.
//
// ZHM3MovementPrimaryMove::Move moves 47 by speed x frame time, lets the collisions push
// him out of what he walked into, then asks IsMovementBlocked whether he covered at least
// a fifth of the way: if not, the step is cancelled and he plays his "blocked" idle. Part
// of what the collisions take does not shrink with the frame, so at high frame rates a
// slide along a door leaf or a wall corner falls just under that fifth, frame after
// frame, and 47 stays stuck where he passes at 60 fps. Below 1/60 s Requiem lowers the
// threshold with the frame time; a wall met head-on still stops him.
#pragma once

namespace Movement
{
    bool Install();
}
