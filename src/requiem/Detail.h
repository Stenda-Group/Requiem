#pragma once

// Level of detail: the engine picks each model's level from a 256-entry table indexed by the
// distance to the camera in metres (ZRender::m_aLODLookupTable for the scenery, 7 levels, and
// m_LODTableCharacters, 6 levels). Requiem stretches both tables by a factor, so that models
// keep their full detail that much farther, and puts the engine's own back when the factor is 1.
namespace Detail
{
    void Frame(void* engine); // ZRenderWintelD3D, from Flip: checks and rewrites the tables
    float Original(int table, int metres); // diagnostics: the engine's level at that distance (-1 if unknown)
}
