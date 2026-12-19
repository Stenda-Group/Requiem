#include "Overlay.h"
#include "Campaign.h"
#include "Cues.h"
#include "Display.h"
#include "Game.h"
#include "Input.h"
#include "Log.h"
#include "Render.h"
#include "Screenshot.h"
#include "Settings.h"
#include "UiScale.h"
#include "Textures.h"
#include "Photo.h"
#include "Player.h"
#include "Actors.h"
#include "Arsenal.h"
#include "Awareness.h"
#include "Escort.h"
#include "Rating.h"
#include "Developer.h"
#include "Fxaa.h"
#include "Post.h"
#include "Gamepad.h"
#include "Update.h"
#include "FreeCam.h"
#include "Instinct.h"
#include "Items.h"
#include "Mods.h"
#include "Profiles.h"
#include "BrandLogo.h"

#include "../../sdk/RequiemMod.h"

#include <imgui.h>
#include <imgui_internal.h> // ImTextCharFromUtf8
#include <imgui_impl_dx9.h>
#include <imgui_impl_win32.h>
#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace
{
    // ------------------------------------------------------------------ state

    bool g_ready = false;
    bool g_open = false;
    HWND g_window = nullptr;
    WNDPROC g_gameProc = nullptr;

    bool g_overlayKeyDown = false;
    bool g_screenshotKeyDown = false;
    bool g_previousTabDown = false;
    bool g_nextTabDown = false;

    ImFont* g_fontBody = nullptr;
    ImFont* g_fontBold = nullptr;
    ImFont* g_fontSmall = nullptr;
    ImFont* g_fontTitle = nullptr;
    ImFont* g_fontBrand = nullptr;
    ImFont* g_fontMono = nullptr;

    IDirect3DTexture9* g_logo = nullptr; // the emblem (BrandLogo.h); managed: survives a Reset

    float g_openAnim = 0.f;  // 0 closed, 1 open
    float g_tabAnim = 1.f;   // 0 right after a tab change, 1 settled
    float g_accentX = -1.f;  // animated underline of the current tab (relative to the bar)
    float g_accentWidth = 0.f;
    float g_toastTime = 0.f; // seconds left for the toast
    std::string g_toast;

    constexpr int HISTORY = 160;
    float g_frameTimes[HISTORY] = {};
    int g_frameIndex = 0;

    enum Tab { TAB_OVERVIEW, TAB_PLAYER, TAB_ACTORS, TAB_ITEMS, TAB_DISPLAY, TAB_VIDEOS, TAB_SETTINGS, TAB_DEVELOPER, TAB_CONSOLE, TAB_ABOUT, TAB_COUNT };
    constexpr const char* TAB_NAMES[TAB_COUNT] = {"Overview", "Player", "Actors", "Items", "Display", "Videos", "Settings", "Developer", "Console", "About"};
    constexpr const char* TAB_DESCRIPTIONS[TAB_COUNT] = {
        "The game, the renderer and how fast it runs.",
        "47 himself: god mode, invisibility, ammo, time, teleport.",
        "Everyone in the mission: guards, civilians and targets.",
        "Anything the level carries, given to 47 one by one.",
        "Resolution and field of view for modern screens.",
        "Cutscenes and intro videos.",
        "Requiem's own preferences.",
        "What the engine's own debug menu switched, where the released game still has it.",
        "What Requiem has been doing, live.",
        "Requiem, its sources and its credits.",
    };
    int g_tab = TAB_OVERVIEW;

    // ------------------------------------------------------------------ look

    constexpr ImVec4 RED{0.78f, 0.09f, 0.11f, 1.f};
    constexpr ImVec4 RED_SOFT{0.93f, 0.33f, 0.33f, 1.f};
    constexpr ImVec4 RED_DARK{0.42f, 0.05f, 0.07f, 1.f};
    constexpr ImVec4 BACKGROUND{0.055f, 0.055f, 0.063f, 0.97f};
    constexpr ImVec4 BAR{0.04f, 0.04f, 0.047f, 0.94f};
    constexpr ImVec4 TEXT{0.93f, 0.91f, 0.89f, 1.f};
    constexpr ImVec4 MUTED{0.53f, 0.52f, 0.55f, 1.f};
    constexpr ImVec4 GOOD{0.46f, 0.80f, 0.50f, 1.f};
    constexpr ImVec4 WARNING{1.f, 0.62f, 0.22f, 1.f};

    // Latin-1, Cyrillic (the trespassing notice in Russian), general punctuation (– — ’ “ ” • …)
    // and the arrows of the key hints.
    const ImWchar GLYPHS[] = { 0x0020, 0x00FF, 0x0152, 0x0153, 0x0400, 0x04FF, 0x2010, 0x2027, 0x2190, 0x2193, 0 };

    ImU32 Color(ImVec4 c, float alpha = 1.f)
    {
        c.w *= alpha * ImGui::GetStyle().Alpha;
        return ImGui::ColorConvertFloat4ToU32(c);
    }

    float EaseOut(float t)
    {
        t = std::clamp(t, 0.f, 1.f);
        return 1.f - (1.f - t) * (1.f - t) * (1.f - t);
    }

    // Exponential approach: frame-rate independent smoothing.
    float Approach(float current, float target, float speed, float dt)
    {
        return current + (target - current) * (1.f - std::exp(-speed * dt));
    }

    float Em()
    {
        return g_fontBody ? g_fontBody->FontSize : 17.f;
    }

    int g_capturing = -1;        // index of the key binding waiting for a key, or -1
    bool g_captureArmed = false; // every key released since the capture began
    float g_noticeTime = 0.f;
    std::string g_notice;

    void Toast(const char* text)
    {
        g_toast = text;
        g_toastTime = 2.2f;
    }

    // The tabs in their order: Requiem's, with a tab for each mod that has a menu after
    // "Actors". A mod's tab id is TAB_COUNT + its rank among them.
    std::vector<int> TabOrder()
    {
        std::vector<int> order = {TAB_OVERVIEW, TAB_PLAYER, TAB_ACTORS, TAB_ITEMS};
        for (int i = 0; i < Mods::MenuCount(); ++i)
            order.push_back(TAB_COUNT + i);
        for (int tab = TAB_DISPLAY; tab < TAB_COUNT; ++tab)
            order.push_back(tab);
        return order;
    }

    std::string TabName(int tab)
    {
        return tab < TAB_COUNT ? TAB_NAMES[tab] : Mods::MenuName(tab - TAB_COUNT);
    }

    void SelectTab(int tab)
    {
        if (tab == g_tab)
            return;
        g_tab = tab;
        g_tabAnim = 0.f;
    }

    // The previous (-1) or next (+1) tab, round.
    void SelectStep(int step)
    {
        const std::vector<int> order = TabOrder();
        const auto at = std::find(order.begin(), order.end(), g_tab);
        const int index = at == order.end() ? 0 : int(at - order.begin());
        SelectTab(order[(index + step + int(order.size())) % int(order.size())]);
    }

    std::string KeyName(int vk)
    {
        if (vk == 0)
            return "None";
        if (vk == VK_MBUTTON)
            return "Middle mouse button";
        if (vk == VK_XBUTTON1)
            return "Mouse button 4";
        if (vk == VK_XBUTTON2)
            return "Mouse button 5";
        if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
            return "Num " + std::to_string(vk - VK_NUMPAD0);
        if (vk >= VK_F1 && vk <= VK_F24)
            return "F" + std::to_string(vk - VK_F1 + 1);
        char name[64] = {};
        const UINT scan = MapVirtualKeyA(static_cast<UINT>(vk), MAPVK_VK_TO_VSC);
        if (scan && GetKeyNameTextA(static_cast<LONG>(scan << 16), name, sizeof(name)))
            return name;
        char code[16];
        sprintf_s(code, "0x%02X", vk);
        return code;
    }

    // ------------------------------------------------------------------ input

    bool IsInputMessage(UINT message)
    {
        return (message >= WM_KEYFIRST && message <= WM_KEYLAST) || (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST);
    }

    LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM w, LPARAM l)
    {
        if (message == Render::WINDOW_STYLE_MESSAGE)
        {
            Render::ApplyWindowStyle();
            return 0;
        }
        if (message == WM_SIZE || message == WM_ACTIVATE || message == WM_SHOWWINDOW)
            Render::GameWindowMessage(message);
        // Fullscreen kept in a window: the game's window must not stay "always on top", or it covers
        // every window a mod opens over it. It becomes so without asking when it comes back in front
        // right below an always-on-top window (an overlay, a mod's window, the IME window they own):
        // it goes back among the ordinary windows, at their top.
        if (message == WM_WINDOWPOSCHANGED && Render::HeldFullscreen() && (GetWindowLongW(window, GWL_EXSTYLE) & WS_EX_TOPMOST))
            SetWindowPos(window, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        if (message == WM_ACTIVATE)
            Log::Write("Game window %s", LOWORD(w) ? "activated" : "deactivated");
        else if (message == WM_KILLFOCUS)
            Log::Write("Game window: focus lost (to %p)", reinterpret_cast<HWND>(w));

        if (g_open)
        {
            // Page Up / Page Down switch tabs (see Overlay::Draw): ImGui must not also use them
            // to move its navigation cursor to the bottom of the window.
            const bool tabKey = (message == WM_KEYDOWN || message == WM_KEYUP) && (w == VK_PRIOR || w == VK_NEXT);
            // The mouse comes from DirectInput (Input.cpp), not from Windows' cursor.
            const bool mouse = message >= WM_MOUSEFIRST && message <= WM_MOUSELAST && Input::MouseSeen();
            if (!tabKey && !mouse)
                ImGui_ImplWin32_WndProcHandler(window, message, w, l);
            // While open, the menu keeps the keyboard for itself (except the key that closes it).
            if (IsInputMessage(message) && !(message == WM_KEYDOWN && static_cast<int>(w) == Config::Get().overlayKey))
                return 0;
        }
        return CallWindowProcW(g_gameProc, window, message, w, l);
    }

    // Rising edge of a key, only while the game has focus.
    bool Pressed(int key, bool& wasDown)
    {
        const bool down = GetForegroundWindow() == g_window && (GetAsyncKeyState(key) & 0x8000) != 0;
        const bool pressed = down && !wasDown;
        wasDown = down;
        return pressed;
    }

    // ------------------------------------------------------------------ set-up

    float Scale()
    {
        const float configured = Config::Get().overlayScale;
        if (configured > 0.f)
            return configured;
        const UINT height = Render::Get().parameters.BackBufferHeight;
        return height ? static_cast<float>(height) / 1080.f : 1.f;
    }

    void ApplyStyle(float scale)
    {
        ImGui::StyleColorsDark();
        ImGuiStyle& s = ImGui::GetStyle();
        s.WindowRounding = 12.f;
        s.ChildRounding = 8.f;
        s.FrameRounding = 6.f;
        s.PopupRounding = 8.f;
        s.GrabRounding = 6.f;
        s.ScrollbarRounding = 6.f;
        s.WindowPadding = ImVec2(0.f, 0.f);
        s.FramePadding = ImVec2(10.f, 6.f);
        s.ItemSpacing = ImVec2(10.f, 7.f);
        s.ItemInnerSpacing = ImVec2(8.f, 6.f);
        s.WindowBorderSize = 0.f;
        s.ChildBorderSize = 0.f;
        s.PopupBorderSize = 1.f;
        s.ScrollbarSize = 10.f;
        s.GrabMinSize = 12.f;

        ImVec4* c = s.Colors;
        c[ImGuiCol_Text] = TEXT;
        c[ImGuiCol_TextDisabled] = MUTED;
        c[ImGuiCol_WindowBg] = BACKGROUND;
        c[ImGuiCol_ChildBg] = ImVec4(0.f, 0.f, 0.f, 0.f);
        c[ImGuiCol_PopupBg] = ImVec4(0.075f, 0.075f, 0.085f, 0.99f);
        c[ImGuiCol_Border] = ImVec4(1.f, 1.f, 1.f, 0.07f);
        c[ImGuiCol_FrameBg] = ImVec4(0.12f, 0.12f, 0.14f, 1.f);
        c[ImGuiCol_FrameBgHovered] = ImVec4(0.17f, 0.17f, 0.20f, 1.f);
        c[ImGuiCol_FrameBgActive] = ImVec4(0.21f, 0.21f, 0.24f, 1.f);
        c[ImGuiCol_Button] = ImVec4(0.14f, 0.14f, 0.16f, 1.f);
        c[ImGuiCol_ButtonHovered] = RED_DARK;
        c[ImGuiCol_ButtonActive] = RED;
        c[ImGuiCol_Header] = ImVec4(RED.x, RED.y, RED.z, 0.35f);
        c[ImGuiCol_HeaderHovered] = ImVec4(1.f, 1.f, 1.f, 0.06f);
        c[ImGuiCol_HeaderActive] = ImVec4(RED.x, RED.y, RED.z, 0.55f);
        c[ImGuiCol_CheckMark] = RED_SOFT;
        c[ImGuiCol_SliderGrab] = RED;
        c[ImGuiCol_SliderGrabActive] = RED_SOFT;
        c[ImGuiCol_Separator] = ImVec4(1.f, 1.f, 1.f, 0.07f);
        c[ImGuiCol_ScrollbarBg] = ImVec4(0.f, 0.f, 0.f, 0.f);
        c[ImGuiCol_ScrollbarGrab] = ImVec4(1.f, 1.f, 1.f, 0.10f);
        c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(1.f, 1.f, 1.f, 0.16f);
        c[ImGuiCol_ScrollbarGrabActive] = ImVec4(1.f, 1.f, 1.f, 0.22f);
        c[ImGuiCol_PlotLines] = RED_SOFT;
        c[ImGuiCol_PlotHistogram] = RED;
        c[ImGuiCol_NavCursor] = RED_SOFT;
        c[ImGuiCol_TextSelectedBg] = ImVec4(RED.x, RED.y, RED.z, 0.45f);
        s.ScaleAllSizes(scale);
    }

    void Initialize(IDirect3DDevice9* device)
    {
        D3DDEVICE_CREATION_PARAMETERS creation{};
        device->GetCreationParameters(&creation);
        g_window = creation.hFocusWindow ? creation.hFocusWindow : Render::Get().window;
        if (!g_window)
            return;

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr; // the layout is never saved
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

        const float scale = Scale();
        char fonts[MAX_PATH];
        GetWindowsDirectoryA(fonts, MAX_PATH);
        strcat_s(fonts, "\\Fonts\\");
        auto load = [&](const char* file, float size) -> ImFont* {
            const std::string path = std::string(fonts) + file;
            if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES)
                return nullptr;
            return io.Fonts->AddFontFromFileTTF(path.c_str(), size * scale, nullptr, GLYPHS);
        };
        g_fontBody = load("segoeui.ttf", 17.f); // first font: ImGui's default
        if (!g_fontBody)
            g_fontBody = io.Fonts->AddFontDefault();
        g_fontBold = load("seguisb.ttf", 17.f);
        g_fontSmall = load("segoeui.ttf", 14.5f);
        g_fontTitle = load("bahnschrift.ttf", 30.f);
        g_fontBrand = load("bahnschrift.ttf", 24.f);
        g_fontMono = load("consola.ttf", 14.5f);
        if (!g_fontBold) g_fontBold = g_fontBody;
        if (!g_fontSmall) g_fontSmall = g_fontBody;
        if (!g_fontTitle) g_fontTitle = g_fontBold;
        if (!g_fontBrand) g_fontBrand = g_fontTitle;
        if (!g_fontMono) g_fontMono = g_fontSmall;

        ApplyStyle(scale);

        ImGui_ImplWin32_Init(g_window);
        ImGui_ImplDX9_Init(device);
        if (SUCCEEDED(device->CreateTexture(BrandLogo::SIZE, BrandLogo::SIZE, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
                                            &g_logo, nullptr)))
        {
            D3DLOCKED_RECT locked{};
            if (SUCCEEDED(g_logo->LockRect(0, &locked, nullptr, 0)))
            {
                for (int y = 0; y < BrandLogo::SIZE; ++y)
                {
                    const unsigned char* from = BrandLogo::RGBA + y * BrandLogo::SIZE * 4;
                    unsigned char* to = static_cast<unsigned char*>(locked.pBits) + y * locked.Pitch;
                    for (int x = 0; x < BrandLogo::SIZE; ++x, from += 4, to += 4)
                    {
                        to[0] = from[2]; // A8R8G8B8 is B, G, R, A in memory
                        to[1] = from[1];
                        to[2] = from[0];
                        to[3] = from[3];
                    }
                }
                g_logo->UnlockRect(0);
            }
        }
        g_gameProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(g_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&WindowProc)));
        g_ready = true;
        g_open = Config::Get().overlayOpen;
        g_openAnim = g_open ? 1.f : 0.f;
        Log::Write("Overlay ready (window %p, scale %.2f)%s", g_window, scale, g_open ? ", open" : "");
    }

    // ------------------------------------------------------------------ widgets

    void SectionTitle(const char* title)
    {
        ImGui::Dummy(ImVec2(0.f, Em() * 0.15f));
        ImGui::PushFont(g_fontSmall);
        ImGui::PushStyleColor(ImGuiCol_Text, RED_SOFT);
        std::string upper = title;
        for (char& ch : upper)
            ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));
        ImGui::TextUnformatted(upper.c_str());
        ImGui::PopStyleColor();
        ImGui::PopFont();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y - Em() * 0.2f),
                                            ImVec2(p.x + ImGui::GetContentRegionAvail().x, p.y - Em() * 0.2f),
                                            Color(ImVec4(1.f, 1.f, 1.f, 0.07f)));
        ImGui::Dummy(ImVec2(0.f, Em() * 0.05f));
    }

    void RowLabel(const char* label)
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", label);
        ImGui::SameLine(Em() * 9.5f);
    }

    void Row(const char* label, const char* format, ...)
    {
        RowLabel(label);
        va_list args;
        va_start(args, format);
        ImGui::TextV(format, args);
        va_end(args);
    }

    void Note(const char* text)
    {
        ImGui::PushFont(g_fontSmall);
        ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
        ImGui::PushTextWrapPos(0.f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }

    // A small rounded badge on the current line.
    void Pill(const char* text, ImVec4 color)
    {
        ImGui::SameLine();
        ImGui::PushFont(g_fontSmall);
        const ImVec2 size = ImGui::CalcTextSize(text);
        const float padX = Em() * 0.5f, padY = Em() * 0.12f;
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float y = p.y + (ImGui::GetFrameHeight() - size.y - padY * 2.f) * 0.5f;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(ImVec2(p.x, y), ImVec2(p.x + size.x + padX * 2.f, y + size.y + padY * 2.f),
                          Color(color, 0.16f), Em());
        dl->AddText(ImVec2(p.x + padX, y + padY), Color(color), text);
        ImGui::Dummy(ImVec2(size.x + padX * 2.f, ImGui::GetFrameHeight()));
        ImGui::PopFont();
    }

    bool PrimaryButton(const char* label)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, RED);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, RED_SOFT);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, RED_DARK);
        const bool pressed = ImGui::Button(label, ImVec2(0.f, Em() * 2.f));
        ImGui::PopStyleColor(3);
        return pressed;
    }

    bool SecondaryButton(const char* label)
    {
        return ImGui::Button(label, ImVec2(0.f, Em() * 2.f));
    }

    // A key drawn as a keycap, followed by what it does.
    void KeyHint(const char* key, const char* action)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImGui::PushFont(g_fontSmall);
        const ImVec2 size = ImGui::CalcTextSize(key);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float pad = Em() * 0.38f;
        dl->AddRectFilled(p, ImVec2(p.x + size.x + pad * 2.f, p.y + size.y + pad * 0.6f),
                          Color(ImVec4(1.f, 1.f, 1.f, 0.09f)), Em() * 0.25f);
        dl->AddText(ImVec2(p.x + pad, p.y + pad * 0.3f), Color(TEXT), key);
        ImGui::Dummy(ImVec2(size.x + pad * 2.f, size.y + pad * 0.6f));
        ImGui::SameLine(0.f, Em() * 0.4f);
        ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + pad * 0.3f);
        ImGui::TextUnformatted(action);
        ImGui::PopStyleColor();
        ImGui::PopFont();
        ImGui::SameLine(0.f, Em() * 1.3f);
    }

    // ------------------------------------------------------------------ tabs

    void TabOverview()
    {
        const Render::State& render = Render::Get();
        const D3DPRESENT_PARAMETERS& p = render.parameters;

        SectionTitle("Game");
        Row("Build", "%s", Game::Build().empty() ? "?" : Game::Build().c_str());
        if (Game::IsKnownBuild())
            Pill("Supported", GOOD);
        else
            Pill("Unknown build", WARNING);

        {
            const Update::State update = Update::Get();
            switch (update.stage)
            {
            case Update::Stage::Available:
                Row("Update", "Requiem %s is out (About tab)", update.latest.c_str());
                Pill("New version", WARNING);
                break;
            case Update::Stage::Installed:
                Row("Update", "Requiem %s installed: restart the game", update.latest.c_str());
                Pill("Restart", GOOD);
                break;
            default:
                break;
            }
        }

        SectionTitle("Renderer");
        Row("Graphics card", "%s", render.adapter.c_str());
        Row("Resolution", "%u × %u", render.width, render.height);
        Pill(Display::Aspect(render.width, render.height), RED_SOFT);
        Row("Display mode", "%s", p.Windowed ? "Windowed" : "Fullscreen");
        if (!p.Windowed && p.FullScreen_RefreshRateInHz)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("· %u Hz", p.FullScreen_RefreshRateInHz);
        }
        Row("Antialiasing", "%s", !Config::Get().antialiasing ? "Off" : Fxaa::Active() ? "FXAA" : "FXAA (in missions)");
        Row("Ambient occlusion", "%s", !Config::Get().ambientOcclusion ? "Off"
                                       : Post::EngineFilterOff()        ? "Unavailable (game's Post filter off)"
                                       : !Post::DepthReadable()         ? "Unavailable (depth not readable)"
                                       : Post::Occluding()              ? (Post::OcclusionHalf() ? "SSAO (half size)" : "SSAO")
                                                                        : "SSAO (in missions)");
        if (Config::Get().horPlus && Display::HorPlusFactor() > 1.001f)
            Row("Field of view", "Hor+ (× %.2f wider)", Display::HorPlusFactor());
        else
            Row("Field of view", "Original");
        if (Config::Get().anisotropy > 1 && render.maxAnisotropy > 1)
            Row("Texture filtering", "Anisotropic × %lu%s",
                std::min<unsigned long>(Config::Get().anisotropy, render.maxAnisotropy),
                render.anisotropySeen ? "" : " (not used yet)");
        else
            Row("Texture filtering", "The game's own");
        Row("Game interface", "× %.2f%s", UiScale::Current(), Config::Get().uiScale > 0.f ? "" : " (automatic)");
        {
            const Textures::Stats t = Textures::GetStats();
            if (Config::Get().replaceTextures && t.available)
                Row("HD textures", "%u in video memory (%.0f MB)%s", t.replaced, t.replacedMegabytes,
                    t.overBudget ? ", budget reached" : "");
            else
                Row("HD textures", "%s", t.available ? "Off" : "None installed");
        }
        Row("Missions", "%s", Config::Get().unlockMissions ? "All unlocked" : "The profile's progress");
        if (Config::Get().unlockWeapons && Arsenal::Added() > 0)
            Row("Weapons", "All unlocked (%d entries completed, not saved to the profile)", Arsenal::Added());
        else
            Row("Weapons", "%s", Config::Get().unlockWeapons ? "All unlocked" : "The profile's own");
        {
            const Gamepad::Status pad = Gamepad::Get();
            Row("Controller", "%s", !Config::Get().gamepad ? "Off"
                                    : !pad.available     ? "XInput unavailable"
                                    : pad.connected      ? "Connected"
                                                         : "None connected");
        }

        SectionTitle("Performance");
        ImGui::PushFont(g_fontTitle);
        ImGui::Text("%.0f", render.fps);
        ImGui::PopFont();
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::Dummy(ImVec2(0.f, Em() * 0.35f));
        ImGui::TextDisabled("frames per second");
        ImGui::Text("%.2f ms per frame", render.msPerFrame);
        ImGui::EndGroup();

        // Frame times, oldest on the left.
        float ordered[HISTORY];
        float highest = 1.f;
        for (int i = 0; i < HISTORY; ++i)
        {
            ordered[i] = g_frameTimes[(g_frameIndex + i) % HISTORY];
            highest = std::max(highest, ordered[i]);
        }
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(1.f, 1.f, 1.f, 0.03f));
        ImGui::PlotLines("##frametimes", ordered, HISTORY, 0, nullptr, 0.f, highest * 1.25f,
                         ImVec2(ImGui::GetContentRegionAvail().x, Em() * 4.f));
        ImGui::PopStyleColor();
        Note("Frame time over the last frames (lower is smoother).");
    }

    void TabDisplay()
    {
        const Render::State& render = Render::Get();
        Settings& settings = Config::Get();

        SectionTitle("Window");
        const bool held = Render::HeldFullscreen();
        ImGui::BeginDisabled(!render.parameters.Windowed);
        if (ImGui::Checkbox("Without frame (borderless)", &settings.borderless) && !held)
            Render::ApplyWindowStyle();
        ImGui::EndDisabled();
        Note(held ? "Fullscreen in a window covering the screen, without the exclusive mode: Alt+Tab is instant "
                    "and other windows (a mod's page, Steam's) show over the game. Changed, it applies at the next "
                    "start."
             : render.parameters.Windowed
                 ? "No title bar nor frame, centred on the screen: at the screen's resolution, the game covers it "
                   "exactly, and Alt+Tab is instant. In fullscreen, no exclusive mode."
                 : "For the windowed mode (Window 1 in HitmanBloodMoney.ini).");

        SectionTitle("Resolution");
        // Same list as the game's Options menu; the change goes through the engine, as if it
        // came from that menu, and is written to HitmanBloodMoney.ini.
        static int choice = -1;
        const std::vector<Display::Mode> modes = Display::Modes();
        if (choice < 0 || choice >= int(modes.size()))
            for (int i = 0; i < int(modes.size()); ++i)
                if (modes[i].width == render.width && modes[i].height == render.height)
                    choice = i;
        char preview[48] = "—";
        if (choice >= 0 && choice < int(modes.size()))
            sprintf_s(preview, "%u × %u   %s", modes[choice].width, modes[choice].height,
                      Display::Aspect(modes[choice].width, modes[choice].height));
        ImGui::SetNextItemWidth(Em() * 13.f);
        if (ImGui::BeginCombo("##resolution", preview, ImGuiComboFlags_HeightLarge))
        {
            for (int i = 0; i < int(modes.size()); ++i)
            {
                char label[48];
                sprintf_s(label, "%u × %u   %s", modes[i].width, modes[i].height,
                          Display::Aspect(modes[i].width, modes[i].height));
                const bool current = modes[i].width == render.width && modes[i].height == render.height;
                if (current)
                    ImGui::PushStyleColor(ImGuiCol_Text, RED_SOFT);
                if (ImGui::Selectable(label, i == choice))
                    choice = i;
                if (current)
                    ImGui::PopStyleColor();
                if (i == choice)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        const bool different = choice >= 0 && choice < int(modes.size()) &&
                               (modes[choice].width != render.width || modes[choice].height != render.height);
        ImGui::BeginDisabled(!different);
        if (PrimaryButton("  Apply  "))
        {
            Display::Request(modes[choice]);
            Toast(Player::InMission() ? "Resolution applied when you leave the mission" : "Resolution applied");
        }
        ImGui::EndDisabled();
        Note("The same list as the game's Options menu: every mode your screen offers, ultrawide and 4K "
             "included. The choice is saved to HitmanBloodMoney.ini. The engine cannot change it during a "
             "mission: chosen there, it applies once you are back in the menus.");

        SectionTitle("Field of view");
        ImGui::Checkbox("Hor+ widescreen field of view", &settings.horPlus);
        if (settings.horPlus && Display::HorPlusFactor() > 1.001f)
        {
            char factor[32];
            sprintf_s(factor, "× %.2f wider", Display::HorPlusFactor());
            Pill(factor, RED_SOFT);
        }
        Note("Keeps the original 4:3 vertical view and widens the sides, instead of cropping the top "
             "and bottom of the image on wide screens.");

        SectionTitle("Antialiasing");
        ImGui::Checkbox("Smooth the edges (FXAA)", &settings.antialiasing);
        if (settings.antialiasing && Fxaa::Active())
        {
            ImGui::SameLine();
            Pill("active", RED_SOFT);
        }
        Note("Smooths the jagged edges of walls, characters and objects in missions. Applied to the scene "
             "before the game's interface, which stays sharp.");

        SectionTitle("Light and colour");
        if (Post::EngineFilterOff())
        {
            ImGui::PushStyleColor(ImGuiCol_Text, WARNING);
            ImGui::TextWrapped("The game's Post filter option is Off: ambient occlusion, the levels' colour filter, "
                               "the livelier picture, the glow and the sharpening below need it. Set Options > "
                               "Graphics > Post filter to High (the Low quality preset turns it off).");
            ImGui::PopStyleColor();
        }
        ImGui::Checkbox("Ambient occlusion (SSAO)", &settings.ambientOcclusion);
        if (settings.ambientOcclusion && Post::Occluding())
        {
            ImGui::SameLine();
            Pill("active", RED_SOFT);
        }
        if (settings.ambientOcclusion)
        {
            RowLabel("Strength");
            ImGui::SetNextItemWidth(Em() * 12.f);
            ImGui::SliderInt("##aoStrength", &settings.aoStrength, 0, 200, "%d %%");
            RowLabel("Resolution");
            ImGui::SetNextItemWidth(Em() * 12.f);
            const char* sizes[] = {"Automatic", "Full", "Half"};
            ImGui::Combo("##aoResolution", &settings.aoResolution, sizes, 3);
            if (settings.aoResolution == 0 && Post::OcclusionHalf())
            {
                ImGui::SameLine();
                ImGui::TextDisabled("half chosen for this card");
            }
        }
        Note("Darkens where surfaces meet - corners, the foot of a wall, under furniture, the folds of "
             "clothes - as the light of a room does, which the 2006 engine never did.");
        ImGui::Checkbox("Softer light and colours", &settings.colourGrading);
        if (settings.colourGrading)
        {
            RowLabel("Strength");
            ImGui::SetNextItemWidth(Em() * 12.f);
            ImGui::SliderInt("##gradingStrength", &settings.gradingStrength, 0, 200, "%d %%");
        }
        Note("The deepest shadows lifted a little, the brightest highlights rolled off instead of clipped, "
             "shadows a touch cooler and lights a touch warmer. Made by Requiem, in missions.");
        RowLabel("The levels' colour filter");
        ImGui::SetNextItemWidth(Em() * 12.f);
        ImGui::SliderInt("##levelFilter", &settings.levelFilter, 0, 100, "%d %%");
        Note("Each level lays its own tint over the picture, which darkens and dulls it. Lower, the colours "
             "come back; at 100 %, the game as it was. Effects of the game (a blow, a drug) keep all of it.");
        ImGui::Checkbox("Livelier picture", &settings.tone);
        if (settings.tone)
        {
            RowLabel("Clarity");
            ImGui::SetNextItemWidth(Em() * 12.f);
            ImGui::SliderInt("##clarity", &settings.clarity, 0, 100, "%d %%");
            RowLabel("Vibrance");
            ImGui::SetNextItemWidth(Em() * 12.f);
            ImGui::SliderInt("##vibrance", &settings.vibrance, 0, 100, "%d %%");
            RowLabel("Contrast");
            ImGui::SetNextItemWidth(Em() * 12.f);
            ImGui::SliderInt("##contrast", &settings.contrast, 0, 100, "%d %%");
        }
        Note("Clarity gives relief to stone, cloth and faces; vibrance brings colour back to dull tones and "
             "spares the skin; contrast deepens the shadows a little and lifts the lights.");
        ImGui::Checkbox("Glow around light", &settings.bloom);
        if (settings.bloom)
        {
            RowLabel("Strength");
            ImGui::SetNextItemWidth(Em() * 12.f);
            ImGui::SliderInt("##bloomStrength", &settings.bloomStrength, 0, 200, "%d %%");
        }
        Note("Lamps, windows and sunlit walls shed a soft halo, as light does through a lens.");

        SectionTitle("Sharpness");
        ImGui::Checkbox("Sharpen the picture", &settings.sharpen);
        if (settings.sharpen)
        {
            RowLabel("Strength");
            ImGui::SetNextItemWidth(Em() * 12.f);
            ImGui::SliderInt("##sharpenStrength", &settings.sharpenStrength, 0, 100, "%d %%");
        }
        Note("Brings back the detail of textures softened by the smoothing and the engine's effects; "
             "edges that are already sharp are left alone.");
        ImGui::Checkbox("The levels' blur of the distance", &settings.engineBlur);
        Note("Some levels blur what is far away, as a camera would. Off, the distance stays sharp.");

        SectionTitle("Level of detail");
        RowLabel("Full detail up to");
        ImGui::SetNextItemWidth(Em() * 12.f);
        ImGui::SliderFloat("##detail", &settings.detailDistance, 1.f, 4.f, "x %.1f the distance");
        if (settings.detailDistance < 1.01f)
        {
            ImGui::SameLine();
            Pill("the game's own", RED_SOFT);
        }
        Note("Characters and scenery keep their finest models farther before the game swaps them for simpler "
             "ones (originally from 3 m for the scenery, 6 m for characters). Applies at once.");

        SectionTitle("Shadows");
        {
            static const int SIZES[] = {256, 512, 1024, 2048};
            static const char* LABELS[] = {"256 (original)", "512", "1024", "2048"};
            int index = 0;
            for (int i = 0; i < 4; ++i)
                if (settings.shadowResolution >= SIZES[i])
                    index = i;
            RowLabel("Character shadow maps");
            ImGui::SetNextItemWidth(Em() * 12.f);
            if (ImGui::Combo("##shadows", &index, LABELS, 4))
                settings.shadowResolution = SIZES[index];
            Note("The shadows characters cast, drawn with more detail: sharp edges instead of blocks. They "
                 "appear when shadows are switched on in the game's own options. Taken into account at the next "
                 "start or change of resolution.");
        }

        SectionTitle("Textures");
        RowLabel("Anisotropic filtering");
        static const int LEVELS[] = {0, 2, 4, 8, 16};
        static const char* NAMES[] = {"Off (the game's own)", "x 2", "x 4", "x 8", "x 16"};
        int level = 0;
        for (int i = 0; i < 5; ++i)
            if (settings.anisotropy >= LEVELS[i])
                level = i;
        ImGui::SetNextItemWidth(Em() * 12.f);
        if (ImGui::Combo("##anisotropy", &level, NAMES, 5))
            settings.anisotropy = LEVELS[level];
        if (render.maxAnisotropy > 1)
        {
            ImGui::SameLine();
            char limit[32];
            sprintf_s(limit, "card: up to x %lu", render.maxAnisotropy);
            Pill(limit, RED_SOFT);
        }
        Note("Keeps floors, walls and roads sharp in the distance instead of blurring them. Costs next to "
             "nothing on a modern card.");
        ImGui::Checkbox("HD textures", &settings.replaceTextures);
        {
            const Textures::Stats t = Textures::GetStats();
            ImGui::SameLine();
            char text[96];
            sprintf_s(text, "%u in video memory, %.0f MB, %u available", t.replaced, t.replacedMegabytes,
                      t.available);
            Pill(text, RED_SOFT);
        }
        Note("Pictures from Requiem\\textures\\replace (made by the launcher) in place of the "
             "game's own, up to 2048 px. They live in video memory only, within [Textures] "
             "video_budget_mb, and take nothing from the game's 2 GB. Applies at once.");
        ImGui::Checkbox("Dump the textures the game uses", &settings.dumpTextures);
        Note("Writes each texture once to Requiem\\textures\\dump, to inspect them. "
             "Takes effect the next time the game starts.");

        SectionTitle("Game interface");
        RowLabel("Interface size");
        ImGui::SetNextItemWidth(Em() * 12.f);
        if (ImGui::SliderFloat("##uiscale", &settings.uiScale, 0.f, 3.f,
                               settings.uiScale <= 0.f ? "Automatic" : "× %.2f"))
            settings.uiScale = settings.uiScale < 0.5f ? (settings.uiScale < 0.25f ? 0.f : 0.5f) : settings.uiScale;
        ImGui::SameLine();
        char current[32];
        sprintf_s(current, "× %.2f now", UiScale::Current());
        Pill(current, RED_SOFT);
        Note("The game draws its HUD, menus and texts in fixed pixels: tiny in 1440p or 4K. Automatic "
             "follows the screen height (× 1 up to 1080p, × 2 in 4K). Applies at once; saved with "
             "\"Save settings\".");
    }

    void TabVideos()
    {
        Settings& settings = Config::Get();
        SectionTitle("Skipping");
        bool all = settings.skipVideos == "*";
        if (ImGui::Checkbox("Skip every video", &all))
            settings.skipVideos = all ? "*" : "";
        ImGui::BeginDisabled(all);
        static char list[512] = {};
        static std::string shown;
        if (shown != settings.skipVideos)
        {
            shown = settings.skipVideos;
            strncpy_s(list, shown == "*" ? "" : shown.c_str(), _TRUNCATE);
        }
        RowLabel("Videos to skip");
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        if (ImGui::InputTextWithHint("##videos", "intro_bi, outro…", list, sizeof(list)))
        {
            settings.skipVideos = list;
            shown = settings.skipVideos;
        }
        ImGui::EndDisabled();
        Note("Names without folder or extension, separated by commas. A skipped video ends after a single "
             "frame, as if it had been watched. Saved with \"Save settings\".");
    }

    void TabPlayer()
    {
        Settings& settings = Config::Get();
        if (!Player::Available())
        {
            Note("The game's cheat table was not found in this build: the player options are unavailable.");
            return;
        }
        SectionTitle("47");
        ImGui::Checkbox("God mode", &settings.godMode);
        Note("Bullets, falls and explosions do not hurt.");
        ImGui::Checkbox("Invisible", &settings.invisible);
        Note("Guards and civilians never notice 47, whatever he does.");
        ImGui::Checkbox("Infinite ammo", &settings.infiniteAmmo);
        ImGui::SameLine(0.f, Em() * 2.f);
        ImGui::Checkbox("No reloading", &settings.infiniteClip);
        ImGui::Checkbox("Hide the HUD", &settings.hideHud);
        Note("The game's interface disappears (health, compass, weapon): for screenshots. Off again at every start.");
        ImGui::Checkbox("No clip", &settings.noclip);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(Em() * 9.f);
        ImGui::SliderFloat("##noclipspeed", &settings.noclipSpeed, 0.5f, 20.f, "%.1f m/s");
        Note("Fly through walls where the camera looks (the mouse turns it): W/Z forward, S back, A/Q and D "
             "sideways, Space up, Ctrl down, Shift four times faster. 47 stays still. Off again at every start.");

        SectionTitle("Places");
        {
            float mat[9], centre[3], half = 0.f;
            if (Player::HitmanPlacement(mat, centre, &half))
                Row("47 stands at", "%.1f, %.1f, %.1f m", centre[0] / 100.f, (centre[1] - half) / 100.f, centre[2] / 100.f);
            ImGui::BeginDisabled(!Player::InMission());
            if (SecondaryButton("  Remember this place  "))
                Player::RememberPlace();
            ImGui::EndDisabled();
            const std::vector<Player::Place> places = Player::Places();
            for (int i = 0; i < int(places.size()); ++i)
            {
                ImGui::PushID(i);
                RowLabel(places[i].name);
                ImGui::TextDisabled("%.1f, %.1f, %.1f m", places[i].feet[0] / 100.f, places[i].feet[1] / 100.f,
                                    places[i].feet[2] / 100.f);
                ImGui::SameLine();
                if (ImGui::SmallButton(" Go "))
                    Player::GoToPlace(i);
                ImGui::SameLine();
                if (ImGui::SmallButton(" Forget "))
                    Player::ForgetPlace(i);
                ImGui::PopID();
            }
            Note("47 goes back there in one click. Kept for each mission, from one game to the next.");
        }

        SectionTitle("Free camera");
        ImGui::BeginDisabled(!FreeCam::Available() || (!settings.freeCam && !Player::InMission()));
        ImGui::Checkbox("Free camera", &settings.freeCam);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::SetNextItemWidth(Em() * 9.f);
        ImGui::SliderFloat("##freecamspeed", &settings.freeCamSpeed, 25.f, 5000.f, "%.0f cm/s", ImGuiSliderFlags_Logarithmic);
        ImGui::Checkbox("Freeze the game while flying", &settings.freeCamFreeze);
        RowLabel("Mouse sensitivity");
        ImGui::SetNextItemWidth(Em() * 12.f);
        ImGui::SliderFloat("##freecamsens", &settings.freeCamSensitivity, 0.02f, 0.5f, "%.2f");
        Note(!FreeCam::Available() ? "The game's camera was not found in this build."
             : "The view leaves 47: the mouse turns it, W/Z S A/Q D move it, Space and C go up and down, Shift "
               "is faster and Alt slower, the wheel sets the speed, P freezes the game. 47 waits where he is; the teleport key "
               "puts him under the camera. Off again at every start.");

        ImGui::BeginDisabled(!FreeCam::Available() || !Player::InMission());
        if (SecondaryButton(Photo::Active() ? "  Leave photo mode  " : "  Photo mode  "))
        {
            Photo::Toggle();
            g_open = false;
        }
        ImGui::EndDisabled();
        Note("The game stands still for a picture: zoom, tilt, depth of field, filters; a PNG in Requiem\\photos.");

        SectionTitle("Time");
        RowLabel("Game speed");
        ImGui::SetNextItemWidth(Em() * 12.f);
        if (ImGui::SliderFloat("##timescale", &settings.timeScale, 0.1f, 2.f, "x %.2f"))
            Player::ApplyTimeScale();
        ImGui::SameLine();
        if (SecondaryButton("  Normal  "))
        {
            settings.timeScale = 1.f;
            Player::ApplyTimeScale();
        }
        RowLabel("Slow-motion key");
        ImGui::SetNextItemWidth(Em() * 12.f);
        ImGui::SliderFloat("##slowmotion", &settings.slowMotion, 0.1f, 0.9f, "x %.2f");
        Note("The slow-motion key switches between this speed and normal speed.");

        SectionTitle("Actions");
        const bool mission = Player::InMission();
        ImGui::BeginDisabled(!mission);
        if (SecondaryButton("  Give every weapon  "))
            Player::Request(Player::Action::GiveAll);
        ImGui::SameLine();
        if (SecondaryButton("  Teleport where the camera looks  "))
            Player::Request(Player::Action::Teleport);
        ImGui::SameLine();
        if (SecondaryButton("  Complete the mission  "))
            Player::Request(Player::Action::CompleteLevel);
        ImGui::EndDisabled();
        Note(mission ? "Done at the start of the next frame, by the game's own cheat functions."
                     : "Available once a mission is loaded.");
        Note("Shortcut keys are set in the Settings tab. These options are saved with \"Save settings\".");
    }

    char g_itemFilter[64] = {};
    int g_itemKind = 0; // 0 weapons, 1 ammunition, 2 the rest

    void TabItems()
    {
        if (!Items::Available())
        {
            Note("The game's item list was not found in this build.");
            return;
        }
        if (!Player::InMission())
        {
            Note("Available once a mission is loaded.");
            return;
        }
        const std::vector<Items::Item> items = Items::List();
        static const char* const kinds[] = {"Weapons", "Ammunition", "Other"};
        int counts[3] = {};
        for (const Items::Item& it : items)
            ++counts[int(it.kind)];
        for (int k = 0; k < 3; ++k)
        {
            if (k)
                ImGui::SameLine();
            const std::string label = std::string(kinds[k]) + " (" + std::to_string(counts[k]) + ")##kind" + std::to_string(k);
            if (k == g_itemKind ? PrimaryButton(label.c_str()) : SecondaryButton(label.c_str()))
                g_itemKind = k;
        }
        ImGui::SetNextItemWidth(Em() * 16.f);
        ImGui::InputTextWithHint("##itemfilter", "Search an item", g_itemFilter, sizeof(g_itemFilter));
        Note("Given as the game gives them: one of each, with its ammunition; the ammunition 47 carries is refilled.");
        std::string filter = g_itemFilter;
        for (char& ch : filter)
            ch = char(tolower(static_cast<unsigned char>(ch)));
        auto lower = [](std::string text)
        {
            for (char& ch : text)
                ch = char(tolower(static_cast<unsigned char>(ch)));
            return text;
        };
        if (ImGui::BeginTable("##items", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH,
                              ImVec2(0.f, ImGui::GetContentRegionAvail().y)))
        {
            ImGui::TableSetupColumn("Item", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("##give", ImGuiTableColumnFlags_WidthFixed, Em() * 6.f);
            for (const Items::Item& it : items)
            {
                if (int(it.kind) != g_itemKind)
                    continue;
                if (!filter.empty() && lower(it.label).find(filter) == std::string::npos &&
                    lower(it.name).find(filter) == std::string::npos)
                    continue;
                ImGui::PushID(it.name.c_str());
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(it.label.c_str());
                if (it.label != it.name && ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", it.name.c_str());
                ImGui::TableNextColumn();
                if (SecondaryButton("  Give  "))
                {
                    Items::Give(it.name);
                    Toast((it.label + " given").c_str());
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }

    void* g_selectedActor = nullptr;
    char g_actorFilter[64] = {};
    bool g_actorsAliveOnly = false;
    int g_actorsKind = -1; // -1: every kind

    ImVec4 StateColor(int state)
    {
        switch (state)
        {
        case int(Actors::State::Dead): return RED_SOFT;
        case int(Actors::State::Unconscious): return WARNING;
        case int(Actors::State::Asleep): return ImVec4(0.55f, 0.65f, 0.95f, 1.f);
        default: return GOOD;
        }
    }

    bool Matches(const Actors::Info& a)
    {
        if (g_actorsAliveOnly && a.state == int(Actors::State::Dead))
            return false;
        if (g_actorsKind >= 0 && Instinct::ShownKind(a.actor, a.kind) != g_actorsKind)
            return false;
        if (!g_actorFilter[0])
            return true;
        std::string text = Mods::ActorName(a.actor, a.name) + '\n' + a.label + '\n' + a.group + '\n' + a.name,
                    filter = g_actorFilter;
        for (char& c : text)
            c = char(tolower(static_cast<unsigned char>(c)));
        for (char& c : filter)
            c = char(tolower(static_cast<unsigned char>(c)));
        return text.find(filter) != std::string::npos;
    }

    void TabActors()
    {
        if (!Actors::Available())
        {
            Note("The game's actor class was not found in this build: actor management is unavailable.");
            return;
        }
        std::vector<Actors::Info> all = Actors::Snapshot();
        if (all.empty())
        {
            Note(Player::InMission() ? "Nobody else in this mission." : "Available once a mission is loaded.");
            return;
        }
        std::sort(all.begin(), all.end(), [](const Actors::Info& a, const Actors::Info& b) {
            return a.distance != b.distance ? a.distance < b.distance : strcmp(a.name, b.name) < 0;
        });
        int alive = 0, dead = 0, out = 0;
        for (const Actors::Info& a : all)
        {
            if (a.state == int(Actors::State::Dead))
                ++dead;
            else if (a.state == int(Actors::State::Unconscious))
                ++out;
            else
                ++alive;
        }
        Row("In the mission", "%d actors: %d standing, %d unconscious, %d dead", int(all.size()), alive, out, dead);

        ImGui::SetNextItemWidth(Em() * 12.f);
        ImGui::InputTextWithHint("##actorfilter", "Search a name", g_actorFilter, sizeof(g_actorFilter));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(Em() * 10.f);
        const char* preview = g_actorsKind < 0 ? "Every kind" : Actors::KindName(g_actorsKind);
        if (ImGui::BeginCombo("##actorkind", preview))
        {
            if (ImGui::Selectable("Every kind", g_actorsKind < 0))
                g_actorsKind = -1;
            for (int k = 0; k <= 7; ++k)
                if (ImGui::Selectable(Actors::KindName(k), g_actorsKind == k))
                    g_actorsKind = k;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::Checkbox("Hide the dead", &g_actorsAliveOnly);
        Settings& settings = Config::Get();
        ImGui::Checkbox("Names in the world", &settings.actorLabels);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(Em() * 9.f);
        ImGui::SliderFloat("##labelrange", &settings.actorLabelRange, 5.f, 150.f, "up to %.0f m");

        const Actors::Info* selected = nullptr;
        const float tableHeight = Em() * 16.f;
        if (ImGui::BeginTable("##actors", 5,
                              ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV |
                                  ImGuiTableFlags_SizingStretchProp,
                              ImVec2(0.f, tableHeight)))
        {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 3.f);
            ImGui::TableSetupColumn("Kind", ImGuiTableColumnFlags_WidthStretch, 1.6f);
            ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthStretch, 1.6f);
            ImGui::TableSetupColumn("Health", ImGuiTableColumnFlags_WidthStretch, 1.f);
            ImGui::TableSetupColumn("Distance", ImGuiTableColumnFlags_WidthStretch, 1.f);
            ImGui::TableHeadersRow();
            for (const Actors::Info& a : all)
            {
                if (a.actor == g_selectedActor)
                    selected = &a;
                if (!Matches(a))
                    continue;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(a.actor);
                const std::string who = Mods::ActorName(a.actor, a.name);
                char shown[200];
                sprintf_s(shown, "%s%s%s", who.c_str(), who.empty() ? "" : "  ",
                          a.label[0] ? a.label : (who.empty() ? "(no name)" : ""));
                if (ImGui::Selectable(shown, a.actor == g_selectedActor, ImGuiSelectableFlags_SpanAllColumns))
                    g_selectedActor = a.actor;
                if (a.group[0] && ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", a.group);
                ImGui::PopID();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(Actors::KindName(Instinct::ShownKind(a.actor, a.kind)));
                ImGui::TableNextColumn();
                ImGui::TextColored(StateColor(a.state), "%s", Actors::StateName(a.state));
                ImGui::TableNextColumn();
                ImGui::Text("%.0f %%", a.health * 100.f);
                ImGui::TableNextColumn();
                if (a.distance > 0.f)
                    ImGui::Text("%.1f m", a.distance);
                else
                    ImGui::TextDisabled("-");
            }
            ImGui::EndTable();
        }

        // The whole list at once, as filtered above.
        {
            std::vector<void*> listed;
            for (const Actors::Info& a : all)
                if (Matches(a) && a.state != int(Actors::State::Dead) && a.state != int(Actors::State::Unconscious))
                    listed.push_back(a.actor);
            ImGui::BeginDisabled(!Player::InMission() || listed.empty());
            char text[64];
            sprintf_s(text, "  Knock out the %d listed  ", int(listed.size()));
            if (SecondaryButton(text))
                for (void* actor : listed)
                    Actors::Request(actor, Actors::Action::KnockOut);
            ImGui::SameLine();
            sprintf_s(text, "  Kill the %d listed  ", int(listed.size()));
            if (SecondaryButton(text))
                for (void* actor : listed)
                    Actors::Request(actor, Actors::Action::Kill);
            ImGui::EndDisabled();
        }

        SectionTitle(selected ? (selected->label[0] ? selected->label : "(no name)") : "Selected actor");
        if (!selected)
        {
            Note("Click an actor in the list.");
            return;
        }
        Row("Kind", "%s", Actors::KindName(Instinct::ShownKind(selected->actor, selected->kind)));
        if (selected->group[0])
            Row("Group", "%s", selected->group);
        Row("In the level", "%s", selected->name);
        Row("State", "%s, health %.0f %%", Actors::StateName(selected->state), selected->health * 100.f);
        Row("Position", "%.1f, %.1f, %.1f m (%.1f m away)", selected->pos[0] / 100.f, selected->pos[1] / 100.f,
            selected->pos[2] / 100.f, selected->distance);
        const bool mission = Player::InMission();
        const bool standing = selected->state == int(Actors::State::Awake) || selected->state == int(Actors::State::Asleep);
        ImGui::BeginDisabled(!mission || selected->state == int(Actors::State::Dead));
        if (SecondaryButton("  Kill  "))
            Actors::Request(selected->actor, Actors::Action::Kill);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!mission || !standing);
        if (SecondaryButton("  Knock out  "))
            Actors::Request(selected->actor, Actors::Action::KnockOut);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!mission);
        if (SecondaryButton("  Bring to 47  "))
            Actors::Request(selected->actor, Actors::Action::BringToPlayer);
        ImGui::SameLine();
        if (SecondaryButton("  Go to this actor  "))
            Actors::Request(selected->actor, Actors::Action::GoTo);
        ImGui::EndDisabled();
        ImGui::BeginDisabled(!mission || selected->state == int(Actors::State::Dead) || selected->health >= 0.999f);
        if (SecondaryButton("  Heal  "))
            Actors::Request(selected->actor, Actors::Action::Heal);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!mission || !FreeCam::Available());
        if (SecondaryButton("  Watch with the free camera  "))
        {
            const float target[3] = {selected->pos[0], selected->pos[1] + 150.f, selected->pos[2]};
            FreeCam::LookAt(target, selected->facing);
        }
        ImGui::EndDisabled();
        Note("Done at the start of the next frame, by the actor's own functions. The selected actor is marked "
             "in the world while this tab is open.");
    }

    void KeyBindings()
    {
        Settings& settings = Config::Get();
        int count = 0;
        const KeyBinding* bindings = Config::Bindings(count);
        for (int i = 0; i < count; ++i)
        {
            RowLabel(bindings[i].label);
            ImGui::PushID(i);
            const bool waiting = g_capturing == i;
            const std::string text = waiting ? "Press a key..." : KeyName(settings.*bindings[i].key);
            if (SecondaryButton(("  " + text + "  ").c_str()) && !waiting)
            {
                g_capturing = i;
                g_captureArmed = false;
            }
            ImGui::PopID();
        }
        Note("Click a key, then press the new one. Escape cancels, Backspace removes the key.");
    }

    void TabSettings()
    {
        Settings& settings = Config::Get();

        SectionTitle("Keys");
        KeyBindings();

        SectionTitle("Menu");
        ImGui::Checkbox("Frame counter while the menu is closed", &settings.showFps);
        RowLabel("Menu scale");
        ImGui::SetNextItemWidth(Em() * 12.f);
        ImGui::SliderFloat("##scale", &settings.overlayScale, 0.f, 3.f,
                           settings.overlayScale <= 0.f ? "Automatic" : "%.2f");
        Note("Automatic follows the screen height (1.00 at 1080p). Takes effect the next time the game starts.");

        SectionTitle("Game");
        if (ImGui::Checkbox("Keep running in the background", &settings.runInBackground))
            Game::RunInBackground(settings.runInBackground);
        Note("By default the game pauses as soon as its window loses focus.");
        if (!Update::Get().offline)
        {
            ImGui::Checkbox("Check for updates at start-up", &settings.checkUpdates);
            Note("Reads Requiem's latest release on GitHub, a few seconds after the game starts; nothing is "
                 "sent. A new version is shown in Overview and installed from About.");
        }
        ImGui::Checkbox("Start on the main menu", &settings.autoProfile);
        Note("No profile screen: the profile played last is loaded, or one is created under your Windows "
             "name when there is none. \"Exit profile\" in the main menu still opens the game's profile "
             "screen. Takes effect the next time the game starts.");
        ImGui::Checkbox("Unlock every mission", &settings.unlockMissions);
        Note("The mission list shows all thirteen missions, whatever the profile has completed. "
             "Nothing is written to the profile. Takes effect the next time the list opens.");
        ImGui::Checkbox("Show when 47 is trespassing", &settings.trespassHud);
        Note("As in the later games: \"Trespassing\" above the health bar while 47's clothes do not "
             "allow where he stands, \"Hostile area\" where guards shoot on sight. In the language chosen "
             "in Requiem's launcher.");
        ImGui::Checkbox("Guards walk 47 out", &settings.escort);
        Note("As in the later games: a guard who catches 47 trespassing comes to him, an exit sign over his "
             "head, and walks him back to where he was allowed. Follow him and nothing more happens; stay "
             "behind or walk away and he turns hostile at once. Not in hostile areas, where guards shoot on "
             "sight.");
        ImGui::Checkbox("Show when 47 is suspected", &settings.suspicionHud);
        Note("Above it, from the game's own suspicion meter: \"Suspicious\" once it turns yellow, "
             "\"Spotted\" in red when it is full.");
        ImGui::Checkbox("Track Silent Assassin", &settings.ratingHud);
        Note("Right above the health bar: \"Silent Assassin\" while the mission would still end with it, "
             "then what cost it (witnesses, bodies found, caught on camera, people killed or hurt who were "
             "not targets), counted as the game counts them at the end.");
        ImGui::Checkbox("Show the mission's objectives", &settings.objectivesHud);
        Note("Top right, under the compass: each target by name and the mission's other objectives, "
             "ticked off as the game ticks them off on its map. A mod that writes the objectives of the "
             "mission played (a contract) shows its own instead.");
        ImGui::Checkbox("Interface sounds", &settings.uiSounds);
        Note("A short sound when 47 is suspected and when he is spotted, another when he walks into a "
             "place his clothes do not allow (rougher in a hostile area), and a chime for each objective "
             "ticked off.");
        if (settings.uiSounds)
        {
            RowLabel("Their volume");
            ImGui::SetNextItemWidth(Em() * 12.f);
            ImGui::SliderFloat("##uivolume", &settings.uiVolume, 0.f, 1.f, "%.2f");
            if (ImGui::IsItemDeactivatedAfterEdit())
                Cues::Play(Cues::Cue::Objective, 0.f); // heard at the volume chosen
        }
        ImGui::Checkbox("Unlock every weapon and upgrade", &settings.unlockWeapons);
        Note("In the briefing, the twenty-one weapons 47 can bring home from the missions, and every "
             "upgrade of the custom weapons and of the equipment, at no cost and whatever tier the campaign "
             "has reached; fitting an upgrade stays your choice. Nothing is written to the profile: "
             "turning this off gives back exactly what it has earned.");
        ImGui::Checkbox("Save as often as you like", &settings.freeSaves);
        Note("In a mission, Save in the pause menu no longer stops at the difficulty's limit (7 on Normal, "
             "3 on Expert). Professional keeps its rule: no saving.");

        SectionTitle("Instinct");
        {
            ImGui::Checkbox("Instinct while its key is held", &settings.instinct);
            RowLabel("Range");
            ImGui::SetNextItemWidth(Em() * 12.f);
            ImGui::SliderFloat("##instinctrange", &settings.instinctRange, 10.f, 150.f, "%.0f m");
            RowLabel("Sound volume");
            ImGui::SetNextItemWidth(Em() * 12.f);
            ImGui::SliderFloat("##instinctvolume", &settings.instinctVolume, 0.f, 1.f, "%.2f");
            RowLabel("Game sound muffled");
            ImGui::SetNextItemWidth(Em() * 12.f);
            ImGui::SliderFloat("##instinctmuffle", &settings.instinctMuffle, 0.f, 1.f, "%.2f");
            ImGui::Checkbox("White dot over who can see through a disguise", &settings.instinctEnforcers);
            RowLabel("Controller button");
            static const char* const LABELS[] = {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "Back", "Start",
                                                 "Left stick (click)", "Right stick (click)", "D-pad up",
                                                 "D-pad down", "D-pad left", "D-pad right"};
            const char* const* names = Gamepad::ButtonNames();
            int chosen = -1, count = 0;
            for (; names[count]; ++count)
                if (settings.gamepadInstinct == names[count])
                    chosen = count;
            const auto label = [&](int i) {
                return i < 0 ? "None" : i < int(sizeof(LABELS) / sizeof(LABELS[0])) ? LABELS[i] : names[i];
            };
            ImGui::SetNextItemWidth(Em() * 12.f);
            if (ImGui::BeginCombo("##instinctbutton", label(chosen)))
            {
                for (int i = -1; i < count; ++i)
                    if (ImGui::Selectable(label(i), i == chosen))
                        settings.gamepadInstinct = i < 0 ? "" : names[i];
                ImGui::EndCombo();
            }
            Note("The picture turns grey; the people within range are outlined, through "
                 "the walls too: civilians in white, guards and police in amber, targets all in red; "
                 "the game's sound is muffled. The key is "
                 "in Keys above (mouse button 5, the upper side button, by default). In a mission the controller button no longer does "
                 "what the game gave it.");
        }

        SectionTitle("Controller");
        {
            const Gamepad::Status pad = Gamepad::Get();
            ImGui::Checkbox("Play with an Xbox controller (or any XInput controller)", &settings.gamepad);
            if (pad.available)
            {
                ImGui::SameLine();
                Pill(pad.connected ? "connected" : "none connected", RED_SOFT);
            }
            RowLabel("Look speed");
            ImGui::SetNextItemWidth(Em() * 12.f);
            ImGui::SliderInt("##look", &settings.gamepadLookSpeed, 10, 400, "%d %%");
            ImGui::Checkbox("Invert the vertical look", &settings.gamepadInvertY);
            Note("The controller presses the game's own keys and moves its mouse: its default PC controls, "
                 "the menus included. Switching it on or off takes effect the next time the game starts.");
            if (ImGui::BeginTable("##layout", 2, ImGuiTableFlags_SizingFixedFit))
            {
                for (const char* const* l = Gamepad::Layout(); l[0]; l += 2)
                {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextDisabled("%s", l[0]);
                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextUnformatted(l[1]);
                }
                ImGui::EndTable();
            }
        }

        SectionTitle("Mods");
        {
            const std::vector<Mods::Entry> mods = Mods::List();
            if (mods.empty())
                Note("No mod in Requiem\\mods. A mod is a 32-bit DLL built against sdk\\RequiemMod.h.");
            for (const Mods::Entry& mod : mods)
            {
                RowLabel(mod.name.c_str());
                if (mod.active)
                    ImGui::TextColored(GOOD, "%s%s%s", mod.version.c_str(), mod.author.empty() ? "" : "  by ",
                                       mod.author.c_str());
                else
                    ImGui::TextColored(RED_SOFT, "%s", mod.problem.c_str());
            }
            if (!mods.empty())
                Note("Loaded from Requiem\\mods when the game starts. Delete a DLL to remove its mod.");
        }

        ImGui::Dummy(ImVec2(0.f, Em() * 0.4f));
        if (PrimaryButton("  Save settings  "))
        {
            Config::Save();
            Log::Write("Settings saved from the menu");
            Toast("Settings saved");
        }
        ImGui::SameLine();
        if (SecondaryButton("  Take a screenshot  "))
        {
            Screenshot::Request();
            Toast("Screenshot saved in Requiem\\screenshots");
        }
    }

    void TabDeveloper()
    {
        SectionTitle("Rendering");
        if (Developer::WireframeAvailable())
        {
            bool wireframe = Developer::Wireframe();
            if (ImGui::Checkbox("Wireframe", &wireframe))
                Developer::SetWireframe(wireframe);
            Note("The engine's own wireframe mode: every triangle's edges. Off at every start.");
        }
        else
            Note("The engine's wireframe mode was not found in this build of the game.");
    }

    void TabConsole()
    {
        const std::vector<std::string> lines = Log::Recent();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.f, 0.f, 0.f, 0.35f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Em() * 0.8f, Em() * 0.6f));
        ImGui::BeginChild("##log", ImVec2(0.f, Em() * 20.f), ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::PushFont(g_fontMono);
        static size_t lastCount = 0;
        const bool atBottom = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 2.f;
        for (const std::string& line : lines)
        {
            const bool failed = line.find("FAILED") != std::string::npos || line.find("not found") != std::string::npos;
            // Time stamp in grey, message in white (red for failures).
            const size_t split = line.size() > 14 ? 14 : 0;
            ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
            ImGui::TextUnformatted(line.c_str(), line.c_str() + split);
            ImGui::PopStyleColor();
            ImGui::SameLine(0.f, 0.f);
            ImGui::PushStyleColor(ImGuiCol_Text, failed ? RED_SOFT : TEXT);
            ImGui::TextUnformatted(line.c_str() + split);
            ImGui::PopStyleColor();
        }
        if (lines.size() != lastCount && atBottom)
            ImGui::SetScrollHereY(1.f);
        lastCount = lines.size();
        ImGui::PopFont();
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }

    void TabAbout()
    {
        ImGui::PushFont(g_fontBold);
        ImGui::Text("Requiem %s", REQUIEM_VERSION);
        ImGui::PopFont();
        Note("A mod SDK and remaster for Hitman: Blood Money (2006): modern resolutions, widescreen field of "
             "view, an in-game menu, and the groundwork for everything that comes next.");

        SectionTitle("Updates");
        {
            const Update::State update = Update::Get();
            switch (update.stage)
            {
            case Update::Stage::Off:
                if (update.offline)
                    Row("Status", "This copy never goes online: new versions are on Nexus Mods");
                else
                    Row("Status", "Not checked (turned off in Settings)");
                break;
            case Update::Stage::Checking:
                Row("Status", "Checking…");
                break;
            case Update::Stage::UpToDate:
                if (update.error.empty())
                    Row("Status", "Up to date");
                else
                    Row("Status", "Not checked: %s", update.error.c_str());
                break;
            case Update::Stage::Available:
            case Update::Stage::Failed:
                Row("Status", "Requiem %s is out (this is %s)", update.latest.c_str(), update.current.c_str());
                if (update.stage == Update::Stage::Failed)
                    Row("Last try", "%s", update.error.c_str());
                if (update.installable && PrimaryButton("Install"))
                    Update::Download();
                if (update.installable)
                    ImGui::SameLine();
                if (SecondaryButton("Release page"))
                    Update::OpenPage();
                Note("Install downloads the two DLLs of the release, checks each against the SHA-256 of its "
                     "notes and puts them in place. The game in progress is not touched: the new version "
                     "runs from the next start.");
                break;
            case Update::Stage::Downloading:
                Row("Status", "Installing Requiem %s…", update.latest.c_str());
                break;
            case Update::Stage::Installed:
                Row("Status", "Requiem %s installed: it runs from the next start", update.latest.c_str());
                break;
            }
        }

        SectionTitle("Built with");
        Row("ReHitman", "reverse-engineering reference");
        Row("MinHook", "function hooking (BSD 2-Clause)");
        Row("Dear ImGui", "this menu (MIT)");
        Row("nlohmann/json", "reading the release list (MIT)");

        SectionTitle("Notice");
        Note("Requiem is a fan project. It is not affiliated with or endorsed by IO Interactive. "
             "Hitman: Blood Money is required and is not included.");
    }

    // ------------------------------------------------------------------ window
    //
    // A bar along the top of the screen (brand, tabs, frame rate), as in the HITMAN
    // World of Assassination mod SDK, and the current tab's panel hanging under it on the
    // left. The game stays visible around them: nothing is dimmed.

    void TopBar(float width, float height, float dt)
    {
        const float em = Em();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetWindowPos();
        const float line = std::max(2.f, em * 0.12f);
        const float mid = origin.y + (height - line) * 0.5f;

        // Background, a faint red glow, and the red line along the bottom edge.
        dl->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), Color(BAR));
        dl->AddRectFilledMultiColor(ImVec2(origin.x, origin.y + height * 0.4f),
                                    ImVec2(origin.x + width, origin.y + height - line), Color(RED, 0.f),
                                    Color(RED, 0.f), Color(RED, 0.12f), Color(RED, 0.12f));
        dl->AddRectFilled(ImVec2(origin.x, origin.y + height - line), ImVec2(origin.x + width, origin.y + height),
                          Color(RED));

        // Brand: the emblem (reticle, barcode R, red tie) and the name.
        float x = origin.x + em * 0.9f;
        const float mark = std::min(height - line - em * 0.3f, em * 1.9f);
        if (g_logo)
        {
            dl->AddImage(reinterpret_cast<ImTextureID>(g_logo), ImVec2(x, mid - mark * 0.5f),
                         ImVec2(x + mark, mid + mark * 0.5f));
            x += mark + em * 0.5f;
        }
        ImGui::PushFont(g_fontBrand);
        ImGui::SetCursorScreenPos(ImVec2(x, mid - g_fontBrand->FontSize * 0.5f));
        ImGui::TextUnformatted("REQUIEM");
        x = ImGui::GetItemRectMax().x + em * 0.45f;
        ImGui::PopFont();
        ImGui::PushFont(g_fontSmall);
        ImGui::SetCursorScreenPos(ImVec2(x, mid - g_fontSmall->FontSize * 0.5f + em * 0.1f));
        ImGui::TextDisabled("v%s", REQUIEM_VERSION);
        x = ImGui::GetItemRectMax().x + em * 1.2f;
        ImGui::PopFont();
        dl->AddLine(ImVec2(x, mid - em * 0.65f), ImVec2(x, mid + em * 0.65f), Color(ImVec4(1.f, 1.f, 1.f, 0.10f)));
        x += em * 0.4f;

        // Tabs, with an underline that glides to the current one.
        const float tabHeight = height - line;
        float targetX = 0.f, targetWidth = 0.f;
        ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.5f, 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.f, 0.f, 0.f, 0.f));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(1.f, 1.f, 1.f, 0.04f));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(1.f, 1.f, 1.f, 0.07f));
        if (g_tab >= TAB_COUNT + Mods::MenuCount()) // a mod switched off
            g_tab = TAB_OVERVIEW;
        static bool testTabDone = false; // [Overlay] test_tab: the tab asked by an automated test, once
        if (!testTabDone)
        {
            testTabDone = true;
            for (const int i : TabOrder())
                if (!Config::Get().overlayTestTab.empty() && TabName(i) == Config::Get().overlayTestTab)
                    SelectTab(i);
        }
        for (const int i : TabOrder())
        {
            const bool selected = i == g_tab;
            const std::string name = TabName(i);
            ImGui::PushFont(selected ? g_fontBold : g_fontBody);
            ImGui::PushStyleColor(ImGuiCol_Text, selected ? TEXT : MUTED);
            const float w = ImGui::CalcTextSize(name.c_str()).x + em * 1.8f;
            ImGui::SetCursorScreenPos(ImVec2(x, origin.y));
            ImGui::PushID(i);
            const bool clicked = ImGui::Selectable(name.c_str(), selected, 0, ImVec2(w, tabHeight));
            ImGui::PopID();
            if (clicked)
                SelectTab(i);
            if (selected)
            {
                targetX = x - origin.x;
                targetWidth = w;
            }
            x += w;
            ImGui::PopStyleColor();
            ImGui::PopFont();
        }
        ImGui::PopStyleColor(3);
        ImGui::PopStyleVar();
        if (g_accentX < 0.f)
        {
            g_accentX = targetX;
            g_accentWidth = targetWidth;
        }
        g_accentX = Approach(g_accentX, targetX, 18.f, dt);
        g_accentWidth = Approach(g_accentWidth, targetWidth, 18.f, dt);
        dl->AddRectFilled(ImVec2(origin.x + g_accentX + em * 0.7f, origin.y + tabHeight - em * 0.2f),
                          ImVec2(origin.x + g_accentX + g_accentWidth - em * 0.7f, origin.y + tabHeight),
                          Color(RED_SOFT), em * 0.1f, ImDrawFlags_RoundCornersTop);

        // On the right: build status, then the frame rate.
        float right = origin.x + width - em * 1.2f;
        ImGui::PushFont(g_fontSmall);
        const char* status = Game::IsKnownBuild() ? "Steam build" : "Unknown build";
        const ImVec2 statusSize = ImGui::CalcTextSize(status);
        ImGui::SetCursorScreenPos(ImVec2(right - statusSize.x, mid - statusSize.y * 0.5f));
        ImGui::TextDisabled("%s", status);
        dl->AddCircleFilled(ImVec2(right - statusSize.x - em * 0.55f, mid), em * 0.22f,
                            Color(Game::IsKnownBuild() ? GOOD : WARNING));
        ImGui::PopFont();
        right -= statusSize.x + em * 1.6f;
        char fps[32];
        sprintf_s(fps, "%.0f FPS", Render::Get().fps);
        ImGui::PushFont(g_fontBold);
        const ImVec2 fpsSize = ImGui::CalcTextSize(fps);
        ImGui::SetCursorScreenPos(ImVec2(right - fpsSize.x, mid - fpsSize.y * 0.5f));
        ImGui::TextUnformatted(fps);
        ImGui::PopFont();
    }

    void KeyHints()
    {
        const float em = Em();
        ImGui::Dummy(ImVec2(0.f, em * 0.2f));
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine(p, ImVec2(p.x + ImGui::GetContentRegionAvail().x, p.y),
                                            Color(ImVec4(1.f, 1.f, 1.f, 0.06f)));
        ImGui::Dummy(ImVec2(0.f, em * 0.25f));
        KeyHint(KeyName(Config::Get().overlayKey).c_str(), "Close");
        KeyHint("Mouse", "Point and click");
        KeyHint("Wheel", "Scroll");
        KeyHint("Page Up / Down", "Switch tab");

        // Toast on the right: fades out over its last half second.
        if (g_toastTime > 0.f)
        {
            ImGui::PushFont(g_fontBold);
            const ImVec2 size = ImGui::CalcTextSize(g_toast.c_str());
            const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
            ImGui::SetCursorScreenPos(ImVec2(right - size.x, ImGui::GetCursorScreenPos().y));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(GOOD.x, GOOD.y, GOOD.z, std::min(1.f, g_toastTime * 2.f)));
            ImGui::TextUnformatted(g_toast.c_str());
            ImGui::PopStyleColor();
            ImGui::PopFont();
        }
        else
            ImGui::NewLine();
    }

    void Panel(ImVec2 position, float width, float maxHeight)
    {
        const float em = Em();
        const float t = EaseOut(g_tabAnim);
        ImGui::SetCursorScreenPos(position);
        ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.f), ImVec2(width, maxHeight));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em * 1.5f, em * 1.1f));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, BACKGROUND);
        ImGui::BeginChild("##panel", ImVec2(width, 0.f),
                          ImGuiChildFlags_NavFlattened | ImGuiChildFlags_AlwaysUseWindowPadding |
                              ImGuiChildFlags_AutoResizeY);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();

        // A red edge on the left of the panel, as a continuation of the bar.
        const ImVec2 origin = ImGui::GetWindowPos();
        const ImVec2 size = ImGui::GetWindowSize();
        ImGui::GetWindowDrawList()->AddRectFilled(origin, ImVec2(origin.x + em * 0.18f, origin.y + size.y), Color(RED),
                                                  ImGui::GetStyle().ChildRounding, ImDrawFlags_RoundCornersLeft);

        // The new tab fades in and slides from the right.
        const float alpha = ImGui::GetStyle().Alpha;
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha * (0.15f + 0.85f * t));
        const float slide = (1.f - t) * em * 1.6f;
        ImGui::Indent(slide + 1.f);

        ImGui::PushFont(g_fontTitle);
        ImGui::TextUnformatted(TabName(g_tab).c_str());
        ImGui::PopFont();
        Note(g_tab < TAB_COUNT ? TAB_DESCRIPTIONS[g_tab] : Mods::MenuAbout(g_tab - TAB_COUNT).c_str());
        ImGui::Dummy(ImVec2(0.f, em * 0.2f));

        if (g_tab >= TAB_COUNT)
        {
            ImGui::PushID(g_tab);
            Mods::Menu(g_tab - TAB_COUNT);
            ImGui::PopID();
        }
        switch (g_tab)
        {
        case TAB_OVERVIEW: TabOverview(); break;
        case TAB_PLAYER: TabPlayer(); break;
        case TAB_ACTORS: TabActors(); break;
        case TAB_ITEMS: TabItems(); break;
        case TAB_DISPLAY: TabDisplay(); break;
        case TAB_VIDEOS: TabVideos(); break;
        case TAB_SETTINGS: TabSettings(); break;
        case TAB_DEVELOPER: TabDeveloper(); break;
        case TAB_CONSOLE: TabConsole(); break;
        case TAB_ABOUT: TabAbout(); break;
        default: break;
        }

        ImGui::Unindent(slide + 1.f);
        ImGui::PopStyleVar();
        KeyHints();
        ImGui::EndChild();
    }

    void MainWindow(float dt)
    {
        const ImGuiIO& io = ImGui::GetIO();
        const float e = EaseOut(g_openAnim);
        const float em = Em();
        const float barHeight = em * 2.8f;

        // One transparent window over the screen holds the bar and the panel, so that the
        // keyboard can move from one to the other. It slides down from the top as it opens.
        ImGui::SetNextWindowPos(ImVec2(0.f, -(1.f - e) * barHeight));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, e);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                                       ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus;
        if (ImGui::Begin("##requiem", nullptr, flags))
        {
            const ImVec2 origin = ImGui::GetWindowPos();
            TopBar(io.DisplaySize.x, barHeight, dt);
            const float width = std::min(em * 40.f, io.DisplaySize.x - em * 2.f);
            Panel(ImVec2(origin.x + em * 0.9f, origin.y + barHeight + em * 0.7f), width,
                  io.DisplaySize.y - barHeight - em * 2.f);
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
    }

    // A key being captured for a binding: the first key pressed once every key is up.
    void CaptureKey()
    {
        if (g_capturing < 0)
            return;
        int count = 0;
        const KeyBinding* bindings = Config::Bindings(count);
        bool anyDown = false;
        int pressed = 0;
        for (int vk = 0x08; vk <= 0xFE; ++vk)
        {
            if (vk >= VK_SHIFT && vk <= VK_MENU)
                continue; // the left/right variants are reported instead
            if (GetAsyncKeyState(vk) & 0x8000)
            {
                anyDown = true;
                if (!pressed)
                    pressed = vk;
            }
        }
        // The mouse's middle and side buttons, which Windows does not see while the game holds
        // the mouse (the left and right ones click in the menu).
        const int mouseKeys[] = {VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2};
        for (int i = 0; i < 3; ++i)
            if (Input::MouseButton(2 + i))
            {
                anyDown = true;
                if (!pressed)
                    pressed = mouseKeys[i];
            }
        if (!g_captureArmed)
        {
            g_captureArmed = !anyDown;
            return;
        }
        if (!pressed)
            return;
        if (pressed == VK_BACK || pressed == VK_DELETE)
            Config::Get().*bindings[g_capturing].key = 0;
        else if (pressed != VK_ESCAPE)
            Config::Get().*bindings[g_capturing].key = pressed;
        g_capturing = -1;
        g_overlayKeyDown = g_screenshotKeyDown = true; // no toggle from the key just captured
    }

    // A short line at the top of the screen while the menu is closed (shortcut keys).
    void NoticeLine()
    {
        if (g_noticeTime <= 0.f)
            return;
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const ImVec2 size = ImGui::CalcTextSize(g_notice.c_str());
        const float pad = Em() * 0.7f;
        const float alpha = std::min(1.f, g_noticeTime * 2.f);
        ImGui::SetNextWindowPos(ImVec2((display.x - size.x) * 0.5f - pad, Em() * 2.f));
        ImGui::SetNextWindowBgAlpha(0.75f * alpha);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad * 0.6f));
        ImGui::Begin("##notice", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.f, 1.f, 1.f, alpha));
        ImGui::TextUnformatted(g_notice.c_str());
        ImGui::PopStyleColor();
        ImGui::End();
        ImGui::PopStyleVar();
    }

    void FpsCounter()
    {
        const float em = Em();
        ImGui::SetNextWindowPos(ImVec2(em * 0.6f, em * 0.6f));
        ImGui::SetNextWindowBgAlpha(0.55f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em * 0.6f, em * 0.3f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, em * 0.4f);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                       ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
        if (ImGui::Begin("##fps", nullptr, flags))
        {
            ImGui::PushFont(g_fontBold);
            ImGui::Text("%.0f", Render::Get().fps);
            ImGui::PopFont();
            ImGui::SameLine();
            ImGui::TextDisabled("FPS");
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
    }
}

