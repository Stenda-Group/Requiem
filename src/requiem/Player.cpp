#include "Player.h"
#include "FreeCam.h"
#include "Log.h"
#include "Overlay.h"
#include "Pattern.h"
#include "Settings.h"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string_view>

namespace
{
    using FnCheat = void(__cdecl*)();

    struct Table
    {
        uint8_t** sysInterface = nullptr; // &g_pSysInterface
        uint8_t** gameData = nullptr;     // &g_pGameData
        uint32_t engineDataOffset = 0;    // ZSysInterface::m_pEngineData
        uint32_t infAmmoOffset = 0;       // ZEngineData::m_bInfAmmo
        uint32_t timeOffset = 0;          // ZSysInterface::m_fTimeMultiplier_override
        int32_t* godMode = nullptr;
        int32_t* invisible = nullptr;
        int32_t* infClip = nullptr;
        int32_t* showOsd = nullptr; // "Show OSD": 1 by default, 0 and ZOSD draws nothing
        FnCheat giveAll = nullptr;
        FnCheat completeLevel = nullptr;
        FnCheat beamHere = nullptr;
    } g;

    bool g_available = false;
    volatile LONG g_pending = 0; // bit per Action

    // Remembered places, for the Hitman they were taken with.
    std::mutex g_placesLock;
    std::vector<Player::Place> g_places;
    void* g_placesOwner = nullptr;
    int g_placesCount = 0;
    int g_goToPlace = -1;
    bool g_applyTime = true;
    // What Requiem last wrote, so that turning an option off gives the value back once
    // (the game's own uses of these switches, M03's container for instance, are left alone).
    bool g_hidHud = false;
    bool g_wroteGod = false, g_wroteInvisible = false, g_wroteAmmo = false, g_wroteClip = false;

