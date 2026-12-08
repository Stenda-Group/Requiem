#include "Movement.h"
#include "Log.h"
#include "Pattern.h"
#include "Player.h"

#include <MinHook.h>
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace
{
    // ZHM3MovementPrimaryMove fields.
    constexpr uint32_t OWNER = 0x38; // the actor that moves (ZHitman3 for 47)

    constexpr float STEP = 1.0f / 60.0f;  // the frame time the engine was tuned for
    constexpr float BLOCKED_RATIO = 0.2f; // IsMovementBlocked's own threshold

    // IsMovementBlocked (__thiscall): the wanted position, the position after the collisions,
    // the position before (heights ignored: the caller zeroes them).
    using FnBlocked = bool(__fastcall*)(void* self, void* edx, const float* wanted, const float* actual,
                                        const float* old);
    FnBlocked o_Blocked = nullptr;
    // The movement's frame time: its own if set, else the engine's (ZHM3Movement::FrameDelta).
    using FnDelta = float(__fastcall*)(void* self, void* edx);
    FnDelta g_Delta = nullptr;
    int g_freed = 0;        // blocked steps let through since the last report
    DWORD g_lastReport = 0;

    bool IsHitman(void* self)
    {
        void* owner = *reinterpret_cast<void**>(static_cast<uint8_t*>(self) + OWNER);
        return owner && owner == Player::HitmanObject();
    }

    float Flat(const float* a, const float* b)
    {
        const float x = b[0] - a[0], z = b[2] - a[2];
        return std::sqrt(x * x + z * z);
    }

    // The engine cancels 47's step when the collisions let him cover less than a fifth of
    // it. Part of what they take is the same whatever the step's length, so the shorter
    // the frame, the smaller that fifth: at 180 fps, sliding along a door leaf gives 0.193
    // where 60 fps gives 0.2, and 47 is put back every frame, for good. Below 1/60 s the
    // threshold follows the frame, never below 0.18 (nine tenths of it): a wall met head-on
    // (almost nothing covered) still stops him; a slide no longer does. Lower (half of it, as it
    // first was) let through steps the collisions had pushed back hard: at the edge of an
    // elevator's hatch or a window sill they took 47 off the floor, and he fell through the map.
    bool __fastcall h_Blocked(void* self, void* edx, const float* wanted, const float* actual, const float* old)
    {
        const bool blocked = o_Blocked(self, edx, wanted, actual, old);
        if (!blocked || !g_Delta || !IsHitman(self))
            return blocked;
        const float dt = g_Delta(self, nullptr);
        if (!(dt > 0.0f && dt < STEP))
            return blocked;
        const float want = Flat(old, wanted);
        if (want <= 1e-4f)
            return blocked;
        const float threshold = BLOCKED_RATIO * (std::max)(0.9f, dt / STEP);
        if (Flat(old, actual) < threshold * want)
            return true;
        ++g_freed;
        const DWORD now = GetTickCount();
        if (now - g_lastReport >= 10000)
        {
            Log::Write("Movement: %d step(s) of 47 kept that the engine cancels above 60 fps (ratio %.3f, threshold %.3f)",
                       g_freed, Flat(old, actual) / want, threshold);
            g_freed = 0;
            g_lastReport = now;
        }
        return false;
    }

    // ZPlayer::EnableCollision (__thiscall), whose two fields are read from its own code:
    // dec dword [ecx+count] / jnz +7 / mov byte [ecx+enabled], 1 / ret. Its pair,
    // DisableCollision, adds a lock and turns the collisions off. The game's version takes a
    // lock off whatever the count: climbing through a window turns them back on at the end
    // even when it never turned them off (it only does so if they were on). The count then
    // stands at -1; the next climb (an elevator's hatch, a wall) takes it to 0 and back to -1,
    // never through 0 again: the collisions stay off for good, and once he walks 47 falls
    // through the floor. Here an unlock with no lock left keeps the count at 0 and the
    // collisions on, which is what the count means.
    using FnEnable = void(__fastcall*)(void* self, void* edx);
    FnEnable o_Enable = nullptr;
    uint32_t g_lockCount = 0, g_enabledFlag = 0; // offsets in ZPlayer
    int g_unmatched = 0;

    void __fastcall h_Enable(void* self, void* edx)
    {
        auto* p = static_cast<uint8_t*>(self);
        int32_t& count = *reinterpret_cast<int32_t*>(p + g_lockCount);
        if (count > 0)
            return o_Enable(self, edx);
        if (g_unmatched++ < 20)
            Log::Write("Collision: one unlock too many on %s (lock count %d): kept at 0, collisions on",
                       self == Player::HitmanObject() ? "47" : "an actor", count);
        count = 0;
        p[g_enabledFlag] = 1;
    }

    bool Hook(const uint8_t* target, void* detour, void** original, const char* name)
    {
        MH_STATUS s = MH_CreateHook(const_cast<uint8_t*>(target), detour, original);
        if (s == MH_OK)
            s = MH_EnableHook(const_cast<uint8_t*>(target));
        Log::Write("Hook %-34s %s (%s)", name, s == MH_OK ? "installed" : "FAILED", MH_StatusToString(s));
        return s == MH_OK;
    }
}

bool Movement::Install()
{
    const Pattern::Region image = Pattern::GameImage();
    // Move, for the call to FrameDelta it starts with: sub esp, 28h / push ebx, ebp, esi / mov esi, ecx / push edi / mov [esi+58h], 0 /
    // call FrameDelta / fmul [60.0] / mov eax, [esi+m_eMode] / add eax, -3 / cmp eax, 10
    const uint8_t* move = Pattern::Find(image,
        "83 EC 28 53 55 56 8B F1 57 C7 46 58 00 00 00 00 E8 ?? ?? ?? ?? D8 0D ?? ?? ?? ?? 8B 86 30 0E 00 00 "
        "83 C0 FD 83 F8 0A",
        "ZHM3MovementPrimaryMove::Move");
    // IsMovementBlocked: sub esp, 24h / mov eax, [esp+30h] (old) / mov edx, [eax+8] / push esi /
    // mov esi, ecx / mov ecx, [eax] / lea eax, [esp+1Ch] / mov [esp+1Ch], ecx / mov [esp+24h], edx
    const uint8_t* blocked = Pattern::Find(image,
        "83 EC 24 8B 44 24 30 8B 50 08 56 8B F1 8B 08 8D 44 24 1C 89 4C 24 1C 89 54 24 24",
        "ZHM3MovementPrimaryMove::IsMovementBlocked");
    if (!move || !blocked)
        return false;
    g_Delta = reinterpret_cast<FnDelta>(const_cast<uint8_t*>(Pattern::RelativeTarget(move + 16)));
    // ZPlayer::EnableCollision: dec dword [ecx+count] / jnz +7 / mov byte [ecx+enabled], 1 / ret
    if (const uint8_t* enable = Pattern::Find(image, "FF 89 ?? ?? 00 00 75 07 C6 81 ?? ?? 00 00 01 C3",
                                              "ZPlayer::EnableCollision"))
    {
        g_lockCount = *reinterpret_cast<const uint32_t*>(enable + 2);
        g_enabledFlag = *reinterpret_cast<const uint32_t*>(enable + 10);
        Hook(enable, reinterpret_cast<void*>(&h_Enable), reinterpret_cast<void**>(&o_Enable), "ZPlayer::EnableCollision");
    }
    return Hook(blocked, reinterpret_cast<void*>(&h_Blocked), reinterpret_cast<void**>(&o_Blocked),
                "ZHM3MovementPrimaryMove::IsMovementBlocked");
}
