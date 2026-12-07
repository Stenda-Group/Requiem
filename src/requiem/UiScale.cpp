#include "UiScale.h"
#include "Campaign.h"
#include "Log.h"
#include "Pattern.h"
#include "Profiles.h"
#include "Render.h"
#include "Settings.h"

#include <MinHook.h>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <map>
#include <string>
#include <unordered_map>

// How the interface is enlarged
// -----------------------------
// The engine lays its interface out in screen pixels: a dialog centred with
// (width - 640) / 2, the health frame 48 pixels from the left and 102 from the
// bottom, the compass 156 pixels from the right… Each element is then drawn
// through ZWINOBJ::CalcPosScale, which turns that pixel position into the camera
// space of the interface.
//
// Requiem enlarges every element by the scale s, around the anchor of the window
// it belongs to: the point of the screen the window was laid out from. That anchor
// is read from the window's margins in the previous frame — equal margins: centred;
// otherwise the side it is closer to — which gives back, for each window, the layout
// the game would have made on a screen s times smaller, enlarged s times.
//
// The mouse cursor is enlarged where it stands, and the mouse hit tests go through
// the same function: the mouse is moved into the window's original layout before the
// test, so that what is clickable is what is seen.

namespace
{
    // Steam build layouts (the same as ReHitman's for build 26123).
    //   ZWINOBJ:   +0x04 ZBaseGeom*, +0x18 m_v2Scale, +0x84 bit 0 m_bModified
    //   ZBaseGeom: +0x40 m_vSize (half size), +0x50 m_pParent, +0x6C m_Name
    constexpr size_t OBJ_GEOM = 0x04;
    constexpr size_t OBJ_SCALE = 0x18;
    constexpr size_t OBJ_FLAGS = 0x84;
    constexpr size_t GEOM_SIZE = 0x40;
    constexpr size_t GEOM_PARENT = 0x50;
    constexpr size_t GEOM_NAME = 0x6C;

    // void ZWINOBJ::CalcPosScale(ZCameraSpace*, const ZMat3x3&, const ZVector3& vPos, ZVector3& vOutPos,
    //                            ZVector3& vOutScale, ZMat3x3& mOutMat, ZDrawBuffer*)   (thiscall)
    using FnCalcPosScale = void(__fastcall*)(void* self, void* edx, void* camera, const float* matrix,
                                             const float* position, float* outPosition, float* outScale,
                                             float* outMatrix, void* drawBuffer);
    // void ZWINOBJ::Draw(ZDrawBuffer*, ZCameraSpace*, const ZMat3x3&, const ZVector3&, uint8_t priority)
    using FnDraw = void(__fastcall*)(void* self, void* edx, void* drawBuffer, void* camera, const float* matrix,
                                     const float* position, uint32_t priority);
    // bool ZOSD::DrawBufferViewUpdate(ZDrawBuffer*, ZCameraSpace*): the HUD, every frame.
    using FnOsdUpdate = bool(__fastcall*)(void* osd, void* edx, void* drawBuffer, void* camera);
    // void ZDrawBuffer::DrawSpriteArray(uint32_t primitive, SSpriteArray*, const float* matrix,
    //                                   const float* position, uint32_t priority, bool, uint32_t color)
    using FnDrawSprites = void(__fastcall*)(void* buffer, void* edx, uint32_t primitive, void* sprites,
                                            const float* matrix, const float* position, uint32_t priority,
                                            uint32_t flag, uint32_t color);
    FnCalcPosScale o_CalcPosScale = nullptr;
    FnDraw o_Draw = nullptr;
    FnOsdUpdate o_OsdUpdate = nullptr;
    FnDrawSprites o_DrawSprites = nullptr;

    // ZOSD (Steam build, as ReHitman's): +0x8BC projection origin (camera space, z = 10),
    // +0x8D0 pixel scale X, +0x8D4 pixel scale Y: camera = pixel * scale + origin.
    constexpr size_t OSD_ORIGIN = 0x8BC;
    constexpr size_t OSD_PIXEL_SCALE = 0x8D0;
    const uint8_t* g_osd = nullptr;  // set while the HUD draws
    // Whether the game drew its health bar: in this frame, and the frames since it last did.
    bool g_healthThisFrame = false;
    int g_framesWithoutHealth = 1000;
    int g_winObjDepth = 0;           // inside ZWINOBJ::Draw (already handled by CalcPosScale)

    float g_scale = 1.f;

    // ------------------------------------------------------------------ memory

