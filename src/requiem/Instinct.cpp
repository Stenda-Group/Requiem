#include "Instinct.h"
#include "Actors.h"
#include "Gamepad.h"
#include "Input.h"
#include "Log.h"
#include "Overlay.h"
#include "Pattern.h"
#include "Player.h"
#include "Render.h"
#include "Settings.h"

#include <MinHook.h>
#include <d3dcompiler.h>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace
{
    // ZRenderObjectInstance: m_pBaseGeom (+0x8), the geometry the mesh belongs to.
    constexpr uint32_t INSTANCE_GEOM = 0x8;
    constexpr uint32_t GEOM_PARENT = 0x50; // ZBaseGeom::m_pParent
    // An actor's meshes hang right under his group (depth 1); a few levels are allowed for
    // what hangs on a bone.
    constexpr int MAX_DEPTH = 4;
    // The skinned meshes (actors), and the slot of Draw(ZRenderContext*) in their table.
    constexpr const char* WEIGHTED = "ZRenderObjectInstanceStandardMeshWeightedD3D";
    constexpr int SLOT_DRAW = 1;

    constexpr float FADE_IN = 0.12f;  // seconds
    constexpr float FADE_OUT = 0.25f;
    constexpr float HIDDEN_ALPHA = 0.70f; // the parts behind a wall
    constexpr float SEEN_ALPHA = 0.20f;   // the parts in sight: a tint only

    // Civilians (and animals, and VIPs, who are not targets), the armed (guards, police),
    // the targets.
    constexpr float COLOURS[3][3] = {
        {0.80f, 0.86f, 0.95f},
        {1.00f, 0.72f, 0.20f},
        {0.95f, 0.16f, 0.14f},
    };
    int Family(int kind)
    {
        switch (Actors::Kind(kind))
        {
        case Actors::Kind::Guard:
        case Actors::Kind::Police:
            return 1;
        case Actors::Kind::Target:
        case Actors::Kind::OptionalTarget:
            return 2;
        default:
            return 0;
        }
    }

    using FnDraw = void(__fastcall*)(void* self, void* edx, void* context);
    FnDraw o_Draw = nullptr;

    std::vector<Actors::Group> g_groups;
    std::vector<const void*> g_drawing; // the actors' groups drawn in this frame
    std::vector<const void*> g_drawn;   // ... and in the last one
    std::vector<const void*> g_tinted;  // the meshes already coloured in this frame
    IDirect3DSurface9* g_scene = nullptr; // compared only, never used: no reference kept
    unsigned long long g_sceneFrame = ~0ull;
    const float* g_tint = nullptr;        // the colour of the mesh being drawn
    float g_colours[3][4] = {};
    float g_strength = 0.f;
    bool g_held = false;
    LARGE_INTEGER g_last{}, g_frequency{};

    IDirect3DDevice9* g_device = nullptr;
    IDirect3DPixelShader9* g_pixel = nullptr;
    bool g_failed = false;

    constexpr char PIXEL_SHADER[] = "float4 colour : register(c0);\n"
                                    "float4 main() : COLOR { return colour; }\n";

    const Actors::Group* OwnerOf(void* instance)
    {
        __try
        {
            const uint8_t* geom = *reinterpret_cast<uint8_t* const*>(static_cast<uint8_t*>(instance) + INSTANCE_GEOM);
            for (int depth = 0; geom && depth < MAX_DEPTH; ++depth)
            {
                for (const Actors::Group& g : g_groups)
                    if (g.geom == geom)
                        return &g;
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

    template <typename T>
    void Add(std::vector<T>& list, T value)
    {
        if (std::find(list.begin(), list.end(), value) == list.end())
            list.push_back(value);
    }

    template <typename T>
    bool Has(const std::vector<T>& list, T value)
    {
        return std::find(list.begin(), list.end(), value) != list.end();
    }

    void __fastcall h_Draw(void* self, void* edx, void* context)
    {
        if (g_groups.empty() || !IntoScene(Render::Get().device))
            return o_Draw(self, edx, context);
        const Actors::Group* owner = OwnerOf(self);
        if (!owner)
            return o_Draw(self, edx, context);
        Add(g_drawing, owner->geom);
        if (g_strength > 0.f && owner->state != int(Actors::State::Dead) && !Has<const void*>(g_tinted, self))
        {
            g_tinted.push_back(self);
            g_tint = g_colours[Family(owner->kind)];
        }
        o_Draw(self, edx, context);
        g_tint = nullptr;
    }

    using FnCompile = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR,
                                       UINT, UINT, ID3DBlob**, ID3DBlob**);

    bool Prepare(IDirect3DDevice9* device)
    {
        if (device != g_device)
        {
            // A new device: the shader made on the old one went with it.
            g_pixel = nullptr;
            g_failed = false;
            g_device = device;
        }
        if (g_pixel || g_failed)
            return g_pixel != nullptr;
        g_failed = true;
        HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
        auto compile = dll ? reinterpret_cast<FnCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
        if (!compile)
        {
            Log::Write("Instinct: d3dcompiler_47.dll not found");
            return false;
        }
        ID3DBlob *code = nullptr, *errors = nullptr;
        const HRESULT hr = compile(PIXEL_SHADER, sizeof(PIXEL_SHADER) - 1, "Instinct", nullptr, nullptr, "main",
                                   "ps_2_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
        if (SUCCEEDED(hr) &&
            SUCCEEDED(device->CreatePixelShader(static_cast<const DWORD*>(code->GetBufferPointer()), &g_pixel)))
        {
            g_failed = false;
            Log::Write("Instinct ready");
        }
        else
            Log::Write("Instinct: shader not made (0x%08lX) %s", hr,
                       errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
        if (code)
            code->Release();
        if (errors)
            errors->Release();
        return g_pixel != nullptr;
    }
}

bool Instinct::Install()
{
    QueryPerformanceFrequency(&g_frequency);
    void* const* table = Pattern::Vtable(Pattern::GameImage(), WEIGHTED);
    if (!table)
    {
        Log::Write("Instinct: %s not found", WEIGHTED);
        return false;
    }
    void* draw = table[SLOT_DRAW];
    MH_STATUS s = MH_CreateHook(draw, reinterpret_cast<void*>(&h_Draw), reinterpret_cast<void**>(&o_Draw));
    if (s == MH_OK)
        s = MH_EnableHook(draw);
    Log::Write("Hook %-34s %s (%s)", "MeshWeighted::Draw (Instinct)", s == MH_OK ? "installed" : "FAILED",
               MH_StatusToString(s));
    return s == MH_OK;
}

void Instinct::Frame()
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    float dt = g_last.QuadPart ? float(double(now.QuadPart - g_last.QuadPart) / double(g_frequency.QuadPart)) : 0.f;
    g_last = now;
    dt = (std::min)(dt, 0.1f);

    const Settings& s = Config::Get();
    const bool mission = Player::InMission();
    const bool held = s.instinct && mission && !Overlay::IsOpen() && !Overlay::CapturingKey() &&
                      (Input::Held(s.keyInstinct) || Gamepad::InstinctHeld());
    if (held != g_held)
    {
        g_held = held;
        Log::Write("Instinct %s", held ? "on" : "off");
    }
    g_strength = std::clamp(g_strength + (held ? dt / FADE_IN : -dt / FADE_OUT), 0.f, 1.f);
    for (int f = 0; f < 3; ++f)
    {
        std::memcpy(g_colours[f], COLOURS[f], sizeof(COLOURS[f]));
        g_colours[f][3] = g_strength;
    }

    g_drawn.swap(g_drawing);
    g_drawing.clear();
    g_tinted.clear();
    g_groups.clear();
    if (!mission)
        return;
    g_groups = Actors::Groups();
    void* hitman = Player::HitmanObject();
    g_groups.erase(std::remove_if(g_groups.begin(), g_groups.end(),
                                  [hitman](const Actors::Group& g) { return g.actor == hitman || !g.geom; }),
                   g_groups.end());
}

void Instinct::SceneCopied(IDirect3DSurface9* source)
{
    const unsigned long long frame = Render::Get().frames;
    if (frame == g_sceneFrame)
        return;
    g_sceneFrame = frame;
    if (source != g_scene)
    {
        g_scene = source;
        Log::Write("Instinct: scene target %p", static_cast<void*>(source));
    }
}

bool Instinct::Tinting()
{
    return g_tint != nullptr;
}

void Instinct::AfterDraw(IDirect3DDevice9* d, FnDrawIndexed draw, D3DPRIMITIVETYPE type, INT base, UINT minIndex,
                         UINT vertices, UINT start, UINT count)
{
    DWORD blend = FALSE, test = FALSE;
    d->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
    d->GetRenderState(D3DRS_ALPHATESTENABLE, &test);
    if (blend || test)
        return; // hair, eyelashes: their shape is in their texture's alpha, flat they would be cards
    if (!Prepare(d))
        return;

    const D3DRENDERSTATETYPE STATES[] = {D3DRS_ZFUNC,        D3DRS_ZWRITEENABLE,     D3DRS_SRCBLEND,
                                         D3DRS_DESTBLEND,    D3DRS_BLENDOP,          D3DRS_FOGENABLE,
                                         D3DRS_STENCILENABLE, D3DRS_COLORWRITEENABLE, D3DRS_SEPARATEALPHABLENDENABLE,
                                         D3DRS_SRGBWRITEENABLE};
    constexpr int N = int(sizeof(STATES) / sizeof(STATES[0]));
    DWORD saved[N] = {};
    for (int i = 0; i < N; ++i)
        d->GetRenderState(STATES[i], &saved[i]);
    IDirect3DPixelShader9* shader = nullptr;
    d->GetPixelShader(&shader);
    float constant[4] = {};
    d->GetPixelShaderConstantF(0, constant, 1);

    d->SetPixelShader(g_pixel);
    d->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    d->SetRenderState(D3DRS_FOGENABLE, FALSE);
    d->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    d->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 7); // the scene's alpha is left alone

    float colour[4] = {g_tint[0], g_tint[1], g_tint[2], g_tint[3] * HIDDEN_ALPHA};
    d->SetPixelShaderConstantF(0, colour, 1);
    d->SetRenderState(D3DRS_ZFUNC, D3DCMP_GREATER);
    draw(d, type, base, minIndex, vertices, start, count);
    colour[3] = g_tint[3] * SEEN_ALPHA;
    d->SetPixelShaderConstantF(0, colour, 1);
    d->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    draw(d, type, base, minIndex, vertices, start, count);

    for (int i = 0; i < N; ++i)
        d->SetRenderState(STATES[i], saved[i]);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    d->SetPixelShaderConstantF(0, constant, 1);
    d->SetPixelShader(shader);
    if (shader)
        shader->Release();
}

float Instinct::Strength()
{
    return g_strength;
}

std::vector<Instinct::Figure> Instinct::Unseen()
{
    std::vector<Figure> figures;
    if (g_strength <= 0.f || g_groups.empty())
        return figures;
    float mat[9], pos[3], half = 0.f;
    if (!Player::HitmanPlacement(mat, pos, &half))
        return figures;
    pos[1] -= half;
    const float range = Config::Get().instinctRange;
    for (const Actors::Group& g : g_groups)
    {
        if (g.state == int(Actors::State::Dead) || Has(g_drawn, g.geom))
            continue;
        const float dx = g.pos[0] - pos[0], dy = g.pos[1] - pos[1], dz = g.pos[2] - pos[2];
        const float distance = std::sqrt(dx * dx + dy * dy + dz * dz) / 100.f; // centimetres -> metres
        if (distance > range)
            continue;
        Figure f{};
        std::memcpy(f.pos, g.pos, sizeof(f.pos));
        std::memcpy(f.colour, g_colours[Family(g.kind)], sizeof(f.colour));
        f.distance = distance;
        figures.push_back(f);
    }
    return figures;
}
