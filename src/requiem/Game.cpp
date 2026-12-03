#include "Game.h"
#include "Log.h"
#include "Pattern.h"

#include <windows.h>
#include <cstring>

namespace
{
    std::string g_build;
    std::wstring g_folder;
    std::wstring g_requiemFolder;

    void ComputeFolders()
    {
        if (!g_folder.empty())
            return;
        wchar_t path[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        g_folder = path;
        g_folder.resize(g_folder.find_last_of(L'\\'));
        g_requiemFolder = g_folder + L"\\Requiem";
    }
}

void Game::Identify()
{
    static constexpr char prefix[] = "blood-build";
    const auto region = Pattern::GameImage();
    const auto* found = Pattern::FindBytes(
        region, { reinterpret_cast<const uint8_t*>(prefix), sizeof(prefix) - 1 });
    if (!found)
    {
        Log::Write("Game build: string not found (unknown executable?)");
        return;
    }
    const char* text = reinterpret_cast<const char*>(found);
    const size_t left = region.size - (found - region.start);
    g_build.assign(text, strnlen(text, left < 64 ? left : 64));
    Log::Write("Game build: %s%s", g_build.c_str(),
               IsKnownBuild() ? "" : " (unknown to Requiem: patterns may fail)");
}

bool Game::RunInBackground(bool enabled)
{
    // ZSysInterfaceWintel::MainWindowProc reads the variable on WM_ACTIVATE and on WM_KILLFOCUS,
    // right before setting m_lIsActive (+0xB1C) back to 0:
    //   mov eax, [g_lRunOutOfFocus] / test eax, eax / jnz … / mov eax, [g_pSysInterface] /
    //   mov dword [eax+0xB1C], 0
    // Steam 26089: 0x8ED930 (ReHitman, build 26123: 0x8EE930).
    static uint32_t* variable = nullptr;
    if (!variable)
    {
        const auto region = Pattern::GameImage();
        const uint8_t* activation = Pattern::Find(
            region, "A1 ?? ?? ?? ?? 85 C0 0F 85 ?? ?? ?? ?? A1 ?? ?? ?? ?? C7 80 1C 0B 00 00 00 00 00 00",
            "g_lRunOutOfFocus (WM_ACTIVATE)");
        const uint8_t* focusLost = Pattern::Find(
            region, "A1 ?? ?? ?? ?? 85 C0 75 ?? A1 ?? ?? ?? ?? C7 80 1C 0B 00 00 00 00 00 00",
            "g_lRunOutOfFocus (WM_KILLFOCUS)");
        if (!activation || !focusLost)
            return false;
        auto* a = *reinterpret_cast<uint32_t* const*>(activation + 1);
        auto* b = *reinterpret_cast<uint32_t* const*>(focusLost + 1);
        if (a != b)
        {
            Log::Write("g_lRunOutOfFocus: the two patterns point to different variables (%p, %p)", a, b);
            return false;
        }
        variable = a;
        Log::Write("g_lRunOutOfFocus found at %p", variable);
    }
    *variable = enabled ? 1 : 0;
    Log::Write("Background: the game %s", enabled ? "keeps running without focus" : "pauses without focus");
    return true;
}

const std::string& Game::Build()
{
    return g_build;
}

bool Game::IsKnownBuild()
{
    return g_build == STEAM_BUILD;
}

const std::wstring& Game::Folder()
{
    ComputeFolders();
    return g_folder;
}

const std::wstring& Game::RequiemFolder()
{
    ComputeFolders();
    return g_requiemFolder;
}
