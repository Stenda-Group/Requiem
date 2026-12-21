#include "Post.h"
#include "Display.h"
#include "Log.h"
#include "Pattern.h"
#include "Photo.h"
#include "Player.h"
#include "Render.h"
#include "Settings.h"

#include <MinHook.h>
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
    //   c1: 1 / width, 1 / height.  c2: radius, radius², intensity / radius^5, fade distance.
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

    // Photo mode's look: exposure, contrast, saturation, temperature and a filter, then the
    // finish (vignette, grain), after the depth of field when there is one. The cinema bars are
    // the overlay's: the engine still draws a few things after this pass.
    //   c3: exposure (multiplier), contrast, saturation, temperature (-1 cold .. 1 warm).
    //   c4: filter, vignette, grain, a seed for the grain.
    //   c5: the screen's aspect, -, 1 to finish in this pass, 1 for photo mode.
    const char* PHOTO = R"(
float4 photo : register(c3);
float4 photo2 : register(c4);
float4 frame : register(c5);

float3 Filter(float3 c, float f)
{
    float l = Luma(c);
    if (f < 0.5) return c;
    if (f < 1.5) return l.xxx;                                        // black and white
    if (f < 2.5) return lerp(l.xxx, l * float3(1.12, 0.98, 0.78), 0.9); // sepia
    if (f < 3.5)                                                      // red alone: blood, not skin
    {
        float chroma = (c.r - max(c.g, c.b)) / max(c.r, 0.001);
        float red = smoothstep(0.5, 0.75, chroma) * smoothstep(0.06, 0.16, c.r);
        return lerp(l.xxx, c, red);
    }
    if (f < 4.5)                                                      // film: cool shadows, warm lights, faded
    {
        float3 g = c * lerp(float3(0.92, 1.0, 1.07), float3(1.08, 1.0, 0.88), smoothstep(0.15, 0.8, l));
        return 0.035 + g * 0.93;
    }
    return lerp(l.xxx, c, 0.55) * float3(0.9, 0.99, 1.12);           // cold
}

float3 Adjust(float3 c)
{
    c *= photo.x;
    c = (c - 0.45) * photo.y + 0.45;
    float l = Luma(c);
    c = lerp(l.xxx, c, photo.z);
    c *= float3(1 + 0.12 * photo.w, 1 + 0.02 * photo.w, 1 - 0.12 * photo.w);
    return saturate(Filter(saturate(c), photo2.x));
}

float3 Finish(float3 c, float2 uv, float2 pixel)
{
    float2 d = (uv - 0.5) * float2(frame.x, 1) / sqrt(frame.x * frame.x + 1) * 2;
    c *= 1 - photo2.y * smoothstep(0.25, 1.05, dot(d, d));
    float n = frac(sin(dot(pixel + photo2.w, float2(12.9898, 78.233))) * 43758.5453) - 0.5;
    c += n * photo2.z * 0.16 * (1.1 - Luma(c));
    return saturate(c);
}
)";

    // Depth of field (photo mode): each pixel gathers its neighbours along one axis, as far as its
    // circle of confusion; a nearer neighbour counts only if it is blurred enough to reach it, so
    // that a sharp foreground does not bleed into the blurred background.
    //   c6: focus distance (0: the centre of the picture), largest radius in pixels.
    //   c7: one texel along the axis; z = 1 on the second pass (which also finishes the picture).
    const char* DOF_SHADER = R"(
float4 dof : register(c6);
float4 dofAxis : register(c7);
sampler2D sceneMap : register(s0);

float Focus()
{
    if (dof.x > 0) return dof.x;
    float z = DistanceAt(float2(0.5, 0.5));
    z = min(z, DistanceAt(float2(0.49, 0.5)));
    z = min(z, DistanceAt(float2(0.51, 0.5)));
    z = min(z, DistanceAt(float2(0.5, 0.49)));
    z = min(z, DistanceAt(float2(0.5, 0.51)));
    return z;
}

float CocAt(float z, float focus)
{
    return saturate(abs(z - focus) / max(z, 1) * 1.5) * dof.y;
}

float4 main(float2 uv : TEXCOORD0, float2 pixel : VPOS) : COLOR
{
    float focus = Focus();
    float zc = DistanceAt(uv);
    float cc = CocAt(zc, focus);
    float3 total = tex2Dlod(sceneMap, float4(uv, 0, 0)).rgb;
    float weight = 1;
    if (cc > 0.5)
    {
        [unroll] for (int i = -8; i <= 8; ++i)
        {
            if (i != 0)
            {
                float o = i / 8.0 * cc;
                float2 at = uv + dofAxis.xy * o;
                float zs = DistanceAt(at);
                float w = zs < zc - 5 ? saturate(CocAt(zs, focus) - abs(o) + 1) : 1;
                total += tex2Dlod(sceneMap, float4(at, 0, 0)).rgb * w;
                weight += w;
            }
        }
    }
    float3 c = total / weight;
    if (dofAxis.z > 0.5)
        c = Finish(c, uv, pixel);
    return float4(c, 1);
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

float4 main(float2 uv : TEXCOORD0, float2 pixel : VPOS) : COLOR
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
    if (frame.w > 0.5)
        c = Adjust(c);
    if (frame.z > 0.5)
        c = Finish(c, uv, pixel);
    return float4(c, 1);
}
)";

    // The glow (bloom), built on smaller and smaller copies of the picture: the first keeps only
    // what is bright, each one halves the size; then each is laid back, softened, on the one
    // above it (additively), and the largest is added to the picture by the last pass.
    //   c8: one texel of the source, z = 1 on the first copy (only the bright part), w: weight.
    const char* BLOOM_DOWN_SHADER = R"(
sampler2D source : register(s0);
float4 step : register(c8);

float4 main(float2 uv : TEXCOORD0) : COLOR
{
    float2 t = step.xy;
    float3 c = (tex2Dlod(source, float4(uv + t * float2(-1, -1), 0, 0)).rgb +
                tex2Dlod(source, float4(uv + t * float2( 1, -1), 0, 0)).rgb +
                tex2Dlod(source, float4(uv + t * float2(-1,  1), 0, 0)).rgb +
                tex2Dlod(source, float4(uv + t * float2( 1,  1), 0, 0)).rgb) * 0.25;
    if (step.z > 0.5)
    {
        // Only light: a bright lamp, a window, the sun on a white wall. Soft knee, so that
        // nothing pops in or out as the camera turns.
        float l = max(c.r, max(c.g, c.b));
        float k = saturate((l - 0.55) / 0.45);
        c *= k * k;
    }
    return float4(c, 1);
}
)";

    const char* BLOOM_UP_SHADER = R"(