namespace
{
    // Once per mission, a few seconds in: every actor's identity is worked out, so that the
    // log says who the targets are (Identity writes them), seen or not.
    void NoteIdentities(float dt)
    {
        static std::string scene;
        static float waited = 0.f;
        if (!Player::InMission())
        {
            scene.clear();
            waited = 0.f;
            return;
        }
        const std::string now = Player::SceneName();
        if (now == scene)
            return;
        waited += dt;
        if (waited < 5.f)
            return;
        const std::vector<Actors::Info> all = Actors::Snapshot();
        if (all.empty())
            return;
        for (const Actors::Info& a : all)
            Mods::ActorName(a.actor, a.name);
        scene = now;
        waited = 0.f;
    }

    // Each actor's name over his head, drawn behind Requiem's windows: the game's camera
    // (FreeCam::View: rows forward, up, right) and the projection of its view (Display).
    void ActorLabels()
    {
        const Settings& s = Config::Get();
        const bool marking = g_open && g_tab == TAB_ACTORS && g_selectedActor;
        if ((!s.actorLabels && !marking) || !Player::InMission())
            return;
        float cm[9], cp[3], sx = 0.f, sy = 0.f;
        if (!FreeCam::View(cm, cp) || !Display::Projection(sx, sy))
            return;
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        ImDrawList* list = ImGui::GetBackgroundDrawList();
        const float pad = Em() * 0.25f;
        std::vector<Actors::Info> all = Actors::Snapshot();
        // The farthest first: the nearest names end up on top.
        std::sort(all.begin(), all.end(), [](const Actors::Info& a, const Actors::Info& b) { return a.distance > b.distance; });
        for (const Actors::Info& a : all)
        {
            const bool chosen = marking && a.actor == g_selectedActor;
            if (!chosen && (!s.actorLabels || a.distance > s.actorLabelRange))
                continue;
            const float d[3] = {a.pos[0] - cp[0], a.pos[1] + 195.f - cp[1], a.pos[2] - cp[2]};
            const float z = d[0] * cm[0] + d[1] * cm[1] + d[2] * cm[2];
            if (z < 30.f)
                continue; // behind the camera, or in its face
            const float x = (d[0] * cm[6] + d[1] * cm[7] + d[2] * cm[8]) / z * sx;
            const float y = (d[0] * cm[3] + d[1] * cm[4] + d[2] * cm[5]) / z * sy;
            if (std::fabs(x) > 1.1f || std::fabs(y) > 1.1f)
                continue;
            char text[200];
            const std::string who = Mods::ActorName(a.actor, a.name);
            if (!who.empty())
                sprintf_s(text, "%s  %s  %.0f m", who.c_str(), Actors::KindName(Instinct::ShownKind(a.actor, a.kind)), a.distance);
            else
                sprintf_s(text, "%s  %s  %.0f m", a.label[0] ? a.label : a.ShortName(), Actors::KindName(Instinct::ShownKind(a.actor, a.kind)), a.distance);
            const ImVec2 size = ImGui::CalcTextSize(text);
            const ImVec2 at(std::floor(screen.x * 0.5f * (1.f + x) - size.x * 0.5f),
                            std::floor(screen.y * 0.5f * (1.f - y) - size.y));
            list->AddRectFilled(ImVec2(at.x - pad * 2.f, at.y - pad), ImVec2(at.x + size.x + pad * 2.f, at.y + size.y + pad),
                                chosen ? ImGui::ColorConvertFloat4ToU32(RED_DARK) : IM_COL32(10, 10, 12, 170), pad * 2.f);
            if (chosen)
                list->AddRect(ImVec2(at.x - pad * 2.f, at.y - pad), ImVec2(at.x + size.x + pad * 2.f, at.y + size.y + pad),
                              ImGui::ColorConvertFloat4ToU32(RED_SOFT), pad * 2.f, 0, 1.5f);
            const ImVec4 colour = a.state == int(Actors::State::Awake) ? ImVec4(0.92f, 0.92f, 0.94f, 1.f)
                                                                         : StateColor(a.state);
            list->AddText(at, ImGui::ColorConvertFloat4ToU32(colour), text);
        }
    }
}

