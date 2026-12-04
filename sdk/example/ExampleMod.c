/*
 * Example mod for Requiem: a mission tally.
 *
 * Announces each target that goes down, counts the dead and the knocked out, and sums the
 * mission up when it ends. Built with Requiem (CMake target ExampleMod) and installed into
 * Requiem\mods; delete Requiem\mods\ExampleMod.dll to remove it.
 */
#include "../RequiemMod.h"

#include <stdio.h>
#include <string.h>

static const RequiemApi* g_api;
static int g_dead, g_knockedOut, g_targets;
static float g_seconds;

static void OnMissionStart(void)
{
    g_dead = g_knockedOut = 0;
    g_seconds = 0.f;
    /* How many targets the mission has, from the actor list. */
    RequiemActor actors[256];
    const int count = g_api->Actors(actors, 256);
    g_targets = 0;
    for (int i = 0; i < count && i < 256; ++i)
        if (actors[i].kind == REQUIEM_TARGET || actors[i].kind == REQUIEM_OPTIONAL_TARGET)
            ++g_targets;
    g_api->Log("mission start: %d actors, %d target(s)", count, g_targets);
}

static void OnFrame(float seconds)
{
    g_seconds += seconds;
}

static void OnActorDied(const RequiemActor* actor)
{
    ++g_dead;
    if (actor->kind == REQUIEM_TARGET || actor->kind == REQUIEM_OPTIONAL_TARGET)
    {
        char text[160];
        snprintf(text, sizeof(text), "Target down: %s", actor->label);
        g_api->Notify(text);
    }
    g_api->Log("%s died (%.1f m from 47)", actor->label, actor->distance);
}

static void OnActorKnockedOut(const RequiemActor* actor)
{
    ++g_knockedOut;
    g_api->Log("%s knocked out", actor->label);
}

static void OnHitmanDied(void)
{
    g_api->Notify("47 is dead");
}

static void OnMissionEnd(void)
{
    const int minutes = (int)(g_seconds / 60.f);
    g_api->Log("mission end after %d min %02d s: %d dead, %d knocked out", minutes, (int)g_seconds % 60, g_dead,
               g_knockedOut);
}

REQUIEM_EXPORT int RequiemModLoad(const RequiemApi* api, RequiemModInfo* info, RequiemEvents* events)
{
    if (api->version < REQUIEM_API_VERSION)
        return 0;
    g_api = api;
    strcpy_s(info->name, sizeof(info->name), "Mission tally");
    strcpy_s(info->author, sizeof(info->author), "Requiem");
    strcpy_s(info->version, sizeof(info->version), "1.0");
    events->OnMissionStart = OnMissionStart;
    events->OnMissionEnd = OnMissionEnd;
    events->OnFrame = OnFrame;
    events->OnActorDied = OnActorDied;
    events->OnActorKnockedOut = OnActorKnockedOut;
    events->OnHitmanDied = OnHitmanDied;
    return 1;
}
