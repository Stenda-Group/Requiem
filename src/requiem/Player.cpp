#include "Player.h"
#include "Photo.h"
#include "Actors.h"
#include "FreeCam.h"
#include "Game.h"
#include "Input.h"
#include "Log.h"
#include "Overlay.h"
#include "Pattern.h"
#include "Settings.h"
#include "Studio.h"

#include <MinHook.h>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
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
        FnCheat giveSome = nullptr;
    } g;

    bool g_available = false;
    volatile LONG g_pending = 0; // bit per Action

    // Remembered places, kept per scene in Requiem\places.ini as the engine's own debug menu
    // kept its locations: loaded when a Hitman appears, written at every change.
    std::mutex g_placesLock;
    std::vector<Player::Place> g_places;
    void* g_placesOwner = nullptr;
    std::string g_placesScene;
    int g_placesCount = 0;
    uint32_t g_sceneNameSlot = 0; // ZEngineData::GetSceneName, its offset in the table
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
    constexpr uint32_t VT_GET_MOVEMENT = 0x628; // ZPlayer::GetMovement(ZHM3MOVEMENTS type)
    using FnGetMovement = void*(__thiscall*)(void* self, int type);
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
    // ZHitman3's "on the ground" flag (virtual at 0x568: mov al, [ecx+570h] / ret): the fall
    // movement starts when it is false and ends when it turns true. During no clip 47 is said
    // to stand on the ground wherever he flies, so the game never makes him fall: he stays
    // as he was, upright.
    constexpr uint32_t VT_ON_GROUND = 0x568;
    using FnOnGround = bool(__fastcall*)(void* self, void* edx);
    FnOnGround o_OnGround = nullptr;
    void* volatile g_flyingHitman = nullptr;
    int g_groundAnswer = 1; // test setting: what the flying 47 answers

    bool __fastcall h_OnGround(void* self, void* edx)
    {
        if (self && self == g_flyingHitman)
            return g_groundAnswer != 0;
        return o_OnGround(self, edx);
    }

    void HookOnGround(void* hitman)
    {
        static bool tried = false;
        if (tried)
            return;
        tried = true;
        void* target = *reinterpret_cast<void**>(*reinterpret_cast<uint8_t**>(hitman) + VT_ON_GROUND);
        const auto* code = static_cast<const uint8_t*>(target);
        // mov al, byte ptr [ecx+disp32] / ret
        if (code[0] != 0x8A || code[1] != 0x81 || code[6] != 0xC3)
        {
            Log::Write("No clip: the on-ground test does not read as expected: 47 may fall");
            return;
        }
        MH_STATUS st = MH_CreateHook(target, reinterpret_cast<void*>(&h_OnGround), reinterpret_cast<void**>(&o_OnGround));
        if (st == MH_OK)
            st = MH_EnableHook(target);
        Log::Write("Hook %-34s %s (%s)", "ZHitman3 on-ground flag", st == MH_OK ? "installed" : "FAILED", MH_StatusToString(st));
    }

    struct Noclip
    {
        bool active = false;
        void* hitman = nullptr;
        float mat[9]{};
        float feet[3]{};
        float inside[3]{}; // his feet when the view was last inside the level (FreeCam::ViewHeld)
        DWORD lastTick = 0;
    } g_noclip;

    // 47's MoveToMatPos (slot 574h, through 2A4h) writes into his movement of type 2 without
    // testing it. While a level loads, 47 exists before the game has made his movements: moving
    // him then wrote through null, and the game crashed (two dumps of 18/12/2026, no clip left
    // on from the contract before, the next one loading after the main menu).
    bool CanBeMoved(void* hitman)
    {
        return hitman && Virtual<FnGetMovement>(hitman, VT_GET_MOVEMENT)(hitman, 2) != nullptr;
    }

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

    // [Player] test_noclip="<seconds>:<up>": the automated tests turn no clip on that many
    // seconds into a mission and rise <up> units a second for two seconds, logging where 47
    // is asked to be and where he is.
    float g_testAhead = 0.f; // the test's speed forwards once risen
    int g_testNoHold = 0;    // the test lets the view leave the level

    struct NoclipTest
    {
        bool parsed = false, on = false, done = false;
        unsigned seconds = 0;
        float up = 0.f;
        DWORD missionSince = 0, startedAt = 0, lastLog = 0;
    } g_noclipTest;

    bool NoclipTesting(void* hitman)
    {
        NoclipTest& t = g_noclipTest;
        if (!t.parsed)
        {
            t.parsed = true;
            t.done = Config::Get().playerTestNoclip.empty() ||
                     sscanf_s(Config::Get().playerTestNoclip.c_str(), "%u:%f:%d:%f:%d", &t.seconds, &t.up, &g_groundAnswer, &g_testAhead, &g_testNoHold) < 2;
        }
        // After the test: 47's health, once a second for eight seconds (the fall).
        if (t.done && t.startedAt && hitman && GetTickCount() - t.startedAt < 12000 &&
            GetTickCount() - t.lastLog >= 1000)
        {
            t.lastLog = GetTickCount();
            Actors::Info self;
            if (Actors::ReadOne(hitman, self))
                Log::Write("No clip test: health %.0f %%", self.health * 100.f);
        }
        if (t.done || !hitman)
            return false;
        const DWORD now = GetTickCount();
        if (!t.missionSince)
            t.missionSince = now;
        if (!t.on && now - t.missionSince >= t.seconds * 1000)
        {
            t.on = true;
            t.startedAt = now;
            Log::Write("No clip test: on, rising %.0f a second", t.up);
        }
        if (t.on && now - t.startedAt > 9000)
        {
            t.done = true;
            t.on = false;
            g_noclip.active = false;
            Log::Write("No clip test: off");
        }
        return t.on;
    }

    // No fall damage while no clip is on, nor for ten seconds after it goes off: 47 falls
    // from where he flew to. The game's own god mode (falls included) is held meanwhile;
    // FallingDamageMultiplier of the difficulty's settings at 0 did not spare him.
    bool g_fallGuard = false;

    void KeepFromFalls(bool flying)
    {
        static DWORD landedBy = 0;
        const DWORD now = GetTickCount();
        if (flying)
            landedBy = now + 10000;
        const bool guard = flying || (landedBy && int(landedBy - now) > 0);
        if (!guard)
            landedBy = 0;
        if (guard != g_fallGuard)
            Log::Write(guard ? "No clip: no damage until 10 s after it ends" : "No clip: damage back");
        g_fallGuard = guard;
    }

    void NoclipFrame()
    {
        Settings& s = Config::Get();
        void* hitman = Hitman();
        // No clip ends with the mission: the next one starts on foot.
        static void* s_lastHitman = nullptr;
        if (hitman != s_lastHitman)
        {
            if (s_lastHitman && s.noclip)
            {
                s.noclip = false;
                Log::Write("No clip off: the mission ended");
            }
            s_lastHitman = hitman;
        }
        const bool testing = NoclipTesting(hitman);
        KeepFromFalls(hitman && (s.noclip || testing));
        FreeCam::SetNoclipView(hitman && (s.noclip || testing) && !(testing && g_testNoHold));
        // The free camera takes the keys: 47 waits where he is.
        g_flyingHitman = (s.noclip || testing) && hitman ? hitman : nullptr;
        if (g_flyingHitman)
            HookOnGround(hitman);
        // The game no longer sees the movement keys: 47 does not run in the air.
        Input::MuteMovement((s.noclip || testing) && hitman && !s.freeCam);
        if (!(s.noclip || testing) || !hitman || Overlay::IsOpen() || s.freeCam)
        {
            if (!(s.noclip || testing) || !hitman)
                g_noclip.active = false;
            return;
        }
        if (!CanBeMoved(hitman))
            return;
        if (!g_noclip.active || g_noclip.hitman != hitman)
            NoclipStart(hitman);
        const DWORD now = GetTickCount();
        const float dt = (std::min)(0.1f, (now - g_noclip.lastTick) / 1000.f);
        g_noclip.lastTick = now;
        // As the WOA SDK's no clip: 5 m/s (Shift 20), along the camera, so W flies where the
        // view looks, up or down included. Glacier is Y-up, in centimetres.
        const float metres = s.noclipSpeed * 100.f;
        float speed = metres * dt * (KeyDown(VK_SHIFT) ? 4.f : 1.f);
        float forward[3], right[3], view[9], viewPos[3];
        if (FreeCam::View(view, viewPos))
        {
            // The camera's rows: forward, up, right.
            std::memcpy(forward, view, sizeof(forward));
            std::memcpy(right, view + 6, sizeof(right));
        }
        else
        {
            // No camera to read: 47's own facing, level (he faces -row 0, his right is -row 2).
            forward[0] = -g_noclip.mat[0], forward[1] = 0.f, forward[2] = -g_noclip.mat[2];
            right[0] = -g_noclip.mat[6], right[1] = 0.f, right[2] = -g_noclip.mat[8];
            Flatten(right);
            Flatten(forward);
        }
        float move[3] = {};
        const float f = (KeyDown('W') || KeyDown('Z') ? 1.f : 0.f) - (KeyDown('S') ? 1.f : 0.f);
        const float r = (KeyDown('D') ? 1.f : 0.f) - (KeyDown('A') || KeyDown('Q') ? 1.f : 0.f);
        float u = (KeyDown(VK_SPACE) ? 1.f : 0.f) - (KeyDown(VK_CONTROL) ? 1.f : 0.f);
        float fw = f;
        if (testing)
        {
            const bool rising = GetTickCount() - g_noclipTest.startedAt < 2000;
            u = rising ? g_noclipTest.up / metres : 0.f;
            fw = rising ? 0.f : g_testAhead / metres;
        }
        // At the edge of the level the view stops (FreeCam::ViewHeld): 47 stops too, where
        // the view was still inside, instead of flying on out of sight.
        if (FreeCam::ViewHeld())
            std::memcpy(g_noclip.feet, g_noclip.inside, sizeof(g_noclip.feet));
        else
            std::memcpy(g_noclip.inside, g_noclip.feet, sizeof(g_noclip.feet));
        // A room that shows nothing but the background (FreeCam::BeforeCopy): 47 goes back by
        // as much as the view.
        float back[3];
        if (FreeCam::TakePushBack(back))
            for (int i = 0; i < 3; ++i)
            {
                g_noclip.feet[i] += back[i];
                g_noclip.inside[i] += back[i];
            }
        for (int i = 0; i < 3; ++i)
            move[i] = (forward[i] * fw + right[i] * r) * speed;
        move[1] += u * speed;
        for (int i = 0; i < 3; ++i)
            g_noclip.feet[i] += move[i];
        // He keeps turning with the mouse: his current matrix gives the direction.
        float mat[9], centre[3], size[3];
        Virtual<FnGetCenterSphere>(hitman, VT_GET_CENTER_SPHERE)(hitman, mat, centre, size);
        std::memcpy(g_noclip.mat, mat, sizeof(mat));
        Virtual<FnMoveToMatPos>(hitman, VT_MOVE_TO_MAT_POS)(hitman, mat, g_noclip.feet);
        if (testing && GetTickCount() - g_noclipTest.lastLog >= 250)
        {
            g_noclipTest.lastLog = GetTickCount();
            float after[3];
            Virtual<FnGetCenterSphere>(hitman, VT_GET_CENTER_SPHERE)(hitman, mat, after, size);
            Log::Write("No clip test: feet asked y %.1f, centre before y %.1f, after y %.1f (x %.0f z %.0f)",
                       g_noclip.feet[1], centre[1], after[1], after[0], after[2]);
        }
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

    std::string PlacesFile()
    {
        const std::wstring file = Game::RequiemFolder() + L"\\places.ini";
        const int size = WideCharToMultiByte(CP_ACP, 0, file.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string path(size > 1 ? size - 1 : 0, '\0');
        if (size > 1)
            WideCharToMultiByte(CP_ACP, 0, file.c_str(), -1, path.data(), size, nullptr, nullptr);
        return path;
    }

    // The scene's places into the file (lock held).
    void SavePlaces()
    {
        if (g_placesScene.empty())
            return;
        const std::string file = PlacesFile();
        WritePrivateProfileStringA(g_placesScene.c_str(), nullptr, nullptr, file.c_str()); // the old list goes
        for (size_t i = 0; i < g_places.size(); ++i)
        {
            char key[16], value[96];
            sprintf_s(key, "place%zu", i + 1);
            sprintf_s(value, "%.1f|%.1f|%.1f|%s", g_places[i].feet[0], g_places[i].feet[1], g_places[i].feet[2],
                      g_places[i].name);
            WritePrivateProfileStringA(g_placesScene.c_str(), key, value, file.c_str());
        }
        char count[16];
        sprintf_s(count, "%d", g_placesCount);
        WritePrivateProfileStringA(g_placesScene.c_str(), "named", count, file.c_str());
    }

    // The scene's places from the file (lock held).
    void LoadPlaces()
    {
        g_places.clear();
        g_placesCount = 0;
        if (g_placesScene.empty())
            return;
        const std::string file = PlacesFile();
        for (int i = 1; i <= 64; ++i)
        {
            char key[16], value[128] = {};
            sprintf_s(key, "place%d", i);
            GetPrivateProfileStringA(g_placesScene.c_str(), key, "", value, sizeof(value), file.c_str());
            Player::Place place{};
            int used = 0;
            if (sscanf_s(value, "%f|%f|%f|%n", &place.feet[0], &place.feet[1], &place.feet[2], &used) != 3 || !used)
                continue;
            if (!std::isfinite(place.feet[0]) || !std::isfinite(place.feet[1]) || !std::isfinite(place.feet[2]))
                continue;
            strncpy_s(place.name, value + used, _TRUNCATE);
            g_places.push_back(place);
        }
        g_placesCount = std::max(int(g_places.size()),
                                 int(GetPrivateProfileIntA(g_placesScene.c_str(), "named", 0, file.c_str())));
        Log::Write("Places of %s: %zu", g_placesScene.c_str(), g_places.size());
    }

    // ZEngineData::GetSceneName, copied out (no C++ object here: __try).
    bool CopySceneName(uint8_t* engine, char* copy, size_t size)
    {
        using FnName = const char*(__thiscall*)(void*);
        __try
        {
            void* const* table = *reinterpret_cast<void* const* const*>(engine);
            const char* name = reinterpret_cast<FnName>(table[g_sceneNameSlot / 4])(engine);
            for (size_t i = 0; name && i + 1 < size && name[i]; ++i)
                copy[i] = name[i];
            return copy[0] != 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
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
    g.giveSome = reinterpret_cast<FnCheat>(EntryValue(init, LENGTH, "Give some"));
    Log::Write("Player options: god mode %p, invisible %p, infinite clip %p, give all %p, complete %p, beam %p",
               static_cast<void*>(g.godMode), static_cast<void*>(g.invisible), static_cast<void*>(g.infClip),
               reinterpret_cast<void*>(g.giveAll), reinterpret_cast<void*>(g.completeLevel),
               reinterpret_cast<void*>(g.beamHere));
    // The scene's name: the code that looks for "*Hideout*" in it asks the engine data first
    // (call [edx+GetSceneName] / mov edx, "*Hideout*").
    static constexpr uint8_t HIDEOUT[] = {'*', 'H', 'i', 'd', 'e', 'o', 'u', 't', '*', 0};
    if (const uint8_t* text = Pattern::FindBytes(image, HIDEOUT))
    {
        const uint32_t address = uint32_t(uintptr_t(text));
        const uint8_t load[] = {0xBA, uint8_t(address), uint8_t(address >> 8), uint8_t(address >> 16),
                                uint8_t(address >> 24)};
        const uint8_t* mov = Pattern::FindBytes(image, load);
        if (mov && mov - image.start >= 3 && mov[-3] == 0xFF && mov[-2] == 0x52 && mov[-1] % 4 == 0)
            g_sceneNameSlot = mov[-1];
    }
    if (!g_sceneNameSlot)
        Log::Write("Player: no scene name: remembered places are kept for the mission only");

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
    if (!CanBeMoved(hitman))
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
    Keep(g.godMode, s.godMode || g_fallGuard, g_wroteGod, int32_t(1));
    Keep(g.invisible, s.invisible, g_wroteInvisible, int32_t(1));
    Keep(g.infClip, s.infiniteClip, g_wroteClip, int32_t(1));
    if (uint8_t* engine = EngineData(); engine && g.infAmmoOffset)
        Keep(reinterpret_cast<bool*>(engine + g.infAmmoOffset), s.infiniteAmmo, g_wroteAmmo, true);

    // Photo mode: the game almost stopped while the free camera flies (the camera keeps its
    // own clock). The time multiplier is applied once by the engine, so only on a change.
    static bool frozen = false;
    const bool freeze = ((s.freeCam && (Photo::Active() ? Photo::Frozen() : s.freeCamFreeze)) || Studio::Shooting()) &&
                        InMission();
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
        if (s.hideHud || Studio::Shooting())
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
        if (g_placesOwner != HitmanObject())
        {
            g_placesOwner = HitmanObject();
            g_placesScene = g_placesOwner ? Player::SceneName() : std::string();
            LoadPlaces();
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

const unsigned char* Player::GiveSomeCode()
{
    return reinterpret_cast<const unsigned char*>(g.giveSome);
}

unsigned char* Player::SystemInterface()
{
    return SysInterface();
}

std::string Player::SceneName()
{
    uint8_t* engine = EngineData();
    if (!engine || !g_sceneNameSlot)
        return {};
    char copy[260] = {};
    if (!CopySceneName(engine, copy, sizeof(copy)))
        return {};
    // "...\Scenes\M01\M01_main.gms" -> "M01\M01_main.gms": the same on every PC.
    std::string scene = copy, lower = copy;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return char(tolower(c)); });
    if (const size_t at = lower.rfind("scenes\\"); at != std::string::npos)
        scene = scene.substr(at + 7);
    return scene;
}

std::vector<Player::Place> Player::Places()
{
    std::lock_guard lock(g_placesLock);
    if (g_placesOwner != HitmanObject())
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
        return false; // the next frame loads the scene's places first
    Place place{};
    sprintf_s(place.name, "Place %d", ++g_placesCount);
    place.feet[0] = centre[0];
    place.feet[1] = centre[1] - half;
    place.feet[2] = centre[2];
    g_places.push_back(place);
    SavePlaces();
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
    {
        g_places.erase(g_places.begin() + index);
        SavePlaces();
    }
}
