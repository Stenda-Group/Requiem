// Screenshots: F12, or a given frame (automated tests).
// BMP files in Requiem\screenshots\, the image as it goes to the screen
// (Requiem's overlay included when it is open).
#pragma once
#include <d3d9.h>

namespace Screenshot
{
    void Request();
    void AfterFrame(IDirect3DDevice9* device, IDirect3DSurface9* backBuffer, unsigned long long frame);
}
