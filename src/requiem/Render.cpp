#include "Render.h"
#include "Textures.h"
#include "Player.h"
#include "Items.h"
#include "Actors.h"
#include "Awareness.h"
#include "Escort.h"
#include "Campaign.h"
#include "Rating.h"
#include "Arsenal.h"
#include "Developer.h"
#include "Mods.h"
#include "FreeCam.h"
#include "Fxaa.h"
#include "Post.h"
#include "Photo.h"
#include "Detail.h"
#include "Gamepad.h"
#include "Instinct.h"
#include "Display.h"
#include "Log.h"
#include "MainMenu.h"
#include "Overlay.h"
#include "Pattern.h"
#include "Screenshot.h"
#include "Studio.h"
#include "Settings.h"
#include "UiScale.h"

#include <MinHook.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <windows.h>

// Three hooks, each chosen on purpose:
//
//  - Direct3DCreate9 and IDirect3D9::CreateDevice: MinHook detours. They are used
//    once, at start-up, to learn about the device.
//
//  - IDirect3DDevice9::Reset: vtable entry replaced (the overlay must release its
//    resources before a Reset and rebuild them afterwards).
//
//  - IDirect3DDevice9::SetSamplerState: vtable entry replaced, for anisotropic
//    filtering (the game, and its D3DX effects, set their filters through it).
//
//  - The frame: a detour of ZRenderWintelD3D::Flip, the GAME function that calls
//    m_pSwapChain->Present. Present itself is no longer hooked, the Steam overlay
//    (GameOverlayRenderer) is already there (seen on 2026-12-03):
//      * a MinHook detour of SwapChain::Present's code was overwritten by its own
//        after one frame;
//      * replacing the vtable entry caused endless recursion: called from d3d9's
//        Present, the overlay calls Present again THROUGH THE VTABLE, lands back in
//        Requiem, which sends it into d3d9… (stack overflow, 6,442 rounds).
//    Flip comes before all of that: Requiem draws, then the game presents, and the
//    Steam overlay does its job afterwards as if it were alone.

namespace
{
    Render::State g_state;

    // Vtable indices (declaration order in d3d9.h).
    constexpr int VT_D3D9_CREATEDEVICE = 16;
    constexpr int VT_DEVICE_RESET = 16;
    constexpr int VT_DEVICE_CREATETEXTURE = 23;
    constexpr int VT_DEVICE_CREATEDEPTHSTENCIL = 29;
    constexpr int VT_DEVICE_STRETCHRECT = 34;
    constexpr int VT_DEVICE_SETDEPTHSTENCIL = 39;
    constexpr int VT_DEVICE_CLEAR = 43;
    constexpr int VT_DEVICE_SETSCISSORRECT = 75;
    constexpr int VT_DEVICE_SETTEXTURE = 65;
    constexpr int VT_DEVICE_SETSAMPLERSTATE = 69;
    constexpr int VT_DEVICE_DRAWINDEXEDPRIMITIVE = 82;

