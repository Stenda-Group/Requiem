#include "Input.h"
#include "Gamepad.h"
#include "Log.h"
#include "Overlay.h"
#include "Render.h"

#define DIRECTINPUT_VERSION 0x0800
#include <MinHook.h>
#include <windows.h>
#include <dinput.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace
{
    // IDirectInputDevice8A: IUnknown (0-2), GetCapabilities (3), ..., GetDeviceState (9),
    // GetDeviceData (10).
    constexpr int VT_GET_CAPABILITIES = 3;
    constexpr int VT_GET_DEVICE_STATE = 9;
    constexpr int VT_GET_DEVICE_DATA = 10;

    using FnGetDeviceState = HRESULT(__stdcall*)(IDirectInputDevice8A*, DWORD, void*);
    using FnGetDeviceData = HRESULT(__stdcall*)(IDirectInputDevice8A*, DWORD, DIDEVICEOBJECTDATA*, DWORD*, DWORD);
    using FnGetCapabilities = HRESULT(__stdcall*)(IDirectInputDevice8A*, DIDEVCAPS*);
    // dinput8 gives the keyboard its own implementation of these two (another table of
    // functions than the mouse's): each is hooked on its own.
    FnGetDeviceState o_GetDeviceState = nullptr, o_GetDeviceStateKeyboard = nullptr;
    FnGetDeviceData o_GetDeviceData = nullptr, o_GetDeviceDataKeyboard = nullptr;

    enum class Kind { Unknown, Mouse, Keyboard, Other };

    std::mutex g_lock;
    std::unordered_map<IDirectInputDevice8A*, Kind> g_kinds;
    Input::Mouse g_mouse;
    bool g_mouseSeen = false;
    volatile bool g_look = false;
    volatile bool g_muteMovement = false;
    volatile bool g_reserved[256]{}; // scan codes a mod keeps from the game (SDK 5)

    // The keys that move 47, by scan code (where the key is: W is Z on an AZERTY keyboard).
    bool MovementKey(DWORD key)
    {
        switch (key)
        {
        case DIK_W: case DIK_A: case DIK_S: case DIK_D: case DIK_Z: case DIK_Q:
        case DIK_UP: case DIK_DOWN: case DIK_LEFT: case DIK_RIGHT:
        case DIK_LSHIFT: case DIK_RSHIFT: case DIK_SPACE: case DIK_LCONTROL: case DIK_RCONTROL:
            return true;
        default:
            return false;
        }
    }
    volatile bool g_photoCursor = false; // photo mode: the mouse moves the cursor over its panel
    float g_lookX = 0.f, g_lookY = 0.f, g_lookWheel = 0.f;

    // The game's input goes to Requiem: the menu, or the free camera.
    bool Taken()
    {
        return Overlay::IsOpen() || g_look || g_photoCursor;
    }

    // The mouse moves Requiem's cursor: the menu is open, or photo mode shows its panel.
    bool Cursor()
    {
        return Overlay::IsOpen() || g_photoCursor;
    }

    Kind KindOf(IDirectInputDevice8A* device)
    {
        {
            std::lock_guard<std::mutex> guard(g_lock);
            const auto known = g_kinds.find(device);
            if (known != g_kinds.end())
                return known->second;
        }
        DIDEVCAPS caps{};
        caps.dwSize = sizeof(caps);
        auto getCapabilities = reinterpret_cast<FnGetCapabilities>((*reinterpret_cast<void***>(device))[VT_GET_CAPABILITIES]);
        Kind kind = Kind::Other;
        if (SUCCEEDED(getCapabilities(device, &caps)))
        {
            const DWORD type = GET_DIDEVICE_TYPE(caps.dwDevType);
            kind = type == DI8DEVTYPE_MOUSE ? Kind::Mouse : type == DI8DEVTYPE_KEYBOARD ? Kind::Keyboard : Kind::Other;
        }
        std::lock_guard<std::mutex> guard(g_lock);
        g_kinds[device] = kind;
        Log::Write("DirectInput device %p: %s", static_cast<void*>(device),
                   kind == Kind::Mouse ? "mouse" : kind == Kind::Keyboard ? "keyboard" : "other");
        return kind;
    }

    // The cursor moves by the mouse's counts, faster on a tall screen so that it crosses
    // a 4K screen in the same gesture as a 1080p one.
    void Move(LONG dx, LONG dy)
    {
        const auto& state = Render::Get();
        const float w = static_cast<float>(state.width ? state.width : 1920);
        const float h = static_cast<float>(state.height ? state.height : 1080);
        const float speed = std::max(1.f, h / 1080.f);
        g_mouse.x = std::clamp(g_mouse.x + dx * speed, 0.f, w - 1.f);
        g_mouse.y = std::clamp(g_mouse.y + dy * speed, 0.f, h - 1.f);
    }

    // The mouse's own buttons, before anything is added or taken away.
    bool g_rawButtons[8]{};

    HRESULT AfterGetDeviceState(IDirectInputDevice8A* device, DWORD size, void* data, HRESULT result)
    {
        if (FAILED(result) || !data)
            return result;
        const Kind kind = KindOf(device);
        if (kind == Kind::Mouse && (size == sizeof(DIMOUSESTATE) || size == sizeof(DIMOUSESTATE2)))
        {
            g_mouseSeen = true;
            {
                const auto* raw = static_cast<const DIMOUSESTATE2*>(data);
                const int buttons = size == sizeof(DIMOUSESTATE2) ? 8 : 4;
                static bool told = false;
                if (!told)
                {
                    told = true;
                    Log::Write("Input: the game reads the mouse with %d buttons", buttons);
                }
                for (int i = 0; i < buttons; ++i)
                    g_rawButtons[i] = (raw->rgbButtons[i] & 0x80) != 0;
            }
            // The controller's right stick and buttons, added to the mouse's own.
            const Gamepad::Mouse pad = Gamepad::TakeMouse();
            const bool* padKeys = Gamepad::Keys();
            if (Cursor())
            {
                const auto* state = static_cast<const DIMOUSESTATE*>(data);
                std::lock_guard<std::mutex> guard(g_lock);
                Move(state->lX + pad.dx, state->lY + pad.dy);
                g_mouse.wheel += state->lZ / static_cast<float>(WHEEL_DELTA) + pad.wheel;
                for (int i = 0; i < 3; ++i)
                    g_mouse.buttons[i] = (state->rgbButtons[i] & 0x80) != 0 || pad.buttons[i];
                // A clicks in Requiem's menu.
                if (padKeys && (padKeys[DIK_RETURN] || padKeys[DIK_E]))
                    g_mouse.buttons[0] = true;
                std::memset(data, 0, size);
            }
            else if (!g_look)
            {
                auto* state = static_cast<DIMOUSESTATE*>(data);
                state->lX += pad.dx;
                state->lY += pad.dy;
                state->lZ += pad.wheel * WHEEL_DELTA;
                for (int i = 0; i < 3; ++i)
                    if (pad.buttons[i])
                        state->rgbButtons[i] = 0x80;
            }
            else if (g_look)
            {
                const auto* state = static_cast<const DIMOUSESTATE*>(data);
                std::lock_guard<std::mutex> guard(g_lock);
                g_lookX += static_cast<float>(state->lX);
                g_lookY += static_cast<float>(state->lY);
                g_lookWheel += state->lZ / static_cast<float>(WHEEL_DELTA);
                std::memset(data, 0, size);
            }
        }
        else if (kind == Kind::Keyboard && Taken())
            std::memset(data, 0, size);
        else if (kind == Kind::Keyboard && size >= 256)
        {
            // Read whole (the menus do): the controller's keys are held like the keyboard's.
            if (const bool* held = Gamepad::Keys())
                for (int key = 0; key < 256; ++key)
                    if (held[key])
                        static_cast<uint8_t*>(data)[key] = 0x80;
            for (DWORD key = 0; key < 256; ++key)
                if ((g_muteMovement && MovementKey(key)) || g_reserved[key])
                    static_cast<uint8_t*>(data)[key] = 0;
        }
        return result;
    }

    // The keys the controller holds as the game last saw them: a change becomes a key event.
    bool g_padSent[256]{};
    DWORD g_padSequence = 0x40000000;

    // Appends the controller's key changes to the events DirectInput returned, as far as the
    // caller's buffer allows (the rest go out on the next call).
    void AddPadKeys(DWORD objectSize, DIDEVICEOBJECTDATA* items, DWORD capacity, DWORD* count)
    {
        const bool* held = Gamepad::Keys();
        static const bool none[256] = {};
        if (!held)
            held = none;
        for (int key = 0; key < 256 && *count < capacity; ++key)
        {
            if (held[key] == g_padSent[key])
                continue;
            auto& item = *reinterpret_cast<DIDEVICEOBJECTDATA*>(reinterpret_cast<uint8_t*>(items) + *count * objectSize);
            std::memset(&item, 0, objectSize);
            item.dwOfs = static_cast<DWORD>(key);
            item.dwData = held[key] ? 0x80 : 0x00;
            item.dwTimeStamp = GetTickCount();
            item.dwSequence = ++g_padSequence;
            g_padSent[key] = held[key];
            ++*count;
        }
    }

    HRESULT AfterGetDeviceData(IDirectInputDevice8A* device, DWORD objectSize, DIDEVICEOBJECTDATA* items,
                               DWORD* count, DWORD flags, DWORD capacity, HRESULT result)
    {
        if (FAILED(result) || !count)
            return result;
        const Kind kind = KindOf(device);
        if (kind == Kind::Mouse)
            g_mouseSeen = true;
        if (kind == Kind::Mouse && items && !(flags & DIGDD_PEEK))
            for (DWORD i = 0; i < *count; ++i)
            {
                const auto& item = *reinterpret_cast<const DIDEVICEOBJECTDATA*>(
                    reinterpret_cast<const uint8_t*>(items) + i * objectSize);
                if (item.dwOfs >= DIMOFS_BUTTON0 && item.dwOfs <= DIMOFS_BUTTON7)
                    g_rawButtons[item.dwOfs - DIMOFS_BUTTON0] = (item.dwData & 0x80) != 0;
            }
        if (kind == Kind::Keyboard && !Taken() && items && !(flags & DIGDD_PEEK) &&
            objectSize >= sizeof(DIDEVICEOBJECTDATA_DX3))
            AddPadKeys(objectSize, items, capacity, count);
        // No clip: a movement key's press reaches the game as a release (its release stays one);
        // so does a key a mod keeps.
        if (kind == Kind::Keyboard && items)
            for (DWORD i = 0; i < *count; ++i)
            {
                auto& item = *reinterpret_cast<DIDEVICEOBJECTDATA*>(reinterpret_cast<uint8_t*>(items) + i * objectSize);
                if ((g_muteMovement && MovementKey(item.dwOfs)) || (item.dwOfs < 256 && g_reserved[item.dwOfs]))
                    item.dwData = 0;
            }
        if ((kind != Kind::Mouse && kind != Kind::Keyboard) || !Taken())
            return result;
        const bool menu = Cursor();
        if (kind == Kind::Mouse && items && !(flags & DIGDD_PEEK) && !menu)
        {
            std::lock_guard<std::mutex> guard(g_lock);
            for (DWORD i = 0; i < *count; ++i)
            {
                const auto& item = *reinterpret_cast<const DIDEVICEOBJECTDATA*>(
                    reinterpret_cast<const uint8_t*>(items) + i * objectSize);
                const LONG value = static_cast<LONG>(item.dwData);
                if (item.dwOfs == DIMOFS_X)
                    g_lookX += static_cast<float>(value);
                else if (item.dwOfs == DIMOFS_Y)
                    g_lookY += static_cast<float>(value);
                else if (item.dwOfs == DIMOFS_Z)
                    g_lookWheel += value / static_cast<float>(WHEEL_DELTA);
            }
        }
        if (kind == Kind::Mouse && items && !(flags & DIGDD_PEEK) && menu)
        {
            std::lock_guard<std::mutex> guard(g_lock);
            for (DWORD i = 0; i < *count; ++i)
            {
                const auto& item = *reinterpret_cast<const DIDEVICEOBJECTDATA*>(
                    reinterpret_cast<const uint8_t*>(items) + i * objectSize);
                const LONG value = static_cast<LONG>(item.dwData);
                switch (item.dwOfs)
                {
                case DIMOFS_X: Move(value, 0); break;
                case DIMOFS_Y: Move(0, value); break;
                case DIMOFS_Z: g_mouse.wheel += value / static_cast<float>(WHEEL_DELTA); break;
                case DIMOFS_BUTTON0: g_mouse.buttons[0] = (item.dwData & 0x80) != 0; break;
                case DIMOFS_BUTTON1: g_mouse.buttons[1] = (item.dwData & 0x80) != 0; break;
                case DIMOFS_BUTTON2: g_mouse.buttons[2] = (item.dwData & 0x80) != 0; break;
                default: break;
                }
            }
        }
        // The game gets nothing while the menu is open or the free camera flies.
        *count = 0;
        return result == DI_BUFFEROVERFLOW ? DI_OK : result;
    }

    HRESULT __stdcall h_GetDeviceState(IDirectInputDevice8A* device, DWORD size, void* data)
    {
        return AfterGetDeviceState(device, size, data, o_GetDeviceState(device, size, data));
    }

    HRESULT __stdcall h_GetDeviceStateKeyboard(IDirectInputDevice8A* device, DWORD size, void* data)
    {
        return AfterGetDeviceState(device, size, data, o_GetDeviceStateKeyboard(device, size, data));
    }

    HRESULT __stdcall h_GetDeviceData(IDirectInputDevice8A* device, DWORD objectSize, DIDEVICEOBJECTDATA* items,
                                      DWORD* count, DWORD flags)
    {
        const DWORD capacity = count ? *count : 0;
        return AfterGetDeviceData(device, objectSize, items, count, flags, capacity,
                                  o_GetDeviceData(device, objectSize, items, count, flags));
    }

    HRESULT __stdcall h_GetDeviceDataKeyboard(IDirectInputDevice8A* device, DWORD objectSize,
                                              DIDEVICEOBJECTDATA* items, DWORD* count, DWORD flags)
    {
        const DWORD capacity = count ? *count : 0;
        return AfterGetDeviceData(device, objectSize, items, count, flags, capacity,
                                  o_GetDeviceDataKeyboard(device, objectSize, items, count, flags));
    }

    bool Hook(void* target, void* detour, void** original, const char* name)
    {
        MH_STATUS s = MH_CreateHook(target, detour, original);
        if (s == MH_OK)
            s = MH_EnableHook(target);
        Log::Write("Hook %-34s %s (%s)", name, s == MH_OK ? "installed" : "FAILED", MH_StatusToString(s));
        return s == MH_OK;
    }
}

