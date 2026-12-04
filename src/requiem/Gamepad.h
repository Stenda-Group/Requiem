// Controller: any XInput controller (Xbox and the like), played as keyboard and mouse.
//
// The PC version still carries an option for a game controller (UseGameController), but
// what it binds to the controller is only the two sticks: firing, using, picking up,
// sneaking and every menu stay on the keyboard and the mouse, and the option swaps the
// PC menus for the PS2 and Xbox ones, which do not work on PC (a "PRESS START BUTTON"
// screen that never reacts). Requiem therefore leaves it alone and translates the
// controller into the keyboard and mouse the PC version is built for: the left stick
// walks (and runs when pushed all the way), the right stick looks, the buttons press the
// game's default keys. Input.cpp adds those keys and moves to what DirectInput returns.
//
// Outside a mission the controller drives the menus instead (d-pad and left stick: arrow
// keys, A: Enter, B: Escape). While Requiem's own menu is open it moves its cursor.
#pragma once

namespace Gamepad
{
    void Install();

    // Called by the Flip hook at the start of every frame (game thread): reads the
    // controller once and works out the keys and the mouse movement of this frame.
    void Frame();

    // The DirectInput keys (DIK_*) the controller holds down now; nullptr when there is none.
    const bool* Keys();

    // Mouse movement in counts and wheel notches since the last call, and the buttons held.
    struct Mouse
    {
        long dx = 0, dy = 0;
        int wheel = 0;
        bool buttons[3]{};
    };
    Mouse TakeMouse();

    struct Status
    {
        bool available = false; // XInput could be loaded
        bool connected = false; // a controller is connected (or the test script runs)
        int slot = -1;          // its XInput user index
    };
    Status Get();

    // The Instinct button ([Gamepad] instinct) held now, in a mission: that button then
    // sends nothing else to the game.
    bool InstinctHeld();

    // The names a button can be given in requiem.ini ("a", "lb", "left"…), ended by nullptr.
    const char* const* ButtonNames();

    // The button layout, for the menu: pairs of (button, what it does), ended by nullptrs.
    const char* const* Layout();
}
