// Requiem.dll entry point.
//
// Loaded by nvCPL.dll at the start of ZRenderWintelD3D::Init, before the
// Direct3D device is created. The work is done in RequiemStart, called by the
// loader once LoadLibrary has returned (outside the Windows loader lock, where
// installing hooks is risky).
#include "Campaign.h"
#include "Display.h"
#include "Game.h"
#include "Gamepad.h"
#include "Input.h"
#include "Textures.h"
#include "Missions.h"
#include "Profiles.h"
#include "Movement.h"
#include "Instinct.h"
#include "Muffle.h"
#include "Player.h"
#include "Items.h"
#include "Post.h"
#include "Actors.h"
#include "GameText.h"
#include "Arsenal.h"
#include "Awareness.h"
#include "Rating.h"
#include "Developer.h"
#include "FreeCam.h"
#include "Log.h"
#include "MainMenu.h"
#include "Mods.h"
#include "Render.h"
#include "Settings.h"
#include "UiScale.h"
#include "Update.h"
#include "Videos.h"

#include <windows.h>
#include <cstdint>

namespace
{
    // "module+offset" for an address inside a loaded module, or empty.
    bool Where(uintptr_t address, char* text, size_t size)
    {
        HMODULE module = nullptr;
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCSTR>(address), &module) || !module)
            return false;
        char path[MAX_PATH] = {};
        GetModuleFileNameA(module, path, MAX_PATH);
        const char* name = strrchr(path, '\\');
        sprintf_s(text, size, "%s+0x%X", name ? name + 1 : path,
                  static_cast<unsigned>(address - reinterpret_cast<uintptr_t>(module)));
        return true;
    }

    // Crashes are written to the log: the faulting address, then every value on the
    // stack that points into a module (return addresses, most of them). Only access
    // violations, and only the first three: the game may raise and handle others.
    LONG CALLBACK OnException(EXCEPTION_POINTERS* info)
    {
        static LONG reported = 0;
        const EXCEPTION_RECORD& record = *info->ExceptionRecord;
        if (record.ExceptionCode != EXCEPTION_ACCESS_VIOLATION || InterlockedIncrement(&reported) > 3)
            return EXCEPTION_CONTINUE_SEARCH;
        const CONTEXT& context = *info->ContextRecord;
        char where[MAX_PATH + 16] = "?";
        Where(context.Eip, where, sizeof(where));
        const ULONG_PTR kind = record.NumberParameters > 0 ? record.ExceptionInformation[0] : 0;
        Log::Write("Access violation at %08X (%s): %s %08X", context.Eip, where,
                   kind == 8 ? "executing" : kind == 1 ? "writing" : "reading",
                   static_cast<unsigned>(record.NumberParameters > 1 ? record.ExceptionInformation[1] : 0));
        Log::Write("  eax %08X ebx %08X ecx %08X edx %08X esi %08X edi %08X ebp %08X esp %08X", context.Eax,
                   context.Ebx, context.Ecx, context.Edx, context.Esi, context.Edi, context.Ebp, context.Esp);
        const auto* stack = reinterpret_cast<const uintptr_t*>(context.Esp);
        int shown = 0;
        for (int i = 0; i < 256 && shown < 16; ++i)
        {
            uintptr_t value = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), stack + i, &value, sizeof(value), nullptr))
                break;
            if (Where(value, where, sizeof(where)))
            {
                Log::Write("  [esp+%03X] %08X %s", i * 4, static_cast<unsigned>(value), where);
                ++shown;
            }
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
}

extern "C" __declspec(dllexport) void __cdecl RequiemStart()
{
    static bool started = false;
    if (started)
        return;
    started = true;

    CreateDirectoryW(Game::RequiemFolder().c_str(), nullptr);
    Log::Open(Game::RequiemFolder());
    Log::Write("Requiem %s", REQUIEM_VERSION);
    AddVectoredExceptionHandler(1, &OnException);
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
    Textures::Install();
    // Player reads g_pGameData in ZLevelList::Begin: before Missions hooks that function.
    Player::Install();
    Items::Install();
    Gamepad::Install();
    Missions::Install();
    Campaign::Install();
    Arsenal::Install();
    Profiles::Install();
    Movement::Install();
    Instinct::Install();
    Post::Install();
    Muffle::Install();
    Actors::Install();
    GameText::Install();
    Awareness::Install();
    Rating::Install();
    Developer::Install();
    FreeCam::Install();
    Videos::Install();
    MainMenu::Install();
    Mods::Load();
    Update::Install();
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(module);
    return TRUE;
}
