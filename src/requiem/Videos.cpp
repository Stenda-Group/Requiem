#include "Videos.h"
#include "Jeu.h"
#include "Journal.h"
#include "Reglages.h"

#include <MinHook.h>
#include <windows.h>
#include <cctype>
#include <string>

namespace
{
    using FnBinkOpen = void*(__stdcall*)(const char*, unsigned int);
    FnBinkOpen o_BinkOpen = nullptr;
    using FnBinkGoto = void(__stdcall*)(void*, unsigned int, int);
    FnBinkGoto o_BinkGoto = nullptr; // appelée telle quelle, pas détournée

    // Nom de la vidéo sans dossier ni extension, en minuscules : « Movies/Intro_bi.bik » → « intro_bi ».
    std::string NomCourt(const char* chemin)
    {
        std::string nom = chemin ? chemin : "";
        const size_t barre = nom.find_last_of("/\\");
        if (barre != std::string::npos)
            nom.erase(0, barre + 1);
        const size_t point = nom.find_last_of('.');
        if (point != std::string::npos)
            nom.erase(point);
        for (char& c : nom)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return nom;
    }

    bool APasser(const std::string& nom)
    {
        // Liste du réglage [Videos] passer, séparée par des virgules (« * » : toutes).
        const std::string& liste = Config::Lire().videosAPasser;
        size_t debut = 0;
        while (debut <= liste.size())
        {
            size_t fin = liste.find(',', debut);
            if (fin == std::string::npos)
                fin = liste.size();
            std::string element = liste.substr(debut, fin - debut);
            element.erase(0, element.find_first_not_of(" \t"));
            element.erase(element.find_last_not_of(" \t") + 1);
            for (char& c : element)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (element == "*" || (!element.empty() && element == nom))
                return true;
            debut = fin + 1;
        }
        return false;
    }

    void* __stdcall h_BinkOpen(const char* chemin, unsigned int drapeaux)
    {
        void* bink = o_BinkOpen(chemin, drapeaux);
        if (!bink)
        {
            Journal::Ecrire("Vidéo « %s » introuvable", chemin ? chemin : "?");
            return bink;
        }

        // Structure Bink : Width, Height, Frames, FrameNum (images numérotées depuis 1).
        auto* champs = static_cast<unsigned int*>(bink);
        const unsigned int images = champs[2];
        if (APasser(NomCourt(chemin)) && images > 1 && o_BinkGoto)
        {
            // Placée sur l'avant-dernière image : le jeu affiche une image, BinkNextFrame
            // atteint la dernière et ZWintelVideoBink::ShowNextFrame déclare la fin.
            // (Refuser l'ouverture fait planter l'exécutable Steam, qui ne teste pas le retour.)
            o_BinkGoto(bink, images - 1, 0);
            Journal::Ecrire("Vidéo « %s » sautée (%u images)", chemin, images);
        }
        else
            Journal::Ecrire("Vidéo « %s » ouverte (%u images)", chemin ? chemin : "?", images);
        return bink;
    }
}

bool Videos::Installer()
{
    // binkw32.dll est à côté de l'exécutable ; le jeu la chargera de là, on la charge d'avance.
    const std::wstring chemin = Jeu::Dossier() + L"\\binkw32.dll";
    HMODULE bink = LoadLibraryW(chemin.c_str());
    void* cible = bink ? reinterpret_cast<void*>(GetProcAddress(bink, "_BinkOpen@8")) : nullptr;
    if (!cible)
    {
        Journal::Ecrire("binkw32.dll ou _BinkOpen@8 introuvable : les vidéos ne sont pas suivies");
        return false;
    }
    o_BinkGoto = reinterpret_cast<FnBinkGoto>(GetProcAddress(bink, "_BinkGoto@12"));
    if (!o_BinkGoto)
        Journal::Ecrire("_BinkGoto@12 introuvable : aucune vidéo ne sera sautée");
    MH_STATUS s = MH_CreateHook(cible, reinterpret_cast<void*>(&h_BinkOpen), reinterpret_cast<void**>(&o_BinkOpen));
    if (s == MH_OK)
        s = MH_EnableHook(cible);
    Journal::Ecrire("Détour %-28s %s (%s)", "BinkOpen", s == MH_OK ? "posé" : "ÉCHEC", MH_StatusToString(s));
    return s == MH_OK;
}