namespace
{
    // Two letters: the language Requiem's launcher shows (the one chosen there, else the one
    // it picked by itself, which it writes down too), else Windows' own. Read again every two
    // seconds: a language changed in the launcher while the game runs is followed.
    const char* Language()
    {
        static char code[3] = {};
        static DWORD readAt = 0;
        if (code[0] && GetTickCount() - readAt < 2000)
            return code;
        readAt = GetTickCount();
        wchar_t path[MAX_PATH] = {}, chosen[8] = {};
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", path, MAX_PATH))
        {
            wcscat_s(path, L"\\Requiem\\launcher.ini");
            GetPrivateProfileStringW(L"Launcher", L"language", L"", chosen, 8, path);
            if (wcslen(chosen) != 2)
                GetPrivateProfileStringW(L"Launcher", L"shown_language", L"", chosen, 8, path);
        }
        if (wcslen(chosen) == 2)
        {
            code[0] = char(towlower(chosen[0]));
            code[1] = char(towlower(chosen[1]));
            return code;
        }
        const char* system = "en";
        switch (PRIMARYLANGID(GetUserDefaultUILanguage()))
        {
        case LANG_FRENCH: system = "fr"; break;
        case LANG_SPANISH: system = "es"; break;
        case LANG_ITALIAN: system = "it"; break;
        case LANG_RUSSIAN: system = "ru"; break;
        default: break;
        }
        strcpy_s(code, system);
        return code;
    }