    using FnDirect3DCreate9 = IDirect3D9*(WINAPI*)(UINT);
    using FnCreateDevice = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD,
                                                        D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
    using FnReset = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);

    FnDirect3DCreate9 o_Direct3DCreate9 = nullptr;
    FnCreateDevice o_CreateDevice = nullptr;
    FnReset o_Reset = nullptr;
    using FnSetSamplerState = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, D3DSAMPLERSTATETYPE, DWORD);
    FnSetSamplerState o_SetSamplerState = nullptr;
    using FnSetTexture = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);
    FnSetTexture o_SetTexture = nullptr;

    // ZRenderWintelD3D::Flip (__thiscall, no argument) and the offset of m_pSwapChain
    // in the object, read from the pattern.
    using FnFlip = void(__fastcall*)(void* engine, void* edx);
    FnFlip o_Flip = nullptr;
    uint32_t g_swapChainOffset = 0;

    LARGE_INTEGER g_frequency{};
    LARGE_INTEGER g_lastFrame{};

    void* Virtual(void* object, int index)
    {
        return (*reinterpret_cast<void***>(object))[index];
    }

    bool Hook(void* target, void* detour, void** original, const char* name)
    {
        if (*original)
            return true; // already installed (same code for every instance)
        MH_STATUS s = MH_CreateHook(target, detour, original);
        if (s == MH_OK)
            s = MH_EnableHook(target);
        Log::Write("Hook %-34s %s (%s)", name, s == MH_OK ? "installed" : "FAILED", MH_StatusToString(s));
        return s == MH_OK;
    }

    // Replaces entry "index" of the object's vtable. Returns the previous value in
    // "original", or nothing if the entry already points to our function.
    bool ReplaceInVtable(void* object, int index, void* detour, void** original, const char* name)
    {
        void** entry = *reinterpret_cast<void***>(object) + index;
        if (*entry == detour)
            return true;
        DWORD protection = 0;
        if (!VirtualProtect(entry, sizeof(void*), PAGE_READWRITE, &protection))
        {
            Log::Write("Vtable %-34s FAILED (VirtualProtect, error %lu)", name, GetLastError());
            return false;
        }
        *original = *entry;
        *entry = detour;
        VirtualProtect(entry, sizeof(void*), protection, &protection);
        Log::Write("Vtable %-34s replaced (table %p)", name, *reinterpret_cast<void***>(object));
        return true;
    }

    void LogParameters(const char* when, const D3DPRESENT_PARAMETERS& p)
    {
        Log::Write("%s: %ux%u, %s, %u Hz, format %d, antialiasing %d (quality %lu), interval 0x%X, swap effect %d, %u back buffers, flags 0x%lX, automatic depth %s (format %d)", when,
                   p.BackBufferWidth, p.BackBufferHeight, p.Windowed ? "windowed" : "fullscreen",
                   p.FullScreen_RefreshRateInHz, p.BackBufferFormat, p.MultiSampleType, p.MultiSampleQuality,
                   p.PresentationInterval, p.SwapEffect, p.BackBufferCount, p.Flags,
                   p.EnableAutoDepthStencil ? "yes" : "no", int(p.AutoDepthStencilFormat));
    }

    void CountFrame()
    {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        if (g_lastFrame.QuadPart)
        {
            const double ms = 1000.0 * double(now.QuadPart - g_lastFrame.QuadPart) / double(g_frequency.QuadPart);
            // Moving average: a readable figure rather than one that flickers.
            g_state.msPerFrame = g_state.msPerFrame == 0.0 ? ms : g_state.msPerFrame * 0.95 + ms * 0.05;
            g_state.fps = g_state.msPerFrame > 0.0 ? 1000.0 / g_state.msPerFrame : 0.0;
        }
        g_lastFrame = now;
        ++g_state.frames;

        // Heartbeat in the log: first frame, then every thirty seconds.
        static LARGE_INTEGER lastBeat{};
        if (g_state.frames == 1 || double(now.QuadPart - lastBeat.QuadPart) / double(g_frequency.QuadPart) >= 30.0)
        {
            lastBeat = now;
            Log::Write("Frame %llu: %.0f fps, focused %s", g_state.frames, g_state.fps,
                       GetForegroundWindow() == g_state.window ? "yes" : "no");
        }
    }

    // Everything Requiem does on each frame, right before it goes to the screen.
    void BeforePresent(IDirect3DDevice9* device, IDirect3DSurface9* backBuffer)
    {
        CountFrame();
        Post::Frame();
        Studio::AfterScene(device, backBuffer);
        Overlay::Draw(device);
        Screenshot::AfterFrame(device, backBuffer, g_state.frames);
    }

    // Requiem draws into the game's swap chain buffer, right before the game presents it.
    void __fastcall h_Flip(void* engine, void* edx)
    {
        auto* chain = *reinterpret_cast<IDirect3DSwapChain9**>(static_cast<uint8_t*>(engine) + g_swapChainOffset);
        if (chain && g_state.device)
        {
            D3DPRESENT_PARAMETERS pp{};
            if (SUCCEEDED(chain->GetPresentParameters(&pp)))
            {
                g_state.width = pp.BackBufferWidth;
                g_state.height = pp.BackBufferHeight;
            }
            Photo::Frame();
            Player::Frame();
            Items::Frame();
            FreeCam::Frame();
            Actors::Frame();
            Awareness::Frame();
            Escort::Frame();
            Rating::Frame();
            Arsenal::Frame();
            Developer::Frame();
            Campaign::Frame();
            Mods::Frame();
            MainMenu::Frame();
            Display::BeforeFrame(engine);
            Detail::Frame(engine);
            Textures::Frame();
            Gamepad::Frame();
            Instinct::Frame();
            IDirect3DSurface9* backBuffer = nullptr;
            chain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &backBuffer);
            BeforePresent(g_state.device, backBuffer);
            if (backBuffer)
                backBuffer->Release();
        }
        o_Flip(engine, edx);
        if (g_state.device)
        {
            UiScale::EndFrame();
            Display::AfterFrame(engine);
        }
    }

    // The style the game gave its window, before Requiem took the frame away.
    LONG g_frameStyle = 0, g_frameExStyle = 0;
    bool g_framed = true;

    // Fullscreen without the exclusive mode. Asked for fullscreen (Window 0) with the borderless
    // setting on, the device is made in a window instead, which covers the whole screen without
    // a frame: the picture is the same, Alt+Tab is instant, and other windows can be shown over
    // the game (a mod's page, the Steam overlay). The game is given back its own parameters, with
    // its fullscreen kept, so that it never knows.
    bool g_heldFullscreen = false;

    // The automatic depth buffer (defined below, after the original functions)
    void TakeAutoDepth(D3DPRESENT_PARAMETERS& p);
    void GiveAutoDepth(IDirect3DDevice9* device);
    void DropAutoDepth(IDirect3DDevice9* device);

    D3DPRESENT_PARAMETERS HoldFullscreen(const D3DPRESENT_PARAMETERS& asked)
    {
        D3DPRESENT_PARAMETERS p = asked;
        g_heldFullscreen = !asked.Windowed && Config::Get().borderless;
        if (!g_heldFullscreen)
            return p;
        p.Windowed = TRUE;
        p.FullScreen_RefreshRateInHz = 0;
        // a window only takes these three
        if (p.PresentationInterval != D3DPRESENT_INTERVAL_DEFAULT && p.PresentationInterval != D3DPRESENT_INTERVAL_ONE &&
            p.PresentationInterval != D3DPRESENT_INTERVAL_IMMEDIATE)
            p.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
        Log::Write("Fullscreen kept in a window covering the screen (no exclusive mode)");
        return p;
    }

    // Black bars around the picture when its shape is not the screen's (a 16:9 picture on a 21:9
    // screen): a black window of the screen's size right behind the game's, as a screen in
    // fullscreen would show them. Hidden with the game when it is minimised.
    HWND g_backdrop = nullptr;
    bool g_backdropWanted = false;

    LRESULT CALLBACK BackdropProc(HWND window, UINT message, WPARAM w, LPARAM l)
    {
        if (message == WM_MOUSEACTIVATE)
            return MA_NOACTIVATE;
        return DefWindowProcW(window, message, w, l);
    }

    void PlaceBackdrop()
    {
        const HWND game = g_state.window;
        if (!g_backdropWanted || !game || !IsWindow(game) || IsIconic(game) || !IsWindowVisible(game))
        {
            if (g_backdrop)
                ShowWindow(g_backdrop, SW_HIDE);
            return;
        }
        if (!g_backdrop)
        {
            WNDCLASSW type{};
            type.lpfnWndProc = &BackdropProc;
            type.hInstance = GetModuleHandleW(nullptr);
            type.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
            type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            type.lpszClassName = L"RequiemBackdrop";
            RegisterClassW(&type);
            g_backdrop = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"RequiemBackdrop", L"", WS_POPUP, 0, 0, 0,
                                         0, nullptr, nullptr, type.hInstance, nullptr);
            if (!g_backdrop)
                return;
        }
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromWindow(game, MONITOR_DEFAULTTONEAREST), &monitor);
        const RECT& r = monitor.rcMonitor;
        SetWindowPos(g_backdrop, game, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    // What the runtime wrote back (buffer count, sizes) goes back to the game, not the window.
    void GiveBack(D3DPRESENT_PARAMETERS& game, const D3DPRESENT_PARAMETERS& used)
    {
        const BOOL windowed = game.Windowed;
        const UINT refresh = game.FullScreen_RefreshRateInHz;
        const UINT interval = game.PresentationInterval;
        const BOOL autoDepth = game.EnableAutoDepthStencil;
        game = used;
        game.EnableAutoDepthStencil = autoDepth;
        game.Windowed = windowed;
        game.FullScreen_RefreshRateInHz = refresh;
        game.PresentationInterval = interval;
    }

    void WindowStyle(bool borderless)
    {
        HWND window = g_state.window;
        if (!window || !IsWindow(window) || !g_state.parameters.Windowed)
            return;
        constexpr LONG FRAME = WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
        constexpr LONG FRAME_EX = WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE | WS_EX_WINDOWEDGE;
        RECT client{};
        GetClientRect(window, &client);
        const int width = g_state.parameters.BackBufferWidth ? int(g_state.parameters.BackBufferWidth) : client.right;
        const int height = g_state.parameters.BackBufferHeight ? int(g_state.parameters.BackBufferHeight) : client.bottom;
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor);
        const RECT& screen = monitor.rcMonitor;
        if (g_heldFullscreen)
        {
            // the game asked for fullscreen: the picture as large as the screen allows, its shape
            // kept, black bars around it if the shapes differ
            if (g_framed)
            {
                g_frameStyle = GetWindowLongW(window, GWL_STYLE);
                g_frameExStyle = GetWindowLongW(window, GWL_EXSTYLE);
            }
            const int sw = screen.right - screen.left, sh = screen.bottom - screen.top;
            const double scale = std::min(sw / double(std::max(1, width)), sh / double(std::max(1, height)));
            const int w = std::min(sw, int(width * scale + 0.5)), h = std::min(sh, int(height * scale + 0.5));
            SetWindowLongW(window, GWL_STYLE, (g_frameStyle & ~FRAME) | WS_POPUP);
            SetWindowLongW(window, GWL_EXSTYLE, g_frameExStyle & ~(FRAME_EX | WS_EX_TOPMOST));
            SetWindowPos(window, HWND_NOTOPMOST, screen.left + (sw - w) / 2, screen.top + (sh - h) / 2, w, h,
                         SWP_FRAMECHANGED | SWP_NOACTIVATE);
            g_framed = false;
            g_backdropWanted = w < sw - 1 || h < sh - 1;
            PlaceBackdrop();
            Log::Write("Fullscreen window: %dx%d picture shown %dx%d on the %dx%d screen", width, height, w, h, sw, sh);
        }
        else if (borderless)
        {
            if (g_framed)
            {
                g_frameStyle = GetWindowLongW(window, GWL_STYLE);
                g_frameExStyle = GetWindowLongW(window, GWL_EXSTYLE);
            }
            SetWindowLongW(window, GWL_STYLE, (g_frameStyle & ~FRAME) | WS_POPUP);
            SetWindowLongW(window, GWL_EXSTYLE, g_frameExStyle & ~FRAME_EX);
            const int x = screen.left + std::max(0L, (screen.right - screen.left - width) / 2);
            const int y = screen.top + std::max(0L, (screen.bottom - screen.top - height) / 2);
            SetWindowPos(window, nullptr, x, y, width, height, SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE);
            g_framed = false;
            Log::Write("Window without frame: %dx%d at %d, %d", width, height, x, y);
        }
        else if (!g_framed)
        {
            SetWindowLongW(window, GWL_STYLE, g_frameStyle);
            SetWindowLongW(window, GWL_EXSTYLE, g_frameExStyle);
            RECT frame{0, 0, width, height};
            AdjustWindowRectEx(&frame, g_frameStyle, FALSE, g_frameExStyle);
            const int w = frame.right - frame.left, h = frame.bottom - frame.top;
            SetWindowPos(window, nullptr, screen.left + std::max(0L, (screen.right - screen.left - w) / 2),
                         screen.top + std::max(0L, (screen.bottom - screen.top - h) / 2), w, h,
                         SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE);
            g_framed = true;
            Log::Write("Window frame given back");
        }
    }

    HRESULT STDMETHODCALLTYPE h_Reset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* parameters)
    {
        Overlay::BeforeReset();
        if (parameters)
            LogParameters("Reset requested", *parameters);
        Fxaa::BeforeReset();
        Post::BeforeReset();
        Instinct::BeforeReset();
        FreeCam::BeforeReset();
        Studio::BeforeReset();
        Textures::BeforeReset(device);
        DropAutoDepth(device);
        D3DPRESENT_PARAMETERS used{};
        if (parameters)
        {
            used = HoldFullscreen(*parameters);
            TakeAutoDepth(used);
        }
        const HRESULT hr = o_Reset(device, parameters ? &used : nullptr);
        if (SUCCEEDED(hr))
            GiveAutoDepth(device);
        if (parameters)
            GiveBack(*parameters, used);
        if (SUCCEEDED(hr) && parameters)
        {
            g_state.parameters = used;
            if (used.Windowed)
            {
                g_framed = true; // a change of mode may have given the window its frame back
                if (Config::Get().borderless)
                    PostMessageW(g_state.window, Render::WINDOW_STYLE_MESSAGE, 0, 0);
            }
        }
        else
            Log::Write("Reset: failed 0x%08lX", hr);
        Overlay::AfterReset();
        return hr;
    }

    // Anisotropic filtering: a texture seen at a grazing angle (floors, walls, roads) keeps
    // its detail in the distance instead of turning to mush. Every linear minification
    // filter the game asks for becomes anisotropic, at the level of the setting.
    HRESULT STDMETHODCALLTYPE h_SetSamplerState(IDirect3DDevice9* device, DWORD sampler, D3DSAMPLERSTATETYPE type,
                                                DWORD value)
    {
        const DWORD level = std::min<DWORD>(static_cast<DWORD>(std::max(0, Config::Get().anisotropy)),
                                            g_state.maxAnisotropy);
        if (level > 1)
        {
            if (type == D3DSAMP_MINFILTER && value == D3DTEXF_LINEAR)
            {
                if (!g_state.anisotropySeen)
                    Log::Write("Anisotropic filtering x%lu applied to the game's textures", level);
                g_state.anisotropySeen = true;
                o_SetSamplerState(device, sampler, D3DSAMP_MAXANISOTROPY, level);
                value = D3DTEXF_ANISOTROPIC;
            }
            else if (type == D3DSAMP_MAXANISOTROPY)
                value = std::max(value, level);
        }
        return o_SetSamplerState(device, sampler, type, value);
    }

    // HD textures: the game's texture is swapped for its replacement, if there is one
    // (Textures.cpp identifies each texture once, by the hash of its pixels).
    HRESULT STDMETHODCALLTYPE h_SetTexture(IDirect3DDevice9* device, DWORD stage, IDirect3DBaseTexture9* texture)
    {
        return o_SetTexture(device, stage, Textures::Substitute(texture));
    }

    // --- The engine's own targets: shadow maps and the copies of the scene -----------------
    using FnCreateTexture = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL,
                                                         IDirect3DTexture9**, HANDLE*);
    using FnCreateSurface = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, UINT, D3DFORMAT, D3DMULTISAMPLE_TYPE,
                                                         DWORD, BOOL, IDirect3DSurface9**, HANDLE*);
    using FnStretchRect = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DSurface9*, const RECT*,
                                                       IDirect3DSurface9*, const RECT*, D3DTEXTUREFILTERTYPE);
    using FnSetScissor = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*);
    FnCreateTexture o_CreateTexture = nullptr;
    FnCreateSurface o_CreateDepthStencil = nullptr;
    FnStretchRect o_StretchRect = nullptr;
    FnSetScissor o_SetScissor = nullptr;

    // Shadow maps (g_texShadowMapColor[4] and g_pShadowMapDepthBuffers in ReHitman): the
    // engine draws the characters' shadows, seen from the light, into four 256x256 R16F
    // targets with a 256x256 D16 depth buffer. Created larger, they hold the same view with
    // more texels: the shaders read them in 0..1 coordinates and do not care about the size.
    constexpr UINT SHADOW_MAP = 256;
    UINT g_shadowSize = SHADOW_MAP; // the size given to the shadow maps created last
    UINT ShadowSize()
    {
        const int asked = Config::Get().shadowResolution;
        return asked == 512 || asked == 1024 || asked == 2048 ? UINT(asked) : SHADOW_MAP;
    }

    HRESULT STDMETHODCALLTYPE h_CreateTexture(IDirect3DDevice9* device, UINT w, UINT h, UINT levels, DWORD usage,
                                              D3DFORMAT format, D3DPOOL pool, IDirect3DTexture9** out, HANDLE* shared)
    {
        if ((usage & D3DUSAGE_RENDERTARGET) && w == SHADOW_MAP && h == SHADOW_MAP && format == D3DFMT_R16F)
        {
            if (g_shadowSize != ShadowSize())
                Log::Write("Shadow maps: %ux%u instead of %ux%u", ShadowSize(), ShadowSize(), SHADOW_MAP, SHADOW_MAP);
            g_shadowSize = ShadowSize();
            w = h = g_shadowSize;
        }
        return o_CreateTexture(device, w, h, levels, usage, format, pool, out, shared);
    }

    HRESULT STDMETHODCALLTYPE h_CreateDepthStencil(IDirect3DDevice9* device, UINT w, UINT h, D3DFORMAT format,
                                                   D3DMULTISAMPLE_TYPE ms, DWORD q, BOOL discard,
                                                   IDirect3DSurface9** out, HANDLE* shared)
    {
        if (w == SHADOW_MAP && h == SHADOW_MAP && format == D3DFMT_D16)
            w = h = ShadowSize();
        else if (Post::CreateSceneDepth(device, w, h, format, ms, out))
            return D3D_OK;
        else
        {
            static int told = 0;
            if (told < 8)
            {
                ++told;
                Log::Write("Depth buffer %ux%u, format %d, antialiasing %d: kept as the engine asked", w, h,
                           int(format), int(ms));
            }
        }
        return o_CreateDepthStencil(device, w, h, format, ms, q, discard, out, shared);
    }

    // The engine keeps a one-texel border empty around each shadow map with a scissor
    // rectangle (1, 1)-(254, 254): on a larger map it grows with it, or only the corner is drawn.
    HRESULT STDMETHODCALLTYPE h_SetScissor(IDirect3DDevice9* device, const RECT* rect)
    {
        if (rect && g_shadowSize != SHADOW_MAP && rect->right <= LONG(SHADOW_MAP) && rect->bottom <= LONG(SHADOW_MAP))
        {
            IDirect3DSurface9* target = nullptr;
            D3DSURFACE_DESC desc{};
            const bool shadow = SUCCEEDED(device->GetRenderTarget(0, &target)) && target &&
                                SUCCEEDED(target->GetDesc(&desc)) && desc.Format == D3DFMT_R16F &&
                                desc.Width == g_shadowSize && desc.Height == g_shadowSize;
            if (target)
                target->Release();
            if (shadow)
            {
                const LONG k = LONG(g_shadowSize / SHADOW_MAP);
                const RECT scaled{rect->left * k, rect->top * k, rect->right * k, rect->bottom * k};
                return o_SetScissor(device, &scaled);
            }
        }
        return o_SetScissor(device, rect);
    }

    // The engine draws its scene into a texture and copies it for its effects: FXAA runs on
    // the scene just before the first of those copies.
    HRESULT STDMETHODCALLTYPE h_StretchRect(IDirect3DDevice9* device, IDirect3DSurface9* src, const RECT* sr,
                                            IDirect3DSurface9* dst, const RECT* dr, D3DTEXTUREFILTERTYPE filter)
    {
        // First: the raw scene, before any of Requiem's passes.
        FreeCam::BeforeCopy(device, src, g_state.frames, {o_SetTexture, o_SetSamplerState, o_StretchRect});
        Post::BeforeCopy(device, src, g_state.frames, {o_SetTexture, o_SetSamplerState, o_StretchRect});
        Fxaa::BeforeCopy(device, src, g_state.frames, {o_SetTexture, o_SetSamplerState, o_StretchRect});
        Instinct::BeforeCopy(device, src, g_state.frames, {o_SetTexture, o_SetSamplerState, o_StretchRect});
        Post::AfterCopies(device, src, g_state.frames, {o_SetTexture, o_SetSamplerState, o_StretchRect});
        return o_StretchRect(device, src, sr, dst, dr, filter);
    }

    // The depth buffer the scene is drawn into, for the ambient occlusion (Post::BeforeCopy).
    using FnSetDepthStencil = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, IDirect3DSurface9*);
    FnSetDepthStencil o_SetDepthStencil = nullptr;
    HRESULT STDMETHODCALLTYPE h_SetDepthStencil(IDirect3DDevice9* device, IDirect3DSurface9* surface)
    {
        Post::DepthBound(surface, g_state.frames);
        return o_SetDepthStencil(device, surface);
    }

    // The automatic depth buffer Direct3D makes with the device cannot be read as a texture.
    // The engine draws the scene into it in fullscreen (in a window it makes its own, which
    // Requiem makes readable): there, the ambient occlusion found only a stray buffer with one
    // building in it (issue #2). Direct3D is asked for none, and a readable one of the same
    // format is bound in its place, after the device is made and after each Reset.
    bool g_autoDepthWanted = false;
    D3DFORMAT g_autoDepthFormat = D3DFMT_UNKNOWN;
    IDirect3DSurface9* g_autoDepth = nullptr; // ours: the device lets go of it whenever another is bound

    void TakeAutoDepth(D3DPRESENT_PARAMETERS& p)
    {
        g_autoDepthWanted = p.EnableAutoDepthStencil && p.MultiSampleType == D3DMULTISAMPLE_NONE &&
                            (p.AutoDepthStencilFormat == D3DFMT_D24S8 || p.AutoDepthStencilFormat == D3DFMT_D24X8);
        if (!g_autoDepthWanted)
            return;
        g_autoDepthFormat = p.AutoDepthStencilFormat;
        p.EnableAutoDepthStencil = FALSE;
        p.Flags &= ~DWORD(D3DPRESENTFLAG_DISCARD_DEPTHSTENCIL);
    }

    void GiveAutoDepth(IDirect3DDevice9* device)
    {
        if (!g_autoDepthWanted || !device)
            return;
        IDirect3DSurface9* backBuffer = nullptr;
        D3DSURFACE_DESC screen{};
        if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer)))
            return;
        backBuffer->GetDesc(&screen);
        backBuffer->Release();
        IDirect3DSurface9* depth = nullptr;
        const bool readable =
            Post::CreateSceneDepth(device, screen.Width, screen.Height, g_autoDepthFormat, D3DMULTISAMPLE_NONE, &depth);
        // No INTZ: an ordinary one, the game needs its depth buffer
        if (!readable && FAILED(o_CreateDepthStencil(device, screen.Width, screen.Height, g_autoDepthFormat,
                                                     D3DMULTISAMPLE_NONE, 0, FALSE, &depth, nullptr)))
        {
            Log::Write("Automatic depth buffer (%ux%u) could not be made", screen.Width, screen.Height);
            return;
        }
        device->SetDepthStencilSurface(depth);
        g_autoDepth = depth;
        Log::Write("Automatic depth buffer (%ux%u, format %d): %s", screen.Width, screen.Height,
                   int(g_autoDepthFormat), readable ? "a readable one in its place" : "an ordinary one in its place");
    }

    // Before a Reset: Direct3D refuses it while the device or Requiem still holds a depth buffer.
    void DropAutoDepth(IDirect3DDevice9* device)
    {
        if (!g_autoDepth)
            return;
        IDirect3DSurface9* bound = nullptr;
        if (SUCCEEDED(device->GetDepthStencilSurface(&bound)) && bound)
        {
            if (bound == g_autoDepth)
                device->SetDepthStencilSurface(nullptr);
            bound->Release();
        }
        g_autoDepth->Release();
        g_autoDepth = nullptr;
    }

    // The colour the scene is cleared with: what the free camera takes for "nothing to see".
    using FnClear = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float,
                                                DWORD);
    FnClear o_Clear = nullptr;
    HRESULT STDMETHODCALLTYPE h_Clear(IDirect3DDevice9* device, DWORD count, const D3DRECT* rects, DWORD flags,
                                      D3DCOLOR colour, float z, DWORD stencil)
    {
        FreeCam::OnClear(device, count, flags, colour);
        return o_Clear(device, count, rects, flags, colour, z, stencil);
    }

    // Instinct colours the actors' meshes by drawing them a second time, right after the
    // game's own draw (Instinct.h).
    Instinct::FnDrawIndexed o_DrawIndexedPrimitive = nullptr;
    HRESULT STDMETHODCALLTYPE h_DrawIndexedPrimitive(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, INT base,
                                                     UINT minIndex, UINT vertices, UINT start, UINT count)
    {
        const HRESULT hr = o_DrawIndexedPrimitive(device, type, base, minIndex, vertices, start, count);
        Post::Drawn();
        if (SUCCEEDED(hr) && Instinct::Tinting())
            Instinct::AfterDraw(device, o_DrawIndexedPrimitive, type, base, minIndex, vertices, start, count);
        return hr;
    }

    void HookDevice(IDirect3DDevice9* device)
    {
        ReplaceInVtable(device, VT_DEVICE_DRAWINDEXEDPRIMITIVE, reinterpret_cast<void*>(&h_DrawIndexedPrimitive),
                        reinterpret_cast<void**>(&o_DrawIndexedPrimitive), "Device::DrawIndexedPrimitive");
        ReplaceInVtable(device, VT_DEVICE_CREATETEXTURE, reinterpret_cast<void*>(&h_CreateTexture),
                        reinterpret_cast<void**>(&o_CreateTexture), "Device::CreateTexture");
        ReplaceInVtable(device, VT_DEVICE_CREATEDEPTHSTENCIL, reinterpret_cast<void*>(&h_CreateDepthStencil),
                        reinterpret_cast<void**>(&o_CreateDepthStencil), "Device::CreateDepthStencilSurface");
        ReplaceInVtable(device, VT_DEVICE_STRETCHRECT, reinterpret_cast<void*>(&h_StretchRect),
                        reinterpret_cast<void**>(&o_StretchRect), "Device::StretchRect");
        ReplaceInVtable(device, VT_DEVICE_SETDEPTHSTENCIL, reinterpret_cast<void*>(&h_SetDepthStencil),
                        reinterpret_cast<void**>(&o_SetDepthStencil), "Device::SetDepthStencilSurface");
        ReplaceInVtable(device, VT_DEVICE_CLEAR, reinterpret_cast<void*>(&h_Clear),
                        reinterpret_cast<void**>(&o_Clear), "Device::Clear");
        ReplaceInVtable(device, VT_DEVICE_SETSCISSORRECT, reinterpret_cast<void*>(&h_SetScissor),
                        reinterpret_cast<void**>(&o_SetScissor), "Device::SetScissorRect");
        D3DCAPS9 caps{};
        if (SUCCEEDED(device->GetDeviceCaps(&caps)))
        {
            g_state.maxAnisotropy = (caps.TextureFilterCaps & D3DPTFILTERCAPS_MINFANISOTROPIC) ? caps.MaxAnisotropy : 1;
            Log::Write("Anisotropic filtering: card up to x%lu, setting x%d", g_state.maxAnisotropy,
                       Config::Get().anisotropy);
        }
        ReplaceInVtable(device, VT_DEVICE_SETSAMPLERSTATE, reinterpret_cast<void*>(&h_SetSamplerState),
                        reinterpret_cast<void**>(&o_SetSamplerState), "Device::SetSamplerState");
        ReplaceInVtable(device, VT_DEVICE_SETTEXTURE, reinterpret_cast<void*>(&h_SetTexture),
                        reinterpret_cast<void**>(&o_SetTexture), "Device::SetTexture");
        ReplaceInVtable(device, VT_DEVICE_RESET, reinterpret_cast<void*>(&h_Reset),
                        reinterpret_cast<void**>(&o_Reset), "Device::Reset");
    }

    HRESULT STDMETHODCALLTYPE h_CreateDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE type, HWND window,
                                             DWORD behavior, D3DPRESENT_PARAMETERS* parameters,
                                             IDirect3DDevice9** result)
    {
        D3DADAPTER_IDENTIFIER9 identifier{};
        if (SUCCEEDED(d3d->GetAdapterIdentifier(adapter, 0, &identifier)))
            g_state.adapter = identifier.Description;
        Log::Write("CreateDevice: adapter %u (%s), window %p, behavior 0x%lX", adapter, g_state.adapter.c_str(),
                   window, behavior);
        if (parameters)
            LogParameters("Requested parameters", *parameters);

        D3DPRESENT_PARAMETERS used{};
        if (parameters)
        {
            used = HoldFullscreen(*parameters);
            TakeAutoDepth(used);
        }
        const HRESULT hr = o_CreateDevice(d3d, adapter, type, window, behavior, parameters ? &used : nullptr, result);
        if (parameters)
            GiveBack(*parameters, used);
        if (FAILED(hr) || !result || !*result)
        {
            Log::Write("CreateDevice: failed 0x%08lX", hr);
            return hr;
        }

        g_state.device = *result;
        g_state.window = window ? window : (parameters ? parameters->hDeviceWindow : nullptr);
        if (parameters)
            g_state.parameters = used;
        HookDevice(*result);
        GiveAutoDepth(*result);
        if (Config::Get().borderless)
            WindowStyle(true);
        return hr;
    }

    IDirect3D9* WINAPI h_Direct3DCreate9(UINT version)
    {
        IDirect3D9* d3d = o_Direct3DCreate9(version);
        Log::Write("Direct3DCreate9(0x%X) -> %p", version, d3d);
        if (d3d)
            Hook(Virtual(d3d, VT_D3D9_CREATEDEVICE), reinterpret_cast<void*>(&h_CreateDevice),
                 reinterpret_cast<void**>(&o_CreateDevice), "IDirect3D9::CreateDevice");
        return d3d;
    }
}

