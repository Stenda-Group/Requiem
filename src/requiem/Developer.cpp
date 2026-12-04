#include "Developer.h"
#include "Log.h"
#include "Pattern.h"
#include "Player.h"

#include <windows.h>
#include <cstdint>
#include <cstring>

namespace
{
    uint32_t g_forbidOffset = 0;            // ZRenderX86::m_lDrawConForbidRender, read in the camera entry's code
    constexpr uint32_t WINDOW_FIRST = 0x97C; // ZSysInterface::WindowFirst (the render windows)
    constexpr uint32_t WINDOW_NEXT = 0x8;    // ZRender::Nxt
    Pattern::Region g_image;

    bool g_wireframe = false;
    bool g_written = false; // wireframe was written: normal has to be put back once

    bool InImage(const void* p)
    {
        const auto* b = static_cast<const uint8_t*>(p);
        return b >= g_image.start && b < g_image.start + g_image.size;
    }

    // Every render window gets the value; false when one of them cannot be read.
    bool WriteAll(uint32_t value)
    {
        uint8_t* sys = Player::SystemInterface();
        if (!sys || !g_forbidOffset)
            return false;
        __try
        {
            int count = 0;
            for (uint8_t* window = *reinterpret_cast<uint8_t**>(sys + WINDOW_FIRST); window && count < 16;
                 window = *reinterpret_cast<uint8_t**>(window + WINDOW_NEXT), ++count)
            {
                if (!InImage(*reinterpret_cast<void**>(window))) // its vtable lies in the game
                    return false;
                auto* forbid = reinterpret_cast<uint32_t*>(window + g_forbidOffset);
                if (*forbid != value)
                    *forbid = value;
            }
            return count > 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }
}

bool Developer::Install()
{
    g_image = Pattern::GameImage();
    // ZRenderEntryCameraD3D: m_lDrawConForbid = render->m_lDrawConForbidRender, then
    // | 2 if CameraCon & 0x2000, | 1 if CameraCon & 0x1000.
    const uint8_t* camera = Pattern::Find(g_image,
        "F6 C5 20 8B 44 24 ?? 8B 80 ?? ?? ?? ?? C6 44 24 ?? 01 74 03 83 C8 02 F6 C5 10 74 03 83 C8 01",
        "ZRenderEntryCameraD3D (wireframe)");
    if (camera)
    {
        std::memcpy(&g_forbidOffset, camera + 9, 4);
        if (g_forbidOffset > 0x4000)
            g_forbidOffset = 0;
        Log::Write("Developer: wireframe at render window +%X", g_forbidOffset);
    }
    return g_forbidOffset != 0;
}

void Developer::Frame()
{
    // No textures (1) and no lights (2): the engine's wireframe.
    if (g_wireframe)
        g_written = WriteAll(3) || g_written;
    else if (g_written && WriteAll(0))
        g_written = false;
}

void Developer::SetWireframe(bool on)
{
    if (on != g_wireframe)
        Log::Write("Developer: wireframe %s", on ? "on" : "off");
    g_wireframe = on;
}

bool Developer::Wireframe()
{
    return g_wireframe;
}

bool Developer::WireframeAvailable()
{
    return g_forbidOffset != 0;
}
