#include "Fxaa.h"
#include "Log.h"
#include "Player.h"
#include "Settings.h"

#include <d3dcompiler.h>
#include <windows.h>

namespace
{
    // FXAA in the classic form (luma of the four diagonal neighbours gives the edge's
    // direction, the image is blurred along it), with the early exit of FXAA 3 so that
    // textures without a real edge are left exactly as they were.
    const char* PIXEL_SHADER = R"(
sampler2D image : register(s0);
float4 texel : register(c0); // 1/width, 1/height

float Luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
float3 At(float2 uv) { return tex2Dlod(image, float4(uv, 0, 0)).rgb; }

float4 main(float2 uv : TEXCOORD0) : COLOR
{
    float3 m = At(uv);
    float lNW = Luma(At(uv + float2(-1, -1) * texel.xy));
    float lNE = Luma(At(uv + float2( 1, -1) * texel.xy));
    float lSW = Luma(At(uv + float2(-1,  1) * texel.xy));
    float lSE = Luma(At(uv + float2( 1,  1) * texel.xy));
    float lM = Luma(m);
    float lMin = min(lM, min(min(lNW, lNE), min(lSW, lSE)));
    float lMax = max(lM, max(max(lNW, lNE), max(lSW, lSE)));
    if (lMax - lMin < max(0.0312, lMax * 0.125))
        return float4(m, 1);

    float2 dir;
    dir.x = -((lNW + lNE) - (lSW + lSE));
    dir.y =  ((lNW + lSW) - (lNE + lSE));
    float reduce = max((lNW + lNE + lSW + lSE) * (0.25 / 8.0), 1.0 / 128.0);
    float scale = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);
    dir = clamp(dir * scale, -8.0, 8.0) * texel.xy;

    float3 a = 0.5 * (At(uv + dir * (1.0 / 3.0 - 0.5)) + At(uv + dir * (2.0 / 3.0 - 0.5)));
    float3 b = a * 0.5 + 0.25 * (At(uv - dir * 0.5) + At(uv + dir * 0.5));
    float lB = Luma(b);
    return float4((lB < lMin || lB > lMax) ? a : b, 1);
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

    struct Vertex
    {
        float x, y, z, u, v;
    };

    IDirect3DTexture9* g_copy = nullptr; // the scene, read by the shader
    IDirect3DSurface9* g_copySurface = nullptr;
    UINT g_width = 0, g_height = 0;
    D3DFORMAT g_format = D3DFMT_UNKNOWN;
    IDirect3DPixelShader9* g_pixel = nullptr;
    IDirect3DVertexShader9* g_vertex = nullptr;
    IDirect3DStateBlock9* g_state = nullptr;
    IDirect3DDevice9* g_device = nullptr;
    bool g_failed = false;
    unsigned long long g_lastFrame = 0;
    unsigned long long g_appliedFrame = 0;