    // Rising edge of a key, only while one of the game's windows has the focus.
    bool Pressed(int key, bool& wasDown)
    {
        DWORD process = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &process);
        const bool down = key && process == GetCurrentProcessId() && (GetAsyncKeyState(key) & 0x8000) != 0;
        const bool pressed = down && !wasDown;
        wasDown = down;
        return pressed;
    }

    void Toggle(bool& option, const char* name)
    {
        option = !option;
        char text[96];
        sprintf_s(text, "%s %s", name, option ? "on" : "off");
        Overlay::Notify(text);
        Log::Write("Player: %s", text);
    }

    void Keys()
    {
        static bool down[9] = {};
        if (Overlay::CapturingKey())
            return;
        Settings& s = Config::Get();
        if (Pressed(s.keyGodMode, down[0]))
            Toggle(s.godMode, "God mode");
        if (Pressed(s.keyInvisible, down[1]))
            Toggle(s.invisible, "Invisible");
        if (Pressed(s.keyInfiniteAmmo, down[2]))
            Toggle(s.infiniteAmmo, "Infinite ammo");
        if (Pressed(s.keyTeleport, down[3]))
        {
            if (FreeCam::Active())
            {
                FreeCam::BringHitman();
                Overlay::Notify("47 brought to the camera");
            }
            else
            {
                Player::Request(Player::Action::Teleport);
                Overlay::Notify("Teleport");
            }
        }
        if (Pressed(s.keySlowMotion, down[4]))
        {
            const bool slow = s.timeScale > 0.99f && s.timeScale < 1.01f;
            s.timeScale = slow ? s.slowMotion : 1.f;
            Player::ApplyTimeScale();
            Overlay::Notify(slow ? "Slow motion" : "Normal speed");
        }
        if (Pressed(s.keyNoclip, down[6]))
            Toggle(s.noclip, "No clip");
        if (Pressed(s.keyHideHud, down[7]))
            Toggle(s.hideHud, "HUD hidden");
        if (Pressed(s.keyFreeCam, down[8]))
        {
            if (s.freeCam || Player::InMission())
                Toggle(s.freeCam, "Free camera");
            else
                Overlay::Notify("Free camera: no mission loaded");
        }
        if (Pressed(s.keyGiveAll, down[5]))
        {
            Player::Request(Player::Action::GiveAll);
            Overlay::Notify("Every weapon given");
        }
    }

    constexpr uint32_t HITMAN_OFFSET = 0xA40; // ZHM3GameData::m_Hitman3

    // ZHitman3 (ZPlayer) virtual functions, as Beam here calls them.
    constexpr uint32_t VT_MOVE_TO_MAT_POS = 0x2A4;   // MoveToMatPos(const float* mat, const float* pos)
    constexpr uint32_t VT_GET_CENTER_SPHERE = 0x564; // GetCenterSphere(float* mat, float* pos, float* size)
    using FnMoveToMatPos = void(__thiscall*)(void* self, const float* mat, const float* pos);
    using FnGetCenterSphere = void(__thiscall*)(void* self, float* mat, float* pos, float* size);

    void* Hitman()
    {
        uint8_t* data = g.gameData ? *g.gameData : nullptr;
        return data ? *reinterpret_cast<void**>(data + HITMAN_OFFSET) : nullptr;
    }

    template <typename Fn>
    Fn Virtual(void* object, uint32_t offset)
    {
        return *reinterpret_cast<Fn*>(*reinterpret_cast<uint8_t**>(object) + offset);
    }

    // No clip: Requiem owns 47's position and puts him back there every frame, moved by
    // the keyboard, so neither walls nor gravity hold him. MoveToMatPos takes the position
    // of his feet while GetCenterSphere gives the centre of his body: the gap between the
    // two is measured once, by moving him to where his centre is and reading it again.
    struct Noclip
    {
        bool active = false;
        void* hitman = nullptr;
        float mat[9]{};
        float feet[3]{};
        DWORD lastTick = 0;
    } g_noclip;

    void NoclipStart(void* hitman)
    {
        float mat[9], centre[3], size[3], again[3];
        Virtual<FnGetCenterSphere>(hitman, VT_GET_CENTER_SPHERE)(hitman, mat, centre, size);
        Virtual<FnMoveToMatPos>(hitman, VT_MOVE_TO_MAT_POS)(hitman, mat, centre);
        Virtual<FnGetCenterSphere>(hitman, VT_GET_CENTER_SPHERE)(hitman, mat, again, size);
        for (int i = 0; i < 3; ++i)
            g_noclip.feet[i] = centre[i] - (again[i] - centre[i]);
        Virtual<FnMoveToMatPos>(hitman, VT_MOVE_TO_MAT_POS)(hitman, mat, g_noclip.feet);
        std::memcpy(g_noclip.mat, mat, sizeof(mat));
        g_noclip.hitman = hitman;
        g_noclip.active = true;
        g_noclip.lastTick = GetTickCount();
        Log::Write("No clip from (%.0f, %.0f, %.0f)", g_noclip.feet[0], g_noclip.feet[1], g_noclip.feet[2]);
    }

    bool KeyDown(int vk)
    {
        DWORD process = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &process);
        return process == GetCurrentProcessId() && (GetAsyncKeyState(vk) & 0x8000) != 0;
    }

    void Flatten(float v[3])
    {
        const float length = std::sqrt(v[0] * v[0] + v[2] * v[2]);
        if (length > 1e-4f)
        {
            v[0] /= length;
            v[2] /= length;
        }
    }

    void NoclipFrame()
    {
        const Settings& s = Config::Get();
        void* hitman = Hitman();
        // The free camera takes the keys: 47 waits where he is.
        if (!s.noclip || !hitman || Overlay::IsOpen() || s.freeCam)
        {
            if (!s.noclip || !hitman)
                g_noclip.active = false;
            return;
        }
        if (!g_noclip.active || g_noclip.hitman != hitman)
            NoclipStart(hitman);
        const DWORD now = GetTickCount();
        const float dt = (std::min)(0.1f, (now - g_noclip.lastTick) / 1000.f);
        g_noclip.lastTick = now;
        float speed = s.noclipSpeed * dt * (KeyDown(VK_SHIFT) ? 3.f : 1.f);
        // Glacier is Y-up, in centimetres, left-handed. Measured in game: 47 faces -row 0 of
        // his matrix and his right is -row 2. Only the horizontal part of each is used, so W
        // stays level whatever the slope.
        float forward[3] = {-g_noclip.mat[0], 0.f, -g_noclip.mat[2]};
        float right[3] = {-g_noclip.mat[6], 0.f, -g_noclip.mat[8]};
        Flatten(right);
        Flatten(forward);
        float move[3] = {};
        const float f = (KeyDown('W') || KeyDown('Z') ? 1.f : 0.f) - (KeyDown('S') ? 1.f : 0.f);
        const float r = (KeyDown('D') ? 1.f : 0.f) - (KeyDown('A') || KeyDown('Q') ? 1.f : 0.f);
        const float u = (KeyDown(VK_SPACE) ? 1.f : 0.f) - (KeyDown(VK_CONTROL) ? 1.f : 0.f);
        for (int i = 0; i < 3; ++i)
            move[i] = (forward[i] * f + right[i] * r) * speed;
        move[1] += u * speed;
        for (int i = 0; i < 3; ++i)
            g_noclip.feet[i] += move[i];
        // He keeps turning with the mouse: his current matrix gives the direction.
        float mat[9], centre[3], size[3];
        Virtual<FnGetCenterSphere>(hitman, VT_GET_CENTER_SPHERE)(hitman, mat, centre, size);
        std::memcpy(g_noclip.mat, mat, sizeof(mat));
        Virtual<FnMoveToMatPos>(hitman, VT_MOVE_TO_MAT_POS)(hitman, mat, g_noclip.feet);
    }

    // The value stored right after the entry's name in ZCheatMenu::Initialize:
    //   mov [esp+a], offset "God mode"   ; C7 44 24 a <name>   (or C7 84 24 a32 <name>)
    //   mov [esp+b], offset g_iPlayerGodMode
    uint32_t EntryValue(const uint8_t* function, size_t length, std::string_view name)
    {
        const Pattern::Region image = Pattern::GameImage();
        std::string text(name);
        const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(text.c_str()), text.size() + 1);
        // The string itself, preceded by a zero (not the tail of a longer name).
        const uint8_t* found = nullptr;
        for (const uint8_t* p = image.start; p < image.start + image.size;)
        {
            const Pattern::Region rest{p, static_cast<size_t>(image.start + image.size - p)};
            const uint8_t* hit = Pattern::FindBytes(rest, bytes);
            if (!hit)
                break;
            if (hit > image.start && hit[-1] == 0)
            {
                found = hit;
                break;
            }
            p = hit + 1;
        }
        if (!found)
            return 0;
        const uint32_t address = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(found));
        for (size_t i = 0; i + 8 < length; ++i)
        {
            if (std::memcmp(function + i, &address, 4) != 0)
                continue;
            const uint8_t* next = function + i + 4;
            if (next[0] == 0xC7 && next[1] == 0x44 && next[2] == 0x24)
                return *reinterpret_cast<const uint32_t*>(next + 4);
            if (next[0] == 0xC7 && next[1] == 0x84 && next[2] == 0x24)
                return *reinterpret_cast<const uint32_t*>(next + 7);
            return 0; // the value comes from a register (InfAmmo, Timemultiplier)
        }
        return 0;
    }

    uint8_t* SysInterface()
    {
        return g.sysInterface ? *g.sysInterface : nullptr;
    }

    uint8_t* EngineData()
    {
        uint8_t* sys = SysInterface();
        return sys && g.engineDataOffset ? *reinterpret_cast<uint8_t**>(sys + g.engineDataOffset) : nullptr;
    }

    // Writes "on" while the option is set; gives the value back once when it is cleared.
    template <typename T>
    void Keep(T* where, bool on, bool& wrote, T value)
    {
        if (!where)
            return;
        if (on)
        {
            if (*where != value)
                *where = value;
            wrote = true;
        }
        else if (wrote)
        {
            *where = T{};
            wrote = false;
        }
    }
}

