#include "Reglages.h"
#include "Journal.h"

#include <windows.h>
#include <string>

namespace
{
    Reglages g_reglages;
    std::wstring g_chemin;

    int LireEntier(const wchar_t* section, const wchar_t* cle, int defaut)
    {
        return static_cast<int>(GetPrivateProfileIntW(section, cle, defaut, g_chemin.c_str()));
    }

    float LireReel(const wchar_t* section, const wchar_t* cle, float defaut)
    {
        wchar_t texte[64] = {};
        GetPrivateProfileStringW(section, cle, L"", texte, 64, g_chemin.c_str());
        if (!texte[0])
            return defaut;
        return static_cast<float>(_wtof(texte));
    }

    std::string LireTexte(const wchar_t* section, const wchar_t* cle, const std::string& defaut)
    {
        wchar_t texte[512] = {};
        GetPrivateProfileStringW(section, cle, L"\x01", texte, 512, g_chemin.c_str());
        if (texte[0] == L'\x01')
            return defaut;
        char utf8[1024] = {};
        WideCharToMultiByte(CP_UTF8, 0, texte, -1, utf8, sizeof(utf8), nullptr, nullptr);
        return utf8;
    }

    std::wstring Large(const std::string& texte)
    {
        wchar_t large[512] = {};
        MultiByteToWideChar(CP_UTF8, 0, texte.c_str(), -1, large, 512);
        return large;
    }

    void EcrireValeur(const wchar_t* section, const wchar_t* cle, const std::wstring& valeur)
    {
        WritePrivateProfileStringW(section, cle, valeur.c_str(), g_chemin.c_str());
    }
}

void Config::Charger(const std::wstring& dossier)
{
    g_chemin = dossier + L"\\requiem.ini";
    const bool existe = GetFileAttributesW(g_chemin.c_str()) != INVALID_FILE_ATTRIBUTES;

    Reglages& r = g_reglages;
    r.arrierePlan = LireEntier(L"Jeu", L"arriere_plan", r.arrierePlan) != 0;
    r.videosAPasser = LireTexte(L"Videos", L"passer", r.videosAPasser);
    r.toucheInterface = LireEntier(L"Interface", L"touche", r.toucheInterface);
    r.afficherFps = LireEntier(L"Interface", L"afficher_fps", r.afficherFps) != 0;
    r.echelleInterface = LireReel(L"Interface", L"echelle", r.echelleInterface);
    r.interfaceOuverte = LireEntier(L"Interface", L"ouverte", r.interfaceOuverte) != 0;
    r.toucheCapture = LireEntier(L"Capture", L"touche", r.toucheCapture);
    r.captureAutoImage = LireEntier(L"Capture", L"image_auto", r.captureAutoImage);

    if (!existe)
        Enregistrer();
    Journal::Ecrire("Réglages lus (%s)", existe ? "requiem.ini" : "valeurs par défaut, requiem.ini créé");
}

Reglages& Config::Lire()
{
    return g_reglages;
}

void Config::Enregistrer()
{
    const Reglages& r = g_reglages;
    EcrireValeur(L"Jeu", L"arriere_plan", r.arrierePlan ? L"1" : L"0");
    EcrireValeur(L"Videos", L"passer", Large(r.videosAPasser));
    EcrireValeur(L"Interface", L"touche", std::to_wstring(r.toucheInterface));
    EcrireValeur(L"Interface", L"afficher_fps", r.afficherFps ? L"1" : L"0");
    wchar_t echelle[32];
    swprintf_s(echelle, L"%.2f", r.echelleInterface);
    EcrireValeur(L"Interface", L"echelle", echelle);
    EcrireValeur(L"Capture", L"touche", std::to_wstring(r.toucheCapture));
    EcrireValeur(L"Capture", L"image_auto", std::to_wstring(r.captureAutoImage));
}