    // Read that survives a bad pointer: the hierarchy is walked blind.
    bool Read(const void* address, void* out, size_t size)
    {
        __try
        {
            std::memcpy(out, address, size);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    const uint8_t* ParentOf(const uint8_t* geom)
    {
        const uint8_t* parent = nullptr;
        return Read(geom + GEOM_PARENT, &parent, sizeof(parent)) ? parent : nullptr;
    }

    // The geom's name, at most 47 characters ("" when unreadable).
    void NameOf(const uint8_t* geom, char (&out)[48])
    {
        out[0] = 0;
        const char* name = nullptr;
        if (!Read(geom + GEOM_NAME, &name, sizeof(name)) || !name || !Read(name, out, sizeof(out) - 1))
            out[0] = 0;
        out[sizeof(out) - 1] = 0;
    }

    // ------------------------------------------------------------------ windows

    // The window of an element: its ancestor just under the "ZWINDOWS" group (menus,
    // dialogs, prompts), or just under a resource package such as "osd.zip" (the HUD:
    // Compass, HealthFrame…). An element found in neither is its own window.
    struct WindowInfo
    {
        const void* key = nullptr;
        bool cursor = false; // the "Mouse" window: the cursor
    };

    WindowInfo WindowOf(const void* self, const uint8_t* geom)
    {
        WindowInfo info{self, false};
        char name[48];
        for (int depth = 0; geom && depth < 24; ++depth)
        {
            const uint8_t* parent = ParentOf(geom);
            if (!parent)
                break;
            NameOf(parent, name);
            const size_t length = std::strlen(name);
            if (std::strcmp(name, "ZWINDOWS") == 0 || (length > 4 && std::strcmp(name + length - 4, ".zip") == 0))
            {
                info.key = geom;
                NameOf(geom, name);
                info.cursor = std::strcmp(name, "Mouse") == 0;
                break;
            }
            geom = parent;
        }
        return info;
    }

    struct Box
    {
        float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
        void Add(float x0, float y0, float x1, float y1)
        {
            minX = std::min(minX, x0);
            minY = std::min(minY, y0);
            maxX = std::max(maxX, x1);
            maxY = std::max(maxY, y1);
        }
        bool Empty() const { return maxX < minX; }
    };

    // Boxes of the windows drawn in this frame, and in the previous one (used for the anchors).
    std::unordered_map<const void*, Box> g_boxes, g_previousBoxes;
    float g_mouse[2]{};        // the cursor's position, as drawn in the previous frame
    float g_mouseNext[2]{};
    bool g_mouseSeen = false;

    // 0: laid out from the left (or top), 0.5: centred, 1: from the right (or bottom).
    float AnchorOf(float min, float max, float screen)
    {
        const float before = min, after = screen - max;
        if (max - min > screen * 0.9f || std::fabs(before - after) <= screen * 0.08f)
            return 0.5f;
        return before < after ? 0.f : 1.f;
    }

    // The element's extent on screen, from its position and half size.
    Box ExtentOf(const uint8_t* object, const uint8_t* geom, const float* position)
    {
        float scale[2]{1.f, 1.f}, size[3]{};
        Read(object + OBJ_SCALE, scale, sizeof(scale));
        if (geom)
            Read(geom + GEOM_SIZE, size, sizeof(size));
        Box box;
        box.Add(position[0], position[1], position[0] + 2.f * size[0] * std::fabs(scale[0]),
                position[1] + 2.f * size[1] * std::fabs(scale[1]));
        return box;
    }

    // ------------------------------------------------------------------ probe

    struct Seen
    {
        std::string chain;
        float x, y, anchorX, anchorY;
        bool drawn;
    };
    int g_probeFrames = 0;
    std::map<const void*, Seen> g_seen;

    std::string ChainOf(const uint8_t* geom)
    {
        std::string chain;
        char name[48];
        for (int depth = 0; geom && depth < 16; ++depth)
        {
            NameOf(geom, name);
            chain = std::string(name[0] ? name : "?") + (chain.empty() ? "" : "/") + chain;
            geom = ParentOf(geom);
        }
        const size_t windows = chain.find("ZWINDOWS/");
        return windows != std::string::npos ? chain.substr(windows) : chain;
    }

    // ------------------------------------------------------------------ hooks

    void __fastcall h_CalcPosScale(void* self, void* edx, void* camera, const float* matrix, const float* position,
                                   float* outPosition, float* outScale, float* outMatrix, void* drawBuffer)
    {
        const auto& state = Render::Get();
        const float s = g_scale;
        if (!position || state.width == 0 || state.height == 0 ||
            (s == 1.f && g_probeFrames == 0))
        {
            o_CalcPosScale(self, edx, camera, matrix, position, outPosition, outScale, outMatrix, drawBuffer);
            return;
        }

        const auto* object = static_cast<const uint8_t*>(self);
        const uint8_t* geom = nullptr;
        Read(object + OBJ_GEOM, &geom, sizeof(geom));
        const WindowInfo window = WindowOf(self, geom);
        const float screen[2] = {static_cast<float>(state.width), static_cast<float>(state.height)};

        // The anchor of the window, in pixels.
        float anchor[2], fraction[2] = {0.5f, 0.5f};
        if (window.cursor)
        {
            anchor[0] = position[0];
            anchor[1] = position[1];
        }
        else
        {
            auto previous = g_previousBoxes.find(window.key);
            const Box box = previous != g_previousBoxes.end() ? previous->second : ExtentOf(object, geom, position);
            fraction[0] = AnchorOf(box.minX, box.maxX, screen[0]);
            fraction[1] = AnchorOf(box.minY, box.maxY, screen[1]);
            anchor[0] = fraction[0] * screen[0];
            anchor[1] = fraction[1] * screen[1];
        }

        float moved[3] = {position[0], position[1], position[2]};
        if (drawBuffer)
        {
            // Drawn: the element lands at anchor + (p - anchor) * s, s times larger.
            // CalcPosScale puts input x at centre + (x - centre) * scale on screen.
            const Box extent = ExtentOf(object, geom, position);
            if (window.cursor)
            {
                g_mouseNext[0] = position[0];
                g_mouseNext[1] = position[1];
                g_mouseSeen = true;
            }
            else if (extent.maxX > 0.f && extent.minX < screen[0] && extent.maxY > 0.f && extent.minY < screen[1])
                g_boxes[window.key].Add(extent.minX, extent.minY, extent.maxX, extent.maxY);
            for (int i = 0; i < 2; ++i)
            {
                const float centre = screen[i] * 0.5f;
                const float target = anchor[i] + (position[i] - anchor[i]) * s;
                moved[i] = centre + (target - centre) / s;
            }
        }
        else if (!window.cursor)
        {
            // Mouse hit test: moving the element by (m - T⁻¹(m)) is the same as testing the
            // mouse m, brought back into the original layout, against the original element.
            for (int i = 0; i < 2; ++i)
            {
                const float back = anchor[i] + (g_mouse[i] - anchor[i]) / s;
                moved[i] = position[i] + (g_mouse[i] - back);
            }
        }

        if (g_probeFrames > 0 && g_seen.size() < 600)
        {
            auto [it, added] = g_seen.try_emplace(self);
            if (added)
                it->second = {geom ? ChainOf(geom) : "?", position[0], position[1], fraction[0], fraction[1], false};
            it->second.drawn |= drawBuffer != nullptr;
        }

        o_CalcPosScale(self, edx, camera, matrix, moved, outPosition, outScale, outMatrix, drawBuffer);
        if (drawBuffer && outScale && s != 1.f)
        {
            outScale[0] *= s;
            outScale[1] *= s;
        }
    }

    void __fastcall h_Draw(void* self, void* edx, void* drawBuffer, void* camera, const float* matrix,
                           const float* position, uint32_t priority)
    {
        // The profile's loading windows at start-up are not shown (Profiles.h), nor the briefing's
        // of a mission started straight away (Campaign.h).
        if (Profiles::Hiding() || Campaign::Hiding())
            return;
        // Recompute the position every frame (the engine only does it when the element
        // moves): the scale and the anchors follow at once.
        static_cast<uint8_t*>(self)[OBJ_FLAGS] |= 1;
        ++g_winObjDepth;
        o_Draw(self, edx, drawBuffer, camera, matrix, position, priority);
        --g_winObjDepth;
    }

    // The HUD's own sprite arrays, members of ZOSD, each followed by its single element
    // (SSpriteArray is 0xC bytes). Their size is not in the matrix (the identity) but in
    // the element's fScale, in camera units: 0x5C into a "raw" element, 0x1C into the
    // weapon's "UV" one.
    struct OsdSprites
    {
        size_t offset;      // of the SSpriteArray in ZOSD
        size_t scaleOffset; // of fScale in its element
    };
    constexpr OsdSprites OSD_SPRITES[] = {
        {0x2E0, 0x1C}, // weapon
        {0x314, 0x5C}, // health bar
        {0x3AC, 0x5C}, // disguise bar
        {0x43C, 0x5C}, // compass strip
        {0x53C, 0x5C}, // status
        {0x5BC, 0x5C}, // visibility
        {0x63C, 0x5C}, // crosshair
    };
    // 0x4BC, the security camera overlay, is a rectangle in screen coordinates: left alone.

    // The draw buffer only records the call and renders later, reading fScale then: the
    // enlarged size has to stay in place. The game rewrites it now and then (health,
    // disguise, a new projection): a value that is not the one Requiem left is the
    // game's new size.
    struct SpriteSize
    {
        float base[2];
        float written[2];
        bool known;
    };
    SpriteSize g_sizes[std::size(OSD_SPRITES)]{};
    const uint8_t* g_sizesOsd = nullptr;

    // Leaves sprite `index` at its game size times s (s = 1 gives the game's size back).
    void Resize(size_t index, uint8_t* where, float s)
    {
        if (g_sizesOsd != g_osd)
        {
            // Another mission, another ZOSD: nothing known about its sprites.
            g_sizesOsd = g_osd;
            for (auto& size : g_sizes)
                size.known = false;
        }
        float* scale = reinterpret_cast<float*>(where);
        SpriteSize& size = g_sizes[index];
        // Axis by axis: the health bar only gets a new height.
        for (int i = 0; i < 2; ++i)
        {
            if (!size.known || scale[i] != size.written[i])
                size.base[i] = scale[i];
            size.written[i] = scale[i] = size.base[i] * s;
        }
        size.known = true;
    }

    // The HUD's own sprites (health and disguise bars, compass strip, weapon, crosshair)
    // are not windows: ZOSD places them itself, from a projection computed once. They are
    // brought back to pixels, anchored on the third of the screen they stand in (the same
    // anchors as their frames: health bottom left, compass top right, crosshair centre),
    // and enlarged for the length of the call through their own fScale.
    void __fastcall h_DrawSprites(void* buffer, void* edx, uint32_t primitive, void* sprites, const float* matrix,
                                  const float* position, uint32_t priority, uint32_t flag, uint32_t color)
    {
        const float s = g_scale;
        const auto& state = Render::Get();
        const OsdSprites* kind = nullptr;
        if (g_osd && g_winObjDepth == 0 && position && state.width != 0)
            for (const auto& k : OSD_SPRITES)
                if (sprites == g_osd + k.offset)
                    kind = &k;
        if (kind == &OSD_SPRITES[1])
            g_healthThisFrame = true;
        if (kind)
            Resize(static_cast<size_t>(kind - OSD_SPRITES), static_cast<uint8_t*>(sprites) + 0xC + kind->scaleOffset, s);
        float origin[3]{}, pixel[2]{};
        if (!kind || !Read(g_osd + OSD_ORIGIN, origin, sizeof(origin)) ||
            !Read(g_osd + OSD_PIXEL_SCALE, pixel, sizeof(pixel)) || pixel[0] == 0.f || pixel[1] == 0.f)
        {
            o_DrawSprites(buffer, edx, primitive, sprites, matrix, position, priority, flag, color);
            return;
        }
        if (s == 1.f)
        {
            o_DrawSprites(buffer, edx, primitive, sprites, matrix, position, priority, flag, color);
            return;
        }
        const float screen[2] = {static_cast<float>(state.width), static_cast<float>(state.height)};
        float moved[3] = {position[0], position[1], position[2]};
        for (int i = 0; i < 2; ++i)
        {
            const float p = (position[i] - origin[i]) / pixel[i];
            const float anchor = (p < screen[i] / 3.f ? 0.f : p > screen[i] * 2.f / 3.f ? 1.f : 0.5f) * screen[i];
            moved[i] = (anchor + (p - anchor) * s) * pixel[i] + origin[i];
        }
        o_DrawSprites(buffer, edx, primitive, sprites, matrix, moved, priority, flag, color);
    }

    bool Hook(const uint8_t* target, void* detour, void** original, const char* name);

    bool __fastcall h_OsdUpdate(void* osd, void* edx, void* drawBuffer, void* camera)
    {
        // DrawSpriteArray is virtual: hooked through the HUD's own draw buffer, the first time.
        static bool hooked = false;
        if (!hooked && drawBuffer)
        {
            hooked = true;
            void** table = *static_cast<void***>(drawBuffer);
            Hook(static_cast<const uint8_t*>(table[4]), reinterpret_cast<void*>(&h_DrawSprites),
                 reinterpret_cast<void**>(&o_DrawSprites), "ZDrawBuffer::DrawSpriteArray");
        }
        g_osd = static_cast<const uint8_t*>(osd);
        const bool result = o_OsdUpdate(osd, edx, drawBuffer, camera);
        g_osd = nullptr;
        return result;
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

bool UiScale::Install()
{
    const Pattern::Region image = Pattern::GameImage();
    // ZWINOBJ::CalcPosScale (0x54F7D0 in the Steam build): "vOutPos.z += 6", then the
    // draw buffer's size, or g_pSysInterface->m_lResolution without one.
    const uint8_t* calc = Pattern::Find(image,
        "8B 54 24 08 83 EC 1C 53 55 56 57 8B F9 8B 4C 24 44 E8 ?? ?? ?? ?? 8B 44 24 38 D9 40 04 8B 74 24 3C",
        "ZWINOBJ::CalcPosScale");
    // ZWINOBJ::Draw (0x54F960), virtual: "if (!m_pSpriteArrays) return".
    const uint8_t* draw = Pattern::Find(image,
        "83 EC 30 56 8B F1 8B 46 2C 85 C0 0F 84 ?? ?? ?? ?? 55 57 8B 7C 24 4C 8D 6E 38 57 55 E8",
        "ZWINOBJ::Draw");
    // ZOSD::DrawBufferViewUpdate (0x661BB0): "if (m_bInitProjection)", then the draw buffer's size.
    const uint8_t* osd = Pattern::Find(image,
        "83 EC 3C 55 56 8B F1 57 8D 4C 24 24 E8 ?? ?? ?? ?? 8A 46 10 84 C0 8B 6C 24 50 8B 7C 24 4C",
        "ZOSD::DrawBufferViewUpdate");
    if (!calc || !draw)
        return false;
    bool ok = Hook(calc, reinterpret_cast<void*>(&h_CalcPosScale), reinterpret_cast<void**>(&o_CalcPosScale),
                   "ZWINOBJ::CalcPosScale") &&
              Hook(draw, reinterpret_cast<void*>(&h_Draw), reinterpret_cast<void**>(&o_Draw), "ZWINOBJ::Draw");
    if (ok && osd)
        ok = Hook(osd, reinterpret_cast<void*>(&h_OsdUpdate), reinterpret_cast<void**>(&o_OsdUpdate),
                  "ZOSD::DrawBufferViewUpdate");
    return ok;
}

float UiScale::Current()
{
    return g_scale;
}

void UiScale::Probe()
{
    if (!Config::Get().uiProbe)
        return;
    g_seen.clear();
    g_probeFrames = 2;
}

void UiScale::EndFrame()
{
    // The scale follows the setting and the height of the image: 1080p keeps the
    // original size, 1440p is 1.33 times larger, 4K twice.
    const float setting = Config::Get().uiScale;
    const auto& state = Render::Get();
    g_scale = setting > 0.f ? std::clamp(setting, 0.5f, 4.f) : std::max(1.f, state.height / 1080.f);

    // The game hides its HUD in its pause menu, its map, its cutscenes: what Requiem adds to
    // it (Overlay's status lines) goes with it. A frame or two without the health bar is
    // not enough: three.
    const bool shownBefore = UiScale::HudShown();
    g_framesWithoutHealth = g_healthThisFrame ? 0 : std::min(g_framesWithoutHealth + 1, 1000);
    g_healthThisFrame = false;
    if (UiScale::HudShown() != shownBefore)
        Log::Write("HUD: the game's health bar %s", shownBefore ? "is no longer drawn" : "is drawn");

    g_previousBoxes.swap(g_boxes);
    g_boxes.clear();
    if (g_mouseSeen)
    {
        g_mouse[0] = g_mouseNext[0];
        g_mouse[1] = g_mouseNext[1];
        g_mouseSeen = false;
    }

    if (g_probeFrames > 0 && --g_probeFrames == 0)
    {
        Log::Write("Interface probe: %zu elements (screen %ux%u, scale %.2f)", g_seen.size(), state.width,
                   state.height, g_scale);
        for (const auto& [self, s] : g_seen)
            Log::Write("  %s  pos %.0f,%.0f  anchor %.1f,%.1f%s", s.chain.c_str(), s.x, s.y, s.anchorX, s.anchorY,
                       s.drawn ? "" : "  (mouse test)");
        g_seen.clear();
    }
}

bool UiScale::HudShown()
{
    return g_framesWithoutHealth < 3;
}
