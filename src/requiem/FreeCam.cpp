#include "FreeCam.h"
#include "Input.h"
#include "Log.h"
#include "Overlay.h"
#include "Pattern.h"
#include "Photo.h"
#include "Player.h"
#include "Settings.h"
#include "Studio.h"

#include <windows.h>
#include <MinHook.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace
{
    // ZHM3Camera (ReHitman's layout, checked against this build's code).
    constexpr uint32_t CAMERA_GEOM = 0x24;      // ZBaseConRout::m_pBaseGeom: the camera geometry (ZGEOM)
    constexpr uint32_t MAIN_CAMERA = 0x6978;    // ZHM3GameData::m_pMainCamera (ZHM3CameraClass)
    constexpr uint32_t CAMERA_CONTROL = 0x1A8;  // ZHM3CameraClass::m_pCameraControl (ZHM3Camera)
    // ZGEOM virtual SetRootTM(const float* mat, const float* pos), as the developers' free
    // camera calls it at the end of ZBaseCamera's update.
    constexpr uint32_t VT_SET_ROOT_TM = 0x9C;
    // ZHM3Camera::ActivateCamera / DeactivateCamera (0x5DE600 / 0x5DE620): the sub-cameras
    // (third person, first person, scope…) stop placing the camera. The developers' free
    // camera deactivates it the same way, and activates it again when it ends.
    constexpr uint32_t VT_ACTIVATE = 0xB0;
    constexpr uint32_t VT_DEACTIVATE = 0xB4;
    using FnVoid = void(__thiscall*)(void* self);

    using FnFrameUpdate = void(__thiscall*)(void* self);
    using FnGetRootTM = void(__thiscall*)(void* geom, float* mat, float* pos);
    using FnSetRootTM = void(__thiscall*)(void* geom, const float* mat, const float* pos);

    FnFrameUpdate o_FrameUpdate = nullptr;
    FnGetRootTM g_getRootTM = nullptr; // ZGEOM::GetRootTM
    bool g_available = false;

    constexpr float DEGREES = 3.14159265f / 180.f;
    constexpr float PITCH_LIMIT = 89.f * DEGREES;

    struct Flight
    {
        bool flying = false;
        void* camera = nullptr;
        float pos[3]{};
        float yaw = 0.f, pitch = 0.f;
        LARGE_INTEGER last{};
        bool logged = false;
    } g_flight;

    // The view kept inside the level (ViewHeld): ZCAMERA::FindCurrentRoom(rooms, count)
    // receives the rooms that hold the camera; with none it keeps its last room and the game
    // draws nothing. ZCAMERA's room at +0x15C (ReHitman's layout, checked in this function).
    constexpr uint32_t CAMERA_ROOM = 0x15C;
    using FnFindRoom = void(__fastcall*)(void* camera, void* edx, void** rooms, unsigned count);
    FnFindRoom o_FindRoom = nullptr;
    volatile bool g_noclipView = false;
    struct Inside
    {
        void* camera = nullptr; // the camera geometry it was measured on
        void* room = nullptr;
        float pos[3]{};
        bool held = false;
    } g_inside;

    // The white screen inside a room (BeforeCopy).
    struct Probe
    {
        bool pending = false;      // h_FindRoom placed the camera this frame, while flying
        void* camera = nullptr;    // where it placed it
        float pos[3]{};
        bool goodValid = false;    // the last frame that showed something
        void* goodCamera = nullptr;
        float goodPos[3]{};
        bool pushPending = false;  // the no clip has to move 47 back
        float push[3]{};
        IDirect3DSurface9* source = nullptr; // the scene the game copies (compared, not held)
        D3DCOLOR clear = 0;        // the colour that scene is cleared with
        bool clearKnown = false;
        IDirect3DSurface9* sample = nullptr;   // the scene in a few pixels ("small" is a macro of rpcndr.h)
        IDirect3DSurface9* readback = nullptr; // the same, readable
        IDirect3DTexture9* goodTexture = nullptr;
        IDirect3DSurface9* goodFrame = nullptr; // the last good frame, as the game drew it
        bool goodFrameValid = false;
        UINT width = 0, height = 0;
        D3DFORMAT format = D3DFMT_UNKNOWN;
        unsigned long long frame = ~0ull;
        DWORD logged = 0;
    } g_probe;
    constexpr UINT PROBE_W = 64, PROBE_H = 36;
    constexpr int PROBE_TOLERANCE = 6;      // per channel, out of 255
    constexpr unsigned PROBE_PERCENT = 90;  // of the samples at the background colour: white

    template <class T> void Free(T*& p)
    {
        if (p)
            p->Release();
        p = nullptr;
    }

    void ProbeForget()
    {
        g_probe.pending = false;
        g_probe.goodValid = false;
        g_probe.goodFrameValid = false;
        g_probe.pushPending = false;
    }

    volatile LONG g_bring = 0;
    std::mutex g_lookLock;
    bool g_lookPending = false;
    float g_lookTarget[3]{};
    float g_lookSide[2]{};
    bool g_lookHasSide = false;

    bool KeyDown(int vk)
    {
        DWORD process = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &process);
        return process == GetCurrentProcessId() && (GetAsyncKeyState(vk) & 0x8000) != 0;
    }

    float Determinant(const float m[9])
    {
        return m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) +
               m[2] * (m[3] * m[7] - m[4] * m[6]);
    }

    // The camera's matrix from its two angles. Measured in game: the camera looks along
    // row 0, row 1 is its up and row 2 its right (= up x forward, Y-up, left-handed).
    void Matrix(float yaw, float pitch, float m[9])
    {
        const float f[3] = {std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
        const float r[3] = {std::cos(yaw), 0.f, -std::sin(yaw)};                 // world up x forward
        const float u[3] = {f[1] * r[2] - f[2] * r[1], f[2] * r[0] - f[0] * r[2], f[0] * r[1] - f[1] * r[0]}; // forward x right
        std::memcpy(m, f, sizeof(f));
        std::memcpy(m + 3, u, sizeof(u));
        std::memcpy(m + 6, r, sizeof(r));
    }

    // The ZHM3Camera that draws the game: the main camera's controller. Read under __try:
    // between two levels the main camera may already be gone.
    bool IsMain(void* camera)
    {
        __try
        {
            uint8_t* data = Player::InMission() ? Player::GameData() : nullptr; // torn down after the mission
            if (!data)
                return false;
            uint8_t* main = *reinterpret_cast<uint8_t**>(data + MAIN_CAMERA);
            return main && *reinterpret_cast<void**>(main + CAMERA_CONTROL) == camera;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    void Start(void* camera, void* geom)
    {
        float m[9], p[3];
        g_getRootTM(geom, m, p);
        std::memcpy(g_flight.pos, p, sizeof(p));
        g_flight.yaw = std::atan2(m[0], m[2]);
        g_flight.pitch = std::asin(std::clamp(m[1], -1.f, 1.f));
        g_flight.camera = camera;
        g_flight.flying = true;
        reinterpret_cast<FnVoid>((*reinterpret_cast<void***>(camera))[VT_DEACTIVATE / 4])(camera);
        QueryPerformanceCounter(&g_flight.last);
        Input::SetLook(true);
        if (!g_flight.logged)
        {
            g_flight.logged = true;
            Log::Write("Free camera from (%.0f, %.0f, %.0f); rows (%.2f %.2f %.2f) (%.2f %.2f %.2f) (%.2f %.2f %.2f), "
                       "det %.2f",
                       p[0], p[1], p[2], m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], Determinant(m));
        }
        else
            Log::Write("Free camera from (%.0f, %.0f, %.0f)", p[0], p[1], p[2]);
    }

    void Fly(void* camera)
    {
        void* geom = *reinterpret_cast<void**>(static_cast<uint8_t*>(camera) + CAMERA_GEOM);
        if (!geom)
            return;
        if (!g_flight.flying || g_flight.camera != camera)
            Start(camera, geom);
        {
            std::lock_guard lock(g_lookLock);
            if (g_lookPending)
            {
                g_lookPending = false;
                // From where the camera is, a few metres from the target and a little above it,
                // turned towards it.
                // In front of an actor: the place he looks at is nearly always open, while the
                // line from the old camera may cross a wall (the view then shows the void).
                float d[3] = {g_lookTarget[0] - g_flight.pos[0], 0.f, g_lookTarget[2] - g_flight.pos[2]};
                if (g_lookHasSide)
                    d[0] = -g_lookSide[0], d[2] = -g_lookSide[1];
                float flat = std::sqrt(d[0] * d[0] + d[2] * d[2]);
                if (flat < 1.f)
                    d[0] = 0.f, d[2] = 1.f, flat = 1.f;
                const float back = g_lookHasSide ? 250.f : 350.f;
                g_flight.pos[0] = g_lookTarget[0] - d[0] / flat * back;
                g_flight.pos[1] = g_lookTarget[1] + 120.f;
                g_flight.pos[2] = g_lookTarget[2] - d[2] / flat * back;
                const float to[3] = {g_lookTarget[0] - g_flight.pos[0], g_lookTarget[1] - g_flight.pos[1],
                                     g_lookTarget[2] - g_flight.pos[2]};
                g_flight.yaw = std::atan2(to[0], to[2]);
                g_flight.pitch = std::atan2(to[1], std::sqrt(to[0] * to[0] + to[2] * to[2]));
                Log::Write("Free camera: looking at (%.0f, %.0f, %.0f) from (%.0f, %.0f, %.0f), yaw %.0f, pitch %.0f",
                           g_lookTarget[0], g_lookTarget[1], g_lookTarget[2], g_flight.pos[0], g_flight.pos[1],
                           g_flight.pos[2], g_flight.yaw / DEGREES, g_flight.pitch / DEGREES);
            }
        }

        LARGE_INTEGER now, frequency;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&frequency);
        const float dt = std::clamp(static_cast<float>(now.QuadPart - g_flight.last.QuadPart) / frequency.QuadPart,
                                    0.f, 0.1f);
        g_flight.last = now;

        Settings& s = Config::Get();
        float dx = 0.f, dy = 0.f, wheel = 0.f;
        Input::TakeLook(dx, dy, wheel);
        const bool steer = !Overlay::IsOpen() && !Overlay::CapturingKey();
        if (steer)
        {
            const float step = s.freeCamSensitivity * DEGREES;
            g_flight.yaw += dx * step;
            g_flight.pitch = std::clamp(g_flight.pitch - dy * step, -PITCH_LIMIT, PITCH_LIMIT);
            if (wheel != 0.f && Photo::Active())
                Photo::ZoomBy(wheel);
            else if (wheel != 0.f)
                s.freeCamSpeed = std::clamp(s.freeCamSpeed * std::pow(1.25f, wheel), 25.f, 20000.f);
        }

        float m[9];
        Matrix(g_flight.yaw, g_flight.pitch, m);
        float level[9];
        std::memcpy(level, m, sizeof(level)); // moves stay level when the picture is tilted
        if (const float roll = Photo::Roll(); roll != 0.f)
        {
            // Up and right turned around the line of sight.
            const float c = std::cos(roll), sn = std::sin(roll);
            for (int i = 0; i < 3; ++i)
            {
                const float up = level[3 + i], right = level[6 + i];
                m[3 + i] = up * c + right * sn;
                m[6 + i] = right * c - up * sn;
            }
        }
        if (steer)
        {
            float speed = s.freeCamSpeed * dt;
            if (KeyDown(VK_SHIFT))
                speed *= 4.f;
            if (KeyDown(VK_MENU))
                speed *= 0.25f;
            const float f = (KeyDown('W') || KeyDown('Z') ? 1.f : 0.f) - (KeyDown('S') ? 1.f : 0.f);
            const float r = (KeyDown('D') ? 1.f : 0.f) - (KeyDown('A') || KeyDown('Q') ? 1.f : 0.f);
            const float u = (KeyDown(VK_SPACE) ? 1.f : 0.f) - (KeyDown('C') || KeyDown(VK_CONTROL) ? 1.f : 0.f);
            for (int i = 0; i < 3; ++i)
                g_flight.pos[i] += (level[i] * f + level[6 + i] * r) * speed;
            g_flight.pos[1] += u * speed;
        }
        reinterpret_cast<FnSetRootTM>((*reinterpret_cast<void***>(geom))[VT_SET_ROOT_TM / 4])(geom, m,
                                                                                            g_flight.pos);
    }

    // The main camera's geometry (ZCAMERA), or nullptr.
    void* MainGeom()
    {
        __try
        {
            uint8_t* data = Player::InMission() ? Player::GameData() : nullptr; // torn down after the mission
            uint8_t* main = data ? *reinterpret_cast<uint8_t**>(data + MAIN_CAMERA) : nullptr;
            uint8_t* camera = main ? *reinterpret_cast<uint8_t**>(main + CAMERA_CONTROL) : nullptr;
            return camera ? *reinterpret_cast<void**>(camera + CAMERA_GEOM) : nullptr;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    // Called while the frame is prepared, the camera already placed: out of every room, the
    // camera goes back to where it last was inside, in that room, before anything is drawn.
    void __fastcall h_FindRoom(void* camera, void* edx, void** rooms, unsigned count)
    {
        const bool flying = g_noclipView || (g_flight.flying && Config::Get().freeCam);
        if (!flying || !g_getRootTM || camera != MainGeom())
        {
            if (camera == MainGeom())
            {
                g_inside.camera = nullptr;
                g_inside.held = false;
                ProbeForget();
            }
            o_FindRoom(camera, edx, rooms, count);
            return;
        }
        float m[9], p[3];
        g_getRootTM(camera, m, p);
        g_probe.pending = true;
        g_probe.camera = camera;
        std::memcpy(g_probe.pos, p, sizeof(p));
        if (count || g_inside.camera != camera)
        {
            o_FindRoom(camera, edx, rooms, count);
            if (count)
            {
                g_inside.camera = camera;
                g_inside.room = *reinterpret_cast<void**>(static_cast<uint8_t*>(camera) + CAMERA_ROOM);
                std::memcpy(g_inside.pos, p, sizeof(p));
                g_inside.held = false;
            }
            return;
        }
        reinterpret_cast<FnSetRootTM>((*reinterpret_cast<void***>(camera))[VT_SET_ROOT_TM / 4])(camera, m,
                                                                                              g_inside.pos);
        std::memcpy(g_probe.pos, g_inside.pos, sizeof(g_inside.pos));
        if (g_flight.flying)
            std::memcpy(g_flight.pos, g_inside.pos, sizeof(g_inside.pos));
        void* room = g_inside.room;
        o_FindRoom(camera, edx, &room, 1);
        // Against the edge it is held and let go frame after frame: logged once in a while.
        static DWORD logged = 0;
        if (!g_inside.held && GetTickCount() - logged > 5000)
        {
            logged = GetTickCount();
            Log::Write("View held at the edge of the level (%.0f, %.0f, %.0f)", g_inside.pos[0], g_inside.pos[1],
                       g_inside.pos[2]);
        }
        g_inside.held = true;
    }

    // ZHM3Camera::FrameUpdate: the camera is placed by the game, then by the free camera.
    void __fastcall h_FrameUpdate(void* self, void* /*edx*/)
    {
        o_FrameUpdate(self);
        // A mod's photo (Studio): the camera stands in front of the person photographed. As for
        // the free camera, the game's controller is switched off meanwhile, or it puts the camera
        // back behind 47; switched on again once the photos are taken (unless the free camera
        // flies it).
        static void* studioCamera = nullptr;
        float studioMat[9], studioPos[3];
        if (Studio::Pose(studioMat, studioPos) && IsMain(self))
        {
            __try
            {
                const bool flown = g_flight.flying && g_flight.camera == self;
                if (studioCamera != self && !flown)
                {
                    reinterpret_cast<FnVoid>((*reinterpret_cast<void***>(self))[VT_DEACTIVATE / 4])(self);
                    studioCamera = self;
                }
                void* geom = *reinterpret_cast<void**>(static_cast<uint8_t*>(self) + CAMERA_GEOM);
                if (geom)
                    reinterpret_cast<FnSetRootTM>((*reinterpret_cast<void***>(geom))[VT_SET_ROOT_TM / 4])(geom, studioMat,
                                                                                                        studioPos);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
            return;
        }
        if (studioCamera && !Studio::Shooting())
        {
            void* camera = studioCamera;
            studioCamera = nullptr;
            if (IsMain(camera) && !(g_flight.flying && g_flight.camera == camera))
            {
                __try
                {
                    reinterpret_cast<FnVoid>((*reinterpret_cast<void***>(camera))[VT_ACTIVATE / 4])(camera);
                }
                __except (EXCEPTION_EXECUTE_HANDLER)
                {
                }
            }
        }
        if (!Config::Get().freeCam || !g_getRootTM || !IsMain(self))
            return;
        __try
        {
            Fly(self);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            Config::Get().freeCam = false;
            g_flight.flying = false;
            Log::Write("Free camera: exception, turned off");
        }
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

bool FreeCam::Install()
{
    const Pattern::Region image = Pattern::GameImage();
    // ZHM3Camera::FrameUpdate: push esi / mov esi, ecx / call ZBaseCamera::FrameUpdate /
    // fld [esi+148h] (m_fExitTimer) / fcomp [-1.0]
    const uint8_t* update = Pattern::Find(image, "56 8B F1 E8 ?? ?? ?? ?? D9 86 48 01 00 00 D8 1D",
                                          "ZHM3Camera::FrameUpdate");
    // In ZBaseCamera's free camera: lea ecx, [esp+20h] / push ecx / mov ecx, [esi+24h] /
    // lea edx, [esp+30h] / push edx / call ZGEOM::GetRootTM
    const uint8_t* get = Pattern::Find(image, "8D 4C 24 20 51 8B 4E 24 8D 54 24 30 52 E8", "ZGEOM::GetRootTM call");
    if (!update || !get)
        return false;
    g_getRootTM = reinterpret_cast<FnGetRootTM>(const_cast<uint8_t*>(Pattern::RelativeTarget(get + 13)));
    g_available = Hook(update, reinterpret_cast<void*>(&h_FrameUpdate), reinterpret_cast<void**>(&o_FrameUpdate),
                       "ZHM3Camera::FrameUpdate");
    // ZCAMERA::FindCurrentRoom: push esi / mov esi, [esp+0Ch] (count) / cmp esi, 1 / push edi /
    // mov edi, ecx / jne / mov eax, [esp+0Ch] / mov ecx, [eax] / mov [edi+15Ch], ecx
    if (const uint8_t* find = Pattern::Find(image, "56 8B 74 24 0C 83 FE 01 57 8B F9 75 11 8B 44 24 0C 8B 08 89 8F 5C 01 00 00",
                                            "ZCAMERA::FindCurrentRoom"))
        Hook(find, reinterpret_cast<void*>(&h_FindRoom), reinterpret_cast<void**>(&o_FindRoom),
             "ZCAMERA::FindCurrentRoom");
    return g_available;
}

void FreeCam::SetNoclipView(bool flying)
{
    g_noclipView = flying;
}

bool FreeCam::ViewHeld()
{
    return g_inside.held;
}

void FreeCam::OnClear(IDirect3DDevice9* device, DWORD rects, DWORD flags, D3DCOLOR colour)
{
    if (rects || !(flags & D3DCLEAR_TARGET) || !g_probe.source)
        return;
    IDirect3DSurface9* target = nullptr;
    if (FAILED(device->GetRenderTarget(0, &target)) || !target)
        return;
    const bool scene = target == g_probe.source;
    target->Release();
    if (!scene || (g_probe.clearKnown && g_probe.clear == colour))
        return;
    g_probe.clear = colour;
    g_probe.clearKnown = true;
    Log::Write("Free camera: the scene is cleared with %u, %u, %u", (colour >> 16) & 0xFF, (colour >> 8) & 0xFF,
               colour & 0xFF);
}

void FreeCam::BeforeCopy(IDirect3DDevice9* device, IDirect3DSurface9* source, unsigned long long frame,
                         const Fxaa::Originals& originals)
{
    if (!g_probe.pending || frame == g_probe.frame || !source)
        return;
    g_probe.pending = false;
    g_probe.frame = frame; // the first copy of the frame only
    IDirect3DSurface9* backBuffer = nullptr;
    D3DSURFACE_DESC screen{}, desc{};
    if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer)))
        return;
    const bool ok = SUCCEEDED(backBuffer->GetDesc(&screen)) && SUCCEEDED(source->GetDesc(&desc));
    backBuffer->Release();
    if (!ok || desc.Width != screen.Width || desc.Height != screen.Height || !(desc.Usage & D3DUSAGE_RENDERTARGET) ||
        desc.MultiSampleType != D3DMULTISAMPLE_NONE ||
        (desc.Format != D3DFMT_X8R8G8B8 && desc.Format != D3DFMT_A8R8G8B8))
        return;
    g_probe.source = source;
    if (!g_probe.clearKnown)
        return;
    if (g_probe.width != desc.Width || g_probe.height != desc.Height || g_probe.format != desc.Format)
    {
        FreeCam::BeforeReset();
        g_probe.source = source;
        g_probe.width = desc.Width;
        g_probe.height = desc.Height;
        g_probe.format = desc.Format;
    }
    if (!g_probe.sample &&
        (FAILED(device->CreateRenderTarget(PROBE_W, PROBE_H, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE,
                                           &g_probe.sample, nullptr)) ||
         FAILED(device->CreateOffscreenPlainSurface(PROBE_W, PROBE_H, desc.Format, D3DPOOL_SYSTEMMEM,
                                                    &g_probe.readback, nullptr)) ||
         FAILED(device->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, desc.Format, D3DPOOL_DEFAULT,
                                      &g_probe.goodTexture, nullptr)) ||
         FAILED(g_probe.goodTexture->GetSurfaceLevel(0, &g_probe.goodFrame))))
    {
        FreeCam::BeforeReset();
        g_probe.source = source;
        return; // tried again at the next frame
    }
    if (FAILED(originals.StretchRect(device, source, nullptr, g_probe.sample, nullptr, D3DTEXF_POINT)) ||
        FAILED(device->GetRenderTargetData(g_probe.sample, g_probe.readback)))
        return;
    D3DLOCKED_RECT locked{};
    if (FAILED(g_probe.readback->LockRect(&locked, nullptr, D3DLOCK_READONLY)))
        return;
    unsigned background = 0;
    const int cr = (g_probe.clear >> 16) & 0xFF, cg = (g_probe.clear >> 8) & 0xFF, cb = g_probe.clear & 0xFF;
    for (UINT y = 0; y < PROBE_H; ++y)
    {
        const uint32_t* row =
            reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(locked.pBits) + y * locked.Pitch);
        for (UINT x = 0; x < PROBE_W; ++x)
        {
            const uint32_t c = row[x];
            if (std::abs(int((c >> 16) & 0xFF) - cr) <= PROBE_TOLERANCE &&
                std::abs(int((c >> 8) & 0xFF) - cg) <= PROBE_TOLERANCE &&
                std::abs(int(c & 0xFF) - cb) <= PROBE_TOLERANCE)
                ++background;
        }
    }
    g_probe.readback->UnlockRect();
    const bool white = background * 100 >= PROBE_W * PROBE_H * PROBE_PERCENT;
    if (!white)
    {
        g_probe.goodValid = true;
        g_probe.goodCamera = g_probe.camera;
        std::memcpy(g_probe.goodPos, g_probe.pos, sizeof(g_probe.pos));
        g_probe.goodFrameValid =
            SUCCEEDED(originals.StretchRect(device, source, nullptr, g_probe.goodFrame, nullptr, D3DTEXF_NONE));
        return;
    }
    // Nothing to see from here: the last good frame is shown, and the view goes back there.
    if (g_probe.goodFrameValid)
        originals.StretchRect(device, g_probe.goodFrame, nullptr, source, nullptr, D3DTEXF_NONE);
    if (g_probe.goodValid && g_probe.goodCamera == g_probe.camera)
    {
        float delta[3];
        for (int i = 0; i < 3; ++i)
            delta[i] = g_probe.goodPos[i] - g_probe.pos[i];
        if (g_flight.flying)
            std::memcpy(g_flight.pos, g_probe.goodPos, sizeof(g_probe.goodPos));
        else
        {
            std::memcpy(g_probe.push, delta, sizeof(delta));
            g_probe.pushPending = true;
        }
    }
    if (GetTickCount() - g_probe.logged > 5000)
    {
        g_probe.logged = GetTickCount();
        Log::Write("Free camera: nothing but the background at (%.0f, %.0f, %.0f) (%u%%), back to the last good view",
                   g_probe.pos[0], g_probe.pos[1], g_probe.pos[2], background * 100 / (PROBE_W * PROBE_H));
    }
}

