#include "Post.h"
#include "Display.h"
#include "Log.h"
#include "Player.h"
#include "Settings.h"

#include <d3dcompiler.h>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace
{
    // What the passes share: a pixel's distance from the camera and its place in the view,
    // from the depth buffer and the projection of the world view (Display).
    //   c0: 1 / tan of the half angles (x, y), depth scale and offset: distance = w / (d - z).
    const char* COMMON = R"(
float4 proj : register(c0);
sampler2D depthMap : register(s2);

float DepthAt(float2 uv) { return tex2Dlod(depthMap, float4(uv, 0, 0)).r; }
float DistanceOf(float d) { return proj.w / (d - proj.z); }
float DistanceAt(float2 uv) { return DistanceOf(DepthAt(uv)); }
float3 PositionAt(float2 uv)
{
    float z = DistanceAt(uv);
    return float3((uv.x * 2 - 1) * z / proj.x, (1 - uv.y * 2) * z / proj.y, z);
}
float Luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
)";

    // Ambient occlusion, after "Scalable Ambient Obscurance" (McGuire et al., 2012): a spiral of
    // samples around the pixel, in a world radius; each one that stands in front of the
    // pixel's surface, and near it, darkens it.
    //   c1: 1 / width, 1 / height.  c2: radius, radius², intensity / radius^6, fade distance.
    const char* AO_SHADER = R"(
float4 texel : register(c1);
float4 ao : register(c2);
#define SAMPLES 14

float4 main(float2 uv : TEXCOORD0, float2 pixel : VPOS) : COLOR
{
    float d = DepthAt(uv);
    if (d >= 0.99999)
        return 1;
    float3 p = PositionAt(uv);
    if (p.z > ao.w)
        return 1;
    // The surface's normal, from the neighbours on the same surface (the nearer in depth of
    // each pair), so that an edge does not bend it.
    float3 r = PositionAt(uv + float2(texel.x, 0)), l = PositionAt(uv - float2(texel.x, 0));
    float3 b = PositionAt(uv + float2(0, texel.y)), t = PositionAt(uv - float2(0, texel.y));
    float3 dx = abs(r.z - p.z) < abs(p.z - l.z) ? r - p : p - l;
    float3 dy = abs(b.z - p.z) < abs(p.z - t.z) ? b - p : p - t;
    float3 n = normalize(cross(dx, dy));
    if (dot(n, p) > 0)
        n = -n;

    // A different turn of the spiral for each pixel (interleaved gradient noise): the blur
    // that follows evens it out.
    float turn = 6.2831853 * frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
    float2 reach = min(0.5 * ao.x * proj.xy / p.z, 0.12);
    float sum = 0;
    [unroll] for (int i = 0; i < SAMPLES; ++i)
    {
        float k = (i + 0.5) / SAMPLES;
        float a = turn + i * 2.3999632;
        float3 v = PositionAt(uv + float2(cos(a), sin(a)) * k * reach) - p;
        float vv = dot(v, v);
        float f = max(ao.y - vv, 0);
        sum += f * f * f * max((dot(v, n) - 0.02 * ao.x) / (vv + 0.01 * ao.y), 0);
    }
    float occlusion = max(0, 1 - sum * ao.z * (5.0 / SAMPLES));
    return lerp(1, occlusion, saturate((ao.w - p.z) / (ao.w * 0.3)));
}
)";

    // Half of the blur (along one axis), which does not mix what lies at different depths.
    //   c1: one texel along the axis.
    const char* BLUR = R"(
float4 axis : register(c1);
sampler2D aoMap : register(s1);

float Blur(float2 uv)
{
    float z = DistanceAt(uv);
    float total = tex2Dlod(aoMap, float4(uv, 0, 0)).r, weight = 1;
    [unroll] for (int i = -5; i <= 5; ++i)
    {
        if (i != 0)
        {
            float2 at = uv + axis.xy * i;
            float w = exp(-i * i / 18.0) * saturate(1 - abs(DistanceAt(at) - z) / (z * 0.03 + 2));
            total += tex2Dlod(aoMap, float4(at, 0, 0)).r * w;
            weight += w;
        }
    }
    return total / weight;
}
)";

    const char* BLUR_SHADER = R"(
float4 main(float2 uv : TEXCOORD0) : COLOR
{
    return Blur(uv);
}
)";

    // The second half of the blur, the occlusion laid on the scene, then the light and colours.
    //   c2: occlusion strength, grading strength, 1 to see the occlusion alone.
    const char* FINAL_SHADER = R"(
