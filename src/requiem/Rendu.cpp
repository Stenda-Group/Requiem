#include "Rendu.h"
#include "Capture.h"
#include "Interface.h"
#include "Journal.h"
#include "Motifs.h"
#include "Reglages.h"

#include <MinHook.h>
#include <cstdint>
#include <cstdio>
#include <windows.h>

// Trois accroches, choisies exprès :
//
//  - Direct3DCreate9 et IDirect3D9::CreateDevice : détours MinHook. Ils servent une
//    fois, au démarrage, pour connaître le périphérique.
//
//  - IDirect3DDevice9::Reset : entrée de la table virtuelle remplacée (l'interface
//    doit rendre ses ressources avant un Reset et les refaire après).
//
//  - L'image : détour de ZRenderWintelD3D::Flip, la fonction DU JEU qui appelle
//    m_pSwapChain->Present. On ne s'accroche plus à Present lui-même, l'overlay de
//    Steam (GameOverlayRenderer) y est déjà (constaté le 03/12/2026) :
//      * un détour MinHook du code de SwapChain::Present était écrasé par le sien au
//        bout d'une image ;
//      * remplacer l'entrée de la table virtuelle faisait une récursion sans fin :
//        appelé depuis le Present de d3d9, l'overlay rappelle Present PAR LA TABLE,
//        retombe sur Requiem, qui le renvoie dans d3d9… (pile pleine, 6 442 tours).
//    Flip est en amont de tout cela : Requiem dessine, puis le jeu présente, et
//    l'overlay de Steam fait son travail ensuite comme s'il était seul.

namespace
{
    Rendu::Etat g_etat;

    // Indices dans les tables virtuelles (ordre des déclarations de d3d9.h).
    constexpr int VT_D3D9_CREATEDEVICE = 16;
    constexpr int VT_DEVICE_RESET = 16;

