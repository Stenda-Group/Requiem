// Journal de Requiem : Requiem\requiem.log, réécrit à chaque lancement du jeu.
#pragma once
#include <string>

namespace Journal
{
    void Ouvrir(const std::wstring& dossier);
    void Ecrire(const char* format, ...);
}
