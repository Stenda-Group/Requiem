// Requiem loader.
//
// When its renderer starts, Hitman: Blood Money calls LoadLibraryA("NVCPL.dll")
// then NvCplGetDataInt to find out whether it runs on several NVIDIA cards in
// SLI (ZRenderWintelD3D::HandleOverrideSLIOption in ReHitman), then frees the
// DLL. Placed next to the executable, this DLL is therefore loaded without any
// injector.
//
// It does only two things:
//   - pin itself in memory (the game frees it right after the probe);
//   - load Requiem\Requiem.dll outside the Windows loader lock, that is on the
//     first call to NvCplGetDataInt rather than in DllMain.
//
// The probe is answered with "failure": the game behaves as it does without an
// old NVIDIA driver, which is the case of every current machine (nvCPL.dll has
// not shipped for years).
#include <windows.h>
#include <cwchar>

namespace
{
    HMODULE g_self = nullptr;
    bool g_loaded = false;

    void LoadRequiem()
    {
        if (g_loaded)
            return;
        g_loaded = true;

        // Stay in memory until the process ends, despite the game's FreeLibrary.
        HMODULE pinned = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&LoadRequiem), &pinned);

        wchar_t path[MAX_PATH] = {};
        GetModuleFileNameW(g_self, path, MAX_PATH);
        wchar_t* slash = wcsrchr(path, L'\\');
        if (!slash)
            return;
        wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - path), L"Requiem\\Requiem.dll");

        // LOAD_WITH_ALTERED_SEARCH_PATH: dependencies are looked up in Requiem\ first.
        HMODULE requiem = LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!requiem)
        {
            wchar_t message[MAX_PATH + 128];
            swprintf_s(message, L"Requiem could not be loaded:\n%s\n\nWindows error %lu.", path, GetLastError());
            MessageBoxW(nullptr, message, L"Requiem", MB_ICONWARNING | MB_OK);
            return;
        }
        using FnStart = void(__cdecl*)();
        if (auto start = reinterpret_cast<FnStart>(GetProcAddress(requiem, "RequiemStart")))
            start();
    }
}

extern "C" int __cdecl NvCplGetDataInt(int, int* value)
{
    LoadRequiem();
    if (value)
        *value = 0;
    return 0; // failure: no SLI, the game keeps its normal behaviour
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_self = module;
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}