    using FnDirect3DCreate9 = IDirect3D9*(WINAPI*)(UINT);
    using FnCreateDevice = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD,
                                                        D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
    using FnReset = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);

    FnDirect3DCreate9 o_Direct3DCreate9 = nullptr;
    FnCreateDevice o_CreateDevice = nullptr;
    FnReset o_Reset = nullptr;

    // ZRenderWintelD3D::Flip (__thiscall, sans argument) et le décalage de m_pSwapChain
    // dans l'objet, lus dans le motif.
    using FnFlip = void(__fastcall*)(void* moteur, void* edx);
    FnFlip o_Flip = nullptr;
    uint32_t g_decalageChaine = 0;

    LARGE_INTEGER g_frequence{};
    LARGE_INTEGER g_derniereImage{};

    void* Virtuelle(void* objet, int indice)
    {
        return (*reinterpret_cast<void***>(objet))[indice];
    }

    bool Detourner(void* cible, void* detour, void** original, const char* nom)
    {
        if (*original)
            return true; // déjà en place (même code pour toutes les instances)
        MH_STATUS s = MH_CreateHook(cible, detour, original);
        if (s == MH_OK)
            s = MH_EnableHook(cible);
        Journal::Ecrire("Détour %-34s %s (%s)", nom, s == MH_OK ? "posé" : "ÉCHEC", MH_StatusToString(s));
        return s == MH_OK;
    }

    // Remplace l'entrée « indice » de la table virtuelle de l'objet. Rend l'ancienne valeur
    // dans « original », ou rien si l'entrée pointe déjà sur notre fonction.
    bool RemplacerDansTable(void* objet, int indice, void* detour, void** original, const char* nom)
    {
        void** entree = *reinterpret_cast<void***>(objet) + indice;
        if (*entree == detour)
            return true;
        DWORD protection = 0;
        if (!VirtualProtect(entree, sizeof(void*), PAGE_READWRITE, &protection))
        {
            Journal::Ecrire("Table %-35s ÉCHEC (VirtualProtect, erreur %lu)", nom, GetLastError());
            return false;
        }
        *original = *entree;
        *entree = detour;
        VirtualProtect(entree, sizeof(void*), protection, &protection);
        Journal::Ecrire("Table %-35s remplacée (table %p)", nom, *reinterpret_cast<void***>(objet));
        return true;
    }

    void JournaliserParametres(const char* quand, const D3DPRESENT_PARAMETERS& p)
    {
        Journal::Ecrire("%s : %ux%u, %s, %u Hz, format %d, anticrénelage %d (qualité %lu), intervalle 0x%X",
                        quand, p.BackBufferWidth, p.BackBufferHeight, p.Windowed ? "fenêtré" : "plein écran",
                        p.FullScreen_RefreshRateInHz, p.BackBufferFormat, p.MultiSampleType, p.MultiSampleQuality,
                        p.PresentationInterval);
    }

    void CompterImage()
    {
        LARGE_INTEGER maintenant;
        QueryPerformanceCounter(&maintenant);
        if (g_derniereImage.QuadPart)
        {
            const double ms = 1000.0 * double(maintenant.QuadPart - g_derniereImage.QuadPart) / double(g_frequence.QuadPart);
            // Moyenne glissante : un chiffre lisible plutôt qu'un chiffre qui tremble.
            g_etat.msParImage = g_etat.msParImage == 0.0 ? ms : g_etat.msParImage * 0.95 + ms * 0.05;
            g_etat.fps = g_etat.msParImage > 0.0 ? 1000.0 / g_etat.msParImage : 0.0;
        }
        g_derniereImage = maintenant;
        ++g_etat.images;

        // Pouls dans le journal : première image, puis toutes les trente secondes.
        static LARGE_INTEGER dernierPouls{};
        if (g_etat.images == 1 ||
            double(maintenant.QuadPart - dernierPouls.QuadPart) / double(g_frequence.QuadPart) >= 30.0)
        {
            dernierPouls = maintenant;
            Journal::Ecrire("Image %llu : %.0f i/s, premier plan %s", g_etat.images, g_etat.fps,
                            GetForegroundWindow() == g_etat.fenetre ? "oui" : "non");
        }
    }

    // Tout ce que Requiem fait à chaque image, juste avant qu'elle parte à l'écran.
    void AvantPresent(IDirect3DDevice9* peripherique, IDirect3DSurface9* tampon)
    {
        CompterImage();
        Interface::Dessiner(peripherique);
        Capture::ApresImage(peripherique, tampon, g_etat.images);
    }

    // Requiem dessine dans le tampon de la swap chain du jeu, juste avant qu'il la présente.
    void __fastcall h_Flip(void* moteur, void* edx)
    {
        auto* chaine = *reinterpret_cast<IDirect3DSwapChain9**>(static_cast<uint8_t*>(moteur) + g_decalageChaine);
        if (chaine && g_etat.peripherique)
        {
            IDirect3DSurface9* tampon = nullptr;
            chaine->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &tampon);
            AvantPresent(g_etat.peripherique, tampon);
            if (tampon)
                tampon->Release();
        }
        o_Flip(moteur, edx);
    }

    HRESULT STDMETHODCALLTYPE h_Reset(IDirect3DDevice9* peripherique, D3DPRESENT_PARAMETERS* parametres)
    {
        Interface::AvantReset();
        if (parametres)
            JournaliserParametres("Reset demandé", *parametres);
        const HRESULT hr = o_Reset(peripherique, parametres);
        if (SUCCEEDED(hr) && parametres)
            g_etat.parametres = *parametres;
        else
            Journal::Ecrire("Reset : échec 0x%08lX", hr);
        Interface::ApresReset();
        return hr;
    }

    void AccrocherPeripherique(IDirect3DDevice9* peripherique)
    {
        RemplacerDansTable(peripherique, VT_DEVICE_RESET, reinterpret_cast<void*>(&h_Reset),
                           reinterpret_cast<void**>(&o_Reset), "Device::Reset");
    }

    HRESULT STDMETHODCALLTYPE h_CreateDevice(IDirect3D9* d3d, UINT adaptateur, D3DDEVTYPE type, HWND fenetre,
                                             DWORD comportement, D3DPRESENT_PARAMETERS* parametres,
                                             IDirect3DDevice9** resultat)
    {
        D3DADAPTER_IDENTIFIER9 identite{};
        if (SUCCEEDED(d3d->GetAdapterIdentifier(adaptateur, 0, &identite)))
            g_etat.carte = identite.Description;
        Journal::Ecrire("CreateDevice : adaptateur %u (%s), fenêtre %p, comportement 0x%lX", adaptateur,
                        g_etat.carte.c_str(), fenetre, comportement);
        if (parametres)
            JournaliserParametres("Paramètres demandés", *parametres);

        const HRESULT hr = o_CreateDevice(d3d, adaptateur, type, fenetre, comportement, parametres, resultat);
        if (FAILED(hr) || !resultat || !*resultat)
        {
            Journal::Ecrire("CreateDevice : échec 0x%08lX", hr);
            return hr;
        }

        g_etat.peripherique = *resultat;
        g_etat.fenetre = fenetre ? fenetre : (parametres ? parametres->hDeviceWindow : nullptr);
        if (parametres)
            g_etat.parametres = *parametres;
        AccrocherPeripherique(*resultat);
        return hr;
    }

    IDirect3D9* WINAPI h_Direct3DCreate9(UINT version)
    {
        IDirect3D9* d3d = o_Direct3DCreate9(version);
        Journal::Ecrire("Direct3DCreate9(0x%X) -> %p", version, d3d);
        if (d3d)
            Detourner(Virtuelle(d3d, VT_D3D9_CREATEDEVICE), reinterpret_cast<void*>(&h_CreateDevice),
                      reinterpret_cast<void**>(&o_CreateDevice), "IDirect3D9::CreateDevice");
        return d3d;
    }
}

