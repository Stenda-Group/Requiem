// Ce que Requiem sait du jeu en cours : sa build, son dossier.
#pragma once
#include <string>

namespace Jeu
{
    // Lit la chaîne de build dans l'image décompressée (« blood-build3-20060601-26089 »
    // pour la version Steam). Vide si introuvable.
    void Identifier();
    const std::string& Build();

    // Build sur laquelle les motifs de Requiem ont été relevés.
    constexpr const char* BUILD_STEAM = "blood-build3-20060601-26089";
    bool EstBuildConnue();

    // Glacier::g_lRunOutOfFocus : à 0 (défaut), le moteur se met en pause dès que sa fenêtre
    // perd le premier plan. À 1, il continue (son, entrées et rendu).
    bool ContinuerEnArrierePlan(bool oui);

    const std::wstring& Dossier();         // dossier du jeu
    const std::wstring& DossierRequiem();  // <jeu>\Requiem
}
