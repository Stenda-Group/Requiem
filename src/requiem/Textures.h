// The game's textures, dumped and replaced.
//
// Every texture the game binds (IDirect3DDevice9::SetTexture) is identified, the first
// time, by a hash of its top level: the same picture gives the same name in every
// mission and on every machine. Then:
//  - dump: it is written to Requiem\textures\dump\<hash>.dds, as the game holds it;
//  - replace: if Requiem\textures\replace\<hash>.dds exists, that file is loaded and
//    bound in its place from then on (the game's own texture is left untouched).
// Both are remembered on the texture itself (private data), so the work is done once
// per texture, and a replacement is released together with the texture it stands for.
#pragma once
#include <d3d9.h>

namespace Textures
{
    void Install();

    // The texture to bind instead of "texture" (itself when there is nothing to do).
    IDirect3DBaseTexture9* Substitute(IDirect3DBaseTexture9* texture);

    struct Stats
    {
        unsigned seen = 0;       // textures identified
        unsigned dumped = 0;     // written to the dump folder
        unsigned replaced = 0;   // bound to a replacement
        unsigned available = 0;  // files in the replace folder
        unsigned overBudget = 0; // replacements left out by [Textures] budget_mb
        double replacedMegabytes = 0.0;
    };
    Stats GetStats();
}