bool Input::Install()
{
    // The functions are shared by every device of dinput8.dll: they are found through a
    // mouse created for the occasion, then released.
    HMODULE dinput = LoadLibraryW(L"dinput8.dll");
    using FnCreate = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
    auto create = dinput ? reinterpret_cast<FnCreate>(GetProcAddress(dinput, "DirectInput8Create")) : nullptr;
    IDirectInput8A* direct = nullptr;
    if (!create || FAILED(create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8A,
                                 reinterpret_cast<void**>(&direct), nullptr)))
    {
        Log::Write("DirectInput 8 unavailable: the menu stays on the keyboard");
        return false;
    }
    IDirectInputDevice8A* mouse = nullptr;
    bool ok = false;
    if (SUCCEEDED(direct->CreateDevice(GUID_SysMouse, &mouse, nullptr)))
    {
        void** table = *reinterpret_cast<void***>(mouse);
        ok = Hook(table[VT_GET_DEVICE_STATE], reinterpret_cast<void*>(&h_GetDeviceState),
                  reinterpret_cast<void**>(&o_GetDeviceState), "IDirectInputDevice8::GetDeviceState") &&
             Hook(table[VT_GET_DEVICE_DATA], reinterpret_cast<void*>(&h_GetDeviceData),
                  reinterpret_cast<void**>(&o_GetDeviceData), "IDirectInputDevice8::GetDeviceData");
        mouse->Release();
        IDirectInputDevice8A* keyboard = nullptr;
        if (SUCCEEDED(direct->CreateDevice(GUID_SysKeyboard, &keyboard, nullptr)))
        {
            // Hooked only where the keyboard does not share the mouse's functions.
            void** keys = *reinterpret_cast<void***>(keyboard);
            if (keys[VT_GET_DEVICE_STATE] != table[VT_GET_DEVICE_STATE])
                ok &= Hook(keys[VT_GET_DEVICE_STATE], reinterpret_cast<void*>(&h_GetDeviceStateKeyboard),
                           reinterpret_cast<void**>(&o_GetDeviceStateKeyboard), "IDirectInputDevice8::GetDeviceState (kb)");
            if (keys[VT_GET_DEVICE_DATA] != table[VT_GET_DEVICE_DATA])
                ok &= Hook(keys[VT_GET_DEVICE_DATA], reinterpret_cast<void*>(&h_GetDeviceDataKeyboard),
                           reinterpret_cast<void**>(&o_GetDeviceDataKeyboard), "IDirectInputDevice8::GetDeviceData (kb)");
            keyboard->Release();
        }
    }
    direct->Release();
    return ok;
}

