#include "Instinct.h"
#include "Actors.h"
#include "Display.h"
#include "Gamepad.h"
#include "Input.h"
#include "Log.h"
#include "Overlay.h"
#include "Pattern.h"
#include "Player.h"
#include "Render.h"
#include "Settings.h"
#include "Sound.h"
#include "Textures.h"

#include <MinHook.h>
#include <d3dcompiler.h>
#include <windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

namespace
{
    // ---------------------------------------------------------------- the engine's objects

    // ZRenderObjectInstance: m_pBaseGeom (+0x8), the geometry the mesh belongs to.
    constexpr uint32_t INSTANCE_GEOM = 0x8;
    constexpr uint32_t GEOM_PARENT = 0x50; // ZBaseGeom::m_pParent
    // An actor's meshes hang right under his group (depth 1); what he holds a little deeper.
    constexpr int MAX_DEPTH = 4;
    // The mesh classes an actor is made of, and the slot of Draw(ZRenderContext*) in their table.
    const char* const CLASSES[] = {
        "ZRenderObjectInstanceStandardMeshWeightedD3D", // his body and clothes, on his bones
        "ZRenderObjectInstanceStandardMeshRigidD3D",    // what hangs on a bone
        "ZRenderObjectInstanceStandardMeshD3D",
    };
    constexpr int CLASS_COUNT = int(sizeof(CLASSES) / sizeof(CLASSES[0]));
    constexpr int SLOT_DRAW = 1;

    // ZVolumeList, given to ZRenderDraw::CreateRenderEntries: the geometries the camera may
    // draw, in groups (one per visible room, others for what is always drawn).
    constexpr uint32_t LIST_GROUP_COUNT = 0x0;
    constexpr uint32_t LIST_GROUPS = 0x4;        // ZVolumeGroup[0x400] {group, index, count}
    constexpr uint32_t LIST_VOLUMES = 0x3004;    // ZBaseGeomVolume*[0x800]
    constexpr uint32_t LIST_COUNT = 0x5884;
    constexpr uint32_t MAX_GROUPS = 0x400;
    constexpr uint32_t MAX_VOLUMES = 0x800;
    constexpr uint32_t SPACE_MAIN = 0x141;       // ZCameraSpace::m_bIsMain
    // ZBaseGeomVolume, as the engine fills it for an actor in a visible room (measured in M01):
    // his root matrix (GetActorRootTM), a box round his body, and his room's lighting.
    struct Volume
    {
        float root[12];   // 3x3 then position
        float centre[3];  // 92 cm above the feet
        float size[3];    // 92.6 cm each way
        float radius;     // 161.3 cm
        const void* geom; // the actor's own geometry, the one with the bones
        void* environment;
    };
    static_assert(sizeof(Volume) == 0x54, "ZBaseGeomVolume");
    constexpr float BODY_CENTRE = 92.4f, BODY_SIZE = 92.6f, BODY_RADIUS = 161.3f;
    constexpr uint32_t MAX_ADDED = 96;

    // ---------------------------------------------------------------- the look

    constexpr float FADE_IN = 0.15f; // seconds
    constexpr float FADE_OUT = 0.30f;
    // Civilians (and VIPs, who are not targets, and animals), the armed, the targets: the
    // outline's colour, and the value written into the mask's blue.
    constexpr float COLOURS[3][4] = {
        {0.92f, 0.94f, 0.97f, 1.f},
        {1.00f, 0.80f, 0.42f, 1.f},
        {0.92f, 0.10f, 0.10f, 1.f},
    };
    constexpr float FAMILY_CODE[3] = {0.33f, 0.66f, 1.f};
    // 47 himself goes into the mask's alpha only: nothing is drawn over him.
    constexpr int HITMAN = 3;
    constexpr float HITMAN_CODE = 2.f;
    // A mod's own targets, when it chose them (RequiemApi::InstinctTargets).
    bool g_modChose = false;
    std::vector<const void*> g_modTargets;
    std::vector<const void*> g_modEver; // every one the mod listed in this mission, dead ones too

    int Family(const void* actor, int kind)
    {
        if (g_modChose && std::find(g_modTargets.begin(), g_modTargets.end(), actor) != g_modTargets.end())
            return 2;
        switch (Actors::Kind(kind))
        {
        case Actors::Kind::Guard:
        case Actors::Kind::Police:
            return 1;
        case Actors::Kind::Target:
        case Actors::Kind::OptionalTarget:
            return g_modChose ? 0 : 2;
        default:
            return 0;
        }
    }

    // ---------------------------------------------------------------- state

    struct Lit
    {
        const void* group = nullptr; // his meshes hang under it
        const void* base = nullptr;
        int family = 0;
        float mat[9] = {}, pos[3] = {};
    };
    std::vector<Lit> g_lit; // the living actors within range, read once per frame
    std::unordered_map<const void*, void*> g_environments; // each actor's room lighting, last seen
    Volume g_added[MAX_ADDED];

    IDirect3DSurface9* g_scene = nullptr; // compared only: no reference kept
    unsigned long long g_sceneFrame = ~0ull;
    float g_tint = -1.f; // the family code of the mesh being drawn, -1 when none
    float g_strength = 0.f;
    bool g_held = false;
    LARGE_INTEGER g_last{}, g_frequency{};
    // The last time it was turned on or off, and the HD textures' counters then: a frame that
    // runs long right after is written down with what was going on (the "freeze" Julien felt).
    LARGE_INTEGER g_toggled{};
    Textures::Stats g_toggleStats;
    int g_slowReported = 0;

    IDirect3DDevice9* g_device = nullptr;
    IDirect3DPixelShader9* g_flat = nullptr;    // mask: one colour
    IDirect3DPixelShader9* g_cutout = nullptr;  // mask: one colour, the texture's alpha (hair)
    IDirect3DPixelShader9* g_finish = nullptr;  // the full-screen pass
    IDirect3DVertexShader9* g_quad = nullptr;
    IDirect3DTexture9* g_mask = nullptr;
    IDirect3DSurface9* g_maskSurface = nullptr;
    IDirect3DTexture9* g_copy = nullptr;        // the scene, read by the full-screen pass
    IDirect3DSurface9* g_copySurface = nullptr;
    IDirect3DStateBlock9* g_state = nullptr;
    UINT g_width = 0, g_height = 0;
    D3DFORMAT g_format = D3DFMT_UNKNOWN;
    unsigned long long g_maskFrame = ~0ull;
    bool g_failed = false;

    Sound::Clip g_soundIn, g_soundOut;
    Sound::Voice* g_voice = nullptr; // made on the game's thread, never freed (no thread at unload)

