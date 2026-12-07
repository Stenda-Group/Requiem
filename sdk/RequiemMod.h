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
 * Coordinates are the engine's: centimetres, Y up. Text is UTF-8.
 *
 * Version 3 adds drawing on the screen (OnHud) and a tab of the mod's own in the F9 menu
 * (OnMenu). Those two events are called while Requiem draws: from them, call only the
 * functions of the "Drawing" and "Menu" parts of RequiemApi (and Log). A mod built against
 * version 3 that sets them must check api->version >= 3 first: an older Requiem has no room
 * for them in its RequiemEvents.
 *
 * Version 4 adds photos of the mission's people and weapons (ActorPhoto, ActorPhotoFrom,
 * WeaponPhoto, PhotoState).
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
#define REQUIEM_API_VERSION 4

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

/* RequiemDeath.weapon (version 3): the kind of weapon, from the game's own item type. */
enum RequiemWeapon
{
    REQUIEM_WEAPON_UNKNOWN = 0,
    REQUIEM_WEAPON_FIBER_WIRE = 1,
    REQUIEM_WEAPON_SILVERBALLER = 2,  /* 47's own pistols */
    REQUIEM_WEAPON_PISTOL = 3,        /* any other pistol or revolver */
    REQUIEM_WEAPON_SMG = 4,
    REQUIEM_WEAPON_SHOTGUN = 5,
    REQUIEM_WEAPON_ASSAULT_RIFLE = 6,
    REQUIEM_WEAPON_SNIPER = 7,
    REQUIEM_WEAPON_MELEE = 8,         /* knives, bats, hammers and other blunt or sharp things */
    REQUIEM_WEAPON_POISON = 9,        /* poison and sedative syringes, poison vial */
    REQUIEM_WEAPON_EXPLOSIVE = 10     /* remote bomb */
};

/* RequiemRating.counts (version 3): what costs Silent Assassin, as the end of the mission counts it. */
enum RequiemRatingCount
{
    REQUIEM_INNOCENTS_KILLED = 0,
    REQUIEM_POLICE_KILLED = 1,
    REQUIEM_GUARDS_KILLED = 2,
    REQUIEM_INNOCENTS_HARMED = 3,
    REQUIEM_POLICE_HARMED = 4,
    REQUIEM_GUARDS_HARMED = 5,
    REQUIEM_WITNESSES = 6,
    REQUIEM_BODIES_FOUND = 7,
    REQUIEM_CAMERA = 8,          /* caught on a security camera (until the tape is taken) */
    REQUIEM_COVER_BLOWN = 9,
    REQUIEM_BLOOD_TRAILS = 10,
    REQUIEM_SPOTTED = 11,
    REQUIEM_RATING_COUNTS = 12
};

/* RequiemApi.ActorPhoto (version 4) */
enum RequiemPhotoFraming
{
    REQUIEM_PHOTO_FACE = 0, /* head and shoulders */
    REQUIEM_PHOTO_BODY = 1  /* from head to foot: the clothes */
};

/* A colour for the drawing and menu functions: REQUIEM_RGBA(255, 255, 255, 255) is opaque white. */
#define REQUIEM_RGBA(r, g, b, a) ((uint32_t)(r) | ((uint32_t)(g) << 8) | ((uint32_t)(b) << 16) | ((uint32_t)(a) << 24))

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

/* Clothes (version 3). */
typedef struct RequiemSuit
{
    char key[64];      /* "ChileanGuard": the suit's name without "HMAS_" nor its number, every variant of a uniform alike */
    char label[96];    /* readable: "Chilean guard" */
    char name[128];    /* the level's own: "Clothbundles!HMAS_ChileanGuard_03" */
    char title[64];    /* the game's own name for them, in the game's language: "Garde" ("" if it has none) */
} RequiemSuit;

/* Who an actor is (version 3). */
typedef struct RequiemIdentity
{
    char name[64];     /* "Manuel Delgado": the game's own for a target its briefing names (in the game's
                          language), else a first and last name drawn from the people of the place, the
                          same every time the mission is played */
    int fromGame;      /* 1: the game's own name; 0: a drawn one */
    int female;        /* 1 if the names of the model and its clothes say so (a guess) */
    int target;        /* his number among the mission's own targets (1-6); 0 if he is not one */
} RequiemIdentity;