bool Player::Install()
{
    const Pattern::Region image = Pattern::GameImage();
    // ZCheatMenu::Initialize:
    //   sub esp, 9Ch / push ebx / push esi / mov esi, [g_pSysInterface] / mov edx, [esi+m_pEngineData]
    //   mov eax, 4 / add esi, m_fTimeMultiplier_override / add edx, m_bInfAmmo
    const uint8_t* init = Pattern::Find(image,
        "81 EC 9C 00 00 00 53 56 8B 35 ?? ?? ?? ?? 8B 96 ?? ?? ?? ?? B8 04 00 00 00 81 C6 ?? ?? ?? ?? 81 C2",
        "ZCheatMenu::Initialize");
    // ZLevelList::Begin reads g_pGameData: mov edi, [g_pGameData] / mov esi, ecx / add edi, m_LevelLinking
    const uint8_t* begin = Pattern::Find(image, "56 57 8B 3D ?? ?? ?? ?? 8B F1 81 C7 58 0A 00 00",
                                         "g_pGameData (ZLevelList::Begin)");
    if (!init || !begin)
        return false;
    g.sysInterface = *reinterpret_cast<uint8_t** const*>(init + 10);
    g.engineDataOffset = *reinterpret_cast<const uint32_t*>(init + 16);
    g.timeOffset = *reinterpret_cast<const uint32_t*>(init + 27);
    g.infAmmoOffset = *reinterpret_cast<const uint32_t*>(init + 33);
    g.gameData = *reinterpret_cast<uint8_t** const*>(begin + 4);

    constexpr size_t LENGTH = 0x180;
    g.godMode = reinterpret_cast<int32_t*>(EntryValue(init, LENGTH, "God mode"));
    g.invisible = reinterpret_cast<int32_t*>(EntryValue(init, LENGTH, "Invisible mode"));
    g.infClip = reinterpret_cast<int32_t*>(EntryValue(init, LENGTH, "InfClip"));
    g.showOsd = reinterpret_cast<int32_t*>(EntryValue(init, LENGTH, "Show OSD"));
    g.giveAll = reinterpret_cast<FnCheat>(EntryValue(init, LENGTH, "GiveAll"));
    g.completeLevel = reinterpret_cast<FnCheat>(EntryValue(init, LENGTH, "Complete level"));
    g.beamHere = reinterpret_cast<FnCheat>(EntryValue(init, LENGTH, "Beam here"));
    Log::Write("Player options: god mode %p, invisible %p, infinite clip %p, give all %p, complete %p, beam %p",
               static_cast<void*>(g.godMode), static_cast<void*>(g.invisible), static_cast<void*>(g.infClip),
               reinterpret_cast<void*>(g.giveAll), reinterpret_cast<void*>(g.completeLevel),
               reinterpret_cast<void*>(g.beamHere));
    g_available = g.godMode && g.invisible;
    return g_available;
}

