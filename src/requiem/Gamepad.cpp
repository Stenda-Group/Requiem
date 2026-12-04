#include "Gamepad.h"
#include "Log.h"
#include "Player.h"
#include "Settings.h"

#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace
{
    // ------------------------------------------------------------------ the controller
    enum Button
    {
        A, B, X, Y, LB, RB, LT, RT, BACK, START, LS, RS, UP, DOWN, LEFT, RIGHT, BUTTONS
    };
    const char* const BUTTON_NAMES[BUTTONS] = {"a", "b", "x", "y", "lb", "rb", "lt", "rt", "back", "start",
                                               "ls", "rs", "up", "down", "left", "right"};

    // Sticks in -1..1, y up as XInput has it.
    struct PadState
    {
        float lx = 0.f, ly = 0.f, rx = 0.f, ry = 0.f;
        bool buttons[BUTTONS]{};
    };

    // ------------------------------------------------------------------ XInput
    struct XPad
    {
        WORD buttons;
        BYTE leftTrigger, rightTrigger;
        SHORT lx, ly, rx, ry;
    };
    struct XState
    {
        DWORD packet;
        XPad pad;
    };
    using FnXInputGetState = DWORD(WINAPI*)(DWORD, XState*);
    FnXInputGetState g_xinput = nullptr;

    int g_slot = -1;         // XInput user index of the controller in use
    DWORD g_nextSearch = 0;  // GetTickCount when the empty slots may be asked again

    float Stick(SHORT value)
    {
        return std::clamp(value / 32767.f, -1.f, 1.f);
    }

    bool ReadXInput(PadState& out)
    {
        if (!g_xinput)
            return false;
        XState state{};
        if (g_slot >= 0 && g_xinput(g_slot, &state) != ERROR_SUCCESS)
        {
            Log::Write("Controller: disconnected (slot %d)", g_slot);
            g_slot = -1;
        }
        if (g_slot < 0)
        {
            // Asking a slot with nothing behind it takes time: at most every two seconds.
            if (GetTickCount() < g_nextSearch)
                return false;
            g_nextSearch = GetTickCount() + 2000;
            for (DWORD i = 0; i < 4 && g_slot < 0; ++i)
                if (g_xinput(i, &state) == ERROR_SUCCESS)
                {
                    g_slot = static_cast<int>(i);
                    Log::Write("Controller: connected (XInput slot %d)", g_slot);
                }
            if (g_slot < 0)
                return false;
        }
        const XPad& p = state.pad;
        out.lx = Stick(p.lx);
        out.ly = Stick(p.ly);
        out.rx = Stick(p.rx);
        out.ry = Stick(p.ry);
        const struct { WORD bit; Button b; } map[] = {
            {0x1000, A}, {0x2000, B}, {0x4000, X}, {0x8000, Y}, {0x0100, LB}, {0x0200, RB}, {0x0020, BACK},
            {0x0010, START}, {0x0040, LS}, {0x0080, RS}, {0x0001, UP}, {0x0002, DOWN}, {0x0004, LEFT},
            {0x0008, RIGHT}};
        for (const auto& m : map)
            out.buttons[m.b] = (p.buttons & m.bit) != 0;
        out.buttons[LT] = p.leftTrigger > 30; // XINPUT_GAMEPAD_TRIGGER_THRESHOLD
        out.buttons[RT] = p.rightTrigger > 30;
        return true;
    }

    // ------------------------------------------------------------------ test script
    // [Gamepad] test_script, for the automated tests (never saved): "<seconds>:<state>"
    // steps separated by semicolons, each state held from that many seconds after the
    // previous step until the next one. The clock starts with Requiem, or when a mission is
    // loaded if the script begins with "mission;". A state is "none" or a comma-separated
    // list of button names (a, b, x, y, lb, rb, lt, rt, back, start, ls, rs, up, down, left,
    // right) and lx=, ly=, rx=, ry= values (-1 to 1, y up), e.g. "mission;2:ly=1;3:none".
    struct Step
    {
        float at = 0.f;
        PadState state;
    };
    std::vector<Step> g_script;
    bool g_scriptFromMission = false;
    DWORD g_scriptStart = 0;

    void ParseScript(std::string text)
    {
        g_script.clear();
        g_scriptFromMission = text.rfind("mission;", 0) == 0;
        if (g_scriptFromMission)
            text.erase(0, 8);
        float at = 0.f;
        size_t i = 0;
        while (i < text.size())
        {
            size_t end = text.find(';', i);
            if (end == std::string::npos)
                end = text.size();
            const std::string item = text.substr(i, end - i);
            i = end + 1;
            const size_t colon = item.find(':');
            if (colon == std::string::npos)
                continue;
            at += static_cast<float>(std::atof(item.substr(0, colon).c_str()));
            Step step;
            step.at = at;
            const std::string rest = item.substr(colon + 1);
            size_t j = 0;
            while (j < rest.size())
            {
                size_t comma = rest.find(',', j);
                if (comma == std::string::npos)
                    comma = rest.size();
                const std::string part = rest.substr(j, comma - j);
                j = comma + 1;
                const size_t eq = part.find('=');
                if (eq != std::string::npos)
                {
                    const std::string axis = part.substr(0, eq);
                    const float value = std::clamp(static_cast<float>(std::atof(part.c_str() + eq + 1)), -1.f, 1.f);
                    if (axis == "lx") step.state.lx = value;
                    else if (axis == "ly") step.state.ly = value;
                    else if (axis == "rx") step.state.rx = value;
                    else if (axis == "ry") step.state.ry = value;
                    continue;
                }
                for (int b = 0; b < BUTTONS; ++b)
                    if (part == BUTTON_NAMES[b])
                        step.state.buttons[b] = true;
            }
            g_script.push_back(step);
        }
    }

    bool ScriptState(PadState& out)
    {
        if (g_script.empty())
            return false;
        if (!g_scriptStart)
            return true; // waiting for the mission: connected, nothing pressed
        const float now = (GetTickCount() - g_scriptStart) / 1000.f;
        int index = -1;
        for (size_t i = 0; i < g_script.size(); ++i)
            if (g_script[i].at <= now)
            {
                out = g_script[i].state;
                index = static_cast<int>(i);
            }
        // Each step logs where 47 stands, so that a test can tell he moved.
        static int logged = -1;
        if (index != logged)
        {
            logged = index;
            float mat[9], pos[3];
            if (Player::HitmanPlacement(mat, pos))
                Log::Write("Controller: script step %d, 47 at %.0f %.0f %.0f, facing %.2f %.2f", index, pos[0], pos[1],
                           pos[2], mat[6], mat[8]);
            else
                Log::Write("Controller: script step %d", index);
        }
        return true;
    }

    // ------------------------------------------------------------------ translation
    bool g_connected = false;
    bool g_keys[256]{};                   // DIK codes held by the controller this frame
    float g_mouseX = 0.f, g_mouseY = 0.f; // counts not handed out yet
    int g_wheel = 0;                      // notches not handed out yet
    bool g_mouseButtons[3]{};
    PadState g_last;                      // last frame's state, for the presses
    bool g_instinct = false;              // the Instinct button, held in a mission

    int InstinctButton()
    {
        const std::string& name = Config::Get().gamepadInstinct;
        for (int b = 0; b < BUTTONS; ++b)
            if (name == BUTTON_NAMES[b])
                return b;
        return -1;
    }
    LARGE_INTEGER g_frequency{}, g_lastFrame{};

    // How far past the dead zone, 0..1, squared for fine aiming near the centre.
    float Shape(float value, float deadZone)
    {
        const float magnitude = std::fabs(value);
        if (magnitude <= deadZone)
            return 0.f;
        const float t = std::min(1.f, (magnitude - deadZone) / (1.f - deadZone));
        return std::copysign(t * t, value);
    }

    // The game's default bindings (ZHitman3Construction, ZGuiInputControl in ReHitman).
    void Translate(const PadState& pad, float seconds)
    {
        std::memset(g_keys, 0, sizeof(g_keys));
        for (bool& b : g_mouseButtons)
            b = false;
        auto pressed = [&](Button b) { return pad.buttons[b] && !g_last.buttons[b]; };
        const bool mission = Player::InMission();

        // Left stick: walk, all the way runs (Run=hold(kb,lshift)). Outside a mission: arrows.
        const float magnitude = std::sqrt(pad.lx * pad.lx + pad.ly * pad.ly);
        if (magnitude > (mission ? 0.3f : 0.6f))
        {
            // Eight directions: a key per axis once the stick leans that way by 22.5° or more.
            const float x = pad.lx / magnitude, y = pad.ly / magnitude;
            const bool up = y > 0.38f, down = y < -0.38f, left = x < -0.38f, right = x > 0.38f;
            g_keys[mission ? DIK_W : DIK_UP] = up;
            g_keys[mission ? DIK_S : DIK_DOWN] = down;
            g_keys[mission ? DIK_A : DIK_LEFT] = left;
            g_keys[mission ? DIK_D : DIK_RIGHT] = right;
            if (mission)
                g_keys[DIK_LSHIFT] = magnitude > 0.92f;
        }

        // Right stick: the mouse; look_speed 100 = 1500 counts a second at full tilt.
        const Settings& s = Config::Get();
        const float speed = 1500.f * std::clamp(s.gamepadLookSpeed, 10, 400) / 100.f;
        g_mouseX += Shape(pad.rx, 0.2f) * speed * seconds;
        g_mouseY += Shape(pad.ry, 0.2f) * speed * 0.75f * seconds * (s.gamepadInvertY ? 1.f : -1.f);

        // D-pad: arrows (menus, the inventory); in a mission up and down turn the mouse
        // wheel instead (walking speed, the menus, the zoom).
        if (mission)
        {
            if (pressed(UP))
                ++g_wheel;
            if (pressed(DOWN))
                --g_wheel;
        }
        else
        {
            g_keys[DIK_UP] |= pad.buttons[UP];
            g_keys[DIK_DOWN] |= pad.buttons[DOWN];
        }
        g_keys[DIK_LEFT] |= pad.buttons[LEFT];
        g_keys[DIK_RIGHT] |= pad.buttons[RIGHT];

        g_keys[DIK_ESCAPE] = pad.buttons[START] || (!mission && pad.buttons[B]);
        g_mouseButtons[0] = pad.buttons[RT];     // fire; a click in the menus
        if (!mission)
        {
            g_keys[DIK_RETURN] = pad.buttons[A];
            return;
        }
        g_keys[DIK_E] = pad.buttons[A];          // use, the action menu when held; Accept in menus
        g_keys[DIK_SPACE] = pad.buttons[X];      // pick up, the pick-up menu when held
        g_keys[DIK_LCONTROL] = pad.buttons[B];   // sneak
        g_mouseButtons[1] = pad.buttons[Y];      // holster, the inventory menu when held
        g_keys[DIK_X] = pad.buttons[LT];         // secondary fire, the scope
        g_keys[DIK_R] = pad.buttons[RB];         // reload
        g_keys[DIK_G] = pad.buttons[LB];         // drop, throw when held
        g_keys[DIK_M] = pad.buttons[BACK];       // map
        g_keys[DIK_Z] = pad.buttons[LS];         // lean left
        g_keys[DIK_C] = pad.buttons[RS];         // lean right
    }

    const char* const LAYOUT[] = {
        "Left stick", "Walk; all the way: run (menus: arrows)",
        "Right stick", "Look (menus: moves the cursor)",
        "RT / LT", "Fire (menus: click) / secondary fire, scope",
        "A", "Use, hold for the action menu (menus: Enter)",
        "X", "Pick up, hold for the pick-up menu",
        "B", "Sneak (menus: back)",
        "Y", "Holster, hold for the inventory",
        "RB / LB", "Reload / drop, hold to throw",
        "L3 / R3", "Lean left / right",
        "D-pad", "Up, down: mouse wheel (walking speed, zoom); left, right: arrows (left: Instinct, held, in a mission, unless set otherwise)",
        "Start / Back", "Pause menu, skip a cut-scene / map",
        nullptr, nullptr};
}

