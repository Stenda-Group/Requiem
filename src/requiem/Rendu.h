// Accroche de Direct3D 9.
//
// Le jeu crée son périphérique dans ZRenderWintelD3D::Init, juste après la
// sonde SLI qui a chargé Requiem : il suffit donc de détourner
// Direct3DCreate9, puis IDirect3D9::CreateDevice, puis les fonctions du
// périphérique. Rien de tout cela ne dépend de la build du jeu.
//
// Le jeu présente ses images par IDirect3DSwapChain9::Present, dans
// ZRenderWintelD3D::Flip : l'interface est dessinée dans un détour de Flip,
// pas de Present, où l'overlay de Steam est déjà accroché (voir Rendu.cpp).
#pragma once
#include <d3d9.h>
#include <string>

namespace Rendu
{
    struct Etat
    {
        IDirect3DDevice9* peripherique = nullptr;
        HWND fenetre = nullptr;
        std::string carte;              // nom de la carte graphique
        D3DPRESENT_PARAMETERS parametres{};
        unsigned long long images = 0;  // images présentées depuis le lancement
        double fps = 0.0;
        double msParImage = 0.0;
    };

    bool Installer();
    const Etat& Lire();
}