    template <typename T> void Free(T*& p)
    {
        if (p)
            p->Release();
        p = nullptr;
    }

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
                Log::Write("FXAA: d3dcompiler_47.dll not found");
                return nullptr;
            }
        }
        ID3DBlob* code = nullptr;
        ID3DBlob* errors = nullptr;
        const HRESULT hr = compile(source, strlen(source), "Fxaa", nullptr, nullptr, "main", profile,
                                  D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
        if (FAILED(hr))
            Log::Write("FXAA: %s shader not compiled (0x%08lX) %s", profile, hr,
                       errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
        Free(errors);
        return SUCCEEDED(hr) ? code : nullptr;
    }

    bool Prepare(IDirect3DDevice9* device, const D3DSURFACE_DESC& desc)
    {
        if (device != g_device)
        {
            // A new device: everything made on the old one is gone with it.
            g_copy = nullptr;
            g_copySurface = nullptr;
            g_pixel = nullptr;
            g_vertex = nullptr;
            g_state = nullptr;
            g_device = device;
        }
        if (!g_pixel)
        {
            ID3DBlob* ps = Compile(PIXEL_SHADER, "ps_3_0");
            ID3DBlob* vs = Compile(VERTEX_SHADER, "vs_3_0");
            if (ps && vs &&
                SUCCEEDED(device->CreatePixelShader(static_cast<const DWORD*>(ps->GetBufferPointer()), &g_pixel)) &&
                SUCCEEDED(device->CreateVertexShader(static_cast<const DWORD*>(vs->GetBufferPointer()), &g_vertex)))
                Log::Write("FXAA ready");
            Free(ps);
            Free(vs);
            if (!g_pixel || !g_vertex)
            {
                Free(g_pixel);
                Free(g_vertex);
                g_failed = true;
                return false;
            }
        }
        if (!g_state && FAILED(device->CreateStateBlock(D3DSBT_ALL, &g_state)))
            return false;
        if (g_copy && (g_width != desc.Width || g_height != desc.Height || g_format != desc.Format))
        {
            Free(g_copySurface);
            Free(g_copy);
        }
        if (!g_copy)
        {
            if (FAILED(device->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, desc.Format,
                                             D3DPOOL_DEFAULT, &g_copy, nullptr)) ||
                FAILED(g_copy->GetSurfaceLevel(0, &g_copySurface)))
            {
                Free(g_copy);
                return false;
            }
            g_width = desc.Width;
            g_height = desc.Height;
            g_format = desc.Format;
        }
        return true;
    }

    void Draw(IDirect3DDevice9* device, IDirect3DSurface9* scene, const Fxaa::Originals& o)
    {
        g_state->Capture();
        IDirect3DSurface9* target = nullptr;
        device->GetRenderTarget(0, &target);
        if (target != scene)
            device->SetRenderTarget(0, scene);

        const D3DVIEWPORT9 viewport{0, 0, g_width, g_height, 0.f, 1.f};
        device->SetViewport(&viewport);
        device->SetVertexShader(g_vertex);
        device->SetPixelShader(g_pixel);
        device->SetFVF(D3DFVF_XYZ | D3DFVF_TEX1);
        const float halfPixel[4] = {-1.f / g_width, 1.f / g_height, 0.f, 0.f};
        const float texel[4] = {1.f / g_width, 1.f / g_height, 0.f, 0.f};
        device->SetVertexShaderConstantF(0, halfPixel, 1);
        device->SetPixelShaderConstantF(0, texel, 1);
        o.SetTexture(device, 0, g_copy);
        o.SetSamplerState(device, 0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        o.SetSamplerState(device, 0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        o.SetSamplerState(device, 0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        o.SetSamplerState(device, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        o.SetSamplerState(device, 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        o.SetSamplerState(device, 0, D3DSAMP_SRGBTEXTURE, FALSE);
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
        const Vertex quad[4] = {{-1.f, 1.f, 0.f, 0.f, 0.f},
                                {1.f, 1.f, 0.f, 1.f, 0.f},
                                {-1.f, -1.f, 0.f, 0.f, 1.f},
                                {1.f, -1.f, 0.f, 1.f, 1.f}};
        device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));

        if (target != scene)
            device->SetRenderTarget(0, target);
        Free(target);
        g_state->Apply();
    }
}

void Fxaa::BeforeCopy(IDirect3DDevice9* device, IDirect3DSurface9* source, unsigned long long frame,
                      const Originals& originals)
{
    if (frame == g_lastFrame || g_failed || !source || !Config::Get().antialiasing || !Player::InMission())
        return;
    g_lastFrame = frame; // the first copy of the frame only, and never the one made below
    // The engine draws the scene into a texture as large as the screen, not into the back
    // buffer, then copies it for its effects: that first copy's source is the scene.
    IDirect3DSurface9* backBuffer = nullptr;
    D3DSURFACE_DESC screen{}, desc{};
    if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer)))
        return;
    const bool ok = SUCCEEDED(backBuffer->GetDesc(&screen)) && SUCCEEDED(source->GetDesc(&desc));
    backBuffer->Release();
    if (!ok || desc.Width != screen.Width || desc.Height != screen.Height ||
        !(desc.Usage & D3DUSAGE_RENDERTARGET) || desc.MultiSampleType != D3DMULTISAMPLE_NONE)
        return;
    if (Prepare(device, desc) &&
        SUCCEEDED(originals.StretchRect(device, source, nullptr, g_copySurface, nullptr, D3DTEXF_NONE)))
    {
        Draw(device, source, originals);
        g_appliedFrame = frame;
    }
}

void Fxaa::BeforeReset()
{
    Free(g_copySurface);
    Free(g_copy);
    Free(g_state);
}

bool Fxaa::Active()
{
    return g_appliedFrame + 5 >= g_lastFrame && g_appliedFrame != 0;
}
