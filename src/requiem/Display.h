// Modern display: resolutions, wide aspect ratios, field of view.
//
//  - Resolution list. The engine only offers a screen mode if it is in its 2006
//    table (16 sizes, four aspect ratios: 4:3, 5:4, 16:9, 16:10) and keeps at most
//    20. Requiem replaces its list (ZRenderWintel::m_Resolutions, this+0x1380) with
//    the screen's real modes: the game's own Options menu then offers them all,
//    21:9 and 32:9 included.
//  - Labels. The menu writes "1920x1080 - ( 16:9 )" from a table of four labels
//    built on the stack; the instruction that reads it is replaced by a call into
//    Requiem's table (21:9, 32:9, 3:2…).
//  - Hor+. The projection (ZRenderWintelD3D::CreateFrustumFromCameraSpace) fixes
//    the horizontal angle and derives the vertical one: the wider the screen, the
//    more the image is cropped at the top and bottom (Vert-). Requiem keeps the 4:3
//    vertical view and widens the sides.
//
// A list entry (20 bytes, Steam build): width, height, bits per pixel, aspect
// (label index, read by the menu), fullscreen (read by ChangeResolution).
// ReHitman names these last two fields the other way round.
#pragma once
#include <cstdint>
#include <vector>

namespace Display
{
    struct Mode
    {
        uint32_t width = 0;
        uint32_t height = 0;
    };

    bool Install();

    // Called by the Flip hook (game thread): before the frame goes out (list), and
    // after it (a resolution change asked from the overlay).
    void BeforeFrame(void* engine);
    void AfterFrame(void* engine);

    // For Requiem's overlay.
    std::vector<Mode> Modes();              // the list offered to the game
    const char* Aspect(uint32_t width, uint32_t height);
    void Request(Mode mode);                // applied on the next frame, as the game's menu does
    float HorPlusFactor();                  // 1 when the screen is not wider than 4:3
    // Scales of the world view's projection (1 / tan of the horizontal and vertical half
    // angles), Hor+ included; false before the first frame of a level.
    bool Projection(float& sx, float& sy);
    // The same projection's depth terms: a depth buffer value d is at distance offset / (d - scale).
    bool DepthTerms(float& scale, float& offset);
    // The camera space (ZCameraSpace) whose clip planes were set last: the view being drawn.
    const uint8_t* LastCameraSpace();
}