    const char* TrespassText(bool hostile)
    {
        const std::string language = Language();
        if (language == "fr") return hostile ? "ZONE HOSTILE" : "INTRUSION";
        if (language == "es") return hostile ? "ZONA HOSTIL" : "ALLANAMIENTO";
        if (language == "it") return hostile ? "ZONA OSTILE" : "VIOLAZIONE";
        if (language == "ru") return hostile ? "ВРАЖДЕБНАЯ ЗОНА" : "НАРУШЕНИЕ";
        return hostile ? "HOSTILE AREA" : "TRESPASSING";
    }

    const char* EscortText()
    {
        const std::string language = Language();
        if (language == "fr") return "SUIVEZ LE GARDE";
        if (language == "es") return "SIGA AL GUARDIA";
        if (language == "it") return "SEGUI LA GUARDIA";
        if (language == "ru") return "ИДИТЕ ЗА ОХРАННИКОМ";
        return "FOLLOW THE GUARD";
    }

    // The rating's name, then a short name for what costs it (Rating::Reason's order).
    const char* SilentText()
    {
        const std::string language = Language();
        if (language == "fr") return "ASSASSIN SILENCIEUX";
        if (language == "es") return "ASESINO SILENCIOSO";
        if (language == "it") return "ASSASSINO SILENZIOSO";
        if (language == "ru") return "ТИХИЙ УБИЙЦА";
        return "SILENT ASSASSIN";
    }