bool Rendu::Installer()
{
    QueryPerformanceFrequency(&g_frequence);

    if (MH_Initialize() != MH_OK)
    {
        Journal::Ecrire("MinHook : initialisation impossible");
        return false;
    }
    HMODULE d3d9 = LoadLibraryW(L"d3d9.dll");
    void* cible = d3d9 ? reinterpret_cast<void*>(GetProcAddress(d3d9, "Direct3DCreate9")) : nullptr;
    if (!cible)
    {
        Journal::Ecrire("d3d9.dll ou Direct3DCreate9 introuvable");
        return false;
    }
    if (!Detourner(cible, reinterpret_cast<void*>(&h_Direct3DCreate9), reinterpret_cast<void**>(&o_Direct3DCreate9),
                   "Direct3DCreate9"))
        return false;

    // ZRenderWintelD3D::Flip : « m_pSwapChain->Present(0, 0, 0, 0, 0) » suivi du test de
    // D3DERR_DEVICELOST. 0x48BC70 dans la build Steam, 0x48BE70 dans celle de ReHitman.
    const uint8_t* flip = Motifs::Chercher(Motifs::ImageDuJeu(),
        "A1 ?? ?? ?? ?? 56 8B F1 8B 48 0C E8 ?? ?? ?? ?? 8B 86 ?? ?? ?? ?? 85 C0 74 ?? 8B 08 "
        "6A 00 6A 00 6A 00 6A 00 6A 00 50 FF 51 0C 3D 68 08 76 88", "ZRenderWintelD3D::Flip");
    if (!flip)
        return false;
    g_decalageChaine = *reinterpret_cast<const uint32_t*>(flip + 18);
    Journal::Ecrire("ZRenderWintelD3D::Flip trouvé à %p (m_pSwapChain à +0x%X)", flip, g_decalageChaine);
    return Detourner(const_cast<uint8_t*>(flip), reinterpret_cast<void*>(&h_Flip), reinterpret_cast<void**>(&o_Flip),
                     "ZRenderWintelD3D::Flip");
}

const Rendu::Etat& Rendu::Lire()
{
    return g_etat;
}
