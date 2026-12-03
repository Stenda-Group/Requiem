// Requiem.dll entry point.
//
// Loaded by nvCPL.dll at the start of ZRenderWintelD3D::Init, before the
// Direct3D device is created. The work is done in RequiemStart, called by the
// loader once LoadLibrary has returned (outside the Windows loader lock, where
// installing hooks is risky).
#include "Display.h"
#include "Game.h"
#include "Input.h"
#include "Log.h"
#include "Render.h"
#include "Settings.h"
#include "UiScale.h"
#include "Videos.h"

#include <windows.h>

extern "C" __declspec(dllexport) void __cdecl RequiemStart()
{
    static bool started = false;
    if (started)
        return;
    started = true;

    CreateDirectoryW(Game::RequiemFolder().c_str(), nullptr);
    Log::Open(Game::RequiemFolder());
    Log::Write("Requiem %s", REQUIEM_VERSION);
    Config::Load(Game::RequiemFolder());
    Game::Identify();
    if (Config::Get().runInBackground)
        Game::RunInBackground(true);
    if (!Render::Install())
    {
        Log::Write("Could not hook Direct3D 9: Requiem stays inactive");
        return;
    }
    Display::Install();
    UiScale::Install();
    Input::Install();
    Videos::Install();
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(module);
    return TRUE;
}