sampler2D source : register(s0);
float4 step : register(c8);

float4 main(float2 uv : TEXCOORD0) : COLOR
{
    // A 3 x 3 tent on the smaller copy, laid on the larger one by additive blending.
    float2 t = step.xy;
    float3 c = tex2Dlod(source, float4(uv, 0, 0)).rgb * 4;
    c += (tex2Dlod(source, float4(uv + float2(-t.x, 0), 0, 0)).rgb + tex2Dlod(source, float4(uv + float2(t.x, 0), 0, 0)).rgb +
          tex2Dlod(source, float4(uv + float2(0, -t.y), 0, 0)).rgb + tex2Dlod(source, float4(uv + float2(0, t.y), 0, 0)).rgb) * 2;
    c += tex2Dlod(source, float4(uv + t * float2(-1, -1), 0, 0)).rgb + tex2Dlod(source, float4(uv + t * float2(1, -1), 0, 0)).rgb +
         tex2Dlod(source, float4(uv + t * float2(-1, 1), 0, 0)).rgb + tex2Dlod(source, float4(uv + t * float2(1, 1), 0, 0)).rgb;
    return float4(c / 16 * step.w, step.z); // alpha: the share laid on the larger copy (local contrast)
}
)";

    // The level's colour filter dosed: the scene as it was before the engine's filter, mixed
    // with what the filter made of it.  c9: how much of the filter is kept (1: all of it).
    const char* MIX_SHADER = R"(
sampler2D sceneMap : register(s0);
sampler2D beforeMap : register(s1);
float4 dose : register(c9);

float4 main(float2 uv : TEXCOORD0) : COLOR
{
    return float4(lerp(tex2Dlod(beforeMap, float4(uv, 0, 0)).rgb, tex2Dlod(sceneMap, float4(uv, 0, 0)).rgb, dose.x), 1);
}
)";

    // The very last pass, after the engine's own effects (its colour curves, its blur of the
    // distance, its glow): contrast adaptive sharpening, after AMD's FidelityFX CAS (sharpens
    // where the texture is soft, less where it already has contrast, so edges do not ring),
    // then the glow added.
    // Then the tone: local contrast ("clarity", the pixel against a wide blur of its
    // surroundings), a gentle S-curve on the luminance, and vibrance (colour added where there is
    // little, skin spared). The glow comes last.
    //   c8: 1 / width, 1 / height, sharpening (0..1), glow strength.
    //   c10: clarity, vibrance, contrast (0..1).
    const char* FINISH_SHADER = R"(
sampler2D sceneMap : register(s0);
sampler2D localMap : register(s2);
sampler2D glowMap : register(s3);
float4 finish : register(c8);
float4 tone : register(c10);

float3 At(float2 uv) { return tex2Dlod(sceneMap, float4(uv, 0, 0)).rgb; }
float Luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }

float4 main(float2 uv : TEXCOORD0) : COLOR
{
    float2 t = finish.xy;
    float3 e = At(uv);
    float3 c = e;
    if (finish.z < 0) // test view: the glow alone
        return float4(saturate(tex2Dlod(glowMap, float4(uv, 0, 0)).rgb * finish.w), 1);
    if (finish.z > 0)
    {
        float3 b = At(uv + float2(0, -t.y)), d = At(uv + float2(-t.x, 0));
        float3 f = At(uv + float2(t.x, 0)), h = At(uv + float2(0, t.y));
        float3 a = At(uv + float2(-t.x, -t.y)), g = At(uv + float2(-t.x, t.y));
        float3 i = At(uv + float2(t.x, -t.y)), j = At(uv + float2(t.x, t.y));
        float3 mn = min(min(min(d, e), min(f, b)), h);
        float3 mx = max(max(max(d, e), max(f, b)), h);
        mn += min(mn, min(min(a, g), min(i, j)));
        mx += max(mx, max(max(a, g), max(i, j)));
        float3 amp = sqrt(saturate(min(mn, 2 - mx) / max(mx, 0.0001)));
        float3 w = amp * (-1 / lerp(8, 5, finish.z));
        c = saturate((b * w + d * w + f * w + h * w + e) / (1 + 4 * w));
    }
    if (tone.x > 0)
    {
        // Clarity: the difference to the surroundings, softly limited so that a strong edge
        // gets no halo, and kept off the deepest blacks and brightest whites.
        float l = Luma(c);
        float d = l - Luma(tex2Dlod(localMap, float4(uv, 0, 0)).rgb);
        d = d / (1 + abs(d) * 6);
        float room = saturate(min(l, 1 - l) * 4);
        float nl = l + d * tone.x * 1.2 * room;
        c = l > 0.0001 ? c * (nl / l) : c + nl;
    }
    if (tone.z > 0)
    {
        // An S-curve around a dark middle grey (the game is dark: 0.35 rather than 0.5).
        float l = Luma(c);
        const float p = 0.25;
        float a = 1 + tone.z * 0.6;
        float nl = l < p ? p * pow(saturate(l / p), a) : 1 - (1 - p) * pow(saturate((1 - l) / (1 - p)), a);
        c = l > 0.0001 ? c * (nl / l) : c;
    }
    if (tone.y > 0)
    {
        // Vibrance: dull colours gain more than vivid ones; skin (red over green over blue,
        // moderately saturated) gains little.
        float mx = max(c.r, max(c.g, c.b)), mn = min(c.r, min(c.g, c.b));
        float sat = mx > 0.0001 ? (mx - mn) / mx : 0;
        float skin = smoothstep(0.0, 0.06, c.r - c.g) * smoothstep(0.0, 0.06, c.g - c.b) * (1 - smoothstep(0.35, 0.6, sat));
        float gain = tone.y * 0.6 * (1 - sat) * (1 - 0.75 * skin);
        float l = Luma(c);
        c = lerp(l.xxx, c, 1 + gain);
    }
    c = saturate(c);
    if (finish.w > 0)
    {
        float3 glow = tex2Dlod(glowMap, float4(uv, 0, 0)).rgb * finish.w;
        c = 1 - (1 - c) * (1 - saturate(glow)); // screen: the glow brightens, never clips to white
    }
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
    constexpr float AO_RADIUS = 40.f;      // world units (centimetres): how far around a pixel
    constexpr float AO_INTENSITY = 0.6f;   // how dark a fully enclosed corner gets, before the strength setting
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
    IDirect3DTexture9* g_lastDepth = nullptr;   // the last of them bound (not owned)
    unsigned long long g_lastDepthFrame = ~0ull; // during that frame
    // The engine has two of them at the screen's size, and the one bound when it copies the
    // scene is not always the one it drew the scene into (that one read empty: no occlusion at
    // all). The scene's is the one that received the most draws during the frame.
    IDirect3DTexture9* g_boundDepth = nullptr;    // ours bound now, if any
    struct DepthDraws
    {
        IDirect3DTexture9* texture;
        unsigned draws;
    };
    DepthDraws g_draws[4] = {};
    unsigned long long g_drawsFrame = ~0ull;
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
    IDirect3DPixelShader9* g_dofShader = nullptr;
    IDirect3DTexture9* g_photo[2] = {}; // photo mode's depth of field: the graded scene, then blurred along x
    IDirect3DSurface9* g_photoSurface[2] = {};
    IDirect3DPixelShader9* g_bloomDownShader = nullptr;
    IDirect3DPixelShader9* g_bloomUpShader = nullptr;
    IDirect3DPixelShader9* g_finishShader = nullptr;
    constexpr int BLOOM_LEVELS = 5;            // half the screen down to a 32nd
    IDirect3DTexture9* g_bloom[BLOOM_LEVELS] = {};
    IDirect3DSurface9* g_bloomSurface[BLOOM_LEVELS] = {};
    UINT g_bloomWidth[BLOOM_LEVELS] = {}, g_bloomHeight[BLOOM_LEVELS] = {};
    unsigned long long g_finishedFrame = 0;     // the last frame the finish was drawn on
    IDirect3DPixelShader9* g_mixShader = nullptr;
    IDirect3DTexture9* g_mixed = nullptr;       // the scene with the level's filter dosed
    IDirect3DSurface9* g_mixedSurface = nullptr;
    constexpr int LOCAL_LEVELS = 4;             // the wide blur for local contrast: a half down to a 16th
    IDirect3DTexture9* g_local[LOCAL_LEVELS] = {};
    IDirect3DSurface9* g_localSurface[LOCAL_LEVELS] = {};
    UINT g_localWidth[LOCAL_LEVELS] = {}, g_localHeight[LOCAL_LEVELS] = {};
    IDirect3DTexture9* g_before = nullptr;      // the scene as the engine's filter received it
    IDirect3DSurface9* g_beforeSurface = nullptr;
    unsigned long long g_beforeFrame = 0;       // the frame g_before was kept on
    bool g_inEngineFilter = false;              // inside ZPostFilterWintelD3D::Update
    bool g_gameEffect = false;                  // the engine's filter shows an effect (trail, finish)
    unsigned long long g_filterFrame = 0;       // the last mission frame the engine's filter ran
    int g_framesWithoutFilter = 0;              // mission frames in a row without it
    float g_dose = 1.f;                         // how much of the level's filter is kept, eased
    IDirect3DVertexShader9* g_vertex = nullptr;
    IDirect3DStateBlock9* g_state = nullptr;
    IDirect3DDevice9* g_device = nullptr;
    bool g_failed = false;
    unsigned long long g_lastFrame = 0, g_appliedFrame = 0, g_occludedFrame = 0;
    // The occlusion is drawn at half the width and height (a quarter of the pixels) when asked, or
    // on its own when the card spends too long on our first passes (g_aoAutoHalf, until the
    // resolution changes): the blur that follows hides the difference.
    bool g_aoHalf = false, g_aoAutoHalf = false;
    UINT g_aoWidth = 0, g_aoHeight = 0;
    constexpr double AO_AUTO_HALF_MS = 1.5;  // our first passes' mean cost beyond which "automatic" halves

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

    bool Target(IDirect3DDevice9* device, D3DFORMAT format, IDirect3DTexture9*& texture, IDirect3DSurface9*& surface,
                UINT width = 0, UINT height = 0)
    {
        if (texture)
            return true;
        if (FAILED(device->CreateTexture(width ? width : g_width, width ? height : g_height, 1, D3DUSAGE_RENDERTARGET,
                                         format, D3DPOOL_DEFAULT,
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
            Free(g_photoSurface[i]);
            Free(g_photo[i]);
        }
        for (int i = 0; i < BLOOM_LEVELS; ++i)
        {
            Free(g_bloomSurface[i]);
            Free(g_bloom[i]);
        }
        Free(g_beforeSurface);
        Free(g_before);
        g_beforeFrame = 0;
        Free(g_mixedSurface);
        Free(g_mixed);
        for (int i = 0; i < LOCAL_LEVELS; ++i)
        {
            Free(g_localSurface[i]);
            Free(g_local[i]);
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
            g_aoShader = g_blurShader = g_finalShader = g_dofShader = nullptr;
            g_photo[0] = g_photo[1] = nullptr;
            g_photoSurface[0] = g_photoSurface[1] = nullptr;
            g_bloomDownShader = g_bloomUpShader = g_finishShader = nullptr;
            g_before = nullptr;
            g_beforeSurface = nullptr;
            g_mixShader = nullptr;
            g_mixed = nullptr;
            g_mixedSurface = nullptr;
            for (int i = 0; i < LOCAL_LEVELS; ++i)
            {
                g_local[i] = nullptr;
                g_localSurface[i] = nullptr;
            }
            for (int i = 0; i < BLOOM_LEVELS; ++i)
            {
                g_bloom[i] = nullptr;
                g_bloomSurface[i] = nullptr;
            }
            g_vertex = nullptr;
            g_state = nullptr;
            g_device = device;
        }
        if (!g_finalShader)
        {
            const std::string common = COMMON;
            g_aoShader = PixelShader(device, common + AO_SHADER, "Ambient occlusion");
            g_blurShader = PixelShader(device, common + BLUR + BLUR_SHADER, "Blur");
            g_finalShader = PixelShader(device, common + BLUR + PHOTO + FINAL_SHADER, "Grading");
            g_dofShader = PixelShader(device, common + PHOTO + DOF_SHADER, "Depth of field");
            g_bloomDownShader = PixelShader(device, BLOOM_DOWN_SHADER, "Glow (down)");
            g_bloomUpShader = PixelShader(device, BLOOM_UP_SHADER, "Glow (up)");
            g_finishShader = PixelShader(device, FINISH_SHADER, "Sharpening");
            g_mixShader = PixelShader(device, MIX_SHADER, "Level filter");
            if (ID3DBlob* vs = Compile(VERTEX_SHADER, "vs_3_0", "Quad"))
            {
                device->CreateVertexShader(static_cast<const DWORD*>(vs->GetBufferPointer()), &g_vertex);
                vs->Release();
            }
            if (!g_aoShader || !g_blurShader || !g_finalShader || !g_dofShader || !g_bloomDownShader ||
                !g_bloomUpShader || !g_finishShader || !g_mixShader || !g_vertex)
            {
                Free(g_mixShader);
                Free(g_bloomDownShader);
                Free(g_bloomUpShader);
                Free(g_finishShader);
                Free(g_aoShader);
                Free(g_blurShader);
                Free(g_finalShader);
                Free(g_dofShader);
                Free(g_vertex);
                g_failed = true;
                return false;
            }
            Log::Write("Post: ambient occlusion and grading ready");
        }
        if (!g_state && FAILED(device->CreateStateBlock(D3DSBT_ALL, &g_state)))
            return false;
        if (g_width != desc.Width || g_height != desc.Height || g_format != desc.Format)
        {
            FreeTargets();
            g_aoAutoHalf = false; // measured again at the new size
        }
        g_width = desc.Width;
        g_height = desc.Height;
        g_format = desc.Format;
        const int resolution = Config::Get().aoResolution;
        const bool half = resolution == 2 || (resolution == 0 && g_aoAutoHalf);
        if (half != g_aoHalf)
            for (int i = 0; i < 2; ++i)
            {
                Free(g_aoSurface[i]);
                Free(g_ao[i]);
            }
        g_aoHalf = half;
        g_aoWidth = half ? (g_width + 1) / 2 : g_width;
        g_aoHeight = half ? (g_height + 1) / 2 : g_height;
        return Target(device, desc.Format, g_copy, g_copySurface) &&
               Target(device, D3DFMT_A8R8G8B8, g_ao[0], g_aoSurface[0], g_aoWidth, g_aoHeight) &&
               Target(device, D3DFMT_A8R8G8B8, g_ao[1], g_aoSurface[1], g_aoWidth, g_aoHeight);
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

    void LinearSampler(IDirect3DDevice9* device, const Fxaa::Originals& o, DWORD stage, IDirect3DBaseTexture9* texture)
    {
        Sampler(device, o, stage, texture);
        o.SetSamplerState(device, stage, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        o.SetSamplerState(device, stage, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    }

    void Pass(IDirect3DDevice9* device, IDirect3DSurface9* target, IDirect3DPixelShader9* shader, UINT width = 0,
              UINT height = 0)
    {
        if (!width)
        {
            width = g_width;
            height = g_height;
        }
        device->SetRenderTarget(0, target);
        const D3DVIEWPORT9 viewport{0, 0, width, height, 0.f, 1.f};
        device->SetViewport(&viewport);
        const float halfPixel[4] = {-1.f / width, 1.f / height, 0.f, 0.f};
        device->SetVertexShaderConstantF(0, halfPixel, 1);
        device->SetPixelShader(shader);
        const Vertex quad[4] = {{-1.f, 1.f, 0.f, 0.f, 0.f},
                                {1.f, 1.f, 0.f, 1.f, 0.f},
                                {-1.f, -1.f, 0.f, 0.f, 1.f},
                                {1.f, -1.f, 0.f, 1.f, 1.f}};
        device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
    }

    // --- What the passes cost on the graphics card ----------------------------------------
    // Four marks a frame (D3D9 timestamp queries): before our first passes, after them (FXAA and
    // Instinct included), at the start of the finish and at its end; between the second and the
    // third runs the engine's own filter. Read four frames later without waiting, averaged over
    // 600 frames and logged (at most every 30 s).
    struct GpuFrame
    {
        IDirect3DQuery9* disjoint = nullptr;
        IDirect3DQuery9* frequency = nullptr;
        IDirect3DQuery9* mark[4] = {};
        unsigned mask = 0;
        bool open = false;
    };
    GpuFrame g_gpu[4];
    unsigned long long g_gpuFrame = ~0ull;
    double g_gpuSum[3] = {};
    int g_gpuCount = 0;
    DWORD g_gpuLogged = 0;
    bool g_gpuFailed = false;

    void FreeTiming()
    {
        for (GpuFrame& f : g_gpu)
        {
            Free(f.disjoint);
            Free(f.frequency);
            for (auto& m : f.mark)
                Free(m);
            f.mask = 0;
            f.open = false;
        }
        g_gpuFrame = ~0ull;
    }

    void Collect(GpuFrame& f)
    {
        if (f.mask != 0xF)
            return;
        BOOL disjoint = TRUE;
        UINT64 frequency = 0, t[4] = {};
        if (f.disjoint->GetData(&disjoint, sizeof(disjoint), 0) != S_OK || disjoint ||
            f.frequency->GetData(&frequency, sizeof(frequency), 0) != S_OK || !frequency)
            return;
        for (int i = 0; i < 4; ++i)
            if (f.mark[i]->GetData(&t[i], sizeof(t[i]), 0) != S_OK)
                return;
        for (int i = 0; i < 3; ++i)
            g_gpuSum[i] += double(t[i + 1] - t[i]) * 1000.0 / double(frequency);
        if (++g_gpuCount >= 600)
        {
            // "Automatic": a card that spends too long on our first passes gets the occlusion at half size.
            const double first = g_gpuSum[0] / g_gpuCount;
            if (!g_aoHalf && !g_aoAutoHalf && Config::Get().aoResolution == 0 &&
                g_occludedFrame + 5 >= g_lastFrame && first > AO_AUTO_HALF_MS)
            {
                g_aoAutoHalf = true;
                Log::Write("Post: %.2f ms for our first passes at %ux%u: the occlusion is drawn at half size from now on",
                           first, g_width, g_height);
            }
            if (!g_gpuLogged || GetTickCount() - g_gpuLogged > 30000)
            {
                g_gpuLogged = GetTickCount();
                Log::Write("Post: on the graphics card, %.2f ms for occlusion, grading and smoothing, %.2f ms for "
                           "the engine's filter, %.2f ms for Requiem's finish (%ux%u, mean of %d frames)",
                           g_gpuSum[0] / g_gpuCount, g_gpuSum[1] / g_gpuCount, g_gpuSum[2] / g_gpuCount, g_width,
                           g_height, g_gpuCount);
            }
            g_gpuSum[0] = g_gpuSum[1] = g_gpuSum[2] = 0.0;
            g_gpuCount = 0;
        }
    }

    void GpuMark(IDirect3DDevice9* device, int index)
    {
        if (g_gpuFailed || !device)
            return;
        const unsigned long long frame = Render::Get().frames;
        if (frame != g_gpuFrame)
        {
            if (g_gpuFrame != ~0ull)
            {
                GpuFrame& previous = g_gpu[g_gpuFrame % 4];
                if (previous.open)
                {
                    previous.disjoint->Issue(D3DISSUE_END);
                    previous.open = false;
                }
            }
            g_gpuFrame = frame;
            GpuFrame& f = g_gpu[frame % 4];
            Collect(f);
            if (!f.disjoint)
            {
                bool ok = SUCCEEDED(device->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT, &f.disjoint)) &&
                          SUCCEEDED(device->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ, &f.frequency));
                for (auto& m : f.mark)
                    ok = ok && SUCCEEDED(device->CreateQuery(D3DQUERYTYPE_TIMESTAMP, &m));
                if (!ok)
                {
                    FreeTiming();
                    g_gpuFailed = true;
                    Log::Write("Post: the graphics card does not time its work (no timestamp queries)");
                    return;
                }
            }
            f.mask = 0;
            f.disjoint->Issue(D3DISSUE_BEGIN);
            f.frequency->Issue(D3DISSUE_END);
            f.open = true;
        }
        GpuFrame& f = g_gpu[frame % 4];
        if (!(f.mask & (1u << index)))
        {
            f.mark[index]->Issue(D3DISSUE_END);
            f.mask |= 1u << index;
        }
    }

    bool Chain(IDirect3DDevice9* device, IDirect3DTexture9** textures, IDirect3DSurface9** surfaces, UINT* widths,
               UINT* heights, int levels)
    {
        for (int i = 0; i < levels; ++i)
        {
            widths[i] = std::max(1u, g_width >> (i + 1));
            heights[i] = std::max(1u, g_height >> (i + 1));
            if (!textures[i] &&
                (FAILED(device->CreateTexture(widths[i], heights[i], 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8,
                                              D3DPOOL_DEFAULT, &textures[i], nullptr)) ||
                 FAILED(textures[i]->GetSurfaceLevel(0, &surfaces[i]))))
            {
                Free(textures[i]);
                return false;
            }
        }
        return true;
    }

    // Draws the passes into the scene; "depth" is null when only the colours are done.
    void Draw(IDirect3DDevice9* device, IDirect3DSurface9* scene, IDirect3DTexture9* depth, const Fxaa::Originals& o)
    {
        const Settings& s = Config::Get();
        float sx = 0.f, sy = 0.f, dz = 0.f, dw = 0.f;
        const bool projected = Display::Projection(sx, sy), terms = Display::DepthTerms(dz, dw);
        const bool occlusion = depth && s.ambientOcclusion && projected && terms;
        const bool photo = Photo::Active();
        const bool blur = photo && s.photoDof && s.photoAperture > 0.f && depth && projected && terms &&
                          Target(device, g_format, g_photo[0], g_photoSurface[0]) &&
                          Target(device, g_format, g_photo[1], g_photoSurface[1]);
        static int logged = -1; // what was logged last: 0 colours only, 1 with occlusion
        if (logged != int(occlusion))
        {
            logged = int(occlusion);
            Log::Write("Post: depth %s, projection %.3f %.3f, depth terms %.6f %.3f: %s", depth ? "found" : "not bound",
                       sx, sy, dz, dw, occlusion ? "occlusion and colours" : "colours only");
        }

        GpuMark(device, 0);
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
        Sampler(device, o, 2, occlusion || blur ? depth : nullptr);

        // Photo mode's look (c3 to c6).
        {
            const float photoLook[4] = {std::pow(2.f, s.photoExposure), 1.f + s.photoContrast * 0.6f,
                                        1.f + s.photoSaturation, s.photoTemperature};
            const float photoFinish[4] = {float(s.photoFilter), s.photoVignette, s.photoGrain,
                                          float(GetTickCount() % 1000)};
            const float framing[4] = {float(g_width) / float(g_height), 0.f,
                                      photo && !blur ? 1.f : 0.f, photo ? 1.f : 0.f};
            const float dof[4] = {s.photoAutoFocus ? 0.f : s.photoFocus * 100.f,
                                  s.photoAperture * 16.f * std::max(1.f, g_height / 1080.f), 0.f, 0.f};
            device->SetPixelShaderConstantF(3, photoLook, 1);
            device->SetPixelShaderConstantF(4, photoFinish, 1);
            device->SetPixelShaderConstantF(5, framing, 1);
            device->SetPixelShaderConstantF(6, dof, 1);
        }

        if (occlusion)
        {
            const float texel[4] = {1.f / g_aoWidth, 1.f / g_aoHeight, 0.f, 0.f};
            const float r = AO_RADIUS;
            // At half size the coarser samples and the filtered read lighten it a little.
            const float intensity = AO_INTENSITY * (g_aoHalf ? 1.1f : 1.f);
            // SAO's sum is in 1 / length (v.n / v.v): written for metres, in the game's centimetres it
            // came out 60 times too weak, and no corner darkened at all. Multiplied by the radius, it
            // no longer depends on the unit.
            const float ao[4] = {r, r * r, intensity / (r * r * r * r * r), AO_FADE};
            device->SetPixelShaderConstantF(1, texel, 1);
            device->SetPixelShaderConstantF(2, ao, 1);
            Pass(device, g_aoSurface[0], g_aoShader, g_aoWidth, g_aoHeight);

            const float alongX[4] = {1.f / g_aoWidth, 0.f, 0.f, 0.f};
            device->SetPixelShaderConstantF(1, alongX, 1);
            Sampler(device, o, 1, g_ao[0]);
            Pass(device, g_aoSurface[1], g_blurShader, g_aoWidth, g_aoHeight);
        }

        // The second half of the blur runs at full size in the final pass; a half-size occlusion
        // is read filtered there, so that its pixels do not show as blocks.
        const float alongY[4] = {0.f, 1.f / g_aoHeight, 0.f, 0.f};
        const float look[4] = {occlusion ? std::clamp(s.aoStrength, 0, 200) / 100.f : 0.f,
                               s.colourGrading ? std::clamp(s.gradingStrength, 0, 200) / 100.f : 0.f,
                               s.postTest == "ao" ? 1.f : s.postTest == "depth" ? 2.f : 0.f, 0.f};
        device->SetPixelShaderConstantF(1, alongY, 1);
        device->SetPixelShaderConstantF(2, look, 1);
        Sampler(device, o, 0, g_copy);
        if (occlusion && g_aoHalf)
            LinearSampler(device, o, 1, g_ao[1]);
        else
            Sampler(device, o, 1, occlusion ? g_ao[1] : nullptr);
        Pass(device, blur ? g_photoSurface[0] : scene, g_finalShader);

        if (blur)
        {
            const float alongX[4] = {1.f / g_width, 0.f, 0.f, 0.f};
            const float alongYLast[4] = {0.f, 1.f / g_height, 1.f, 0.f};
            Sampler(device, o, 1, nullptr);
            device->SetPixelShaderConstantF(7, alongX, 1);
            Sampler(device, o, 0, g_photo[0]);
            Pass(device, g_photoSurface[1], g_dofShader);
            device->SetPixelShaderConstantF(7, alongYLast, 1);
            Sampler(device, o, 0, g_photo[1]);
            Pass(device, scene, g_dofShader);
        }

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

    // The finish, after the engine's post filter: the level's filter dosed, the glow and the wide
    // blur for local contrast, then sharpening and tone in one pass.
    void Finish(IDirect3DDevice9* device, IDirect3DSurface9* scene, const Fxaa::Originals& o, float sharpness,
                float glow, float kept, float tone[4])
    {
        GpuMark(device, 2);
        if (glow > 0.f && !Chain(device, g_bloom, g_bloomSurface, g_bloomWidth, g_bloomHeight, BLOOM_LEVELS))
            glow = 0.f;
        if (tone[0] > 0.f && !Chain(device, g_local, g_localSurface, g_localWidth, g_localHeight, LOCAL_LEVELS))
            tone[0] = 0.f;

        g_state->Capture();
        IDirect3DSurface9* target = nullptr;
        IDirect3DSurface9* depthSurface = nullptr;
        device->GetRenderTarget(0, &target);
        device->GetDepthStencilSurface(&depthSurface);
        device->SetDepthStencilSurface(nullptr);
        device->SetVertexShader(g_vertex);
        device->SetFVF(D3DFVF_XYZ | D3DFVF_TEX1);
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
        for (DWORD stage = 1; stage < 4; ++stage)
            o.SetTexture(device, stage, nullptr);

        // The level's filter dosed, once, into the picture every pass below reads.
        IDirect3DTexture9* base = g_copy;
        if (kept < 0.999f && g_before && Target(device, g_format, g_mixed, g_mixedSurface))
        {
            const float dose[4] = {kept, 0.f, 0.f, 0.f};
            device->SetPixelShaderConstantF(9, dose, 1);
            Sampler(device, o, 0, g_copy);
            Sampler(device, o, 1, g_before);
            Pass(device, g_mixedSurface, g_mixShader);
            o.SetTexture(device, 1, nullptr);
            base = g_mixed;
        }

        if (tone[0] > 0.f)
        {
            // The wide blur: halved down to a 16th, then each smaller copy laid at half weight on
            // the one above, down to the quarter, which the last pass reads.
            for (int i = 0; i < LOCAL_LEVELS; ++i)
            {
                const UINT sw = i ? g_localWidth[i - 1] : g_width, sh = i ? g_localHeight[i - 1] : g_height;
                const float step[4] = {1.f / sw, 1.f / sh, 0.f, 1.f};
                device->SetPixelShaderConstantF(8, step, 1);
                LinearSampler(device, o, 0, i ? static_cast<IDirect3DBaseTexture9*>(g_local[i - 1]) : base);
                Pass(device, g_localSurface[i], g_bloomDownShader, g_localWidth[i], g_localHeight[i]);
            }
            device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
            for (int i = LOCAL_LEVELS - 2; i >= 1; --i)
            {
                o.SetTexture(device, 0, nullptr);
                const float step[4] = {1.f / g_localWidth[i + 1], 1.f / g_localHeight[i + 1], 0.5f, 1.f};
                device->SetPixelShaderConstantF(8, step, 1);
                LinearSampler(device, o, 0, g_local[i + 1]);
                Pass(device, g_localSurface[i], g_bloomUpShader, g_localWidth[i], g_localHeight[i]);
            }
            device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        }

        if (glow > 0.f)
        {
            // Down: the bright part at half size, then halved again and again.
            for (int i = 0; i < BLOOM_LEVELS; ++i)
            {
                const UINT sw = i ? g_bloomWidth[i - 1] : g_width, sh = i ? g_bloomHeight[i - 1] : g_height;
                const float step[4] = {0.5f / sw * 2.f, 0.5f / sh * 2.f, i ? 0.f : 1.f, 1.f};
                device->SetPixelShaderConstantF(8, step, 1);
                LinearSampler(device, o, 0, i ? static_cast<IDirect3DBaseTexture9*>(g_bloom[i - 1]) : base);
                Pass(device, g_bloomSurface[i], g_bloomDownShader, g_bloomWidth[i], g_bloomHeight[i]);
            }
            // Up: each smaller copy laid on the one above it, the wider rings a little fainter.
            device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
            device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
            device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
            for (int i = BLOOM_LEVELS - 2; i >= 0; --i)
            {
                o.SetTexture(device, 0, nullptr); // the target was the source of the pass before
                const float step[4] = {1.f / g_bloomWidth[i + 1], 1.f / g_bloomHeight[i + 1], 0.f, 0.8f};
                device->SetPixelShaderConstantF(8, step, 1);
                LinearSampler(device, o, 0, g_bloom[i + 1]);
                Pass(device, g_bloomSurface[i], g_bloomUpShader, g_bloomWidth[i], g_bloomHeight[i]);
            }
            device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        }

        const float finish[4] = {1.f / g_width, 1.f / g_height, sharpness, glow * 0.35f};
        device->SetPixelShaderConstantF(8, finish, 1);
        device->SetPixelShaderConstantF(10, tone, 1);
        Sampler(device, o, 0, base);
        LinearSampler(device, o, 2, tone[0] > 0.f ? g_local[1] : nullptr);
        LinearSampler(device, o, 3, glow > 0.f ? g_bloom[0] : nullptr);
        Pass(device, scene, g_finishShader);
        GpuMark(device, 3);

        for (DWORD stage = 0; stage < 4; ++stage)
            o.SetTexture(device, stage, nullptr);
        device->SetRenderTarget(0, target);
        device->SetDepthStencilSurface(depthSurface);
        Free(target);
        Free(depthSurface);
        g_state->Apply();
    }

    // --- The engine's post filter (ZPostFilterWintelD3D in ReHitman) ------------------------
    // Its Update draws, on the scene, the level's colour curves, its blur of the distance, its
    // glow, its trail of the last frames and its noise, then the scene is finished: the HUD
    // comes after. Requiem's finish goes right after it.
    //   +0x10 m_fDepthBlur (verified by SetDepthBlurriness), +0x14 m_fLastBlur,
    //   +0x18 m_fLastBlendAmountLastBuffer, +0x30 m_fFinishBlendAmount, +0x38 m_fFinishBlur,
    //   +0x58 m_fNoiseScale, +0x70 m_fBloomAmount, +0x74 m_fBloomBlurriness,
    //   +0x78 m_fHeatShimmerSpeed (verified by SetHeatShimmerSpeed).
    using FnUpdate = void(__fastcall*)(void* self, void* edx, void* view);
    FnUpdate o_Update = nullptr;

    float Field(void* self, size_t offset)
    {
        return *reinterpret_cast<float*>(static_cast<uint8_t*>(self) + offset);
    }

    void DescribeEngineFilter(void* self)
    {
        static float last[8] = {-1.f};
        static const size_t OFFSETS[8] = {0x10, 0x14, 0x18, 0x30, 0x38, 0x58, 0x70, 0x74};
        bool changed = false;
        for (int i = 0; i < 8; ++i)
            if (std::fabs(Field(self, OFFSETS[i]) - last[i]) > 0.01f)
                changed = true;
        static DWORD lastLog = 0;
        if (!changed || GetTickCount() - lastLog < 2000)
            return;
        lastLog = GetTickCount();
        for (int i = 0; i < 8; ++i)
            last[i] = Field(self, OFFSETS[i]);
        Log::Write("Engine post filter: distance blur %.2f, trail %.2f (blur %.2f), finish %.2f (blur %.2f), "
                   "noise %.2f, glow %.2f (blur %.2f)",
                   last[0], last[2], last[1], last[3], last[4], last[5], last[6], last[7]);
    }

    void __fastcall h_Update(void* self, void* edx, void* view)
    {
        const Settings& s = Config::Get();
        const bool mission = Player::InMission();
        float* distanceBlur = reinterpret_cast<float*>(static_cast<uint8_t*>(self) + 0x10);
        const float kept = *distanceBlur;
        const bool cut = mission && !s.engineBlur;
        if (mission)
            DescribeEngineFilter(self);
        if (cut)
            *distanceBlur = 0.f;
        // The trail of the last frames and the "finish" are off in ordinary play: on, they are an
        // effect of the game (death, a blow, a drug), which keeps the whole filter.
        g_gameEffect = mission && (std::fabs(Field(self, 0x18)) > 0.001f || std::fabs(Field(self, 0x30)) > 0.001f);
        if (mission)
            g_filterFrame = Render::Get().frames;
        g_inEngineFilter = true;
        if (!(mission && s.postTest == "noengine")) // test view: the scene without the engine's filter
            o_Update(self, edx, view);
        g_inEngineFilter = false;
        if (cut)
            *distanceBlur = kept;
        if (mission)
            Post::AfterFilter();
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
            if (g_lastDepth == it->texture)
                g_lastDepth = nullptr;
            if (g_boundDepth == it->texture)
                g_boundDepth = nullptr;
            for (auto& d : g_draws)
                if (d.texture == it->texture)
                    d = {};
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
        !((s.ambientOcclusion && s.aoStrength > 0) || (s.colourGrading && s.gradingStrength > 0) || Photo::Active()))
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
    // Otherwise the last of ours bound during this frame: the engine may have bound another depth
    // buffer (or none) by the time it copies the scene, and that one keeps what was drawn.
    IDirect3DTexture9* depth = nullptr;
    IDirect3DSurface9* bound = nullptr;
    D3DSURFACE_DESC boundDesc{};
    if (SUCCEEDED(device->GetDepthStencilSurface(&bound)) && bound)
    {
        for (const Depth& d : g_depths)
            if (d.surface == bound)
                depth = d.texture;
        if (!depth)
            bound->GetDesc(&boundDesc);
        bound->Release();
    }
    const bool earlier = !depth && g_lastDepth && g_lastDepthFrame == frame;
    if (earlier)
        depth = g_lastDepth;
    // The one that received the most draws this frame, if it is not that one.
    IDirect3DTexture9* most = nullptr;
    unsigned mostDraws = 0, boundDraws = 0;
    if (g_drawsFrame == frame)
        for (const auto& d : g_draws)
        {
            if (d.texture && d.draws > mostDraws)
                most = d.texture, mostDraws = d.draws;
            if (d.texture && d.texture == depth)
                boundDraws = d.draws;
        }
    const bool swapped = most && most != depth;
    if (swapped)
    {
        static bool told = false;
        if (!told)
        {
            told = true;
            Log::Write("Post: the scene's depth is the one drawn into (%u draws), not the one bound (%u)", mostDraws,
                       boundDraws);
        }
        depth = most;
    }
    static int said = -1; // what was logged last: 0 bound, 1 bound earlier in the frame, 2 none of ours
    const int now = !depth ? 2 : earlier ? 1 : 0;
    if (now != said)
    {
        said = now;
        if (now == 2)
            Log::Write("Post: no readable depth this frame (%d made readable; bound now: %s %ux%u, format %d)",
                       int(g_depths.size()), bound ? "another" : "none", boundDesc.Width, boundDesc.Height,
                       int(boundDesc.Format));
        else
            Log::Write("Post: the scene's depth read %s", earlier ? "from earlier in the frame" : "as bound");
    }
    if (Prepare(device, desc) &&
        SUCCEEDED(originals.StretchRect(device, source, nullptr, g_copySurface, nullptr, D3DTEXF_NONE)))
    {
        Draw(device, source, depth, originals);
        g_appliedFrame = frame;
    }
}

bool Post::Install()
{
    const Pattern::Region image = Pattern::GameImage();
    void* const* table = Pattern::Vtable(image, "ZPostFilterWintelD3D");
    if (!table)
    {
        Log::Write("Post: the engine's post filter not found: no sharpening nor glow");
        return false;
    }
    // Slot 2: Update(ZRenderViewBase*), after the destructor and Flush.
    MH_STATUS st = MH_CreateHook(table[2], reinterpret_cast<void*>(&h_Update), reinterpret_cast<void**>(&o_Update));
    if (st == MH_OK)
        st = MH_EnableHook(table[2]);
    Log::Write("Hook %-34s %s (%s)", "ZPostFilterWintelD3D::Update", st == MH_OK ? "installed" : "FAILED",
               MH_StatusToString(st));
    return st == MH_OK;
}

void Post::AfterFilter()
{
    const Settings& s = Config::Get();
    const unsigned long long frame = Render::Get().frames;
    const float sharpness = s.sharpen ? std::clamp(s.sharpenStrength, 0, 100) / 100.f : 0.f;
    const float glow = s.bloom ? std::clamp(s.bloomStrength, 0, 200) / 100.f : 0.f;
    IDirect3DDevice9* device = Render::Get().device;
    // The level's filter: eased towards its dose (half a second), all of it during a game effect
    // or when the scene before it was not kept this frame.
    static DWORD lastTick = GetTickCount();
    const DWORD now = GetTickCount();
    const float dt = std::min(0.1f, (now - lastTick) / 1000.f);
    lastTick = now;
    const float wanted = g_gameEffect ? 1.f : std::clamp(s.levelFilter, 0, 100) / 100.f;
    g_dose += std::clamp(wanted - g_dose, -dt * 2.f, dt * 2.f);
    const float kept = g_beforeFrame == frame ? g_dose : 1.f;
    float tone[4] = {s.tone ? std::clamp(s.clarity, 0, 100) / 100.f : 0.f,
                     s.tone ? std::clamp(s.vibrance, 0, 100) / 100.f : 0.f,
                     s.tone ? std::clamp(s.contrast, 0, 100) / 100.f : 0.f, 0.f};
    const bool toned = tone[0] > 0.f || tone[1] > 0.f || tone[2] > 0.f;
    if (g_failed || !device || frame == g_finishedFrame ||
        (sharpness <= 0.f && glow <= 0.f && kept >= 0.999f && !toned) ||
        s.postTest == "ao" || s.postTest == "depth")
        return;
    g_finishedFrame = frame;
    const float shown = s.postTest == "glow" ? -1.f : sharpness;

    // The scene: the target the engine's post filter has just finished drawing into.
    IDirect3DSurface9* scene = nullptr;
    IDirect3DSurface9* backBuffer = nullptr;
    D3DSURFACE_DESC desc{}, screen{};
    const bool ok = SUCCEEDED(device->GetRenderTarget(0, &scene)) && scene && SUCCEEDED(scene->GetDesc(&desc)) &&
                    SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer)) &&
                    SUCCEEDED(backBuffer->GetDesc(&screen)) && desc.Width == screen.Width &&
                    desc.Height == screen.Height && desc.MultiSampleType == D3DMULTISAMPLE_NONE;
    Free(backBuffer);
    const Fxaa::Originals o = Render::Originals();
    if (ok && Prepare(device, desc) &&
        SUCCEEDED(o.StretchRect(device, scene, nullptr, g_copySurface, nullptr, D3DTEXF_NONE)))
    {
        static bool logged = false;
        if (!logged)
        {
            logged = true;
            Log::Write("Post: sharpening and glow after the engine's post filter (%ux%u)", desc.Width, desc.Height);
        }
        Finish(device, scene, o, shown, glow, kept, tone);
    }
    Free(scene);
}

void Post::AfterCopies(IDirect3DDevice9* device, IDirect3DSurface9* source, unsigned long long frame,
                       const Fxaa::Originals& o)
{
    // The first copy inside the engine's filter is its own copy of the scene (BeginPostFilter):
    // the scene as the filter receives it, our occlusion, grading and smoothing done.
    if (g_inEngineFilter && Player::InMission())
        GpuMark(device, 1);
    if (!g_inEngineFilter || frame == g_beforeFrame || !source || g_failed || g_width == 0 ||
        Config::Get().levelFilter >= 100 || !Player::InMission())
        return;
    D3DSURFACE_DESC desc{};
    if (FAILED(source->GetDesc(&desc)) || desc.Width != g_width || desc.Height != g_height ||
        desc.Format != g_format || !(desc.Usage & D3DUSAGE_RENDERTARGET))
        return;
    if (Target(device, g_format, g_before, g_beforeSurface) &&
        SUCCEEDED(o.StretchRect(device, source, nullptr, g_beforeSurface, nullptr, D3DTEXF_NONE)))
        g_beforeFrame = frame;
}

void Post::BeforeReset()
{
    FreeTiming();
    FreeTargets();
    Free(g_state);
    for (Depth& d : g_depths)
        Free(d.texture);
    g_depths.clear();
    g_lastDepth = nullptr;
    g_lastDepthFrame = ~0ull;
    g_boundDepth = nullptr;
    for (auto& d : g_draws)
        d = {};
}

void Post::DepthBound(IDirect3DSurface9* surface, unsigned long long frame)
{
    g_boundDepth = nullptr;
    if (!surface)
        return;
    for (const Depth& d : g_depths)
        if (d.surface == surface)
        {
            g_lastDepth = d.texture;
            g_lastDepthFrame = frame;
            g_boundDepth = d.texture;
        }
}

void Post::Drawn()
{
    if (!g_boundDepth)
        return;
    const unsigned long long frame = Render::Get().frames;
    if (frame != g_drawsFrame)
    {
        g_drawsFrame = frame;
        for (auto& d : g_draws)
            d = {};
    }
    for (auto& d : g_draws)
        if (d.texture == g_boundDepth || !d.texture)
        {
            d.texture = g_boundDepth;
            ++d.draws;
            return;
        }
}

void Post::Frame()
{
    // The game's "Post filter" option (Options, Graphics) at Off: the engine draws no filter in
    // missions, so nothing runs after it (the levels' colour filter is its own, sharpening, glow
    // and the livelier picture come after it) and the scene is not copied where the occlusion is
    // drawn. Said once in the log, and shown in the overlay.
    if (!Player::InMission())
    {
        g_framesWithoutFilter = 0;
        return;
    }
    const unsigned long long frame = Render::Get().frames;
    if (g_filterFrame + 1 >= frame)
    {
        if (g_framesWithoutFilter >= 120)
            Log::Write("Post: the engine's post filter runs again");
        g_framesWithoutFilter = 0;
        return;
    }
    if (++g_framesWithoutFilter == 120)
        Log::Write("Post: the engine's post filter does not run in this mission (the game's Post filter "
                   "option is Off?): no ambient occlusion, levels' colour filter, sharpening nor glow");
}

bool Post::EngineFilterOff()
{
    return g_framesWithoutFilter >= 120;
}

bool Post::DepthReadable()
{
    return !g_depths.empty();
}

bool Post::OcclusionHalf()
{
    return g_aoHalf;
}

bool Post::Occluding()
{
    return g_occludedFrame != 0 && g_occludedFrame + 5 >= g_lastFrame;
}

bool Post::Active()
{
    return g_appliedFrame != 0 && g_appliedFrame + 5 >= g_lastFrame;
}
