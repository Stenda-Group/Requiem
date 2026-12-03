// Point d'entrée de Requiem.dll.
//
// Chargée par nvCPL.dll au début de ZRenderWintelD3D::Init, avant la création
// du périphérique Direct3D. Le travail se fait dans RequiemDemarrer, appelée
// par le chargeur une fois LoadLibrary revenu (hors du verrou du chargeur de
// Windows, où poser des détours est risqué).
#include "Jeu.h"
#include "Journal.h"
#include "Reglages.h"
#include "Rendu.h"
#include "Videos.h"

#include <windows.h>

extern "C" __declspec(dllexport) void __cdecl RequiemDemarrer()
{
    static bool demarre = false;
    if (demarre)
        return;
    demarre = true;

    CreateDirectoryW(Jeu::DossierRequiem().c_str(), nullptr);
    Journal::Ouvrir(Jeu::DossierRequiem());
    Journal::Ecrire("Requiem %s", REQUIEM_VERSION);
    Config::Charger(Jeu::DossierRequiem());
    Jeu::Identifier();
    if (Config::Lire().arrierePlan)
        Jeu::ContinuerEnArrierePlan(true);
    if (!Rendu::Installer())
    {
        Journal::Ecrire("Accroche de Direct3D 9 impossible : Requiem reste inactif");
        return;
    }
    Videos::Installer();
}

BOOL APIENTRY DllMain(HMODULE module, DWORD raison, LPVOID)
{
    if (raison == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(module);
    return TRUE;
}