void FreeCam::BeforeReset()
{
    Free(g_probe.sample);
    Free(g_probe.readback);
    Free(g_probe.goodFrame);
    Free(g_probe.goodTexture);
    g_probe.goodFrameValid = false;
    g_probe.source = nullptr;
    g_probe.width = 0;
}

bool FreeCam::TakePushBack(float delta[3])
{
    if (!g_probe.pushPending)
        return false;
    g_probe.pushPending = false;
    std::memcpy(delta, g_probe.push, sizeof(g_probe.push));
    return true;
}

bool FreeCam::Available()
{
    return g_available;
}

bool FreeCam::Active()
{
    return g_available && Config::Get().freeCam;
}

void FreeCam::Frame()
{
    Settings& s = Config::Get();
    if (s.freeCam && (!g_available || !Player::InMission()))
    {
        s.freeCam = false;
        Log::Write("Free camera off: %s", g_available ? "no mission" : "unavailable");
    }
    if (!s.freeCam && g_flight.flying)
    {
        g_flight.flying = false;
        // The game's camera takes over again, if it is still the one of this mission.
        bool restored = false;
        if (Player::InMission() && IsMain(g_flight.camera))
        {
            __try
            {
                reinterpret_cast<FnVoid>((*reinterpret_cast<void***>(g_flight.camera))[VT_ACTIVATE / 4])(
                    g_flight.camera);
                restored = true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
        }
        Log::Write("Free camera off%s", restored ? "" : " (the game's camera was not there any more)");
    }
    Input::SetLook(s.freeCam);

    // P: the game stands still or goes on (photo mode).
    static bool wasDown = false;
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    const bool down = g_flight.flying && !Overlay::IsOpen() && !Overlay::CapturingKey() &&
                      process == GetCurrentProcessId() && (GetAsyncKeyState('P') & 0x8000) != 0;
    if (down && !wasDown)
    {
        bool frozen;
        if (Photo::Active())
            Photo::SetFrozen(frozen = !Photo::Frozen());
        else
            frozen = s.freeCamFreeze = !s.freeCamFreeze;
        Overlay::Notify(frozen ? "Game frozen" : "Game running");
        Log::Write("Free camera: game %s", frozen ? "frozen" : "running");
    }
    wasDown = down;

    if (InterlockedExchange(&g_bring, 0) && g_flight.flying)
    {
        // His eyes where the camera is: the feet 1.6 m lower.
        const float feet[3] = {g_flight.pos[0], g_flight.pos[1] - 160.f, g_flight.pos[2]};
        if (Player::MoveHitman(feet))
            Log::Write("47 brought to the camera (%.0f, %.0f, %.0f)", feet[0], feet[1], feet[2]);
    }
}

void FreeCam::BringHitman()
{
    InterlockedExchange(&g_bring, 1);
}

bool FreeCam::View(float mat[9], float pos[3])
{
    if (!g_getRootTM || !Player::InMission())
        return false;
    __try
    {
        uint8_t* data = Player::GameData();
        uint8_t* main = data ? *reinterpret_cast<uint8_t**>(data + MAIN_CAMERA) : nullptr;
        void* camera = main ? *reinterpret_cast<void**>(main + CAMERA_CONTROL) : nullptr;
        void* geom = camera ? *reinterpret_cast<void**>(static_cast<uint8_t*>(camera) + CAMERA_GEOM) : nullptr;
        if (!geom)
            return false;
        g_getRootTM(geom, mat, pos);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

void FreeCam::LookAt(const float target[3], const float* side)
{
    {
        std::lock_guard lock(g_lookLock);
        std::memcpy(g_lookTarget, target, sizeof(g_lookTarget));
        g_lookHasSide = side != nullptr;
        if (side)
            g_lookSide[0] = side[0], g_lookSide[1] = side[1];
        g_lookPending = true;
    }
    if (g_available && Player::InMission())
        Config::Get().freeCam = true;
}

bool FreeCam::RootTM(const void* geom, float mat[9], float pos[3])
{
    if (!g_getRootTM || !geom)
        return false;
    __try
    {
        g_getRootTM(const_cast<void*>(geom), mat, pos);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
