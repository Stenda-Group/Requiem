// Interface en jeu de Requiem (Dear ImGui), ouverte par F9.
//
// Le jeu lit souris et clavier par DirectInput, la souris en mode exclusif :
// pour l'instant l'interface se pilote au clavier (flèches, Entrée, Espace),
// la souris viendra avec l'accroche de DirectInput.
#pragma once
#include <d3d9.h>

namespace Interface
{
    void Dessiner(IDirect3DDevice9* peripherique);
    void AvantReset();
    void ApresReset();
    bool EstOuverte();
}
