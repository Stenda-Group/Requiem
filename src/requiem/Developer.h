// What the engine's own debug menu offered its developers, where the release build still has
// it. The menus themselves (ZRenderDebugMenu, drawn by ZDrawDebugText) are not in the PC
// release; some of what they switched still is:
//
//  - wireframe: ZRenderX86's m_lDrawConForbidRender, which every camera entry still reads at
//    each frame (ZRenderEntryCameraD3D). Both bits set make the fill mode wireframe. Each bit
//    alone was "textures only" and "lighting only" in the menu; in this build neither changes
//    the picture, so they are not offered. Requiem writes it into every render window of
//    g_pSysInterface.
#pragma once

namespace Developer
{
    bool Install();

    // Once per frame on the game's thread.
    void Frame();

    void SetWireframe(bool on); // never saved: off at every start
    bool Wireframe();
    bool WireframeAvailable();
}