bool Player::Available()
{
    return g_available;
}

bool Player::InMission()
{
    uint8_t* data = g.gameData ? *g.gameData : nullptr;
    return data && *reinterpret_cast<void**>(data + HITMAN_OFFSET);
}

void* Player::HitmanObject()
{
    return Hitman();
}

unsigned char* Player::GameData()
{
    return g.gameData ? *g.gameData : nullptr;
}

bool Player::MoveHitman(const float feet[3])
{
    void* hitman = Hitman();
    if (!hitman)
        return false;
    float mat[9], centre[3], size[3];
    Virtual<FnGetCenterSphere>(hitman, VT_GET_CENTER_SPHERE)(hitman, mat, centre, size);
    Virtual<FnMoveToMatPos>(hitman, VT_MOVE_TO_MAT_POS)(hitman, mat, feet);
    // No clip keeps its own position: it starts again from here.
    g_noclip.active = false;
    return true;
}

bool Player::HitmanPlacement(float mat[9], float pos[3], float* halfHeight)
{
    void* hitman = Hitman();
    if (!hitman)
        return false;
    float size[3];
    Virtual<FnGetCenterSphere>(hitman, VT_GET_CENTER_SPHERE)(hitman, mat, pos, size);
    if (halfHeight)
        *halfHeight = size[1];
    return true;
}

void Player::Request(Action action)
{
    InterlockedOr(&g_pending, 1 << static_cast<int>(action));
}

