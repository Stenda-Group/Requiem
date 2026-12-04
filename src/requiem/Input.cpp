#include "Input.h"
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
    FnGetDeviceState o_GetDeviceState = nullptr;
    FnGetDeviceData o_GetDeviceData = nullptr;

    enum class Kind { Unknown, Mouse, Keyboard, Other };

    std::mutex g_lock;
    std::unordered_map<IDirectInputDevice8A*, Kind> g_kinds;
    Input::Mouse g_mouse;
    bool g_mouseSeen = false;
    volatile bool g_look = false;
    float g_lookX = 0.f, g_lookY = 0.f, g_lookWheel = 0.f;

    // The game's input goes to Requiem: the menu, or the free camera.
    bool Taken()
    {
        return Overlay::IsOpen() || g_look;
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

    HRESULT __stdcall h_GetDeviceState(IDirectInputDevice8A* device, DWORD size, void* data)
    {
        const HRESULT result = o_GetDeviceState(device, size, data);
        if (FAILED(result) || !data)
            return result;
        const Kind kind = KindOf(device);
        if (kind == Kind::Mouse && (size == sizeof(DIMOUSESTATE) || size == sizeof(DIMOUSESTATE2)))
        {
            g_mouseSeen = true;
            if (Overlay::IsOpen())
            {
                const auto* state = static_cast<const DIMOUSESTATE*>(data);
                std::lock_guard<std::mutex> guard(g_lock);
                Move(state->lX, state->lY);
                g_mouse.wheel += state->lZ / static_cast<float>(WHEEL_DELTA);
                for (int i = 0; i < 3; ++i)
                    g_mouse.buttons[i] = (state->rgbButtons[i] & 0x80) != 0;
                std::memset(data, 0, size);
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
        return result;
    }

    HRESULT __stdcall h_GetDeviceData(IDirectInputDevice8A* device, DWORD objectSize, DIDEVICEOBJECTDATA* items,
                                      DWORD* count, DWORD flags)
    {
        const HRESULT result = o_GetDeviceData(device, objectSize, items, count, flags);
        if (FAILED(result) || !count)
            return result;
        const Kind kind = KindOf(device);
        if (kind == Kind::Mouse)
            g_mouseSeen = true;
        if ((kind != Kind::Mouse && kind != Kind::Keyboard) || !Taken())
            return result;
        const bool menu = Overlay::IsOpen();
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
