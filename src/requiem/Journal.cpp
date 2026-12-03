#include "Journal.h"

#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace
{
    FILE* g_fichier = nullptr;
    std::mutex g_verrou;
}

void Journal::Ouvrir(const std::wstring& dossier)
{
    std::lock_guard verrou(g_verrou);
    if (g_fichier)
        return;
    const std::wstring chemin = dossier + L"\\requiem.log";
    g_fichier = _wfsopen(chemin.c_str(), L"w", _SH_DENYWR);
}

void Journal::Ecrire(const char* format, ...)
{
    char texte[2048];
    va_list args;
    va_start(args, format);
    vsnprintf(texte, sizeof(texte), format, args);
    va_end(args);

    SYSTEMTIME t;
    GetLocalTime(&t);

    std::lock_guard verrou(g_verrou);
    if (!g_fichier)
        return;
    fprintf(g_fichier, "%02d:%02d:%02d.%03d  %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, texte);
    fflush(g_fichier); // un plantage du jeu ne doit pas emporter les dernières lignes
}
