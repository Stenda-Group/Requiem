// The game's Bink videos (Movies\*.bik).
//
// _BinkOpen@8 of binkw32.dll is hooked (independent of the game build): every
// video is logged, and a video to skip is moved to its second-to-last frame
// (BinkGoto), which the game takes for a normal end. Refusing to open it, as
// ReHitman's code would allow, crashes the Steam executable: it does not check
// BinkOpen's return value.
#pragma once

namespace Videos
{
    bool Install();
}
