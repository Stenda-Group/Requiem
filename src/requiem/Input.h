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

    // Photo mode: the mouse moves Requiem's cursor over its panel, the menu closed (the game
    // still receives nothing).
    void SetPhotoCursor(bool on);

    // The mouse's own buttons (0 left, 1 right, 2 middle, 3 and 4 the side buttons) as
    // DirectInput last gave them: Windows does not see them while the game holds the mouse.
    bool MouseButton(int index);

    // A key of the settings (Windows virtual-key code) held now: the mouse's buttons through
    // DirectInput (VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2), the
    // keyboard through Windows, only while the game's window is in front.
    bool Held(int vk);

    // No clip: the game no longer sees the keys that move 47 (W A S D, Z Q of an AZERTY
    // keyboard, the arrows, Shift, Space, Ctrl), so he stands still instead of running in the
    // air; Requiem reads them through Windows. Every other key still reaches the game.
    void MuteMovement(bool on);

    // A keyboard key (Windows virtual-key code) the game no longer sees while a mod keeps it;
    // Held still reads it. false for a key without a scan code (the mouse's buttons).
    bool Reserve(int vk, bool on);
}
