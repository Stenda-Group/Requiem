// What the people of a mission make of 47, as the later Hitman games show it: whether he is
// trespassing, who can see through his disguise, how suspicious they are.
//
//  - Zones: ZHitman3 keeps the zone of the room he stands in (or a custom zone a script set),
//    and whether his clothes allow it (m_bZoneClear, set by ZHitman3::UpdateClearance from the
//    suit's IsZoneAllowed). The offsets are read out of UpdateClearance's code. Zone 1 is
//    public, 128 is the engine's "mega forbidden": guards shoot on sight.
//  - Disguise: 47's current suit against his own one (ZHitman3, read in the same function).
//  - Who can unmask him: an awake actor whose own outfit (a ZREF on the actor, turned into
//    the suit object by ZGeomBuffer::GeomRefToPtr) belongs to the same disguise group as the
//    suit 47 wears - a guard sees through a guard's uniform, a worker through a worker's.
//  - Their heads: the actor's own virtual functions, HeadBoneIndex and GetIKBonePos.
//  - Suspicion: the HUD's suspicion meter (ZOSD), each actor's tension (0..100), whether he
//    sees 47 now, and how many witnesses the level counts.
#pragma once

#include <cstdint>
#include <vector>

namespace Awareness
{
    bool Install();

    // Once per frame on the game's thread, after Actors::Frame.
    void Frame();

    enum class Zone
    {
        None = 0,        // allowed where he is (or no mission)
        Trespassing = 1, // a zone his clothes do not allow
        Hostile = 2,     // a zone where guards shoot on sight
    };

    struct Hitman
    {
        bool known = false;    // a mission is loaded and 47's fields were read
        int zone = 0;          // the engine's zone value (1 public … 128 hostile), 0 unknown
        Zone trespass = Zone::None;
        bool disguised = false;
        int suitGroup = -1;    // disguise group of what he wears (-1 for his own suit)
        void* suit = nullptr;  // the suit he wears (ZHM3HmAs), his own one when not disguised
        float suspicion = 0.f; // the HUD's meter, 0..1: where it is heading (ZOSD::m_fTargetTension)
        float shown = 0.f;     // what it shows now, 0..1, which follows the first
        // As the meter's colours say it (ZOSD::SetTension: 30 when someone takes an interest,
        // 60 for a trespasser, 100 when 47 is spotted): its level now, read from what it shows.
        enum class Alert { None, Suspicious, Detected } alert = Alert::None;
        int witnesses = 0;
    };
    Hitman State();

    struct Watcher
    {
        void* actor = nullptr;
        int kind = 0;
        int state = 1;
        float tension = 0.f;   // 0..1
        bool seeing = false;   // he sees 47 now
        bool canUnmask = false; // a white dot during Instinct: he sees through 47's disguise, or he is a guard where 47 trespasses
        bool hasHead = false;
        float head[3] = {};    // the top of his head, when hasHead
        float distance = 0.f;  // metres
    };
    // Every actor of the mission, read this frame. Heads are only read for those who can
    // unmask 47 while Instinct is on.
    std::vector<Watcher> Watchers();

    // One actor of the list of this frame; false if he is not in it.
    bool Find(void* actor, Watcher& watcher);

    // The base of an actor's skull in the world (47 included), read now; false if it cannot be read.
    bool Head(void* actor, float world[3]);

    // The object a ZREF names (ZGeomBuffer::GeomRefToPtr), or nullptr.
    void* Object(uint32_t ref);

    // The zone of the room 47 stands in (ZHitman3), whatever a script imposes; 0 if unknown.
    int RoomZone();
    // Whether the suit 47 wears allows the zone (the suit's own IsZoneAllowed, as
    // UpdateClearance asks it). Zones 0 and 1 are allowed to everyone.
    bool ZoneAllowed(int zone);
    // A zone imposed on 47 the way the mission scripts do it (ZHitman3's custom zone, which
    // wins over the room's), and the game asked to judge it again: Escort makes him "public"
    // while a guard leads him out. Lift puts back what was there. Game's thread only.
    void ImposeZone(int zone);
    void LiftZone();
}
