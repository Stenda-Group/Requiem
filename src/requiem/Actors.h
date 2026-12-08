// The people of a mission (guards, civilians, targets…), listed and acted upon from the menu.
//
// Every one of them is a ZHM3Actor built by a single constructor and freed by a single
// destructor: Requiem hooks both and keeps the set of live actors, so nothing walks the
// engine's own reference tables. What the menu shows is read from the actor itself:
//
//  - name: its geometry's name (ZBaseGeom::m_Name);
//  - kind: ZHM3Actor::m_eCharacterType (civilian, guard, VIP, target…);
//  - state: ZActor::m_ActorState (dead, awake, unconscious, asleep);
//  - health: m_fHitpoints / m_fStartingHitpoints;
//  - position: its geometry's matrix and position.
//
// The actions (kill, knock out, bring to 47, go to the actor) call the actor's own virtual
// functions on the game's thread, at the start of the next frame.
#pragma once

#include <cstdint>
#include <vector>

namespace Actors
{
    bool Install();

    // Called every frame on the game's thread: runs the pending actions.
    void Frame();

    enum class Kind : int
    {
        Civilian = 0,
        Guard = 1,
        Vip = 2,
        Target = 3,
        Animal = 4,
        Police = 5,
        OptionalTarget = 6,
    };

    enum class State : int
    {
        Dead = 0,
        Awake = 1,
        Unconscious = 2,
        Asleep = 3,
    };

    struct Info
    {
        void* actor = nullptr;
        char name[96] = {};    // "Characters!Guards!Outside!1_Sentries!Guard_ReceptionEntry"
        int shortStart = 0;    // where the last part begins: "Guard_ReceptionEntry"
        const char* ShortName() const { return name + shortStart; }
        // The same, readable: "Guard guardhouse floorsitter (4)" for
        // "Guard_Guardhouse_04_Floorsitter", and its group "Guards / Outside / Sentries" for
        // "Characters!Guards!Outside!1_Sentries".
        char label[96] = {};
        char group[96] = {};
        int kind = 0;
        int state = 1;
        float health = 1.f;   // 0..1
        float pos[3] = {};
        float facing[2] = {0.f, 1.f}; // where he looks, on the ground (x, z)
        float distance = 0.f; // from 47, in metres (0 when no mission is loaded)
    };

    // Copy of every live actor, read now. Unreadable entries are skipped.
    std::vector<Info> Snapshot();

    // One actor (47 included), read now; false if it cannot be read.
    bool ReadOne(void* actor, Info& info);

    bool Available();

    // What the renderer needs to tell an actor's meshes apart, read now: the actor's geometry
    // group (the parent of its root bone, where its meshes hang), its kind and its state.
    struct Group
    {
        const void* geom = nullptr;    // his group
        const void* base = nullptr;    // his own geometry (ZGEOM::m_baseGeom), the one with the bones
        void* actor = nullptr;
        int kind = 0;
        int state = 1;
        float pos[3] = {}; // his feet
        float mat[9] = {}; // his orientation (GetActorRootTM)
    };
    std::vector<Group> Groups();
    // The same for one object built like them but not counted among them: 47.
    bool GroupOf(void* actor, Group& group);

    // A name of the level made readable, as the menu shows the actors: "MovieStarAgent" gives
    // "Movie star agent", "Guard_Guardhouse_04" gives "Guard guardhouse (4)".
    void Readable(const char* name, size_t length, char* out, size_t size);

    const char* KindName(int kind);
    const char* StateName(int state);

    enum class Action { Kill, KnockOut, BringToPlayer, GoTo, Heal };
    void Request(void* actor, Action action);

    // Whether the actor is still one of the mission's (his destructor has not run).
    bool IsLive(void* actor);

    // Moving and calming an actor, as the mission scripts do (their Zactor__Movetoposq,
    // Zactor__Stoppath, Zhm3Actor__Settension): on the game's thread only, the actor live.
    // The functions are read out of the scripts' own wrappers in this build.
    bool CanWalk();
    // He walks (or runs) to "feet" by the pathfinder, as far as it takes him. The engine's
    // answer: 2 when a path is under way.
    int WalkTo(void* actor, const float feet[3], bool run);
    void StopWalking(void* actor);
    // The tension levels of ZHM3Actor::SetTensionLevel: 2 strange (30), 3 suspicious (60),
    // 4 alerted (100). It also widens his vision past 30, as the game does.
    void SetTensionLevel(void* actor, int level);
    // His tension written as it is (0..100), and whether it is left to fall back by itself.
    void HoldTension(void* actor, float tension);
    void ReleaseTension(void* actor);

    // He says one of the lines of his kind (eAudioType), as Zhm3Actor__Playactorspeech: the
    // guards' warnings to a trespasser are 37 (first), 36, then 35 (last). False if he cannot.
    enum Speech : int { Trespass3 = 35, Trespass2 = 36, Trespass1 = 37 };
    bool Speak(void* actor, int type);

    // His script held or let go, as Zactor__Setscriptpaused: held, a guard stops his rounds and
    // goes only where he is sent (WalkTo). False if it cannot be done.
    bool PauseScript(void* actor, bool paused);

    // He plays one of the level's animations by its name ("/AI/Deny_Access_01"), as the scripts
    // do: on his upper body if it is made for it, whole otherwise. Its length in seconds, 0 if
    // he cannot.
    float Gesture(void* actor, const char* name);
}
