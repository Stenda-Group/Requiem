// The game's mouse and keyboard, read through DirectInput 8 (the mouse in exclusive mode,
// so Windows sees neither its moves nor its clicks).
//
// Requiem hooks IDirectInputDevice8::GetDeviceState and GetDeviceData, shared by every
// device of dinput8.dll. While the menu is open, the mouse moves Requiem's own cursor
// and the game receives nothing (neither mouse nor keyboard): Hitman stays still behind
// the menu. The free camera takes the game's input the same way.
#pragma once

namespace Input
{
    bool Install();

    // True once the game's mouse has been seen through the hooks.
    bool MouseSeen();

    // Requiem's cursor, in pixels of the back buffer, while the menu is open.
    struct Mouse
    {
        float x = 0.f, y = 0.f;
        bool buttons[3]{};
        float wheel = 0.f; // notches since the last call, consumed by TakeMouse
    };
    Mouse TakeMouse();

    // Puts the cursor at (x, y): called when the menu opens.
    void PlaceMouse(float x, float y);

    // While the free camera flies, the game receives nothing either, and the mouse's
    // movements are kept for the camera instead (counts, and wheel notches).
    void SetLook(bool on);
    void TakeLook(float& dx, float& dy, float& wheel);
}