    const char* ReasonText(int reason)
    {
        static const char* const en[] = {"INNOCENTS KILLED", "POLICE KILLED", "GUARDS KILLED", "INNOCENTS HURT",
                                         "POLICE HURT", "GUARDS HURT", "WITNESSES", "BODIES FOUND", "ON CAMERA",
                                         "COVER BLOWN", "BLOOD FOUND", "SPOTTED"};
        static const char* const fr[] = {"INNOCENTS TUÉS", "POLICIERS TUÉS", "GARDES TUÉS", "INNOCENTS BLESSÉS",
                                         "POLICIERS BLESSÉS", "GARDES BLESSÉS", "TÉMOINS", "CORPS DÉCOUVERTS", "FILMÉ",
                                         "COUVERTURE GRILLÉE", "SANG DÉCOUVERT", "REPÉRÉ"};
        static const char* const es[] = {"INOCENTES MUERTOS", "POLICÍAS MUERTOS", "GUARDIAS MUERTOS", "INOCENTES HERIDOS",
                                         "POLICÍAS HERIDOS", "GUARDIAS HERIDOS", "TESTIGOS", "CUERPOS HALLADOS", "GRABADO",
                                         "TAPADERA DESCUBIERTA", "SANGRE HALLADA", "AVISTADO"};
        static const char* const it[] = {"INNOCENTI UCCISI", "POLIZIOTTI UCCISI", "GUARDIE UCCISE", "INNOCENTI FERITI",
                                         "POLIZIOTTI FERITI", "GUARDIE FERITE", "TESTIMONI", "CORPI SCOPERTI", "RIPRESO",
                                         "COPERTURA SALTATA", "SANGUE SCOPERTO", "AVVISTATO"};
        static const char* const ru[] = {"НЕВИННЫЕ УБИТЫ", "ПОЛИЦЕЙСКИЕ УБИТЫ", "ОХРАННИКИ УБИТЫ", "НЕВИННЫЕ РАНЕНЫ",
                                         "ПОЛИЦЕЙСКИЕ РАНЕНЫ", "ОХРАННИКИ РАНЕНЫ", "СВИДЕТЕЛИ", "ТЕЛА НАЙДЕНЫ", "НА КАМЕРЕ",
                                         "ПРИКРЫТИЕ РАСКРЫТО", "КРОВЬ НАЙДЕНА", "ЗАМЕЧЕН"};
        static_assert(std::size(en) == size_t(Rating::Reason::Count));
        if (reason < 0 || reason >= int(Rating::Reason::Count))
            return "";
        const std::string language = Language();
        const char* const* names = language == "fr" ? fr : language == "es" ? es : language == "it" ? it
                                 : language == "ru" ? ru : en;
        return names[reason];
    }

    // The same names for one of them (the people and the bodies; the events keep their name).
    const char* ReasonOne(int reason)
    {
        static const char* const en[] = {"INNOCENT KILLED", "POLICE OFFICER KILLED", "GUARD KILLED", "INNOCENT HURT",
                                         "POLICE OFFICER HURT", "GUARD HURT", "WITNESS", "BODY FOUND"};
        static const char* const fr[] = {"INNOCENT TUÉ", "POLICIER TUÉ", "GARDE TUÉ", "INNOCENT BLESSÉ",
                                         "POLICIER BLESSÉ", "GARDE BLESSÉ", "TÉMOIN", "CORPS DÉCOUVERT"};
        static const char* const es[] = {"INOCENTE MUERTO", "POLICÍA MUERTO", "GUARDIA MUERTO", "INOCENTE HERIDO",
                                         "POLICÍA HERIDO", "GUARDIA HERIDO", "TESTIGO", "CUERPO HALLADO"};
        static const char* const it[] = {"INNOCENTE UCCISO", "POLIZIOTTO UCCISO", "GUARDIA UCCISA", "INNOCENTE FERITO",
                                         "POLIZIOTTO FERITO", "GUARDIA FERITA", "TESTIMONE", "CORPO SCOPERTO"};
        if (reason < 0 || reason >= int(std::size(en)))
            return ReasonText(reason);
        const std::string language = Language();
        const char* const* names = language == "fr" ? fr : language == "es" ? es : language == "it" ? it : en;
        return names[reason];
    }