void Player::ApplyTimeScale()
{
    g_applyTime = true;
}

void Player::Frame()
{
    if (!g_available)
        return;
    Keys();
    const Settings& s = Config::Get();
    Keep(g.godMode, s.godMode, g_wroteGod, int32_t(1));
    Keep(g.invisible, s.invisible, g_wroteInvisible, int32_t(1));
    Keep(g.infClip, s.infiniteClip, g_wroteClip, int32_t(1));
    if (uint8_t* engine = EngineData(); engine && g.infAmmoOffset)
        Keep(reinterpret_cast<bool*>(engine + g.infAmmoOffset), s.infiniteAmmo, g_wroteAmmo, true);

    // Photo mode: the game almost stopped while the free camera flies (the camera keeps its
    // own clock). The time multiplier is applied once by the engine, so only on a change.
    static bool frozen = false;
    const bool freeze = s.freeCam && s.freeCamFreeze && InMission();
    if (freeze != frozen)
    {
        frozen = freeze;
        g_applyTime = true;
    }
    if (g_applyTime)
    {
        if (uint8_t* sys = SysInterface(); sys && g.timeOffset)
        {
            *reinterpret_cast<float*>(sys + g.timeOffset) = frozen ? 0.001f : s.timeScale > 0.f ? s.timeScale : 1.f;
            g_applyTime = false;
        }
    }

    if (g.showOsd)
    {
        if (s.hideHud)
        {
            *g.showOsd = 0;
            g_hidHud = true;
        }
        else if (g_hidHud)
        {
            *g.showOsd = 1;
            g_hidHud = false;
        }
    }

    NoclipFrame();

    {
        std::lock_guard lock(g_placesLock);
        if (g_placesOwner && g_placesOwner != HitmanObject())
        {
            g_places.clear();
            g_placesOwner = nullptr;
            g_placesCount = 0;
        }
        if (g_goToPlace >= 0)
        {
            if (g_goToPlace < int(g_places.size()) && MoveHitman(g_places[g_goToPlace].feet))
                Log::Write("47 moved to %s", g_places[g_goToPlace].name);
            g_goToPlace = -1;
        }
    }

    const LONG pending = InterlockedExchange(&g_pending, 0);
    if (!pending)
        return;
    if (!InMission())
    {
        Log::Write("Player action ignored: no mission loaded");
        return;
    }
    if ((pending & (1 << int(Action::GiveAll))) && g.giveAll)
    {
        Log::Write("Player: give every weapon");
        g.giveAll();
    }
    if ((pending & (1 << int(Action::Teleport))) && g.beamHere)
    {
        Log::Write("Player: teleport where the camera looks");
        g.beamHere();
    }
    if ((pending & (1 << int(Action::CompleteLevel))) && g.completeLevel)
    {
        Log::Write("Player: complete the mission");
        g.completeLevel();
    }
}

std::vector<Player::Place> Player::Places()
{
    std::lock_guard lock(g_placesLock);
    if (g_placesOwner && g_placesOwner != HitmanObject())
        return {};
    return g_places;
}

bool Player::RememberPlace()
{
    float mat[9], centre[3], half = 0.f;
    if (!HitmanPlacement(mat, centre, &half))
        return false;
    std::lock_guard lock(g_placesLock);
    if (g_placesOwner != HitmanObject())
    {
        g_places.clear();
        g_placesCount = 0;
        g_placesOwner = HitmanObject();
    }
    Place place{};
    sprintf_s(place.name, "Place %d", ++g_placesCount);
    place.feet[0] = centre[0];
    place.feet[1] = centre[1] - half;
    place.feet[2] = centre[2];
    g_places.push_back(place);
    Log::Write("%s remembered (%.0f, %.0f, %.0f)", place.name, place.feet[0], place.feet[1], place.feet[2]);
    return true;
}

void Player::GoToPlace(int index)
{
    std::lock_guard lock(g_placesLock);
    g_goToPlace = index;
}

void Player::ForgetPlace(int index)
{
    std::lock_guard lock(g_placesLock);
    if (index >= 0 && index < int(g_places.size()))
        g_places.erase(g_places.begin() + index);
}
