// Screenshots: F12, or a given frame (automated tests).
// BMP files in Requiem\screenshots\, the image as it goes to the screen
// (Requiem's overlay included when it is open).
#pragma once
#include <d3d9.h>
#include <string>

namespace Screenshot
{
    void Request();
    // Photo mode's picture: a PNG in Requiem\photos (the frame being drawn).
    void RequestPhoto();
    std::wstring PhotoFolder();
    // The last photo written ("" if none yet), for the panel.
    std::wstring LastPhoto();
    void AfterFrame(IDirect3DDevice9* device, IDirect3DSurface9* backBuffer, unsigned long long frame);
}