    // One reason with its count: the number first, as one says it ("1 WITNESS", "2 BODIES
    // FOUND"); the events (cover blown, blood, spotted) "SPOTTED ×2". Russian keeps the name
    // first ("СВИДЕТЕЛИ 2"): a number before it would need three endings.
    std::string CountedReason(int reason, int count)
    {
        const char* name = ReasonText(reason);
        if (reason == int(Rating::Reason::Camera))
            return name;
        if (reason > int(Rating::Reason::Camera))
            return count > 1 ? std::string(name) + " ×" + std::to_string(count) : std::string(name);
        if (Language() == "ru")
            return std::string(name) + " " + std::to_string(count);
        return std::to_string(count) + " " + (count == 1 ? ReasonOne(reason) : name);
    }

    // What costs the rating: the reason that rose last first, then the others in their order,
    // three at most ("2 WITNESSES / 1 BODY FOUND / ..."). The camera has no count.
    std::string RatingText(const Rating::State& r)
    {
        std::vector<int> order;
        if (r.last >= 0 && r.counts[r.last] > 0)
            order.push_back(r.last);
        for (int i = 0; i < int(Rating::Reason::Count); ++i)
            if (r.counts[i] > 0 && i != r.last)
                order.push_back(i);
        std::string text;
        for (size_t i = 0; i < order.size() && i < 3; ++i)
        {
            if (!text.empty())
                text += " / ";
            text += CountedReason(order[i], r.counts[order[i]]);
        }
        if (order.size() > 3)
            text += " / +" + std::to_string(order.size() - 3);
        return text;
    }

    bool HudHidden()
    {
        const Settings& s = Config::Get();
        return s.hideHud || s.freeCam || !Player::InMission();
    }

    // Text in capitals with room between the letters, as the game's own HUD writes; from the
    // first font that has every letter of it (Bahnschrift, else Segoe UI for what it lacks).
    float SpacedWidth(ImFont* font, float size, float spacing, const char* text)
    {
        float width = 0.f;
        for (const char* s = text; *s;)
        {
            unsigned int c = 0;
            s += ImTextCharFromUtf8(&c, s, nullptr);
            if (const ImFontGlyph* glyph = font->FindGlyph(ImWchar(c)))
                width += glyph->AdvanceX * size / font->FontSize + spacing;
        }
        return width > 0.f ? width - spacing : 0.f;
    }

    void SpacedText(ImDrawList* list, ImFont* font, float size, float spacing, ImVec2 at, ImU32 colour, const char* text)
    {
        for (const char* s = text; *s;)
        {
            unsigned int c = 0;
            const int n = ImTextCharFromUtf8(&c, s, nullptr);
            char one[8] = {};
            std::memcpy(one, s, std::min(n, 7));
            s += n;
            const ImFontGlyph* glyph = font->FindGlyph(ImWchar(c));
            if (!glyph)
                continue;
            list->AddText(font, size, ImVec2(std::floor(at.x), at.y), colour, one);
            at.x += glyph->AdvanceX * size / font->FontSize + spacing;
        }
    }

    ImFont* FontFor(const char* text)
    {
        for (const char* s = text; *s;)
        {
            unsigned int c = 0;
            s += ImTextCharFromUtf8(&c, s, nullptr);
            if (!g_fontBrand->FindGlyphNoFallback(ImWchar(c)))
                return g_fontBold;
        }
        return g_fontBrand;
    }

    const char* SuspicionText(bool detected)
    {
        const std::string language = Language();
        if (language == "fr") return detected ? "DÉTECTÉ" : "SOUPÇONNEUX";
        if (language == "es") return detected ? "DETECTADO" : "SOSPECHOSO";
        if (language == "it") return detected ? "SCOPERTO" : "SOSPETTO";
        if (language == "ru") return detected ? "ОБНАРУЖЕН" : "ПОДОЗРЕНИЕ";
        return detected ? "SPOTTED" : "SUSPICIOUS";
    }

    enum class Sign { NoEntry, Eye, EyeOpen, Badge, BadgeLost, Exit };

    // One line of the status HUD: what it says, its colour, its sign, its fade.
    struct StatusLine
    {
        float shown = 0.f;  // 0 hidden .. 1 in place
        float clock = 0.f;  // seconds on screen, for the beat
        const char* text = "";
        ImVec4 tint{1.f, 1.f, 1.f, 1.f};
        Sign sign = Sign::NoEntry;
        bool beat = false;  // its edge pulses (hostile area, spotted)
    };

    // A stroke with round ends, through "count" points.
    void RoundStroke(ImDrawList* list, const ImVec2* points, int count, ImU32 colour, float thick)
    {
        list->AddPolyline(points, count, colour, ImDrawFlags_None, thick);
        for (int i = 0; i < count; ++i)
            list->AddCircleFilled(points[i], thick * 0.5f, colour, 12);
    }

    // The way out: a doorway open on the right, as a bracket with rounded corners, and an arrow
    // leaving through it. "slide" (0..1) pushes the arrow out, for the sign that walks 47 out.
    void DrawExitShape(ImDrawList* list, ImVec2 c, float icon, float thick, ImU32 colour, float slide)
    {
        const float s = icon * 0.5f;
        const float left = c.x - s * 0.80f, open = c.x - s * 0.05f, top = c.y - s * 0.78f, bottom = c.y + s * 0.78f;
        const float r = s * 0.22f;
        list->PathLineTo(ImVec2(open, top));
        list->PathArcTo(ImVec2(left + r, top + r), r, IM_PI * 1.5f, IM_PI, 8);
        list->PathArcTo(ImVec2(left + r, bottom - r), r, IM_PI, IM_PI * 0.5f, 8);
        list->PathLineTo(ImVec2(open, bottom));
        list->PathStroke(colour, ImDrawFlags_None, thick);
        list->AddCircleFilled(ImVec2(open, top), thick * 0.5f, colour, 12);
        list->AddCircleFilled(ImVec2(open, bottom), thick * 0.5f, colour, 12);
        const float shift = slide * s * 0.22f;
        const float tail = c.x - s * 0.38f + shift, tip = c.x + s * 0.86f + shift, wing = s * 0.42f;
        const ImVec2 shaft[2] = {ImVec2(tail, c.y), ImVec2(tip - thick * 0.3f, c.y)};
        RoundStroke(list, shaft, 2, colour, thick);
        const ImVec2 head[3] = {ImVec2(tip - wing, c.y - wing), ImVec2(tip, c.y), ImVec2(tip - wing, c.y + wing)};
        RoundStroke(list, head, 3, colour, thick);
    }

    void DrawExit(ImDrawList* list, ImVec2 c, float icon, float thick, ImU32 colour, float slide = 0.f)
    {
        DrawExitShape(list, c, icon, thick, colour, slide);
    }

    void DrawSign(ImDrawList* list, Sign sign, ImVec2 centre, float icon, float u, ImU32 colour, ImU32 dark)
    {
        if (sign == Sign::Exit)
        {
            DrawExit(list, centre, icon, 2.2f * u, colour);
            return;
        }
        if (sign == Sign::NoEntry)
        {
            list->AddCircle(centre, icon * 0.5f - u, colour, 32, 2.2f * u);
            list->AddRectFilled(ImVec2(centre.x - icon * 0.27f, centre.y - 1.4f * u),
                                ImVec2(centre.x + icon * 0.27f, centre.y + 1.4f * u), colour, u);
            return;
        }
        if (sign == Sign::Badge || sign == Sign::BadgeLost)
        {
            // A diamond, the rating's mark: a smaller one inside while it holds, struck through
            // once it is lost.
            const float r = icon * 0.5f - u;
            const ImVec2 diamond[4] = {ImVec2(centre.x, centre.y - r), ImVec2(centre.x + r, centre.y),
                                       ImVec2(centre.x, centre.y + r), ImVec2(centre.x - r, centre.y)};
            list->AddPolyline(diamond, 4, colour, ImDrawFlags_Closed, 2.f * u);
            if (sign == Sign::Badge)
            {
                const float k = r * 0.45f;
                list->AddQuadFilled(ImVec2(centre.x, centre.y - k), ImVec2(centre.x + k, centre.y),
                                    ImVec2(centre.x, centre.y + k), ImVec2(centre.x - k, centre.y), colour);
            }
            else
                list->AddLine(ImVec2(centre.x - r * 0.62f, centre.y + r * 0.62f),
                              ImVec2(centre.x + r * 0.62f, centre.y - r * 0.62f), colour, 2.2f * u);
            return;
        }
        // An eye: two arcs meeting at the corners, the pupil in the middle. Open (filled) when
        // 47 has been spotted.
        const float w = icon * 0.56f, h = icon * 0.34f;
        constexpr int STEPS = 14;
        ImVec2 points[STEPS * 2];
        for (int i = 0; i < STEPS; ++i)
        {
            const float t = float(i) / float(STEPS - 1);
            const float x = centre.x - w + 2.f * w * t, y = h * std::sin(3.14159265f * t);
            points[i] = ImVec2(x, centre.y - y);
            points[STEPS * 2 - 1 - i] = ImVec2(x, centre.y + y);
        }
        if (sign == Sign::EyeOpen)
        {
            list->AddConvexPolyFilled(points, STEPS * 2, colour);
            list->AddCircleFilled(centre, h * 0.62f, dark, 20);
        }
        else
        {
            list->AddPolyline(points, STEPS * 2, colour, ImDrawFlags_Closed, 2.f * u);
            list->AddCircleFilled(centre, h * 0.5f, colour, 20);
        }
    }

    constexpr float STATUS_HEIGHT = 28.f; // a line of the status HUD, at 1080 lines

    // A dark band that fades to the right, thin lines above and below, a coloured edge, the
    // sign and the word. "bottom" is where its lower edge goes; it slides in from the left.
    void DrawStatusLine(ImDrawList* list, const StatusLine& line, float bottom, float u)
    {
        const float alpha = EaseOut(line.shown);
        ImFont* font = FontFor(line.text);
        const float size = 17.f * u, spacing = 1.2f * u;
        const float height = STATUS_HEIGHT * u, edge = 3.f * u, icon = 15.f * u;
        const float textWidth = SpacedWidth(font, size, spacing, line.text);
        const float width = edge + 10.f * u + icon + 9.f * u + textWidth + 52.f * u;
        const float left = 48.f * u - (1.f - alpha) * 18.f * u;
        const ImVec2 min(std::floor(left), std::floor(bottom - height)), max(std::floor(left + width), std::floor(bottom));
        const ImVec4 tint = line.tint;
        const float beat = line.beat ? 0.65f + 0.35f * std::cos(line.clock * 6.f) : 1.f;
        const auto rgba = [&](ImVec4 c, float a) { return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, a * alpha)); };

        const float solid = min.x + (max.x - min.x) * 0.55f;
        const ImU32 band = IM_COL32(6, 6, 8, int(200 * alpha)), none = IM_COL32(6, 6, 8, 0);
        list->AddRectFilled(min, ImVec2(solid, max.y), band);
        list->AddRectFilledMultiColor(ImVec2(solid, min.y), max, band, none, none, band);
        list->AddRectFilledMultiColor(min, ImVec2(min.x + 72.f * u, max.y), rgba(tint, 0.22f), rgba(tint, 0.f), rgba(tint, 0.f),
                                      rgba(tint, 0.22f));
        const float rule = std::max(1.f, u);
        list->AddRectFilledMultiColor(min, ImVec2(max.x, min.y + rule), rgba(tint, 0.6f), rgba(tint, 0.f), rgba(tint, 0.f),
                                      rgba(tint, 0.6f));
        list->AddRectFilledMultiColor(ImVec2(min.x, max.y - rule), max, rgba(tint, 0.6f), rgba(tint, 0.f), rgba(tint, 0.f),
                                      rgba(tint, 0.6f));
        list->AddRectFilled(min, ImVec2(min.x + edge, max.y), rgba(tint, beat));

        const ImVec2 centre(min.x + edge + 10.f * u + icon * 0.5f, (min.y + max.y) * 0.5f);
        DrawSign(list, line.sign, centre, icon, u, rgba(tint, 1.f), IM_COL32(6, 6, 8, int(230 * alpha)));

        const ImVec2 at(centre.x + icon * 0.5f + 9.f * u, std::floor((min.y + max.y - size) * 0.5f));
        SpacedText(list, font, size, spacing, ImVec2(at.x + u, at.y + u), IM_COL32(0, 0, 0, int(160 * alpha)), line.text);
        SpacedText(list, font, size, spacing, at, rgba(ImVec4(0.97f, 0.96f, 0.94f, 1.f), 1.f), line.text);
    }

    // The sounds of the status lines (Cues), each heard when its state is reached, whether its
    // line is shown or not. While the HUD is hidden (pause menu, map, cutscenes) nothing is heard
    // and nothing is noted: closing the map does not replay what was already there.
    void StatusCues(const Awareness::Hitman& h, bool hidden)
    {
        static Awareness::Zone zone = Awareness::Zone::None;
        static Awareness::Hitman::Alert alert = Awareness::Hitman::Alert::None;
        if (hidden || !Player::InMission())
        {
            if (!Player::InMission())
            {
                zone = Awareness::Zone::None;
                alert = Awareness::Hitman::Alert::None;
            }
            return;
        }
        if (h.trespass != zone && h.trespass != Awareness::Zone::None)
            Cues::Play(h.trespass == Awareness::Zone::Hostile ? Cues::Cue::Hostile : Cues::Cue::Trespass);
        if (h.alert != alert && h.alert == Awareness::Hitman::Alert::Detected)
            Cues::Play(Cues::Cue::Spotted);
        else if (alert == Awareness::Hitman::Alert::None && h.alert == Awareness::Hitman::Alert::Suspicious)
            Cues::Play(Cues::Cue::Suspicious, 4.f);
        zone = h.trespass;
        alert = h.alert;
    }

    // Over 47's health, where the game's own HUD is, as the later games show it: how far he
    // is suspected (from the game's meter: yellow "Suspicious", red "Spotted"), and whether
    // he is trespassing. Each line slides in and out; the one above follows when the lower
    // one goes.
    void StatusHud(float dt)
    {
        static StatusLine rating, trespass, suspicion;
        static std::string ratingText;
        const Settings& s = Config::Get();
        const Awareness::Hitman h = Awareness::State();
        // Hidden with the game's own HUD (pause menu, map, cutscenes) too.
        const bool hidden = HudHidden() || !UiScale::HudShown();
        StatusCues(h, hidden);

        // Walked out by a guard (Escort): his zone is made public meanwhile, so the line says
        // that instead of "Trespassing", in green, beating as he lags behind.
        const Escort::View escort = Escort::Current();
        const bool escorted = s.trespassHud && !hidden && escort.active;
        bool trespassing = s.trespassHud && !hidden && h.trespass != Awareness::Zone::None;
        if (escorted)
        {
            trespassing = true;
            trespass.text = EscortText();
            trespass.tint = escort.lagging > 0.f ? ImVec4(1.f, 0.56f, 0.16f, 1.f) : ImVec4(0.30f, 0.82f, 0.45f, 1.f);
            trespass.sign = Sign::Exit;
            trespass.beat = escort.lagging > 0.f;
        }
        else if (trespassing)
        {
            const bool hostile = h.trespass == Awareness::Zone::Hostile;
            trespass.text = TrespassText(hostile);
            trespass.tint = hostile ? ImVec4(0.92f, 0.16f, 0.14f, 1.f) : ImVec4(1.f, 0.56f, 0.16f, 1.f);
            trespass.sign = Sign::NoEntry;
            trespass.beat = hostile;
        }
        const bool suspected = s.suspicionHud && !hidden && h.alert != Awareness::Hitman::Alert::None;
        if (suspected)
        {
            const bool detected = h.alert == Awareness::Hitman::Alert::Detected;
            suspicion.text = SuspicionText(detected);
            suspicion.tint = detected ? ImVec4(0.92f, 0.16f, 0.14f, 1.f) : ImVec4(1.f, 0.84f, 0.22f, 1.f);
            suspicion.sign = detected ? Sign::EyeOpen : Sign::Eye;
            suspicion.beat = detected;
        }
        // Nearest the health bar: Silent Assassin while it holds (green), what lost it
        // after (red for five seconds after each new cost, then grey). Shown again in gold if
        // the costs go back to nothing (the witnesses dealt with, the tape taken), in green again.
        const Rating::State r = Rating::Get();
        const bool rated = s.ratingHud && !hidden && r.known;
        if (rated)
        {
            const bool news = !r.silent && r.last >= 0 && GetTickCount() - r.lastAt < 5000;
            ratingText = r.silent ? SilentText() : RatingText(r);
            rating.text = ratingText.c_str();
            rating.tint = r.silent ? ImVec4(0.30f, 0.82f, 0.45f, 1.f)
                        : news     ? ImVec4(0.92f, 0.16f, 0.14f, 1.f)
                                   : ImVec4(0.60f, 0.60f, 0.64f, 1.f);
            rating.sign = r.silent ? Sign::Badge : Sign::BadgeLost;
            rating.beat = news;
        }
        for (auto [line, on] : {std::pair{&rating, rated}, std::pair{&trespass, trespassing}, std::pair{&suspicion, suspected}})
        {
            line->shown = std::clamp(line->shown + (on ? dt : -dt) / 0.3f, 0.f, 1.f);
            line->clock = line->shown > 0.f ? line->clock + dt : 0.f;
        }
        if (rating.shown <= 0.f && trespass.shown <= 0.f && suspicion.shown <= 0.f)
            return;

        // The game's HUD is laid out for 1080 lines and enlarged by UiScale; its health box
        // starts 48 pixels from the left and its top is 100 above the bottom.
        const float u = UiScale::Current();
        ImDrawList* list = ImGui::GetBackgroundDrawList();
        float bottom = ImGui::GetIO().DisplaySize.y - 112.f * u;
        for (const StatusLine* line : {&rating, &trespass, &suspicion})
        {
            if (line->shown <= 0.f)
                continue;
            DrawStatusLine(list, *line, bottom, u);
            bottom -= (STATUS_HEIGHT + 5.f) * u * EaseOut(line->shown);
        }
    }

    // During Instinct, a white dot over the head of everyone who could see through 47's
    // disguise (Awareness: an awake actor dressed like him), through the walls too.
    // Above the head bone (the base of the skull): 26 cm sat on caps and hair (Julien: higher).
    constexpr float HEAD_DOT_LIFT = 42.f;

    // Over the head of the guard who walks 47 out (Escort), through the walls too: a white exit
    // sign, as the later games put one over their escorts, its arrow going out through the door
    // and back. When 47 lags behind, it beats faster and faster. Out of the screen, it waits at
    // its edge, on the guard's side.
    void EscortSign(float dt)
    {
        static float clock = 0.f;
        const Escort::View v = Escort::Current();
        if (!v.active || !v.hasHead || HudHidden() || !UiScale::HudShown())
        {
            clock = 0.f;
            return;
        }
        clock += dt;
        float cm[9], cp[3], sx = 0.f, sy = 0.f;
        if (!FreeCam::View(cm, cp) || !Display::Projection(sx, sy))
            return;
        // Just over his hat: the point of the Instinct dots, the sign standing on it.
        const float d[3] = {v.head[0] - cp[0], v.head[1] + HEAD_DOT_LIFT - cp[1], v.head[2] - cp[2]};
        float z = d[0] * cm[0] + d[1] * cm[1] + d[2] * cm[2];
        const bool behind = z < 30.f;
        z = std::max(std::fabs(z), 30.f);
        float x = (d[0] * cm[6] + d[1] * cm[7] + d[2] * cm[8]) / z * sx;
        float y = (d[0] * cm[3] + d[1] * cm[4] + d[2] * cm[5]) / z * sy;
        if (behind)
        {
            // Behind the camera: on the side he is, low on the screen.
            x = x > 0.f ? -0.95f : 0.95f;
            y = -0.80f;
        }
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const float urgent = std::clamp(v.lagging * 1.6f, 0.f, 1.f);
        const float beat = urgent > 0.f ? 0.5f + 0.5f * std::sin(clock * (7.f + 9.f * urgent)) : 0.f;
        const float base = Em() * 2.2f;
        const float icon = base * (1.f + 0.14f * beat * urgent);
        const float bob = base * 0.06f * std::sin(clock * 2.4f);
        const ImVec2 at(std::floor(screen.x * 0.5f * (1.f + std::clamp(x, -0.94f, 0.94f))),
                        std::floor(screen.y * 0.5f * (1.f - std::clamp(y, -0.86f, 0.90f)) - base * 0.5f + bob));
        // The arrow goes out, holds, comes back: eased, never a jump.
        const float phase = std::fmod(clock * 0.8f, 1.f);
        const float slide = 0.5f - 0.5f * std::cos(phase * 2.f * IM_PI);
        const float thick = std::max(2.f, icon * 0.115f);
        ImDrawList* list = ImGui::GetBackgroundDrawList();
        // A dark rim of the same shape, so the white reads on light walls and in the sun.
        DrawExitShape(list, at, icon, thick + std::max(2.5f, icon * 0.09f), IM_COL32(0, 0, 0, 120), slide);
        DrawExitShape(list, at, icon, thick, IM_COL32(255, 255, 255, 255), slide);
    }

    void Enforcers()
    {
        const float strength = Instinct::Strength();
        if (!Config::Get().instinctEnforcers || strength <= 0.f || HudHidden())
            return;
        float cm[9], cp[3], sx = 0.f, sy = 0.f;
        if (!FreeCam::View(cm, cp) || !Display::Projection(sx, sy))
            return;
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        ImDrawList* list = ImGui::GetBackgroundDrawList();
        const float radius = Em() * 0.32f;
        for (const Awareness::Watcher& w : Awareness::Watchers())
        {
            if (!w.canUnmask || !w.hasHead)
                continue;
            const float d[3] = {w.head[0] - cp[0], w.head[1] + HEAD_DOT_LIFT - cp[1], w.head[2] - cp[2]};
            const float z = d[0] * cm[0] + d[1] * cm[1] + d[2] * cm[2];
            if (z < 30.f)
                continue;
            const float x = (d[0] * cm[6] + d[1] * cm[7] + d[2] * cm[8]) / z * sx;
            const float y = (d[0] * cm[3] + d[1] * cm[4] + d[2] * cm[5]) / z * sy;
            if (std::fabs(x) > 1.05f || std::fabs(y) > 1.05f)
                continue;
            const ImVec2 at(screen.x * 0.5f * (1.f + x), screen.y * 0.5f * (1.f - y));
            list->AddCircleFilled(at, radius + std::max(1.5f, radius * 0.28f), IM_COL32(0, 0, 0, int(150 * strength)), 24);
            list->AddCircleFilled(at, radius, IM_COL32(255, 255, 255, int(255 * strength)), 24);
        }
    }
}