/* How an actor died (version 3), as far as the game says it. */
typedef struct RequiemDeath
{
    int accident;      /* 1: the game counts it as an accident (fall, drowning, electrocution, falling object...) */
    int byHitman;      /* 1: the last harm came from 47; 0: from someone else; -1: not known */
    int weapon;        /* RequiemWeapon of the last weapon that harmed him (the level's own record for a target) */
    int weaponType;    /* the game's EHM3ItemType of that weapon, -1 if none */
} RequiemDeath;

/* The mission's counts (version 3). */
typedef struct RequiemRating
{
    int silentAssassin; /* 1 if the mission ended now with Silent Assassin */
    int counts[REQUIEM_RATING_COUNTS]; /* RequiemRatingCount */
} RequiemRating;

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

    /* --- Version 3: the mission, its targets, clothes and deaths (check api->version >= 3) --- */

    /* The scene loaded, "M01\M01_main.gms" ("" outside a mission); returns its length. */
    int (*SceneName)(char* out, int size);
    /* The language Requiem shows its texts in: "en", "fr", "es", "it" or "ru". */
    const char* (*Language)(void);
    /* A folder of the mod's own for its files, "<game>\Requiem\mods\<the DLL's name>", created on
       demand (UTF-8, no backslash at the end). */
    const char* (*ModFolder)(void);
    /* The level's own list of targets: their handles, up to "max"; returns how many there are
       (0 for a few seconds after the start of a mission, until the level fills it). */
    int (*LevelTargets)(void** out, int max);
    /* What 47 wears: 1 and the suit when disguised, 0 in his own suit. */
    int (*HitmanSuit)(RequiemSuit* out);
    /* The clothes 47 would take from that actor; 0 if none. */
    int (*ActorSuit)(void* handle, RequiemSuit* out);
    /* How the actor died (call it from OnActorDied, or later); 0 if the handle is not an actor of the mission. */
    int (*ActorDeath)(void* handle, RequiemDeath* out);
    /* The mission's counts; 0 outside a mission. */
    int (*Rating)(RequiemRating* out);
    /* Who that actor is; 0 if the handle is not an actor of the mission. */
    int (*ActorIdentity)(void* handle, RequiemIdentity* out);
    /* A text of the game, in the language it is installed in (UTF-8): base "AllLevels/Actions",
       key "ActionKill" gives "Tuer" in French. 0 if the game has no such text. */
    int (*GameText)(const char* base, const char* key, char* out, int size);
    /* The people Instinct shows in red, in place of the mission's own targets (who are then shown as
       what they otherwise are). Kept until called again or the mission ends; count < 0 gives the red
       back to the mission's targets. Handles from Actors. */
    void (*InstinctTargets)(void* const* handles, int count);

    /* --- Version 3, Drawing: only from OnHud. Pixels of the game's window, from its top left. --- */

    void (*ScreenSize)(float size[2]);
    /* Requiem's interface scale (1 at 1080p, the player's own setting included): multiply sizes by it. */
    float (*UiScale)(void);
    /* 0 while the HUD should not be drawn (the game's HUD hidden, a cut-scene, the photo mode). */
    int (*HudShown)(void);
    /* Width of a text at that size (pixels). bold 0: the HUD's font (Bahnschrift, as the game's own HUD), 1: Requiem's bold font. */
    float (*TextWidth)(const char* text, float size, int bold);
    void (*DrawString)(float x, float y, const char* text, float size, uint32_t color, int bold);
    void (*DrawRect)(float x0, float y0, float x1, float y1, uint32_t color);
    void (*DrawLine)(float x0, float y0, float x1, float y1, uint32_t color, float thickness);
    /* thickness 0: a filled disc. */
    void (*DrawCircle)(float x, float y, float radius, uint32_t color, float thickness);
    /* Where a point of the world (an actor's pos) is on the screen, in pixels; 0 if it is behind the
       camera. The point may lie outside the screen: compare with ScreenSize. */
    int (*WorldToScreen)(const float pos[3], float out[2]);

    /* --- Version 3, Menu: only from OnMenu, in Requiem's own style. Labels are ids too: keep
       them unique within the tab. --- */

    void (*MenuSection)(const char* title);
    /* Small grey text, wrapped. */
    void (*MenuNote)(const char* text);
    /* color 0: the menu's own. */
    void (*MenuText)(const char* text, uint32_t color, int bold);
    /* A grey label on the left, the value on its right. */
    void (*MenuRow)(const char* label, const char* value);
    /* A small rounded badge after what is on the line. */
    void (*MenuPill)(const char* text, uint32_t color);
    /* The next item on the same line. */
    void (*MenuSameLine)(void);
    void (*MenuSpace)(void);
    /* 1 when clicked. primary: Requiem's red button. */
    int (*MenuButton)(const char* label, int primary);
    /* 1 when changed. The checkbox has its label on its right. */
    int (*MenuCheckbox)(const char* label, int* value);
    /* 1 when changed. Slider and list have their label on the left, as a row. */
    int (*MenuSlider)(const char* label, int* value, int min, int max);
    int (*MenuCombo)(const char* label, int* index, const char* const* items, int count);

    /* --- Version 3, the game's main menu and window --- */

    /* Adds a button to the game's main menu, right under "Start game", in the menu's own style.
       Only from RequiemModLoad: the menus are read afterwards. label in UTF-8; Requiem writes it
       in capitals, as the game writes its own buttons. Returns the button's number,
       given back by OnMainMenuButton; -1 if it could not be added. */
    int (*MainMenuButton)(const char* label);
    /* Opens a window of the game's menus by its name in menu/frontend.xml, as a button of the
       menus would ("DifficultySelectMenu" is what "Start game" opens). From any thread: done at
       the next frame. 0 during a mission. */
    int (*OpenGameWindow)(const char* name);
    /* The game's window (an HWND), for a mod that places a window of its own over it; NULL until
       the game has made it. Other windows show over it in a window, and in fullscreen when Requiem
       keeps the fullscreen in a window (its "borderless" setting, on by default); not in the game's
       own exclusive fullscreen. */
    void* (*GameWindow)(void);

    /* --- Version 4: photos of the mission's people and weapons (check api->version >= 4) --- */

    /* A photo of the actor (NULL: 47), seen from where he looks, with the game's own camera:
       RequiemPhotoFraming, width x height pixels (16 to 1024), written as a JPEG to path (UTF-8,
       folders made). Photos are taken one after the other over the next frames; meanwhile the
       game stands still, its HUD is hidden and the screen keeps the picture it showed before the
       first one. Returns a ticket (> 0) for PhotoState; 0 outside a mission or for a size out of
       range. */
    int (*ActorPhoto)(void* handle, int framing, int width, int height, const char* path);
    /* 0 while the photo waits, 1 once its file is written, -1 if it could not be taken (the actor
       gone, the mission over, the file not written). */
    int (*PhotoState)(int ticket);
    /* A photo of a weapon of that kind (RequiemWeapon) found in the level, seen from above at an
       angle: one lying around if there is one, else one someone holds; never 47's own, which
       wait out of sight in his inventory (fiber wire, Silverballers, syringes, bomb). As
       ActorPhoto otherwise; 0 when the level has none. */
    int (*WeaponPhoto)(int weapon, int width, int height, const char* path);
    /* As ActorPhoto, from one side only: "yaw" radians around the actor from where he looks
       (positive: towards his left), one try at that angle. Several of them, kept apart, let the
       mod choose afterwards the one where nothing stands in front of him. */
    int (*ActorPhotoFrom)(void* handle, int framing, float yaw, int width, int height, const char* path);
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

    /* --- Version 3 (set them only if api->version >= 3) --- */
    /* Every frame while Requiem draws its HUD, in a mission or not: Drawing functions only. */
    void (*OnHud)(float seconds);
    /* The mod's tab of the F9 menu (named after the mod) is shown: Menu functions only. */
    void (*OnMenu)(void);
    /* One of the mod's buttons of the main menu (RequiemApi::MainMenuButton) was clicked: its number. */
    void (*OnMainMenuButton)(int button);
} RequiemEvents;

/* Exported by every mod. Returns 1 to be loaded, 0 to be left out. */
typedef int (*RequiemModLoadFn)(const RequiemApi* api, RequiemModInfo* info, RequiemEvents* events);

#endif
