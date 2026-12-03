#include "Jeu.h"
#include "Journal.h"
#include "Motifs.h"

#include <windows.h>
#include <cstring>

namespace
{
    std::string g_build;
    std::wstring g_dossier;
    std::wstring g_dossierRequiem;

    void CalculerDossiers()
    {
        if (!g_dossier.empty())
            return;
        wchar_t chemin[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, chemin, MAX_PATH);
        g_dossier = chemin;
        g_dossier.resize(g_dossier.find_last_of(L'\\'));
        g_dossierRequiem = g_dossier + L"\\Requiem";
    }
}

void Jeu::Identifier()
{
    static constexpr char prefixe[] = "blood-build";
    const auto zone = Motifs::ImageDuJeu();
    const auto* trouve = Motifs::ChercherOctets(
        zone, { reinterpret_cast<const uint8_t*>(prefixe), sizeof(prefixe) - 1 });
    if (!trouve)
    {
        Journal::Ecrire("Build du jeu : chaîne introuvable (exécutable inconnu ?)");
        return;
    }
    const char* texte = reinterpret_cast<const char*>(trouve);
    const size_t reste = zone.taille - (trouve - zone.debut);
    g_build.assign(texte, strnlen(texte, reste < 64 ? reste : 64));
    Journal::Ecrire("Build du jeu : %s%s", g_build.c_str(),
                    EstBuildConnue() ? "" : " (inconnue de Requiem : les motifs peuvent échouer)");
}

bool Jeu::ContinuerEnArrierePlan(bool oui)
{
    // ZSysInterfaceWintel::MainWindowProc lit la variable à WM_ACTIVATE puis à WM_KILLFOCUS,
    // juste avant de remettre m_lIsActive (+0xB1C) à 0 :
    //   mov eax, [g_lRunOutOfFocus] / test eax, eax / jnz … / mov eax, [g_pSysInterface] /
    //   mov dword [eax+0xB1C], 0
    // Steam 26089 : 0x8ED930 (ReHitman, build 26123 : 0x8EE930).
    static uint32_t* variable = nullptr;
    if (!variable)
    {
        const auto zone = Motifs::ImageDuJeu();
        const uint8_t* activation = Motifs::Chercher(
            zone, "A1 ?? ?? ?? ?? 85 C0 0F 85 ?? ?? ?? ?? A1 ?? ?? ?? ?? C7 80 1C 0B 00 00 00 00 00 00",
            "g_lRunOutOfFocus (WM_ACTIVATE)");
        const uint8_t* perte = Motifs::Chercher(
            zone, "A1 ?? ?? ?? ?? 85 C0 75 ?? A1 ?? ?? ?? ?? C7 80 1C 0B 00 00 00 00 00 00",
            "g_lRunOutOfFocus (WM_KILLFOCUS)");
        if (!activation || !perte)
            return false;
        auto* a = *reinterpret_cast<uint32_t* const*>(activation + 1);
        auto* b = *reinterpret_cast<uint32_t* const*>(perte + 1);
        if (a != b)
        {
            Journal::Ecrire("g_lRunOutOfFocus : les deux motifs ne désignent pas la même variable (%p, %p)", a, b);
            return false;
        }
        variable = a;
        Journal::Ecrire("g_lRunOutOfFocus trouvé à %p", variable);
    }
    *variable = oui ? 1 : 0;
    Journal::Ecrire("Arrière-plan : le jeu %s", oui ? "continue sans le premier plan" : "se met en pause sans le premier plan");
    return true;
}

const std::string& Jeu::Build()
{
    return g_build;
}

bool Jeu::EstBuildConnue()
{
    return g_build == BUILD_STEAM;
}

const std::wstring& Jeu::Dossier()
{
    CalculerDossiers();
    return g_dossier;
}

const std::wstring& Jeu::DossierRequiem()
{
    CalculerDossiers();
    return g_dossierRequiem;
}