float4 look : register(c2);
sampler2D sceneMap : register(s0);

float3 Grade(float3 c)
{
    // Softer light: the deepest shadows lifted a little, the brightest highlights rolled off
    // instead of clipped; the colours keep their hue (the luminance is what changes).
    float l = Luma(c);
    float lift = 0.025 * pow(1 - saturate(l), 3);
    float roll = 0.04 * pow(saturate((l - 0.6) / 0.4), 2);
    float3 g = l > 0.0001 ? c * ((l + lift - roll) / l) : c + lift;
    // A touch more colour; shadows a little cooler, lights a little warmer.
    float lg = Luma(g);
    g = lerp(lg.xxx, g, 1.06);
    g *= lerp(float3(0.985, 1.0, 1.025), float3(1.025, 1.0, 0.975), smoothstep(0.15, 0.75, lg));
    return saturate(g);
}

float4 main(float2 uv : TEXCOORD0) : COLOR
{
    float3 c = tex2Dlod(sceneMap, float4(uv, 0, 0)).rgb;
    float a = 1;
    if (look.x > 0)
        a = lerp(1, Blur(uv), look.x);
    if (look.z > 1.5)
    {
        float d = DepthAt(uv);
        return float4(d > 0.5 ? 1 : 0, d > 0.9 ? 1 : 0, d > 0.99 ? 1 : 0, 1);
    }
    if (look.z > 0.5)
        return float4(a, a, a, 1);
    // Lit surfaces keep a little more of their light: the occlusion is of the room's light.
    c *= lerp(a, 1, saturate(Luma(c)) * 0.35);
    if (look.y > 0)
        c = lerp(c, Grade(c), look.y);
    return float4(c, 1);
}
)";

    const char* VERTEX_SHADER = R"(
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

    constexpr D3DFORMAT INTZ = D3DFORMAT(MAKEFOURCC('I', 'N', 'T', 'Z'));
    constexpr float AO_RADIUS = 60.f;      // world units (centimetres): how far around a pixel
    constexpr float AO_INTENSITY = 1.4f;   // how dark a fully enclosed corner gets, before the strength setting
    constexpr float AO_FADE = 4000.f;      // no occlusion beyond 40 m (it would only add noise)

    struct Vertex
    {
        float x, y, z, u, v;
    };

    // The scene's depth buffers made readable: the texture (one reference is ours) and its surface.
    struct Depth
    {
        IDirect3DTexture9* texture = nullptr;
        IDirect3DSurface9* surface = nullptr;
    };
    std::vector<Depth> g_depths;
    int g_intz = -1; // the card can read a depth buffer (INTZ): -1 not asked yet

    IDirect3DTexture9* g_copy = nullptr; // the scene, read by the last pass
    IDirect3DSurface9* g_copySurface = nullptr;
    IDirect3DTexture9* g_ao[2] = {};     // occlusion, then blurred along x
    IDirect3DSurface9* g_aoSurface[2] = {};
    UINT g_width = 0, g_height = 0;
    D3DFORMAT g_format = D3DFMT_UNKNOWN;
    IDirect3DPixelShader9* g_aoShader = nullptr;
    IDirect3DPixelShader9* g_blurShader = nullptr;
    IDirect3DPixelShader9* g_finalShader = nullptr;
    IDirect3DVertexShader9* g_vertex = nullptr;
    IDirect3DStateBlock9* g_state = nullptr;
    IDirect3DDevice9* g_device = nullptr;
    bool g_failed = false;
    unsigned long long g_lastFrame = 0, g_appliedFrame = 0, g_occludedFrame = 0;

    template <typename T> void Free(T*& p)
    {
        if (p)
            p->Release();
        p = nullptr;
    }

    using FnCompile = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR,
                                       UINT, UINT, ID3DBlob**, ID3DBlob**);

    ID3DBlob* Compile(const std::string& source, const char* profile, const char* name)
    {
        static FnCompile compile = nullptr;
        if (!compile)
        {
            HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
            compile = dll ? reinterpret_cast<FnCompile>(GetProcAddress(dll, "D3DCompile")) : nullptr;
            if (!compile)
            {
                Log::Write("Post: d3dcompiler_47.dll not found");
                return nullptr;
            }
        }
        ID3DBlob* code = nullptr;
        ID3DBlob* errors = nullptr;
        const HRESULT hr = compile(source.data(), source.size(), name, nullptr, nullptr, "main", profile,
                                  D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
        if (FAILED(hr))
            Log::Write("Post: %s shader not compiled (0x%08lX) %s", name, hr,
                       errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
        Free(errors);
        return SUCCEEDED(hr) ? code : nullptr;
    }

    IDirect3DPixelShader9* PixelShader(IDirect3DDevice9* device, const std::string& source, const char* name)
    {
        IDirect3DPixelShader9* shader = nullptr;
        if (ID3DBlob* code = Compile(source, "ps_3_0", name))
        {
            device->CreatePixelShader(static_cast<const DWORD*>(code->GetBufferPointer()), &shader);
            code->Release();
        }
        return shader;
    }

    bool Target(IDirect3DDevice9* device, D3DFORMAT format, IDirect3DTexture9*& texture, IDirect3DSurface9*& surface)
    {
        if (texture)
            return true;
        if (FAILED(device->CreateTexture(g_width, g_height, 1, D3DUSAGE_RENDERTARGET, format, D3DPOOL_DEFAULT,
                                         &texture, nullptr)) ||
            FAILED(texture->GetSurfaceLevel(0, &surface)))
        {
            Free(texture);
            return false;
        }
        return true;
    }

    void FreeTargets()
    {
        Free(g_copySurface);
        Free(g_copy);
        for (int i = 0; i < 2; ++i)
        {
            Free(g_aoSurface[i]);
            Free(g_ao[i]);
        }
    }

    bool Prepare(IDirect3DDevice9* device, const D3DSURFACE_DESC& desc)
    {
        if (device != g_device)
        {
            // A new device: everything made on the old one is gone with it.
            g_copy = nullptr;
            g_copySurface = nullptr;
            g_ao[0] = g_ao[1] = nullptr;
            g_aoSurface[0] = g_aoSurface[1] = nullptr;
            g_aoShader = g_blurShader = g_finalShader = nullptr;
            g_vertex = nullptr;
            g_state = nullptr;
            g_device = device;
        }
        if (!g_finalShader)
        {
            const std::string common = COMMON;
            g_aoShader = PixelShader(device, common + AO_SHADER, "Ambient occlusion");
            g_blurShader = PixelShader(device, common + BLUR + BLUR_SHADER, "Blur");
            g_finalShader = PixelShader(device, common + BLUR + FINAL_SHADER, "Grading");
            if (ID3DBlob* vs = Compile(VERTEX_SHADER, "vs_3_0", "Quad"))
            {
                device->CreateVertexShader(static_cast<const DWORD*>(vs->GetBufferPointer()), &g_vertex);
                vs->Release();
            }
            if (!g_aoShader || !g_blurShader || !g_finalShader || !g_vertex)
            {
                Free(g_aoShader);
                Free(g_blurShader);
                Free(g_finalShader);
                Free(g_vertex);
                g_failed = true;
                return false;
            }
            Log::Write("Post: ambient occlusion and grading ready");
        }
        if (!g_state && FAILED(device->CreateStateBlock(D3DSBT_ALL, &g_state)))
            return false;
        if (g_width != desc.Width || g_height != desc.Height || g_format != desc.Format)
            FreeTargets();
        g_width = desc.Width;
        g_height = desc.Height;
        g_format = desc.Format;
        return Target(device, desc.Format, g_copy, g_copySurface) &&
               Target(device, D3DFMT_A8R8G8B8, g_ao[0], g_aoSurface[0]) &&
               Target(device, D3DFMT_A8R8G8B8, g_ao[1], g_aoSurface[1]);
    }

    void Sampler(IDirect3DDevice9* device, const Fxaa::Originals& o, DWORD stage, IDirect3DBaseTexture9* texture)
    {
        o.SetTexture(device, stage, texture);
        o.SetSamplerState(device, stage, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        o.SetSamplerState(device, stage, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        o.SetSamplerState(device, stage, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        o.SetSamplerState(device, stage, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        o.SetSamplerState(device, stage, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        o.SetSamplerState(device, stage, D3DSAMP_SRGBTEXTURE, FALSE);
    }

    void Pass(IDirect3DDevice9* device, IDirect3DSurface9* target, IDirect3DPixelShader9* shader)
    {
        device->SetRenderTarget(0, target);
        const D3DVIEWPORT9 viewport{0, 0, g_width, g_height, 0.f, 1.f};
        device->SetViewport(&viewport);
        device->SetPixelShader(shader);
        const Vertex quad[4] = {{-1.f, 1.f, 0.f, 0.f, 0.f},
                                {1.f, 1.f, 0.f, 1.f, 0.f},
                                {-1.f, -1.f, 0.f, 0.f, 1.f},
                                {1.f, -1.f, 0.f, 1.f, 1.f}};
        device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
    }

    // Draws the passes into the scene; "depth" is null when only the colours are done.
    void Draw(IDirect3DDevice9* device, IDirect3DSurface9* scene, IDirect3DTexture9* depth, const Fxaa::Originals& o)
    {
        const Settings& s = Config::Get();
        float sx = 0.f, sy = 0.f, dz = 0.f, dw = 0.f;
        const bool projected = Display::Projection(sx, sy), terms = Display::DepthTerms(dz, dw);
        const bool occlusion = depth && s.ambientOcclusion && projected && terms;
        static int logged = -1; // what was logged last: 0 colours only, 1 with occlusion
        if (logged != int(occlusion))
        {
            logged = int(occlusion);
            Log::Write("Post: depth %s, projection %.3f %.3f, depth terms %.6f %.3f: %s", depth ? "found" : "not bound",
                       sx, sy, dz, dw, occlusion ? "occlusion and colours" : "colours only");
        }

        g_state->Capture();
        IDirect3DSurface9* target = nullptr;
        IDirect3DSurface9* depthSurface = nullptr;
        device->GetRenderTarget(0, &target);
        device->GetDepthStencilSurface(&depthSurface);
        device->SetDepthStencilSurface(nullptr); // read below: it cannot be bound at the same time

        device->SetVertexShader(g_vertex);
        device->SetFVF(D3DFVF_XYZ | D3DFVF_TEX1);
        const float halfPixel[4] = {-1.f / g_width, 1.f / g_height, 0.f, 0.f};
        device->SetVertexShaderConstantF(0, halfPixel, 1);
        const float projection[4] = {sx, sy, dz, dw};
        device->SetPixelShaderConstantF(0, projection, 1);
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
        Sampler(device, o, 2, occlusion ? depth : nullptr);

        if (occlusion)
        {
            const float texel[4] = {1.f / g_width, 1.f / g_height, 0.f, 0.f};
            const float r = AO_RADIUS;
            const float ao[4] = {r, r * r, AO_INTENSITY / (r * r * r * r * r * r), AO_FADE};
            device->SetPixelShaderConstantF(1, texel, 1);
            device->SetPixelShaderConstantF(2, ao, 1);
            Pass(device, g_aoSurface[0], g_aoShader);

            const float alongX[4] = {1.f / g_width, 0.f, 0.f, 0.f};
            device->SetPixelShaderConstantF(1, alongX, 1);
            Sampler(device, o, 1, g_ao[0]);
            Pass(device, g_aoSurface[1], g_blurShader);
        }

        const float alongY[4] = {0.f, 1.f / g_height, 0.f, 0.f};
        const float look[4] = {occlusion ? std::clamp(s.aoStrength, 0, 200) / 100.f : 0.f,
                               s.colourGrading ? std::clamp(s.gradingStrength, 0, 200) / 100.f : 0.f,
                               s.postTest == "ao" ? 1.f : s.postTest == "depth" ? 2.f : 0.f, 0.f};
        device->SetPixelShaderConstantF(1, alongY, 1);
        device->SetPixelShaderConstantF(2, look, 1);
        Sampler(device, o, 0, g_copy);
        Sampler(device, o, 1, occlusion ? g_ao[1] : nullptr);
        Pass(device, scene, g_finalShader);

        for (DWORD stage = 0; stage < 3; ++stage)
            o.SetTexture(device, stage, nullptr);
        device->SetRenderTarget(0, target);
        device->SetDepthStencilSurface(depthSurface);
        Free(target);
        Free(depthSurface);
        g_state->Apply();
        if (occlusion)
            g_occludedFrame = g_lastFrame;
    }

    bool CanReadDepth(IDirect3DDevice9* device)
    {
        if (g_intz >= 0)
            return g_intz == 1;
        g_intz = 0;
        IDirect3D9* d3d = nullptr;
        D3DDEVICE_CREATION_PARAMETERS creation{};
        D3DDISPLAYMODE mode{};
        if (SUCCEEDED(device->GetDirect3D(&d3d)) && SUCCEEDED(device->GetCreationParameters(&creation)) &&
            SUCCEEDED(d3d->GetAdapterDisplayMode(creation.AdapterOrdinal, &mode)))
            g_intz = SUCCEEDED(d3d->CheckDeviceFormat(creation.AdapterOrdinal, creation.DeviceType, mode.Format,
                                                      D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, INTZ)) ? 1 : 0;
        Free(d3d);
        Log::Write("Post: %s", g_intz ? "the card reads depth buffers (INTZ)" : "no INTZ: no ambient occlusion");
        return g_intz == 1;
    }
}

bool Post::CreateSceneDepth(IDirect3DDevice9* device, UINT width, UINT height, D3DFORMAT format,
                            D3DMULTISAMPLE_TYPE multisample, IDirect3DSurface9** out)
{
    if (!out || multisample != D3DMULTISAMPLE_NONE || (format != D3DFMT_D24S8 && format != D3DFMT_D24X8))
        return false;
    IDirect3DSurface9* backBuffer = nullptr;
    D3DSURFACE_DESC screen{};
    if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer)))
        return false;
    const bool ok = SUCCEEDED(backBuffer->GetDesc(&screen));
    backBuffer->Release();
    if (!ok || screen.Width != width || screen.Height != height || !CanReadDepth(device))
        return false;

    // Those the engine has let go of (only our reference left) go now.
    for (auto it = g_depths.begin(); it != g_depths.end();)
    {
        it->texture->AddRef();
        if (it->texture->Release() == 1)
        {
            it->texture->Release();
            it = g_depths.erase(it);
        }
        else
            ++it;
    }
    Depth depth;
    if (FAILED(device->CreateTexture(width, height, 1, D3DUSAGE_DEPTHSTENCIL, INTZ, D3DPOOL_DEFAULT, &depth.texture,
                                     nullptr)) ||
        FAILED(depth.texture->GetSurfaceLevel(0, &depth.surface)))
    {
        Free(depth.texture);
        Log::Write("Post: the scene's depth buffer (%ux%u) could not be made readable", width, height);
        return false;
    }
    *out = depth.surface; // the engine's reference; ours is the texture's
    g_depths.push_back(depth);
    Log::Write("Post: the scene's depth buffer (%ux%u) made readable", width, height);
    return true;
}

void Post::BeforeCopy(IDirect3DDevice9* device, IDirect3DSurface9* source, unsigned long long frame,
                      const Fxaa::Originals& originals)
{
    const Settings& s = Config::Get();
    if (frame == g_lastFrame || g_failed || !source || !Player::InMission() ||
        !((s.ambientOcclusion && s.aoStrength > 0) || (s.colourGrading && s.gradingStrength > 0)))
        return;
    g_lastFrame = frame; // the first copy of the frame only, as FXAA
    IDirect3DSurface9* backBuffer = nullptr;
    D3DSURFACE_DESC screen{}, desc{};
    if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer)))
        return;
    const bool ok = SUCCEEDED(backBuffer->GetDesc(&screen)) && SUCCEEDED(source->GetDesc(&desc));
    backBuffer->Release();
    if (!ok || desc.Width != screen.Width || desc.Height != screen.Height ||
        !(desc.Usage & D3DUSAGE_RENDERTARGET) || desc.MultiSampleType != D3DMULTISAMPLE_NONE)
        return;

    // The depth of this scene: the depth buffer bound while it was drawn, if it is one of ours.
    IDirect3DTexture9* depth = nullptr;
    IDirect3DSurface9* bound = nullptr;
    if (SUCCEEDED(device->GetDepthStencilSurface(&bound)) && bound)
    {
        for (const Depth& d : g_depths)
            if (d.surface == bound)
                depth = d.texture;
        bound->Release();
    }
    if (Prepare(device, desc) &&
        SUCCEEDED(originals.StretchRect(device, source, nullptr, g_copySurface, nullptr, D3DTEXF_NONE)))
    {
        Draw(device, source, depth, originals);
        g_appliedFrame = frame;
    }
}

void Post::BeforeReset()
{
    FreeTargets();
    Free(g_state);
    for (Depth& d : g_depths)
        Free(d.texture);
    g_depths.clear();
}

bool Post::DepthReadable()
{
    return !g_depths.empty();
}

bool Post::Occluding()
{
    return g_occludedFrame != 0 && g_occludedFrame + 5 >= g_lastFrame;
}

bool Post::Active()
{
    return g_appliedFrame != 0 && g_appliedFrame + 5 >= g_lastFrame;
}