void Gamepad::Install()
{
    if (!Config::Get().gamepad)
    {
        Log::Write("Controller: off");
        return;
    }
    HMODULE xinput = LoadLibraryW(L"xinput1_4.dll");
    if (!xinput)
        xinput = LoadLibraryW(L"xinput9_1_0.dll");
    g_xinput = xinput ? reinterpret_cast<FnXInputGetState>(GetProcAddress(xinput, "XInputGetState")) : nullptr;
    QueryPerformanceFrequency(&g_frequency);
    ParseScript(Config::Get().gamepadTestScript);
    if (!g_script.empty())
    {
        Log::Write("Controller: test script of %zu steps, from %s", g_script.size(),
                   g_scriptFromMission ? "the first mission" : "now");
        if (!g_scriptFromMission)
            g_scriptStart = GetTickCount();
    }
    PadState ignored;
    ReadXInput(ignored);
    Log::Write("Controller: %s", !g_xinput ? "XInput unavailable"
                                 : g_slot >= 0 ? "ready" : "ready, no controller connected yet");
}

void Gamepad::Frame()
{
    if (!g_xinput && g_script.empty())
        return;
    if (!g_scriptStart && g_scriptFromMission && !g_script.empty() && Player::InMission())
    {
        g_scriptStart = GetTickCount();
        Log::Write("Controller: test script started");
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const float seconds =
        g_lastFrame.QuadPart ? std::min(0.1f, float(now.QuadPart - g_lastFrame.QuadPart) / float(g_frequency.QuadPart))
                             : 0.f;
    g_lastFrame = now;

    PadState pad;
    g_connected = ScriptState(pad) || ReadXInput(pad);
    if (!g_connected)
        pad = {};
    // The Instinct button belongs to Instinct alone in a mission (the menus keep it).
    g_instinct = false;
    const int instinct = InstinctButton();
    if (instinct >= 0 && Player::InMission())
    {
        g_instinct = pad.buttons[instinct];
        pad.buttons[instinct] = false;
    }
    Translate(pad, seconds);
    g_last = pad;
}

const bool* Gamepad::Keys()
{
    return g_connected ? g_keys : nullptr;
}

Gamepad::Mouse Gamepad::TakeMouse()
{
    Mouse m;
    m.dx = static_cast<long>(g_mouseX);
    m.dy = static_cast<long>(g_mouseY);
    g_mouseX -= static_cast<float>(m.dx);
    g_mouseY -= static_cast<float>(m.dy);
    m.wheel = g_wheel;
    g_wheel = 0;
    for (int i = 0; i < 3; ++i)
        m.buttons[i] = g_connected && g_mouseButtons[i];
    return m;
}

Gamepad::Status Gamepad::Get()
{
    Status s;
    s.available = g_xinput != nullptr;
    s.connected = g_connected;
    s.slot = g_slot;
    return s;
}

const char* const* Gamepad::Layout()
{
    return LAYOUT;
}

bool Gamepad::InstinctHeld()
{
    return g_connected && g_instinct;
}

const char* const* Gamepad::ButtonNames()
{
    static const char* names[BUTTONS + 1] = {};
    for (int b = 0; b < BUTTONS; ++b)
        names[b] = BUTTON_NAMES[b];
    return names;
}