    template <typename T>
    void Free(T*& p)
    {
        if (p)
            p->Release();
        p = nullptr;
    }

    // ---------------------------------------------------------------- shaders

    constexpr char FLAT_SHADER[] = R"(
float4 colour : register(c0);
float4 main() : COLOR { return colour; }
)";

    constexpr char CUTOUT_SHADER[] = R"(
float4 colour : register(c0);
sampler2D diffuse : register(s0);
float4 main(float2 uv : TEXCOORD0) : COLOR { return float4(colour.rgb, tex2D(diffuse, uv).a); }
)";

    constexpr char QUAD_SHADER[] = R"(
float4 halfPixel : register(c0); // -1/width, 1/height: D3D9 pixel centres
struct Out { float4 position : POSITION; float2 uv : TEXCOORD0; };
Out main(float3 position : POSITION, float2 uv : TEXCOORD0)
{
    Out o;
    o.position = float4(position.xy + halfPixel.xy, 0, 1);
    o.uv = uv;
    return o;
}
)";

    // The mask: red = hidden by something, green = seen, blue = what the person is, alpha = 47
// (in front of everything: nothing is drawn over him).
    constexpr char FINISH_SHADER[] = R"(
sampler2D scene : register(s0);
sampler2D mask : register(s1);
float4 texel : register(c0);  // 1/width, 1/height, outline width in pixels, strength
float4 civil : register(c1);
float4 armed : register(c2);
float4 target : register(c3);

float3 Colour(float code) { return code > 0.83 ? target.rgb : code > 0.5 ? armed.rgb : civil.rgb; }