namespace
{
    // While the profile loads at start-up, the game's windows are not drawn (Profiles.h): only
    // the menu's 3D scene is there. Requiem's emblem with a turning red arc says it is loading.
    float g_loadingShown = 0.f;
    float g_loadingClock = 0.f;

    void LoadingSpinner(float dt)
    {
        // A mission started straight away (Campaign.h): the screen is covered, the briefing's
        // scene and the game's loading sequence under it.
        const bool mission = Campaign::Hiding();
        g_loadingShown = std::clamp(g_loadingShown + (Profiles::Hiding() || mission ? dt : -dt) / 0.25f, 0.f, 1.f);
        g_loadingClock = g_loadingShown > 0.f ? g_loadingClock + dt : 0.f;
        static bool covering = false;
        if (mission)
            covering = true;
        else if (g_loadingShown <= 0.f)
            covering = false;
        if (g_loadingShown <= 0.f)
            return;
        const float a = EaseOut(g_loadingShown);
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        if (covering)
            ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0.f, 0.f), display, IM_COL32(0, 0, 0, int(255 * a)));
        const float r = std::max(Em() * 1.9f, display.y * 0.04f);
        const ImVec2 centre(display.x * 0.5f, display.y * 0.5f);
        const float thickness = std::max(2.f, r * 0.1f);
        ImDrawList* list = ImGui::GetForegroundDrawList();
        list->AddCircleFilled(centre, r * 1.45f, IM_COL32(0, 0, 0, int(120 * a)), 64);
        list->AddCircle(centre, r, IM_COL32(255, 255, 255, int(28 * a)), 64, thickness);
        // An arc that turns and breathes: its length goes from a quarter to two thirds of a turn.
        const float t = g_loadingClock;
        const float length = 1.6f + 1.2f * std::sin(t * 2.4f);
        const float start = t * 4.8f;
        list->PathArcTo(centre, r, start, start + length, 48);
        list->PathStroke(Color(RED_SOFT, a), ImDrawFlags_None, thickness);
        if (g_logo)
        {
            const float mark = r * 1.15f;
            list->AddImage(reinterpret_cast<ImTextureID>(g_logo), ImVec2(centre.x - mark * 0.5f, centre.y - mark * 0.5f),
                           ImVec2(centre.x + mark * 0.5f, centre.y + mark * 0.5f), ImVec2(0.f, 0.f), ImVec2(1.f, 1.f),
                           IM_COL32(255, 255, 255, int(255 * a)));
        }
    }
}

namespace
{
    // ------------------------------------------------------------------ photo mode

    // The rule-of-thirds grid, over the whole screen (never on the photo: the panel is not drawn
    // on that frame).
    void PhotoGrid()
    {
        const ImVec2 d = ImGui::GetIO().DisplaySize;
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        const ImU32 line = Color(ImVec4(1.f, 1.f, 1.f, 0.28f));
        for (int i = 1; i < 3; ++i)
        {
            dl->AddLine(ImVec2(d.x * i / 3.f, 0.f), ImVec2(d.x * i / 3.f, d.y), line, 1.f);
            dl->AddLine(ImVec2(0.f, d.y * i / 3.f), ImVec2(d.x, d.y * i / 3.f), line, 1.f);
        }
        // The point the automatic focus measures.
        const float r = Em() * 0.5f;
        dl->AddCircle(ImVec2(d.x * 0.5f, d.y * 0.5f), r, Color(ImVec4(1.f, 1.f, 1.f, 0.5f)), 24, 1.5f);
    }

    // The cinema bars, black, over everything the game drew (the photo included).
    void PhotoBars()
    {
        static const float ASPECTS[] = {0.f, 2.39f, 1.85f, 1.f, 0.8f};
        const float target = ASPECTS[std::clamp(Config::Get().photoBars, 0, 4)];
        const ImVec2 d = ImGui::GetIO().DisplaySize;
        if (target <= 0.f || d.y <= 0.f)
            return;
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        const ImU32 black = IM_COL32(0, 0, 0, 255);
        if (target > d.x / d.y)
        {
            const float bar = (d.y - d.x / target) * 0.5f;
            dl->AddRectFilled(ImVec2(0.f, 0.f), ImVec2(d.x, bar), black);
            dl->AddRectFilled(ImVec2(0.f, d.y - bar), ImVec2(d.x, d.y), black);
        }
        else
        {
            const float bar = (d.x - d.y * target) * 0.5f;
            dl->AddRectFilled(ImVec2(0.f, 0.f), ImVec2(bar, d.y), black);
            dl->AddRectFilled(ImVec2(d.x - bar, 0.f), ImVec2(d.x, d.y), black);
        }
    }

    // A slider in percent over a value from lo to hi.
    bool PercentSlider(const char* label, const char* id, float& value, float lo, float hi)
    {
        RowLabel(label);
        ImGui::SetNextItemWidth(-1.f);
        int percent = int(std::lround(value * 100.f));
        const bool changed = ImGui::SliderInt(id, &percent, int(lo * 100.f), int(hi * 100.f), "%d %%");
        if (changed)
            value = percent / 100.f;
        return changed;
    }

    void PhotoPanel()
    {
        Settings& s = Config::Get();
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const float em = Em();
        const float width = std::min(em * 21.f, display.x * 0.4f);
        if (s.photoGrid)
            PhotoGrid();

        ImGui::SetNextWindowPos(ImVec2(display.x - width - em * 0.8f, em * 0.8f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.f), ImVec2(width, display.y - em * 1.6f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em * 1.2f, em * 0.9f));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(BACKGROUND.x, BACKGROUND.y, BACKGROUND.z, 0.9f));
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize |
                                       ImGuiWindowFlags_NoFocusOnAppearing;
        if (ImGui::Begin("##photo", nullptr, flags))
        {
            const ImVec2 origin = ImGui::GetWindowPos();
            const ImVec2 size = ImGui::GetWindowSize();
            ImGui::GetWindowDrawList()->AddRectFilled(origin, ImVec2(origin.x + em * 0.18f, origin.y + size.y),
                                                      Color(RED), ImGui::GetStyle().WindowRounding,
                                                      ImDrawFlags_RoundCornersLeft);
            ImGui::PushFont(g_fontTitle);
            ImGui::TextUnformatted("Photo mode");
            ImGui::PopFont();

            SectionTitle("Camera");
            {
                // The zoom shown as the focal length of a 35 mm camera (24 mm high).
                float sx = 0.f, sy = 0.f;
                const float zoom = Photo::Zoom();
                const float base = Display::Projection(sx, sy) && sy > 0.f ? 12.f * sy / zoom : 0.f;
                RowLabel("Focal length");
                ImGui::SetNextItemWidth(-1.f);
                if (base > 0.f)
                {
                    float focal = base * zoom;
                    if (ImGui::SliderFloat("##focal", &focal, base * 0.5f, base * 8.f, "%.0f mm",
                                           ImGuiSliderFlags_Logarithmic))
                        Photo::SetZoom(focal / base);
                }
                else
                {
                    float z = zoom;
                    if (ImGui::SliderFloat("##zoom", &z, 0.5f, 8.f, "x %.2f", ImGuiSliderFlags_Logarithmic))
                        Photo::SetZoom(z);
                }
                RowLabel("Tilt");
                ImGui::SetNextItemWidth(-1.f);
                float roll = Photo::Roll() * 57.29578f;
                if (ImGui::SliderFloat("##roll", &roll, -45.f, 45.f, "%.0f°"))
                    Photo::SetRoll(roll / 57.29578f);
                RowLabel("Speed");
                ImGui::SetNextItemWidth(-1.f);
                ImGui::SliderFloat("##photospeed", &s.freeCamSpeed, 25.f, 5000.f, "%.0f cm/s",
                                   ImGuiSliderFlags_Logarithmic);
                bool frozen = Photo::Frozen();
                if (ImGui::Checkbox("Game frozen", &frozen))
                    Photo::SetFrozen(frozen);
                ImGui::SameLine(0.f, em * 1.5f);
                if (ImGui::SmallButton(" Level "))
                    Photo::SetRoll(0.f);
                ImGui::SameLine();
                if (ImGui::SmallButton(" Zoom 1:1 "))
                    Photo::SetZoom(1.f);
            }

            SectionTitle("Depth of field");
            {
                ImGui::BeginDisabled(!Post::DepthReadable());
                ImGui::Checkbox("Depth of field", &s.photoDof);
                ImGui::BeginDisabled(!s.photoDof);
                int mode = s.photoAutoFocus ? 0 : 1;
                if (ImGui::RadioButton("Focus at the centre", mode == 0))
                    s.photoAutoFocus = true;
                ImGui::SameLine();
                if (ImGui::RadioButton("At a distance", mode == 1))
                    s.photoAutoFocus = false;
                ImGui::BeginDisabled(s.photoAutoFocus);
                RowLabel("Distance");
                ImGui::SetNextItemWidth(-1.f);
                ImGui::SliderFloat("##focus", &s.photoFocus, 0.3f, 200.f, "%.1f m", ImGuiSliderFlags_Logarithmic);
                ImGui::EndDisabled();
                PercentSlider("Blur", "##aperture", s.photoAperture, 0.f, 1.f);
                ImGui::EndDisabled();
                ImGui::EndDisabled();
                if (!Post::DepthReadable())
                    Note("The scene's depth cannot be read on this card.");
            }

            SectionTitle("Picture");
            {
                static const char* FILTERS[] = {"None", "Black and white", "Sepia", "Red alone", "Film", "Cold"};
                RowLabel("Filter");
                ImGui::SetNextItemWidth(-1.f);
                ImGui::Combo("##filter", &s.photoFilter, FILTERS, IM_ARRAYSIZE(FILTERS));
                RowLabel("Exposure");
                ImGui::SetNextItemWidth(-1.f);
                ImGui::SliderFloat("##exposure", &s.photoExposure, -2.f, 2.f, "%+.1f EV");
                PercentSlider("Contrast", "##contrast", s.photoContrast, -1.f, 1.f);
                PercentSlider("Saturation", "##saturation", s.photoSaturation, -1.f, 1.f);
                PercentSlider("Temperature", "##temperature", s.photoTemperature, -1.f, 1.f);
                PercentSlider("Vignette", "##vignette", s.photoVignette, 0.f, 1.f);
                PercentSlider("Film grain", "##grain", s.photoGrain, 0.f, 1.f);
                static const char* BARS[] = {"None", "2.39:1 (cinema)", "1.85:1", "Square", "4:5 (portrait)"};
                RowLabel("Frame");
                ImGui::SetNextItemWidth(-1.f);
                ImGui::Combo("##bars", &s.photoBars, BARS, IM_ARRAYSIZE(BARS));
                ImGui::Checkbox("Rule-of-thirds grid", &s.photoGrid);
                ImGui::SameLine(0.f, em * 1.5f);
                if (ImGui::SmallButton(" Reset the picture "))
                {
                    const Settings defaults;
                    s.photoFilter = defaults.photoFilter;
                    s.photoExposure = defaults.photoExposure;
                    s.photoContrast = defaults.photoContrast;
                    s.photoSaturation = defaults.photoSaturation;
                    s.photoTemperature = defaults.photoTemperature;
                    s.photoVignette = defaults.photoVignette;
                    s.photoGrain = defaults.photoGrain;
                    s.photoBars = defaults.photoBars;
                }
            }

            ImGui::Dummy(ImVec2(0.f, em * 0.4f));
            if (PrimaryButton("  Take the photo  "))
                Photo::Capture();
            ImGui::SameLine();
            if (SecondaryButton("  Folder  "))
            {
                const std::wstring folder = Screenshot::PhotoFolder();
                CreateDirectoryW(folder.c_str(), nullptr);
                ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            ImGui::SameLine();
            if (SecondaryButton("  Leave  "))
                Photo::Toggle();
            const std::wstring last = Screenshot::LastPhoto();
            if (!last.empty())
            {
                char name[260] = {};
                WideCharToMultiByte(CP_UTF8, 0, last.substr(last.find_last_of(L'\\') + 1).c_str(), -1, name,
                                    sizeof(name), nullptr, nullptr);
                ImGui::PushFont(g_fontSmall);
                ImGui::TextColored(MUTED, "Last: %s", name);
                ImGui::PopFont();
            }

            ImGui::Dummy(ImVec2(0.f, em * 0.3f));
            ImGui::PushFont(g_fontSmall);
            ImGui::PushStyleColor(ImGuiCol_Text, MUTED);
            std::string keys = "Right button held: turn the camera, and the wheel zooms. W/Z S A/Q D, Space and C "
                               "move it, Shift faster, Alt slower. P: freeze or let go. H: hide this panel.";
            if (s.screenshotKey)
                keys += " " + KeyName(s.screenshotKey) + ": the photo.";
            if (s.keyPhoto)
                keys += " " + KeyName(s.keyPhoto) + ": leave.";
            ImGui::TextWrapped("%s", keys.c_str());
            ImGui::PopStyleColor();
            ImGui::PopFont();
        }
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
    }
}

namespace
{
    void ObjectivesHud(float dt);
}

