/*
 * Requiem mod SDK — the only file a mod needs.
 *
 * A mod is a 32-bit DLL placed in "<game>\Requiem\mods\". At start-up Requiem loads every
 * DLL of that folder and calls its exported RequiemModLoad, which fills in its name and the
 * events it wants. Every event is called on the game's thread, once per frame at most,
 * outside any Direct3D drawing: a mod may call any function of RequiemApi from them.
 *
 *     #include "RequiemMod.h"
 *
 *     static const RequiemApi* g_api;
 *     static void OnMissionStart(void) { g_api->Notify("Hello from my mod"); }
 *
 *     REQUIEM_EXPORT int RequiemModLoad(const RequiemApi* api, RequiemModInfo* info, RequiemEvents* events)
 *     {
 *         if (api->version < REQUIEM_API_VERSION) return 0;   // Requiem too old: not loaded
 *         g_api = api;
 *         strcpy_s(info->name, sizeof(info->name), "My mod");
 *         events->OnMissionStart = OnMissionStart;
 *         return 1;
 *     }
 *
 * Plain C, cdecl, no C++ object crosses the boundary: a mod can be built with any compiler
 * that makes 32-bit Windows DLLs. An exception thrown by a mod's event (an access violation
 * included) is caught by Requiem, written to requiem.log, and the mod's events are switched
 * off; the game goes on.
 *
 * Coordinates are the engine's: centimetres, Y up.
 */
#ifndef REQUIEM_MOD_H
#define REQUIEM_MOD_H

#include <stdint.h>

#ifdef __cplusplus
#define REQUIEM_EXPORT extern "C" __declspec(dllexport)
#else
#define REQUIEM_EXPORT __declspec(dllexport)
#endif

/* Raised when RequiemApi gains functions (added at the end: older mods keep working). */
#define REQUIEM_API_VERSION 2

/* RequiemActor.kind */
enum RequiemActorKind
{
    REQUIEM_CIVILIAN = 0,
    REQUIEM_GUARD = 1,
    REQUIEM_VIP = 2,
    REQUIEM_TARGET = 3,
    REQUIEM_ANIMAL = 4,
    REQUIEM_POLICE = 5,
    REQUIEM_OPTIONAL_TARGET = 6
};

/* RequiemActor.state */
enum RequiemActorState
{
    REQUIEM_DEAD = 0,
    REQUIEM_AWAKE = 1,
    REQUIEM_UNCONSCIOUS = 2,
    REQUIEM_ASLEEP = 3
};

/* RequiemApi.Trespassing, RequiemEvents.OnTrespassing (version 2) */
enum RequiemZone
{
    REQUIEM_ZONE_ALLOWED = 0,     /* 47's clothes allow where he stands */
    REQUIEM_ZONE_TRESPASSING = 1, /* they do not: whoever sees him reacts */
    REQUIEM_ZONE_HOSTILE = 2      /* an area where guards shoot on sight */
};

/* RequiemApi.ActorAction */
enum RequiemActorAction
{
    REQUIEM_KILL = 0,
    REQUIEM_KNOCK_OUT = 1,
    REQUIEM_BRING_TO_47 = 2,
    REQUIEM_GO_TO = 3,
    REQUIEM_HEAL = 4
};

typedef struct RequiemActor
{
    void* handle;      /* the game's ZHM3Actor: valid while the actor lives, pass it back to ActorAction */
    char label[96];    /* readable: "Guard guardhouse floorsitter (4)" */
    char group[96];    /* "Guards / Outside / Sentries" */
    char path[96];     /* the level's own: "Characters!Guards!Outside!1_Sentries!Guard_Guardhouse_04_Floorsitter" */
    int kind;          /* RequiemActorKind */
    int state;         /* RequiemActorState */
    float health;      /* 0..1 */
    float pos[3];      /* the actor's position */
    float distance;    /* from 47, in metres */
} RequiemActor;

typedef struct RequiemApi
{
    uint32_t version;  /* REQUIEM_API_VERSION of the running Requiem */
    uint32_t size;     /* sizeof(RequiemApi) of the running Requiem */
    const char* requiemVersion; /* "0.1.0" */

    /* requiem.log, prefixed with the mod's name. printf format. */
    void (*Log)(const char* format, ...);
    /* A short message at the top of the screen for a few seconds. */
    void (*Notify)(const char* text);

    /* 1 while a mission is loaded (47 exists). */
    int (*InMission)(void);
    /* 47's feet; 0 outside a mission. */
    int (*HitmanPosition)(float feet[3]);
    /* Puts 47's feet there, keeping his orientation; 0 outside a mission. */
    int (*MoveHitman)(const float feet[3]);

    /* Copies up to "max" actors of the mission into "out" (47 excluded); returns how many there are. */
    int (*Actors)(RequiemActor* out, int max);
    /* RequiemActorAction on the actor, at the start of the next frame. */
    void (*ActorAction)(void* handle, int action);

    /* Game speed: 1 normal, 0.1 to 2. */
    void (*SetTimeScale)(float scale);

    /* --- Version 2: what the people of the mission make of 47 (check api->version >= 2) --- */

    /* The HUD's suspicion meter: 0 (nobody suspects 47) to 1. */
    float (*Suspicion)(void);
    /* RequiemZone: whether 47's clothes allow where he stands. */
    int (*Trespassing)(void);
    /* 1 while 47 wears someone else's clothes. */
    int (*Disguised)(void);
    /* The witnesses the level counts (people who saw what they should not have), the living
       ones, as the end of the mission counts them. */
    int (*Witnesses)(void);
    /* The actor's tension: 0 (calm) to 1 (alerted); -1 if the handle is not a live actor of the mission. */
    float (*ActorTension)(void* handle);
    /* 1 while the actor sees 47. */
    int (*ActorSeesHitman)(void* handle);
    /* 1 if the actor is awake and dressed like 47's disguise: he can see through it. */
    int (*ActorCanUnmask)(void* handle);
} RequiemApi;

typedef struct RequiemModInfo
{
    char name[64];     /* shown in the menu (Settings > Mods) and in the log */
    char author[64];
    char version[16];
} RequiemModInfo;

/* Every member may stay NULL. */
typedef struct RequiemEvents
{
    void (*OnMissionStart)(void);
    void (*OnMissionEnd)(void);
    /* Every frame while a mission is loaded; seconds since the previous frame (real time). */
    void (*OnFrame)(float seconds);
    /* An actor of the mission died, or was knocked out, since the previous frame. */
    void (*OnActorDied)(const RequiemActor* actor);
    void (*OnActorKnockedOut)(const RequiemActor* actor);
    /* 47 died. */
    void (*OnHitmanDied)(void);

    /* --- Version 2 --- */
    /* An actor's tension went past half: he is suspicious. */
    void (*OnActorSuspicious)(const RequiemActor* actor);
    /* An actor's tension reached the top: he is alerted. */
    void (*OnActorAlerted)(const RequiemActor* actor);
    /* The level counts one witness more; the new count. */
    void (*OnWitness)(int witnesses);
    /* 47 went into, or out of, a zone his clothes do not allow: RequiemZone. */
    void (*OnTrespassing)(int zone);
    /* 47 put on a disguise (1) or his own suit again (0). */
    void (*OnDisguise)(int disguised);
} RequiemEvents;

/* Exported by every mod. Returns 1 to be loaded, 0 to be left out. */
typedef int (*RequiemModLoadFn)(const RequiemApi* api, RequiemModInfo* info, RequiemEvents* events);

#endif