float4 main(float2 uv : TEXCOORD0) : COLOR
{
    float s = texel.w;
    float3 c = tex2Dlod(scene, float4(uv, 0, 0)).rgb;
    float4 m = tex2Dlod(mask, float4(uv, 0, 0));
    float lum = dot(c, float3(0.299, 0.587, 0.114));
    float3 grey = lerp(c, lum.xxx * 0.78, 0.92 * s);

    // The outline lies just outside each silhouette: the most coverage around the pixel,
    // less its own.
    float inside = max(m.r, m.g);
    float around = 0;
    float code = m.b;
    [unroll] for (int i = 0; i < 16; i++)
    {
        float a = i * (6.2831853 / 16);
        float r = fmod(i, 2) > 0.5 ? texel.z : texel.z * 0.5;
        float4 n = tex2Dlod(mask, float4(uv + float2(cos(a), sin(a)) * r * texel.xy, 0, 0));
        around = max(around, max(n.r, n.g));
        code = max(code, n.b);
    }
    float edge = saturate(around - inside);
    float3 colour = Colour(code);

    float3 result = grey;
    if (m.a > 0.5)
        return float4(grey, 1);
    if (inside > 0.01)
    {
        if (m.b > 0.83)
            result = lerp(grey, colour * (0.30 + lum * 1.5), 0.85 * s);         // a target: red
        else if (m.g > 0.5)
            result = lerp(grey, grey * 0.88 + colour * 0.12, s);               // seen: lifted
        else
            result = lerp(grey, grey * 0.40 + colour * 0.10, s);               // behind a wall
    }
    result = lerp(result, colour, edge * s);
    return float4(result, 1);
}
)";

    using FnCompile = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR,
                                       UINT, UINT, ID3DBlob**, ID3DBlob**);

    ID3DBlob* Compile(const char* source, const char* profile)
    {
        static FnCompile compile = nullptr;
        if (!compile)
        {
            HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
            compile = dll ? reinterpret_cast<FnCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
            if (!compile)
            {
                Log::Write("Instinct: d3dcompiler_47.dll not found");
                return nullptr;
            }
        }
        ID3DBlob *code = nullptr, *errors = nullptr;
        const HRESULT hr = compile(source, strlen(source), "Instinct", nullptr, nullptr, "main", profile,
                                   D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
        if (FAILED(hr))
            Log::Write("Instinct: %s shader not compiled (0x%08lX) %s", profile, hr,
                       errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
        Free(errors);
        return SUCCEEDED(hr) ? code : nullptr;
    }

    bool PixelShader(IDirect3DDevice9* device, const char* source, const char* profile, IDirect3DPixelShader9** out)
    {
        ID3DBlob* code = Compile(source, profile);
        const bool ok =
            code && SUCCEEDED(device->CreatePixelShader(static_cast<const DWORD*>(code->GetBufferPointer()), out));
        Free(code);
        return ok;
    }

    // Shaders and the mask, made on the device that draws, as large as the scene.
    bool Prepare(IDirect3DDevice9* device)
    {
        if (device != g_device)
        {
            // A new device: what was made on the old one went with it.
            g_flat = g_cutout = g_finish = nullptr;
            g_quad = nullptr;
            g_mask = g_copy = nullptr;
            g_maskSurface = g_copySurface = nullptr;
            g_state = nullptr;
            g_failed = false;
            g_device = device;
        }
        if (g_failed || !g_scene)
            return false;
        if (!g_flat)
        {
            ID3DBlob* vs = Compile(QUAD_SHADER, "vs_3_0");
            const bool ok = PixelShader(device, FLAT_SHADER, "ps_2_0", &g_flat) &&
                            PixelShader(device, CUTOUT_SHADER, "ps_2_0", &g_cutout) &&
                            PixelShader(device, FINISH_SHADER, "ps_3_0", &g_finish) && vs &&
                            SUCCEEDED(device->CreateVertexShader(static_cast<const DWORD*>(vs->GetBufferPointer()), &g_quad));
            Free(vs);
            if (!ok)
            {
                Free(g_flat);
                Free(g_cutout);
                Free(g_finish);
                Free(g_quad);
                g_failed = true;
                return false;
            }
            Log::Write("Instinct ready");
        }
        D3DSURFACE_DESC desc{};
        if (FAILED(g_scene->GetDesc(&desc)))
            return false;
        if (g_mask && (g_width != desc.Width || g_height != desc.Height || g_format != desc.Format))
        {
            Free(g_maskSurface);
            Free(g_mask);
            Free(g_copySurface);
            Free(g_copy);
        }
        if (!g_mask)
        {
            if (FAILED(device->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8,
                                             D3DPOOL_DEFAULT, &g_mask, nullptr)) ||
                FAILED(g_mask->GetSurfaceLevel(0, &g_maskSurface)) ||
                FAILED(device->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, desc.Format,
                                             D3DPOOL_DEFAULT, &g_copy, nullptr)) ||
                FAILED(g_copy->GetSurfaceLevel(0, &g_copySurface)))
            {
                Free(g_maskSurface);
                Free(g_mask);
                Free(g_copySurface);
                Free(g_copy);
                return false;
            }
            g_width = desc.Width;
            g_height = desc.Height;
            g_format = desc.Format;
        }
        if (!g_state && FAILED(device->CreateStateBlock(D3DSBT_ALL, &g_state)))
            return false;
        return true;
    }

    // The mask starts empty in each frame.
    void ClearMask(IDirect3DDevice9* device)
    {
        const unsigned long long frame = Render::Get().frames;
        if (g_maskFrame != frame && g_maskSurface)
        {
            device->ColorFill(g_maskSurface, nullptr, 0);
            g_maskFrame = frame;
        }
    }

    // ---------------------------------------------------------------- the meshes

    const Lit* OwnerOf(void* instance)
    {
        __try
        {
            const uint8_t* geom = *reinterpret_cast<uint8_t* const*>(static_cast<uint8_t*>(instance) + INSTANCE_GEOM);
            for (int depth = 0; geom && depth < MAX_DEPTH; ++depth)
            {
                for (const Lit& l : g_lit)
                    if (l.group == geom)
                        return &l;
                geom = *reinterpret_cast<uint8_t* const*>(geom + GEOM_PARENT);
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        return nullptr;
    }

    bool IntoScene(IDirect3DDevice9* device)
    {
        if (!g_scene || !device)
            return false;
        IDirect3DSurface9* target = nullptr;
        if (FAILED(device->GetRenderTarget(0, &target)) || !target)
            return false;
        target->Release();
        return target == g_scene;
    }

    using FnDraw = void(__fastcall*)(void* self, void* edx, void* context);
    FnDraw o_Draw[CLASS_COUNT] = {};

    template <int I>
    void __fastcall h_Draw(void* self, void* edx, void* context)
    {
        if (g_strength <= 0.f || g_lit.empty() || !IntoScene(Render::Get().device))
            return o_Draw[I](self, edx, context);
        const Lit* owner = OwnerOf(self);
        if (!owner)
            return o_Draw[I](self, edx, context);
        g_tint = owner->family == HITMAN ? HITMAN_CODE : FAMILY_CODE[owner->family];
        o_Draw[I](self, edx, context);
        g_tint = -1.f;
    }

    template <int... I>
    constexpr auto Detours(std::integer_sequence<int, I...>)
    {
        return std::array<void*, sizeof...(I)>{reinterpret_cast<void*>(&h_Draw<I>)...};
    }

    // ---------------------------------------------------------------- the actors out of view

    using FnCreate = uint32_t(__fastcall*)(void* self, void* edx, void** entries, uint32_t max, uint8_t* list,
                                           void* lists, void* observer, float* vObserver, float lodScale);
    FnCreate o_Create = nullptr;
    const void* g_cameraTable = nullptr; // ZRenderEntryCameraD3D's vtable

    // Adds the actors in range the camera does not already draw. One never seen yet is lit as
    // 47 is (without a room's lighting he would be drawn black).
    void AddActors(uint8_t* list)
    {
        uint32_t& count = *reinterpret_cast<uint32_t*>(list + LIST_COUNT);
        uint32_t& groups = *reinterpret_cast<uint32_t*>(list + LIST_GROUP_COUNT);
        auto** volumes = reinterpret_cast<Volume**>(list + LIST_VOLUMES);
        if (count >= MAX_VOLUMES || groups >= MAX_GROUPS)
            return;
        // The lighting of the room each visible actor stands in, kept for when he is not; and
        // those already there are left to the engine.
        static std::vector<const void*> seen;
        seen.clear();
        for (uint32_t i = 0; i < count; ++i)
            if (const Volume* v = volumes[i])
                for (const Lit& l : g_lit)
                    if (v->geom == l.base)
                    {
                        g_environments[l.base] = v->environment;
                        seen.push_back(l.base);
                    }
        void* hitman = nullptr;
        for (const Lit& l : g_lit)
            if (l.family == HITMAN)
            {
                const auto known = g_environments.find(l.base);
                hitman = known != g_environments.end() ? known->second : nullptr;
            }
        uint32_t added = 0;
        for (const Lit& l : g_lit)
        {
            if (l.family == HITMAN || std::find(seen.begin(), seen.end(), l.base) != seen.end())
                continue;
            if (added >= MAX_ADDED || count + added >= MAX_VOLUMES)
                break;
            Volume& v = g_added[added];
            std::memcpy(v.root, l.mat, sizeof(l.mat));
            std::memcpy(v.root + 9, l.pos, sizeof(l.pos));
            v.centre[0] = l.pos[0];
            v.centre[1] = l.pos[1] + BODY_CENTRE;
            v.centre[2] = l.pos[2];
            v.size[0] = v.size[1] = v.size[2] = BODY_SIZE;
            v.radius = BODY_RADIUS;
            v.geom = l.base;
            const auto known = g_environments.find(l.base);
            v.environment = known != g_environments.end() ? known->second : hitman;
            volumes[count + added] = &v;
            ++added;
        }
        static DWORD reported = 0;
        if (GetTickCount() - reported > 5000)
        {
            reported = GetTickCount();
            Log::Write("Instinct: %u actor(s) in range added to the camera's %u volumes", added, count);
        }
        if (!added)
            return;
        // A group of its own, as the engine does for what a camera always draws.
        uint32_t* group = reinterpret_cast<uint32_t*>(list + LIST_GROUPS + 12 * groups);
        group[0] = 0;
        group[1] = count;
        group[2] = added;
        ++groups;
        count += added;
    }

    uint32_t __fastcall h_Create(void* self, void* edx, void** entries, uint32_t max, uint8_t* list, void* lists,
                                 void* observer, float* vObserver, float lodScale)
    {
        // Two cameras go through here: the world's, and the one of the UI windows (45°, at the
        // origin), drawn after the picture has turned grey. Only the world's is the main one.
        const uint8_t* space = Display::LastCameraSpace();
        if (g_strength > 0.f && !g_lit.empty() && observer && list && *static_cast<void**>(observer) == g_cameraTable &&
            space && space[SPACE_MAIN])
        {
            __try
            {
                AddActors(list);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                Log::Write("Instinct: AddActors faulted");
            }
        }
        return o_Create(self, edx, entries, max, list, lists, observer, vObserver, lodScale);
    }

    bool Hook(const void* target, void* detour, void** original, const char* name)
    {
        MH_STATUS s = MH_CreateHook(const_cast<void*>(target), detour, original);
        if (s == MH_OK)
            s = MH_EnableHook(const_cast<void*>(target));
        Log::Write("Hook %-34s %s (%s)", name, s == MH_OK ? "installed" : "FAILED", MH_StatusToString(s));
        return s == MH_OK;
    }

    // ---------------------------------------------------------------- the map

    // The in-game map (B) draws each person as an icon whose colour comes from its EIconType,
    // set by the level's own data and scripts: the red ones are the level's targets, whoever a
    // mod chose. CMapIconDraw keeps the icons to draw in a flat list (count at +10h, entries of
    // 38h bytes at +14h: the type, then the handle of the person's ZGEOM); its slot 118 draws
    // them. While a mod has chosen its targets, the types are swapped for the time of that draw
    // only: the mod's targets red, the level's own as civilians, and put back right after.
    constexpr int MAP_SLOT_DRAW = 118;
    constexpr uint32_t MAP_COUNT = 0x10, MAP_ENTRIES = 0x14, MAP_STRIDE = 0x38, MAP_MAX = 4096;
    enum IconType : int
    {
        ICON_ENEMY = 11, ICON_NEUTRAL = 12, ICON_TARGET = 13, ICON_ENEMY_DEAD = 16, ICON_NEUTRAL_DEAD = 17,
        ICON_TARGET_DEAD = 18, ICON_ANIMAL_DEAD = 19, ICON_POLICE_DEAD = 21, ICON_VIP_DEAD = 24,
        ICON_OPTIONAL = 28, ICON_OPTIONAL_DEAD = 29,
    };
    using FnMapDraw = void(__fastcall*)(void* self, void* edx, void* a, void* b);
    using FnResolve = void*(__cdecl*)(uint32_t handle);
    FnMapDraw o_MapDraw = nullptr;
    FnResolve g_resolve = nullptr;

    bool IsDeadIcon(int type)
    {
        switch (type)
        {
        case ICON_ENEMY_DEAD: case ICON_NEUTRAL_DEAD: case ICON_TARGET_DEAD: case ICON_ANIMAL_DEAD:
        case ICON_POLICE_DEAD: case ICON_VIP_DEAD: case ICON_OPTIONAL_DEAD:
            return true;
        default:
            return false;
        }
    }

    // The swapped entries and their own types, put back after the draw.
    struct Swap
    {
        int* type;
        int was;
    };

    void SwapIcons(uint8_t* self, std::vector<Swap>& swaps)
    {
        const uint32_t count = *reinterpret_cast<const uint32_t*>(self + MAP_COUNT);
        if (count > MAP_MAX)
            return;
        // The handle's object is the person himself (the actor); his own geometry (+4) as a second check.
        std::vector<const void*> bases;
        for (const void* t : g_modTargets)
            if (t)
                bases.push_back(*reinterpret_cast<const void* const*>(static_cast<const uint8_t*>(t) + 4));
        int matched = 0;
        for (uint32_t i = 0; i < count; ++i)
        {
            uint8_t* entry = self + MAP_ENTRIES + i * MAP_STRIDE;
            int* type = reinterpret_cast<int*>(entry);
            const uint32_t handle = *reinterpret_cast<const uint32_t*>(entry + 4);
            const void* who = handle ? g_resolve(handle) : nullptr;
            bool ours = false;
            if (who)
            {
                const void* base = *reinterpret_cast<const void* const*>(static_cast<const uint8_t*>(who) + 4);
                ours = std::find(g_modTargets.begin(), g_modTargets.end(), who) != g_modTargets.end() ||
                       (base && std::find(bases.begin(), bases.end(), base) != bases.end());
            }
            int now = *type;
            if (ours)
                now = IsDeadIcon(*type) ? ICON_TARGET_DEAD : ICON_TARGET, ++matched;
            else if (*type == ICON_TARGET || *type == ICON_OPTIONAL)
                now = ICON_NEUTRAL;
            else if (*type == ICON_TARGET_DEAD || *type == ICON_OPTIONAL_DEAD)
                now = ICON_NEUTRAL_DEAD;
            if (now != *type)
            {
                swaps.push_back({type, *type});
                *type = now;
            }
        }
        // One line each time the map shows another floor (another list), not one per frame.
        static uint32_t s_count = ~0u;
        static int s_matched = -1;
        if (count != s_count || matched != s_matched)
        {
            s_count = count, s_matched = matched;
            Log::Write("Map: %u icons, %d of the mod's %zu targets among them, %zu recoloured", count, matched,
                       g_modTargets.size(), swaps.size());
        }
    }

    // No object to unwind here: __try cannot sit in a function that has one.
    void TrySwapIcons(void* self, std::vector<Swap>* swaps)
    {
        __try
        {
            SwapIcons(static_cast<uint8_t*>(self), *swaps);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            Log::Write("Map: reading the icons faulted");
        }
    }

    // A target the level gives no icon (a tourist chosen by a mod) is not on the map at all,
    // whatever its colour. Every frame the map rebuilds the icon list of the floor it shows
    // (count back to 0, then one entry per person of that floor who has an icon); right after,
    // each of the mod's targets missing from it is added the way the game adds its own: the
    // same Add, the handle of the person, his pose as the first position, and only if the
    // game's own test puts him on the floor shown. The draw then treats him like the others.
    using FnMapRebuild = void(__fastcall*)(void* map, void* edx, float scale);
    using FnIconAdd = uint8_t*(__thiscall*)(void* list, int type, uint32_t handle);
    using FnHandleOf = uint32_t(__thiscall*)(const void* object);
    using FnPose = void(__thiscall*)(const void* object, float* mat, float* pos);
    using FnFloorOf = const uint8_t*(__thiscall*)(void* map, const void* object);
    FnMapRebuild o_MapRebuild = nullptr;
    FnIconAdd g_iconAdd = nullptr;
    FnHandleOf g_handleOf = nullptr;
    FnPose g_pose = nullptr;
    FnFloorOf g_floorOf = nullptr;
    constexpr uint32_t MAP_LIST = 0x1D0;      // the map's CMapIconDraw
    uint32_t g_mapFloor = 0;                  // the map's floor shown (2ACh), read from the rebuild
    constexpr uint32_t MAP_CAPACITY = 0x100;  // the game's own bound (it breaks above)

    bool OnMapAlready(const uint8_t* list, uint32_t count, uint32_t handle, const void* actor)
    {
        const void* base = *reinterpret_cast<const void* const*>(static_cast<const uint8_t*>(actor) + 4);
        for (uint32_t i = 0; i < count; ++i)
        {
            const uint32_t h = *reinterpret_cast<const uint32_t*>(list + MAP_ENTRIES + i * MAP_STRIDE + 4);
            if (h == handle)
                return true;
            const void* who = h ? g_resolve(h) : nullptr;
            if (who == actor ||
                (who && base && *reinterpret_cast<const void* const*>(static_cast<const uint8_t*>(who) + 4) == base))
                return true;
        }
        return false;
    }

    int AddMissingTargets(uint8_t* map)
    {
        uint8_t* list = *reinterpret_cast<uint8_t**>(map + MAP_LIST);
        const uint8_t* floor = *reinterpret_cast<const uint8_t* const*>(map + g_mapFloor);
        if (!list || !floor)
            return 0;
        int added = 0;
        for (const void* t : g_modTargets)
        {
            uint32_t& count = *reinterpret_cast<uint32_t*>(list + MAP_COUNT);
            if (count >= MAP_CAPACITY)
                break;
            Actors::Info info;
            if (!t || !Actors::IsLive(const_cast<void*>(t)) || !Actors::ReadOne(const_cast<void*>(t), info))
                continue;
            // Hidden by the level (its geometry's flag 400h), as the game's own test.
            const uint8_t* base = *reinterpret_cast<const uint8_t* const*>(static_cast<const uint8_t*>(t) + 4);
            if (!base || (*reinterpret_cast<const uint32_t*>(base + 0x3C) & 0x400))
                continue;
            const uint8_t* where = g_floorOf(map, t);
            if (!where || *reinterpret_cast<const uint32_t*>(where + 4) != *reinterpret_cast<const uint32_t*>(floor + 4))
                continue;
            const uint32_t handle = g_handleOf(t);
            if (!handle || OnMapAlready(list, count, handle, t))
                continue;
            const int type = info.state == int(Actors::State::Dead) ? ICON_TARGET_DEAD : ICON_TARGET;
            uint8_t* entry = g_iconAdd(list, type, handle);
            if (!entry)
                continue;
            // Position at +8, orientation at +14h: where the draw starts from.
            g_pose(t, reinterpret_cast<float*>(entry + 0x14), reinterpret_cast<float*>(entry + 8));
            ++added;
        }
        return added;
    }

    int TryAddMissingTargets(void* map)
    {
        __try
        {
            return AddMissingTargets(static_cast<uint8_t*>(map));
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    void __fastcall h_MapRebuild(void* map, void* edx, float scale)
    {
        o_MapRebuild(map, edx, scale);
        if (!g_modChose || g_modTargets.empty())
            return;
        const int added = TryAddMissingTargets(map);
        static int s_added = -2;
        if (added != s_added)
        {
            s_added = added;
            if (added < 0)
                Log::Write("Map: adding the mod's targets faulted");
            else
                Log::Write("Map: %d of the mod's targets added to the floor shown (the level gave them no icon)", added);
        }
    }

    void __fastcall h_MapDraw(void* self, void* edx, void* a, void* b)
    {
        std::vector<Swap> swaps;
        if (g_modChose && g_resolve)
            TrySwapIcons(self, &swaps);
        o_MapDraw(self, edx, a, b);
        for (const Swap& s : swaps)
            *s.type = s.was;
    }

    void InstallMap(Pattern::Region image)
    {
        void* const* table = Pattern::Vtable(image, "CMapIconDraw");
        // push ebx / mov ebx, [esp+8] / push esi / push edi / mov edi, [esp+14h] / push edi /
        // push ebx / mov esi, ecx / call <the icons> / ... / ret 8
        const auto* draw = table ? static_cast<const uint8_t*>(table[MAP_SLOT_DRAW]) : nullptr;
        static const uint8_t HEAD[] = {0x53, 0x8B, 0x5C, 0x24, 0x08, 0x56, 0x57, 0x8B, 0x7C,
                                       0x24, 0x14, 0x57, 0x53, 0x8B, 0xF1, 0xE8};
        if (!draw || std::memcmp(draw, HEAD, sizeof(HEAD)) != 0)
        {
            Log::Write("Map: CMapIconDraw's draw not recognised: the map keeps the level's targets");
            return;
        }
        // In the icons' loop: mov edx, [ebx+esi+18h] (the entry's handle) / push edx /
        // call <the handle's object>.
        const uint8_t* icons = Pattern::RelativeTarget(draw + 15);
        for (int i = 0; i < 0x200 && !g_resolve; ++i)
            if (icons[i] == 0x8B && icons[i + 1] == 0x54 && icons[i + 3] == 0x18 && icons[i + 4] == 0x52 &&
                icons[i + 5] == 0xE8)
                g_resolve = reinterpret_cast<FnResolve>(const_cast<uint8_t*>(Pattern::RelativeTarget(icons + i + 5)));
        if (!g_resolve)
        {
            Log::Write("Map: the icons' handles cannot be read: the map keeps the level's targets");
            return;
        }
        Hook(draw, reinterpret_cast<void*>(&h_MapDraw), reinterpret_cast<void**>(&o_MapDraw), "CMapIconDraw::Draw");

        // The rebuild of the floor's list (the map's, every frame), and what it calls.
        const uint8_t* rebuild = Pattern::Find(image,
            "6A FF 68 ?? ?? ?? ?? 64 A1 00 00 00 00 50 64 89 25 00 00 00 00 83 EC 30 53 55 8B D9 "
            "8B 83 D0 01 00 00 8B 4C 24 48", "the map's rebuild of its icons");
        // call [eax+280h] / mov ecx, eax / call <handle of> / ... / mov ecx, [ebx+1D0h] / call <add>
        const uint8_t* add = Pattern::Find(image,
            "FF 90 80 02 00 00 8B C8 E8 ?? ?? ?? ?? 85 C0 74 02 8B F8 8B 4E 08 57 51 8B 8B D0 01 00 00 E8",
            "the icons' add");
        // lea ecx, [ebp+8] / push ecx / add ebp, 14h / push ebp / mov ecx, eax / call <pose>
        const uint8_t* pose = Pattern::Find(image, "8D 4D 08 51 83 C5 14 55 8B C8 E8", "an icon's pose");
        // push esi / mov ecx, edi / call <floor of> / test eax, eax / je / mov edx, [eax+4] / ...
        const uint8_t* floorOf = Pattern::Find(image,
            "56 8B CF E8 ?? ?? ?? ?? 85 C0 74 ?? 8B 50 04 8B 44 24 14 8B 48 04", "a person's floor");
        // mov ebp, [ebx+<floor shown>] / lea esi, [ebx+1D4h]
        const uint8_t* shown = Pattern::Find(image, "8B AB ?? ?? 00 00 8D B3 D4 01 00 00", "the floor shown");
        if (!rebuild || !add || !pose || !floorOf || !shown)
        {
            Log::Write("Map: the floor's rebuild not recognised: targets without an icon stay off the map");
            return;
        }
        g_handleOf = reinterpret_cast<FnHandleOf>(const_cast<uint8_t*>(Pattern::RelativeTarget(add + 8)));
        g_iconAdd = reinterpret_cast<FnIconAdd>(const_cast<uint8_t*>(Pattern::RelativeTarget(add + 30)));
        g_pose = reinterpret_cast<FnPose>(const_cast<uint8_t*>(Pattern::RelativeTarget(pose + 10)));
        g_floorOf = reinterpret_cast<FnFloorOf>(const_cast<uint8_t*>(Pattern::RelativeTarget(floorOf + 3)));
        g_mapFloor = *reinterpret_cast<const uint32_t*>(shown + 2);
        Hook(rebuild, reinterpret_cast<void*>(&h_MapRebuild), reinterpret_cast<void**>(&o_MapRebuild),
             "CMap::RebuildIcons");
    }

    // ---------------------------------------------------------------- the exits
    //
    // Each level's way out is its own business (a box that sends the level a message, which
    // ends the mission only once the level's own targets are dead), but every exit also has an
    // icon on the map: a CMapObject of type ExitPoint (8), registered with the map once shown
    // (from the start in the levels seen). The map (ZHM3GameData +A54h) keeps them in a REFTAB at +1D4h: blocks
    // (previous, next, count, pad) of records of EleSize dwords, the geometry's handle first,
    // the icon's type third; full blocks hold BlkSize dwords, the last its count.
    constexpr uint32_t GAMEDATA_MAP = 0xA54, MAP_ICONS = 0x1D4;
    constexpr uint32_t ICON_EXIT = 8;

    // Each exit's trigger: a box (ZBoxPrimitive, half sizes at +10h, along the rows of its
    // matrix) whose entering is what the level answers to. Anything else: its point only.
    constexpr uint32_t BOX_HALF = 0x10;
    void* const* g_boxTable = nullptr;

    struct ExitBox
    {
        float mat[9];
        float pos[3];
        float half[3]; // 0 when the exit is not a box
    };

    int ReadExits(ExitBox* out, int max)
    {
        const uint8_t* data = Player::GameData();
        if (!data || !g_resolve || !g_pose)
            return 0;
        const uint8_t* map = *reinterpret_cast<const uint8_t* const*>(data + GAMEDATA_MAP);
        if (!map)
            return 0;
        const uint8_t* tab = map + MAP_ICONS;
        const auto* first = *reinterpret_cast<const uint32_t* const*>(tab + 4);
        const auto* last = *reinterpret_cast<const uint32_t* const*>(tab + 8);
        const int blockSize = *reinterpret_cast<const int*>(tab + 0x10);
        const int eleSize = *reinterpret_cast<const int*>(tab + 0x18);
        if (eleSize < 3 || eleSize > 16 || blockSize < eleSize || blockSize > 0x10000)
            return 0;
        int found = 0, blocks = 0;
        for (const uint32_t* block = first; block && found < max && blocks < 256; ++blocks)
        {
            const int used = block == last ? int(block[2]) : blockSize;
            for (int at = 0; at + eleSize <= used && found < max; at += eleSize)
            {
                const uint32_t* record = block + 4 + at;
                if (record[2] != ICON_EXIT || !record[0])
                    continue;
                void* geom = g_resolve(record[0]);
                if (!geom)
                    continue;
                ExitBox& e = out[found++];
                g_pose(geom, e.mat, e.pos);
                const bool box = g_boxTable && *reinterpret_cast<void* const* const*>(geom) == g_boxTable;
                for (int i = 0; i < 3; ++i)
                    e.half[i] = box ? reinterpret_cast<const float*>(static_cast<const uint8_t*>(geom) + BOX_HALF)[i] : 0.f;
            }
            block = reinterpret_cast<const uint32_t*>(block[1]);
        }
        return found;
    }

    int TryReadExits(ExitBox* out, int max)
    {
        __try
        {
            return ReadExits(out, max);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
    }

    // ---------------------------------------------------------------- the sound

    // The sound was far too loud next to the game (Julien): the slider's whole range is kept,
    // a third as loud (about -10 dB), the volumes already saved included.
    constexpr float INSTINCT_GAIN = 0.3f;

    void Announce(bool starting)
    {
        if (g_soundIn.samples.empty())
            return;
        if (!g_voice)
            g_voice = new Sound::Voice();
        const Sound::Clip& clip = starting ? g_soundIn : g_soundOut;
        // Cut short, the sound turns back from where it had got to.
        const size_t frames = clip.Frames();
        const size_t from = g_voice->Playing() ? frames - (std::min)(frames, g_voice->Position()) : 0;
        g_voice->Play(&clip, from, Config::Get().instinctVolume * INSTINCT_GAIN);
    }
}

bool Instinct::Install()
{
    QueryPerformanceFrequency(&g_frequency);
    const Pattern::Region image = Pattern::GameImage();
    const auto detours = Detours(std::make_integer_sequence<int, CLASS_COUNT>{});
    int meshes = 0;
    for (int i = 0; i < CLASS_COUNT; ++i)
        if (void* const* table = Pattern::Vtable(image, CLASSES[i]))
            meshes += Hook(table[SLOT_DRAW], detours[i], reinterpret_cast<void**>(&o_Draw[i]), CLASSES[i] + 21);

    InstallMap(image);
    g_boxTable = Pattern::Vtable(image, "ZBoxPrimitive");
    g_cameraTable = Pattern::Vtable(image, "ZRenderEntryCameraD3D");
    // mov eax, 2010h / call _chkstk / push ebx / mov ebx, [esp+2020h] (the volume list) /
    // mov edx, [ebx+5884h] (its count) / push ebp / xor ebp, ebp / cmp edx, ebp
    const uint8_t* create = Pattern::Find(image,
        "B8 10 20 00 00 E8 ?? ?? ?? ?? 53 8B 9C 24 20 20 00 00 8B 93 84 58 00 00 55 33 ED 3B D5",
        "ZRenderDraw::CreateRenderEntries");
    if (g_cameraTable && create)
        Hook(create, reinterpret_cast<void*>(&h_Create), reinterpret_cast<void**>(&o_Create),
             "ZRenderDraw::CreateRenderEntries");

    if (Sound::FromResource(101, g_soundIn))
    {
        g_soundOut = Sound::Reversed(g_soundIn);
        Log::Write("Instinct: sound of %.2f s", g_soundIn.Seconds());
    }
    return meshes > 0;
}

void Instinct::Frame()
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    float dt = g_last.QuadPart ? float(double(now.QuadPart - g_last.QuadPart) / double(g_frequency.QuadPart)) : 0.f;
    g_last = now;
    if (g_toggled.QuadPart && dt > 0.04f && g_slowReported < 5)
    {
        const double since = double(now.QuadPart - g_toggled.QuadPart) / double(g_frequency.QuadPart);
        if (since < 2.0)
        {
            const Textures::Stats t = Textures::GetStats();
            Log::Write("Instinct: a frame of %.0f ms, %.2f s after it was turned %s (HD textures since: %u loaded, "
                       "%u identified, %u put off to later frames)",
                       dt * 1000.f, since, g_held ? "on" : "off", t.loads - g_toggleStats.loads,
                       t.seen - g_toggleStats.seen, t.deferred - g_toggleStats.deferred);
            ++g_slowReported;
        }
    }
    dt = (std::min)(dt, 0.1f);

    const Settings& s = Config::Get();
    const bool mission = Player::InMission();
    const bool held = s.instinct && mission && !Overlay::IsOpen() && !Overlay::CapturingKey() &&
                      (Input::Held(s.keyInstinct) || Gamepad::InstinctHeld());
    if (held != g_held)
    {
        g_held = held;
        Log::Write("Instinct %s", held ? "on" : "off");
        Announce(held);
        g_toggled = now;
        g_toggleStats = Textures::GetStats();
        g_slowReported = 0;
    }
    g_strength = std::clamp(g_strength + (held ? dt / FADE_IN : -dt / FADE_OUT), 0.f, 1.f);

    g_lit.clear();
    if (!mission)
    {
        g_environments.clear();
        g_modChose = false;
        g_modTargets.clear();
        g_modEver.clear();
        return;
    }
    if (g_strength <= 0.f)
        return;
    float mat[9], pos[3], half = 0.f;
    if (!Player::HitmanPlacement(mat, pos, &half))
        return;
    pos[1] -= half;
    const float range = s.instinctRange * 100.f; // metres -> centimetres
    // 47 first: he is not one of the actors the engine counts, but built like them. His meshes
    // go into the mask too, so that nobody behind him is drawn over him.
    void* hitman = Player::HitmanObject();
    Actors::Group him;
    if (Actors::GroupOf(hitman, him) && him.geom && him.base)
    {
        Lit me;
        me.group = him.geom;
        me.base = him.base;
        me.family = HITMAN;
        g_lit.push_back(me);
    }
    for (const Actors::Group& g : Actors::Groups())
    {
        if (!g.geom || !g.base || g.actor == hitman)
            continue;
        if (g.state == int(Actors::State::Dead))
            continue;
        const float dx = g.pos[0] - pos[0], dy = g.pos[1] - pos[1], dz = g.pos[2] - pos[2];
        if (dx * dx + dy * dy + dz * dz > range * range)
            continue;
        Lit l;
        l.group = g.geom;
        l.base = g.base;
        l.family = Family(g.actor, g.kind);
        std::memcpy(l.mat, g.mat, sizeof(l.mat));
        std::memcpy(l.pos, g.pos, sizeof(l.pos));
        g_lit.push_back(l);
    }
}

void Instinct::SetTargets(void* const* handles, int count)
{
    g_modChose = count >= 0 && Player::InMission();
    g_modTargets.clear();
    if (g_modChose && handles)
        g_modTargets.assign(handles, handles + count);
    if (!g_modChose)
        g_modEver.clear();
    for (const void* t : g_modTargets)
        if (std::find(g_modEver.begin(), g_modEver.end(), t) == g_modEver.end())
            g_modEver.push_back(t);
}

namespace
{
    constexpr int MAX_EXITS = 16;

    int Exits(ExitBox* boxes)
    {
        if (!Player::InMission())
            return 0;
        const int n = TryReadExits(boxes, MAX_EXITS);
        static int s_logged = -2;
        static const void* s_hitman = nullptr;
        if (n != s_logged || s_hitman != Player::HitmanObject())
        {
            s_logged = n;
            s_hitman = Player::HitmanObject();
            if (n < 0)
                Log::Write("Exits: reading the map's icons faulted");
            else
            {
                Log::Write("Exits: %d on the level's map", n);
                for (int i = 0; i < n; ++i)
                    Log::Write("  exit %d at (%.0f, %.0f, %.0f), box %.0f x %.0f x %.0f", i + 1, boxes[i].pos[0],
                               boxes[i].pos[1], boxes[i].pos[2], boxes[i].half[0] * 2, boxes[i].half[1] * 2,
                               boxes[i].half[2] * 2);
            }
        }
        return n < 0 ? 0 : n;
    }
}

int Instinct::ExitPoints(float* out, int max)
{
    if (!out || max <= 0)
        return 0;
    ExitBox boxes[MAX_EXITS];
    const int n = (std::min)(Exits(boxes), max);
    for (int i = 0; i < n; ++i)
        std::memcpy(out + i * 3, boxes[i].pos, sizeof(boxes[i].pos));
    return n;
}

int Instinct::HitmanAtExit(float margin)
{
    ExitBox boxes[MAX_EXITS];
    const int n = Exits(boxes);
    float mat[9], centre[3], half = 0.f;
    if (n <= 0 || !Player::HitmanPlacement(mat, centre, &half))
        return 0;
    // His feet, a little above the ground: boxes laid on the floor hold them, tall ones too.
    const float p[3] = {centre[0], centre[1] - half + 30.f, centre[2]};
    for (int i = 0; i < n; ++i)
    {
        const ExitBox& e = boxes[i];
        const float d[3] = {p[0] - e.pos[0], p[1] - e.pos[1], p[2] - e.pos[2]};
        if (e.half[0] > 0.f && e.half[1] > 0.f && e.half[2] > 0.f)
        {
            bool inside = true;
            for (int axis = 0; axis < 3 && inside; ++axis)
            {
                const float* row = e.mat + axis * 3;
                const float length = std::sqrt(row[0] * row[0] + row[1] * row[1] + row[2] * row[2]);
                const float along = length > 1e-4f ? (d[0] * row[0] + d[1] * row[1] + d[2] * row[2]) / length : 0.f;
                inside = std::fabs(along) <= e.half[axis] + margin;
            }
            if (inside)
                return i + 1;
        }
        // Not a box: within 3 m of its point, on the same floor.
        else if (std::sqrt(d[0] * d[0] + d[2] * d[2]) <= 300.f + margin && std::fabs(d[1]) <= 250.f + margin)
            return i + 1;
    }
    return 0;
}

int Instinct::ShownKind(const void* actor, int kind)
{
    if (!g_modChose)
        return kind;
    if (std::find(g_modEver.begin(), g_modEver.end(), actor) != g_modEver.end())
        return int(Actors::Kind::Target);
    if (kind == int(Actors::Kind::Target) || kind == int(Actors::Kind::OptionalTarget))
        return 7;
    return kind;
}

bool Instinct::Tinting()
{
    return g_tint >= 0.f;
}

void Instinct::AfterDraw(IDirect3DDevice9* d, FnDrawIndexed draw, D3DPRIMITIVETYPE type, INT base, UINT minIndex,
                         UINT vertices, UINT start, UINT count)
{
    if (!Prepare(d))
        return;
    ClearMask(d);

    DWORD blend = FALSE, test = FALSE;
    d->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
    d->GetRenderState(D3DRS_ALPHATESTENABLE, &test);
    const bool hitman = g_tint > 1.5f;
    const bool cutout = (blend || test) && !hitman; // hair, eyelashes: their shape is in their texture's alpha

    const D3DRENDERSTATETYPE STATES[] = {
        D3DRS_ZFUNC,           D3DRS_ZWRITEENABLE,   D3DRS_ALPHABLENDENABLE, D3DRS_ALPHATESTENABLE,
        D3DRS_ALPHAREF,        D3DRS_ALPHAFUNC,      D3DRS_FOGENABLE,        D3DRS_STENCILENABLE,
        D3DRS_COLORWRITEENABLE, D3DRS_SRGBWRITEENABLE};
    constexpr int N = int(sizeof(STATES) / sizeof(STATES[0]));
    DWORD saved[N] = {};
    for (int i = 0; i < N; ++i)
        d->GetRenderState(STATES[i], &saved[i]);
    IDirect3DPixelShader9* shader = nullptr;
    d->GetPixelShader(&shader);
    float constant[4] = {};
    d->GetPixelShaderConstantF(0, constant, 1);
    IDirect3DSurface9 *target = nullptr, *second = nullptr;
    d->GetRenderTarget(0, &target);
    d->GetRenderTarget(1, &second);
    D3DVIEWPORT9 viewport{};
    d->GetViewport(&viewport);

    d->SetRenderTarget(0, g_maskSurface);
    if (second)
        d->SetRenderTarget(1, nullptr);
    d->SetViewport(&viewport); // SetRenderTarget resets it
    d->SetPixelShader(cutout ? g_cutout : g_flat);
    d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_FOGENABLE, FALSE);
    d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    d->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    if (cutout)
    {
        d->SetRenderState(D3DRS_ALPHATESTENABLE, TRUE);
        d->SetRenderState(D3DRS_ALPHAREF, 0x60);
        d->SetRenderState(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
    }
    const float colour[4] = {1.f, 1.f, g_tint, 1.f};
    d->SetPixelShaderConstantF(0, colour, 1);
    if (hitman)
    {
        // 47 where he is seen: alpha.
        d->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_ALPHA);
        d->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
        draw(d, type, base, minIndex, vertices, start, count);
    }
    else
    {
        // Where something stands in front: red. Where it is seen: green. Both carry the family.
        d->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_BLUE);
        d->SetRenderState(D3DRS_ZFUNC, D3DCMP_GREATER);
        draw(d, type, base, minIndex, vertices, start, count);
        d->SetRenderState(D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
        d->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
        draw(d, type, base, minIndex, vertices, start, count);
    }

    d->SetRenderTarget(0, target);
    if (second)
        d->SetRenderTarget(1, second);
    d->SetViewport(&viewport);
    for (int i = 0; i < N; ++i)
        d->SetRenderState(STATES[i], saved[i]);
    d->SetPixelShaderConstantF(0, constant, 1);
    d->SetPixelShader(shader);
    Free(shader);
    Free(target);
    Free(second);
}

void Instinct::BeforeCopy(IDirect3DDevice9* device, IDirect3DSurface9* source, unsigned long long frame,
                          const Fxaa::Originals& o)
{
    if (frame == g_sceneFrame)
        return;
    g_sceneFrame = frame;
    if (source != g_scene)
    {
        g_scene = source;
        Log::Write("Instinct: scene target %p", static_cast<void*>(source));
    }
    if (!source || !Player::InMission())
        return;
    if (g_strength <= 0.f)
    {
        // Ready before it is wanted: compiling the shaders and making two screen-sized
        // targets on the first press held that frame up (and again after every Reset).
        if (Config::Get().instinct && !g_failed && (!g_flat || !g_mask || device != g_device))
            Prepare(device);
        return;
    }
    if (!Prepare(device))
        return;
    ClearMask(device); // nobody drawn this frame: an empty mask, the grey only
    if (FAILED(o.StretchRect(device, source, nullptr, g_copySurface, nullptr, D3DTEXF_NONE)))
        return;

    g_state->Capture();
    IDirect3DSurface9* target = nullptr;
    device->GetRenderTarget(0, &target);
    if (target != source)
        device->SetRenderTarget(0, source);
    const D3DVIEWPORT9 viewport{0, 0, g_width, g_height, 0.f, 1.f};
    device->SetViewport(&viewport);
    device->SetVertexShader(g_quad);
    device->SetPixelShader(g_finish);
    device->SetFVF(D3DFVF_XYZ | D3DFVF_TEX1);
    const float halfPixel[4] = {-1.f / g_width, 1.f / g_height, 0.f, 0.f};
    device->SetVertexShaderConstantF(0, halfPixel, 1);
    // The outline: 1.3 pixel at 1080p, as thick on any screen.
    const float texel[4] = {1.f / g_width, 1.f / g_height, (std::max)(1.f, 1.3f * g_height / 1080.f), g_strength};
    device->SetPixelShaderConstantF(0, texel, 1);
    device->SetPixelShaderConstantF(1, &COLOURS[0][0], 3);
    o.SetTexture(device, 0, g_copy);
    o.SetTexture(device, 1, g_mask);
    for (DWORD s = 0; s < 2; ++s)
    {
        o.SetSamplerState(device, s, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        o.SetSamplerState(device, s, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        o.SetSamplerState(device, s, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        o.SetSamplerState(device, s, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        o.SetSamplerState(device, s, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        o.SetSamplerState(device, s, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    device->SetRenderState(D3DRS_ZENABLE, FALSE);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    struct Vertex
    {
        float x, y, z, u, v;
    };
    const Vertex quad[4] = {{-1.f, 1.f, 0.f, 0.f, 0.f},
                            {1.f, 1.f, 0.f, 1.f, 0.f},
                            {-1.f, -1.f, 0.f, 0.f, 1.f},
                            {1.f, -1.f, 0.f, 1.f, 1.f}};
    device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
    if (target != source)
        device->SetRenderTarget(0, target);
    Free(target);
    g_state->Apply();
}

void Instinct::BeforeReset()
{
    Free(g_maskSurface);
    Free(g_mask);
    Free(g_copySurface);
    Free(g_copy);
    Free(g_state);
    g_scene = nullptr;
    g_maskFrame = ~0ull;
}

float Instinct::Strength()
{
    return g_strength;
}
