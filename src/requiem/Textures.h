// The game's textures, dumped and replaced.
//
// Every texture the game binds (IDirect3DDevice9::SetTexture) is identified, the first
// time, by a hash of its top level: the same picture gives the same name in every
// mission and on every machine. Then:
//  - dump: it is written to Requiem\textures\dump\<hash>.dds, as the game holds it;
//  - replace: if Requiem\textures\replace\<hash>.dds exists, that file is loaded and
//    bound in its place (the game's own texture is left untouched).
// The hash is remembered on the texture itself (private data), so the work is done once
// per texture. Replacements live in video memory only, one per hash, within
// [Textures] budget_mb: none of it is taken from the game's 2 GB of address space.
#pragma once
#include <d3d9.h>

namespace Textures
{
    void Install();

    // The texture to bind instead of "texture" (itself when there is nothing to do).
    IDirect3DBaseTexture9* Substitute(IDirect3DBaseTexture9* texture);

    // At the start of every frame: releases the replacements no longer used.
    void Frame();

    // Before IDirect3DDevice9::Reset: video memory textures must all be released.
    void BeforeReset(IDirect3DDevice9* device);

    struct Stats
    {
        unsigned seen = 0;       // textures identified
        unsigned dumped = 0;     // written to the dump folder
        unsigned replaced = 0;   // replacements in video memory now
        unsigned loads = 0;      // replacements loaded since the start
        unsigned evicted = 0;    // released early to make room within the budget
        unsigned available = 0;  // files in the replace folder
        unsigned overBudget = 0; // binds that kept the game's picture for want of room
        unsigned deferred = 0;   // first binds put off to a later frame (too much work in one)
        double replacedMegabytes = 0.0;
    };
    Stats GetStats();
}