bool Render::Install()
{
    QueryPerformanceFrequency(&g_frequency);

    if (MH_Initialize() != MH_OK)
    {
        Log::Write("MinHook: initialization failed");
        return false;
    }
    HMODULE d3d9 = LoadLibraryW(L"d3d9.dll");
    void* target = d3d9 ? reinterpret_cast<void*>(GetProcAddress(d3d9, "Direct3DCreate9")) : nullptr;
    if (!target)
    {
        Log::Write("d3d9.dll or Direct3DCreate9 not found");
        return false;
    }
    if (!Hook(target, reinterpret_cast<void*>(&h_Direct3DCreate9), reinterpret_cast<void**>(&o_Direct3DCreate9),
              "Direct3DCreate9"))
        return false;

    // ZRenderWintelD3D::Flip: "m_pSwapChain->Present(0, 0, 0, 0, 0)" followed by the test
    // for D3DERR_DEVICELOST. 0x48BC70 in the Steam build, 0x48BE70 in ReHitman's.
    const uint8_t* flip = Pattern::Find(Pattern::GameImage(),
        "A1 ?? ?? ?? ?? 56 8B F1 8B 48 0C E8 ?? ?? ?? ?? 8B 86 ?? ?? ?? ?? 85 C0 74 ?? 8B 08 "
        "6A 00 6A 00 6A 00 6A 00 6A 00 50 FF 51 0C 3D 68 08 76 88", "ZRenderWintelD3D::Flip");
    if (!flip)
        return false;
    g_swapChainOffset = *reinterpret_cast<const uint32_t*>(flip + 18);
    Log::Write("ZRenderWintelD3D::Flip found at %p (m_pSwapChain at +0x%X)", flip, g_swapChainOffset);
    return Hook(const_cast<uint8_t*>(flip), reinterpret_cast<void*>(&h_Flip), reinterpret_cast<void**>(&o_Flip),
                "ZRenderWintelD3D::Flip");
}

Fxaa::Originals Render::Originals()
{
    return {o_SetTexture, o_SetSamplerState, o_StretchRect};
}

const Render::State& Render::Get()
{
    return g_state;
}

void Render::ApplyWindowStyle()
{
    WindowStyle(Config::Get().borderless);
}

bool Render::HeldFullscreen()
{
    return g_heldFullscreen;
}

void Render::GameWindowMessage(unsigned message)
{
    // the black bars follow the game: minimised, restored, brought back in front
    if (g_backdropWanted && (message == WM_SIZE || message == WM_ACTIVATE || message == WM_SHOWWINDOW))
        PlaceBackdrop();
}
