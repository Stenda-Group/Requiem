// Chargeur de Requiem.
//
// Au démarrage du moteur de rendu, Hitman: Blood Money appelle
// LoadLibraryA("NVCPL.dll") puis NvCplGetDataInt pour savoir s'il tourne sur
// plusieurs cartes NVIDIA en SLI (ZRenderWintelD3D::HandleOverrideSLIOption
// chez ReHitman), puis relâche la DLL. Posée à côté de l'exécutable, celle-ci
// est donc chargée sans aucun injecteur.
//
// Elle ne fait que deux choses :
//   - s'épingler en mémoire (le jeu la relâche aussitôt après la sonde) ;
//   - charger Requiem\Requiem.dll, hors du verrou du chargeur de Windows, c'est-à-dire
//     au premier appel de NvCplGetDataInt et non dans DllMain.
//
// La sonde reçoit « échec » : le jeu se comporte comme sans pilote NVIDIA
// ancien, ce qui est le cas de toute machine actuelle (nvCPL.dll n'existe
// plus depuis des années).
#include <windows.h>
#include <cwchar>

namespace
{
    HMODULE g_moi = nullptr;
    bool g_charge = false;

    void ChargerRequiem()
    {
        if (g_charge)
            return;
        g_charge = true;

        // Reste en mémoire jusqu'à la fin du processus, malgré le FreeLibrary du jeu.
        HMODULE epingle = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&ChargerRequiem), &epingle);

        wchar_t chemin[MAX_PATH] = {};
        GetModuleFileNameW(g_moi, chemin, MAX_PATH);
        wchar_t* barre = wcsrchr(chemin, L'\\');
        if (!barre)
            return;
        wcscpy_s(barre + 1, MAX_PATH - (barre + 1 - chemin), L"Requiem\\Requiem.dll");

        // LOAD_WITH_ALTERED_SEARCH_PATH : les dépendances se cherchent d'abord dans Requiem\.
        HMODULE requiem = LoadLibraryExW(chemin, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!requiem)
        {
            wchar_t message[MAX_PATH + 128];
            swprintf_s(message, L"Requiem n'a pas pu être chargé :\n%s\n\nErreur Windows %lu.", chemin, GetLastError());
            MessageBoxW(nullptr, message, L"Requiem", MB_ICONWARNING | MB_OK);
            return;
        }
        using FnDemarrer = void(__cdecl*)();
        if (auto demarrer = reinterpret_cast<FnDemarrer>(GetProcAddress(requiem, "RequiemDemarrer")))
            demarrer();
    }
}

extern "C" int __cdecl NvCplGetDataInt(int, int* valeur)
{
    ChargerRequiem();
    if (valeur)
        *valeur = 0;
    return 0; // échec : pas de SLI, le jeu garde son comportement normal
}

BOOL APIENTRY DllMain(HMODULE module, DWORD raison, LPVOID)
{
    if (raison == DLL_PROCESS_ATTACH)
    {
        g_moi = module;
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}