void Overlay::Draw(IDirect3DDevice9* device)
{
    if (!g_ready)
    {
        Initialize(device);
        if (!g_ready)
            return;
    }

    g_frameTimes[g_frameIndex] = static_cast<float>(Render::Get().msPerFrame);
    g_frameIndex = (g_frameIndex + 1) % HISTORY;

    const Settings& settings = Config::Get();
    if (Pressed(settings.overlayKey, g_overlayKeyDown))
    {
        g_open = !g_open;
        Log::Write("Menu %s", g_open ? "opened" : "closed");
        if (g_open)
        {
            const auto& render = Render::Get();
            Input::PlaceMouse(render.width * 0.5f, render.height * 0.5f);
        }
    }
    if (Pressed(settings.screenshotKey, g_screenshotKeyDown))
    {
        if (Photo::Active())
            Photo::Capture();
        else
            Screenshot::Request();
    }
    const bool previousTab = Pressed(VK_PRIOR, g_previousTabDown);
    const bool nextTab = Pressed(VK_NEXT, g_nextTabDown);
    if (g_open && previousTab)
        SelectStep(-1);
    if (g_open && nextTab)
        SelectStep(1);

    CaptureKey();
    // The photo: this frame is drawn without anything of Requiem's but the cinema bars.
    const bool capture = Photo::TakeCaptureFrame();
    if (!g_open && g_openAnim <= 0.f && !settings.showFps && g_noticeTime <= 0.f && g_loadingShown <= 0.f &&
        !Profiles::Hiding() && !Photo::Active() &&
        !(Player::InMission() && (settings.actorLabels || settings.trespassHud || settings.escort || settings.suspicionHud || settings.ratingHud ||
                                  settings.objectivesHud || settings.instinctEnforcers || settings.uiSounds)) &&
        !Mods::WantsHud())
        return;

    ImGui_ImplDX9_NewFrame();
    ImGui_ImplWin32_NewFrame();
    // Requiem's own cursor, moved by the game's mouse while the menu is open: queued after
    // the Win32 back end's, so it wins.
    ImGuiIO& io = ImGui::GetIO();
    const bool mouse = (g_open || Photo::CursorShown()) && Input::MouseSeen();
    io.MouseDrawCursor = mouse && !capture; // never on the photo
    if (mouse)
    {
        const Input::Mouse m = Input::TakeMouse();
        io.AddMousePosEvent(m.x, m.y);
        for (int i = 0; i < 3; ++i)
            io.AddMouseButtonEvent(i, m.buttons[i]);
        if (m.wheel != 0.f)
            io.AddMouseWheelEvent(0.f, m.wheel);
    }
    else
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    ImGui::NewFrame();
    const float dt = std::min(ImGui::GetIO().DeltaTime, 0.1f);
    if (Photo::Active())
        PhotoBars();
    if (capture)
    {
        ImGui::EndFrame();
        ImGui::Render();
        if (SUCCEEDED(device->BeginScene()))
        {
            ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
            device->EndScene();
        }
        return;
    }
    g_openAnim = std::clamp(g_openAnim + (g_open ? dt : -dt) / 0.22f, 0.f, 1.f);
    g_tabAnim = std::min(1.f, g_tabAnim + dt / 0.28f);
    g_toastTime = std::max(0.f, g_toastTime - dt);
    g_noticeTime = std::max(0.f, g_noticeTime - dt);

    NoteIdentities(dt);
    ActorLabels();
    Enforcers();
    EscortSign(dt);
    StatusHud(dt);
    ObjectivesHud(dt);
    Mods::Hud(dt);
    LoadingSpinner(dt);
    if (g_openAnim > 0.f)
        MainWindow(dt);
    else
    {
        if (Photo::PanelShown())
            PhotoPanel();
        else if (settings.showFps)
            FpsCounter();
        NoticeLine();
    }
    ImGui::EndFrame();
    ImGui::Render();

    if (SUCCEEDED(device->BeginScene()))
    {
        ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
        device->EndScene();
    }
}

void Overlay::BeforeReset()
{
    if (g_ready)
        ImGui_ImplDX9_InvalidateDeviceObjects();
}

void Overlay::AfterReset()
{
    if (g_ready)
        ImGui_ImplDX9_CreateDeviceObjects();
}

void Overlay::Notify(const char* text)
{
    g_notice = text;
    g_noticeTime = 1.8f;
    if (g_open)
        Toast(text);
}

bool Overlay::CapturingKey()
{
    return g_capturing >= 0;
}

bool Overlay::IsOpen()
{
    return g_open;
}

// ------------------------------------------------------------------ mods: drawing and menu

namespace
{
    ImU32 ModColor(uint32_t color)
    {
        return ImU32(color); // REQUIEM_RGBA packs as ImGui's IM_COL32 does
    }

    ImFont* ModFont(const char* text, int bold)
    {
        return bold ? g_fontBold : FontFor(text);
    }

    const char* ObjectivesTitle()
    {
        const std::string language = Language();
        if (language == "fr") return "OBJECTIFS";
        if (language == "es") return "OBJETIVOS";
        if (language == "it") return "OBIETTIVI";
        if (language == "ru") return "ЗАДАЧИ";
        return "OBJECTIVES";
    }

    // Capitals in UTF-8 for the targets' names: ASCII, the accented Latin letters, Cyrillic.
    std::string Capitals(std::string s)
    {
        for (size_t i = 0; i < s.size(); ++i)
        {
            unsigned char& a = reinterpret_cast<unsigned char&>(s[i]);
            if (a >= 'a' && a <= 'z')
                a = static_cast<unsigned char>(a - 'a' + 'A');
            else if (a >= 0xC0 && i + 1 < s.size())
            {
                unsigned char& b = reinterpret_cast<unsigned char&>(s[i + 1]);
                if (a == 0xC3 && b >= 0xA0 && b <= 0xBE && b != 0xB7)
                    b = static_cast<unsigned char>(b - 0x20);
                else if (a == 0xD0 && b >= 0xB0 && b <= 0xBF)
                    b = static_cast<unsigned char>(b - 0x20);
                else if (a == 0xD1 && b >= 0x80 && b <= 0x8F)
                {
                    a = 0xD0;
                    b = static_cast<unsigned char>(b + 0x20);
                }
                else if (a == 0xD1 && b == 0x91)
                {
                    a = 0xD0;
                    b = 0x81;
                }
                ++i;
            }
        }
        return s;
    }

    // Top right, under the compass, in a mission played as the game made it: the targets by
    // name, the other objectives by their text, each ticked off when the game ticks it off on
    // its map. Read twice a second (the game's texts are looked up, the bits read).
    void ObjectivesHud(float dt)
    {
        static float shown = 0.f, readIn = 0.f;
        static std::vector<Campaign::ShownObjective> rows;
        static float doneAt[6] = {};
        const bool on = Config::Get().objectivesHud && Player::InMission() && !HudHidden() && UiScale::HudShown() &&
                        !Photo::Active() && !Campaign::Hiding();
        readIn -= dt;
        if (!on)
            readIn = 0.f;
        else if (readIn <= 0.f)
        {
            readIn = 0.5f;
            std::vector<Campaign::ShownObjective> now = Campaign::Objectives();
            bool ticked = false;
            for (size_t i = 0; i < now.size() && i < 6; ++i)
                if (now[i].done && !(i < rows.size() && rows[i].done && rows[i].text == now[i].text))
                {
                    doneAt[i] = rows.empty() ? 0.f : 1.f; // ticked while it was shown: a flash
                    // Heard only for a row that was open: a ticked row rewritten by a mod stays silent.
                    ticked = ticked || (i < rows.size() && !rows[i].done);
                }
            if (ticked)
                Cues::Play(Cues::Cue::Objective, 0.5f); // its sound, once for those ticked together
            rows = std::move(now);
        }
        shown = std::clamp(shown + (on && !rows.empty() ? dt : -dt) / 0.3f, 0.f, 1.f);
        for (float& d : doneAt)
            d = std::max(0.f, d - dt / 1.2f);
        if (shown <= 0.f || rows.empty())
            return;

        const float alpha = EaseOut(shown);
        const float u = UiScale::Current();
        ImDrawList* list = ImGui::GetBackgroundDrawList();
        const auto rgba = [&](int r, int g, int b, float a) { return IM_COL32(r, g, b, int(255.f * a * alpha)); };
        const char* title = ObjectivesTitle();
        const float titleSize = 15.f * u, nameSize = 17.f * u, textSize = 15.f * u;
        const float icon = 13.f * u, pad = 12.f * u, indent = icon + 8.f * u, wrap = 340.f * u;

        struct Row
        {
            std::string text;
            ImFont* font;
            float size;
            ImVec2 box;
        };
        std::vector<Row> laid;
        ImFont* titleFont = ModFont(title, 0);
        float width = titleFont->CalcTextSizeA(titleSize, FLT_MAX, 0.f, title).x;
        float height = pad + titleSize * 1.15f;
        for (const Campaign::ShownObjective& o : rows)
        {
            Row r;
            r.text = o.target ? Capitals(o.text) : o.text;
            r.font = ModFont(r.text.c_str(), 0);
            r.size = o.target ? nameSize : textSize;
            r.box = r.font->CalcTextSizeA(r.size, FLT_MAX, wrap, r.text.c_str());
            width = std::max(width, indent + r.box.x);
            height += 7.f * u + r.box.y;
            laid.push_back(std::move(r));
        }
        width += pad * 2.f;
        height += pad;

        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const float right = display.x - 48.f * u + (1.f - alpha) * 18.f * u, top = 76.f * u;
        const ImVec2 min(std::floor(right - width), std::floor(top)), max(std::floor(right), std::floor(top + height));
        const bool all = std::all_of(rows.begin(), rows.end(), [](const Campaign::ShownObjective& o) { return o.done; });
        list->AddRectFilled(min, max, rgba(6, 6, 8, 0.75f));
        list->AddRectFilled(ImVec2(max.x - 3.f * u, min.y), max, all ? rgba(77, 209, 115, 1.f) : rgba(199, 23, 28, 1.f));

        float y = min.y + pad;
        list->AddText(titleFont, titleSize, ImVec2(min.x + pad + u, y + u), rgba(0, 0, 0, 0.6f), title);
        list->AddText(titleFont, titleSize, ImVec2(min.x + pad, y), all ? rgba(77, 209, 115, 1.f) : rgba(237, 84, 84, 1.f), title);
        y += titleSize * 1.15f;
        for (size_t i = 0; i < laid.size(); ++i)
        {
            const Row& r = laid[i];
            const bool done = rows[i].done;
            y += 7.f * u;
            const float flash = i < 6 ? doneAt[i] : 0.f;
            if (flash > 0.f)
                list->AddRectFilled(ImVec2(min.x, y - 3.f * u), ImVec2(max.x - 3.f * u, y + r.box.y + 3.f * u),
                                    rgba(77, 209, 115, 0.25f * flash));
            const float cx = min.x + pad + icon * 0.5f, cy = y + r.size * 0.55f, radius = icon * 0.45f;
            if (!done)
                list->AddCircle(ImVec2(cx, cy), radius, rgba(184, 181, 178, 1.f), 0, 1.5f * u);
            else
            {
                const ImU32 ink = rgba(6, 6, 8, 0.9f);
                list->AddCircleFilled(ImVec2(cx, cy), radius, rgba(77, 209, 115, 1.f));
                list->AddLine(ImVec2(cx - radius * 0.5f, cy), ImVec2(cx - radius * 0.1f, cy + radius * 0.4f), ink, 1.8f * u);
                list->AddLine(ImVec2(cx - radius * 0.1f, cy + radius * 0.4f), ImVec2(cx + radius * 0.5f, cy - radius * 0.4f), ink, 1.8f * u);
            }
            const ImVec2 at(min.x + pad + indent, y);
            const ImU32 ink = done ? rgba(184, 181, 178, 1.f) : rgba(247, 245, 240, 1.f);
            list->AddText(r.font, r.size, ImVec2(at.x + u, at.y + u), rgba(0, 0, 0, 0.6f), r.text.c_str(), nullptr, wrap);
            list->AddText(r.font, r.size, at, ink, r.text.c_str(), nullptr, wrap);
            y += r.box.y;
        }
    }

    int ApiSceneName(char* out, int size)
    {
        const std::string scene = Player::InMission() ? Player::SceneName() : std::string();
        if (out && size > 0)
            strncpy_s(out, size_t(size), scene.c_str(), _TRUNCATE);
        return int(scene.size());
    }

    const char* ApiLanguage()
    {
        return Language();
    }

    void ApiScreenSize(float size[2])
    {
        if (!size)
            return;
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        size[0] = display.x;
        size[1] = display.y;
    }

    float ApiUiScale()
    {
        return UiScale::Current();
    }

    int ApiHudShown()
    {
        return !HudHidden() && UiScale::HudShown() && !Photo::Active() ? 1 : 0;
    }

    float ApiTextWidth(const char* text, float size, int bold)
    {
        if (!text || !*text)
            return 0.f;
        return ModFont(text, bold)->CalcTextSizeA(size, FLT_MAX, 0.f, text).x;
    }

    void ApiDrawString(float x, float y, const char* text, float size, uint32_t color, int bold)
    {
        if (text && *text)
            ImGui::GetBackgroundDrawList()->AddText(ModFont(text, bold), size, ImVec2(x, y), ModColor(color), text);
    }

    void ApiDrawRect(float x0, float y0, float x1, float y1, uint32_t color)
    {
        ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), ModColor(color));
    }

    void ApiDrawLine(float x0, float y0, float x1, float y1, uint32_t color, float thickness)
    {
        ImGui::GetBackgroundDrawList()->AddLine(ImVec2(x0, y0), ImVec2(x1, y1), ModColor(color), std::max(thickness, 0.5f));
    }

    void ApiDrawCircle(float x, float y, float radius, uint32_t color, float thickness)
    {
        ImDrawList* list = ImGui::GetBackgroundDrawList();
        if (thickness <= 0.f)
            list->AddCircleFilled(ImVec2(x, y), radius, ModColor(color));
        else
            list->AddCircle(ImVec2(x, y), radius, ModColor(color), 0, thickness);
    }

    // The same projection as the names over the actors' heads (ActorLabels).
    int ApiWorldToScreen(const float pos[3], float out[2])
    {
        float cm[9], cp[3], sx = 0.f, sy = 0.f;
        if (!pos || !out || !FreeCam::View(cm, cp) || !Display::Projection(sx, sy))
            return 0;
        const float d[3] = {pos[0] - cp[0], pos[1] - cp[1], pos[2] - cp[2]};
        const float z = d[0] * cm[0] + d[1] * cm[1] + d[2] * cm[2];
        if (z < 10.f)
            return 0;
        const float x = (d[0] * cm[6] + d[1] * cm[7] + d[2] * cm[8]) / z * sx;
        const float y = (d[0] * cm[3] + d[1] * cm[4] + d[2] * cm[5]) / z * sy;
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        out[0] = screen.x * 0.5f * (1.f + x);
        out[1] = screen.y * 0.5f * (1.f - y);
        return 1;
    }

    void ApiMenuSection(const char* title)
    {
        SectionTitle(title ? title : "");
    }

    void ApiMenuNote(const char* text)
    {
        Note(text ? text : "");
    }

    void ApiMenuText(const char* text, uint32_t color, int bold)
    {
        if (bold)
            ImGui::PushFont(g_fontBold);
        ImGui::AlignTextToFramePadding();
        if (color)
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ModColor(color)), "%s", text ? text : "");
        else
            ImGui::TextUnformatted(text ? text : "");
        if (bold)
            ImGui::PopFont();
    }

    void ApiMenuRow(const char* label, const char* value)
    {
        RowLabel(label ? label : "");
        ImGui::TextUnformatted(value ? value : "");
    }

    void ApiMenuPill(const char* text, uint32_t color)
    {
        Pill(text ? text : "", ImGui::ColorConvertU32ToFloat4(ModColor(color)));
    }

    void ApiMenuSameLine()
    {
        ImGui::SameLine();
    }

    void ApiMenuSpace()
    {
        ImGui::Dummy(ImVec2(0.f, Em() * 0.4f));
    }

    int ApiMenuButton(const char* label, int primary)
    {
        const std::string text = std::string("  ") + (label ? label : "") + "  ";
        return (primary ? PrimaryButton(text.c_str()) : SecondaryButton(text.c_str())) ? 1 : 0;
    }

    int ApiMenuCheckbox(const char* label, int* value)
    {
        if (!value)
            return 0;
        bool checked = *value != 0;
        const bool changed = ImGui::Checkbox(label ? label : "", &checked);
        *value = checked ? 1 : 0;
        return changed ? 1 : 0;
    }

    int ApiMenuSlider(const char* label, int* value, int min, int max)
    {
        if (!value)
            return 0;
        RowLabel(label ? label : "");
        ImGui::SetNextItemWidth(Em() * 12.f);
        return ImGui::SliderInt((std::string("##") + (label ? label : "")).c_str(), value, min, max) ? 1 : 0;
    }

    int ApiMenuCombo(const char* label, int* index, const char* const* items, int count)
    {
        if (!index || !items || count <= 0)
            return 0;
        RowLabel(label ? label : "");
        ImGui::SetNextItemWidth(Em() * 16.f);
        *index = std::clamp(*index, 0, count - 1);
        bool changed = false;
        if (ImGui::BeginCombo((std::string("##") + (label ? label : "")).c_str(), items[*index] ? items[*index] : ""))
        {
            for (int i = 0; i < count; ++i)
            {
                ImGui::PushID(i);
                if (ImGui::Selectable(items[i] ? items[i] : "", i == *index) && i != *index)
                {
                    *index = i;
                    changed = true;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        return changed ? 1 : 0;
    }
}

const char* Overlay::Language()
{
    return ::Language();
}

void Overlay::ModApi(RequiemApi& api)
{
    api.SceneName = &ApiSceneName;
    api.Language = &ApiLanguage;
    api.ScreenSize = &ApiScreenSize;
    api.UiScale = &ApiUiScale;
    api.HudShown = &ApiHudShown;
    api.TextWidth = &ApiTextWidth;
    api.DrawString = &ApiDrawString;
    api.DrawRect = &ApiDrawRect;
    api.DrawLine = &ApiDrawLine;
    api.DrawCircle = &ApiDrawCircle;
    api.WorldToScreen = &ApiWorldToScreen;
    api.MenuSection = &ApiMenuSection;
    api.MenuNote = &ApiMenuNote;
    api.MenuText = &ApiMenuText;
    api.MenuRow = &ApiMenuRow;
    api.MenuPill = &ApiMenuPill;
    api.MenuSameLine = &ApiMenuSameLine;
    api.MenuSpace = &ApiMenuSpace;
    api.MenuButton = &ApiMenuButton;
    api.MenuCheckbox = &ApiMenuCheckbox;
    api.MenuSlider = &ApiMenuSlider;
    api.MenuCombo = &ApiMenuCombo;
}
