// Direct3D 9 hooks.
//
// The game creates its device in ZRenderWintelD3D::Init, right after the SLI
// probe that loaded Requiem: hooking Direct3DCreate9, then
// IDirect3D9::CreateDevice, then the device functions is therefore enough.
// None of this depends on the game build.
//
// The game presents its frames through IDirect3DSwapChain9::Present, in
// ZRenderWintelD3D::Flip: the overlay is drawn in a hook of Flip, not of
// Present, where the Steam overlay is already hooked (see Render.cpp).
#pragma once
#include <d3d9.h>
#include <cstdint>

#include "Fxaa.h"
#include <string>

namespace Render
{
    struct State
    {
        IDirect3DDevice9* device = nullptr;
        HWND window = nullptr;
        std::string adapter;            // graphics card name
        D3DPRESENT_PARAMETERS parameters{};
        uint32_t width = 0;             // size of the image the game presents (read on every Flip:
        uint32_t height = 0;            // in a window it changes size without a Reset)
        unsigned long long frames = 0;  // frames presented since start-up
        double fps = 0.0;
        double msPerFrame = 0.0;
        unsigned long maxAnisotropy = 1; // the card's limit (D3DCAPS9)
        bool anisotropySeen = false;     // the game has asked for a linear filter since start-up
    };

    bool Install();

    // In a window and with "borderless" on: the window loses its title bar and frame and is
    // centred on its screen (a window as large as the screen then covers it exactly, without
    // the display mode change of fullscreen). Off: the window gets its frame back.
    void ApplyWindowStyle();
    // Fullscreen asked by the game, kept in a window covering the screen (borderless setting).
    bool HeldFullscreen();
    // From the game window's procedure: the black bars of the fullscreen follow the window.
    void GameWindowMessage(unsigned message);
    // Posted to the game's window after a Reset: the style is applied when the game is back
    // in its message loop (Overlay's window procedure calls ApplyWindowStyle). Done inside the
    // Reset, SetWindowPos had the game handle a resize in the middle of ChangeResolution, and
    // it faulted (0x48FD43, a null pointer).
    constexpr unsigned WINDOW_STYLE_MESSAGE = 0x8000 /* WM_APP */ + 0x152;
    const State& Get();
    // The device functions as they were before Requiem's hooks (for Requiem's own passes).
    Fxaa::Originals Originals();
}