bool Input::MouseSeen()
{
    return g_mouseSeen;
}

Input::Mouse Input::TakeMouse()
{
    std::lock_guard<std::mutex> guard(g_lock);
    Mouse mouse = g_mouse;
    g_mouse.wheel = 0.f;
    return mouse;
}

void Input::PlaceMouse(float x, float y)
{
    std::lock_guard<std::mutex> guard(g_lock);
    g_mouse.x = x;
    g_mouse.y = y;
    for (bool& button : g_mouse.buttons)
        button = false;
    g_mouse.wheel = 0.f;
}

void Input::SetPhotoCursor(bool on)
{
    g_photoCursor = on;
}

void Input::MuteMovement(bool on)
{
    g_muteMovement = on;
}

bool Input::Reserve(int vk, bool on)
{
    // The key's scan code, where DirectInput reports it (an extended key adds 0x80: the
    // arrows, Insert, Delete, Home, End, Page Up and Down, the right Ctrl and Alt).
    UINT scan = MapVirtualKeyW(UINT(vk), MAPVK_VK_TO_VSC_EX);
    if (!scan)
        return false;
    if ((scan & 0xFF00) == 0xE000)
        scan = (scan & 0x7F) | 0x80;
    if (scan >= 256)
        return false;
    g_reserved[scan] = on;
    return true;
}

void Input::SetLook(bool on)
{
    if (on == g_look)
        return;
    std::lock_guard<std::mutex> guard(g_lock);
    g_look = on;
    g_lookX = g_lookY = g_lookWheel = 0.f;
}

void Input::TakeLook(float& dx, float& dy, float& wheel)
{
    std::lock_guard<std::mutex> guard(g_lock);
    dx = g_lookX;
    dy = g_lookY;
    wheel = g_lookWheel;
    g_lookX = g_lookY = g_lookWheel = 0.f;
}

bool Input::MouseButton(int index)
{
    return index >= 0 && index < 8 && g_rawButtons[index];
}

bool Input::Held(int vk)
{
    switch (vk)
    {
    case 0: return false;
    case VK_LBUTTON: return MouseButton(0);
    case VK_RBUTTON: return MouseButton(1);
    case VK_MBUTTON: return MouseButton(2);
    case VK_XBUTTON1: return MouseButton(3);
    case VK_XBUTTON2: return MouseButton(4);
    default: break;
    }
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process == GetCurrentProcessId() && (GetAsyncKeyState(vk) & 0x8000) != 0;
}
