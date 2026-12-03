#include "Capture.h"
#include "Jeu.h"
#include "Journal.h"
#include "Reglages.h"

#include <windows.h>
#include <cstdio>
#include <string>
#include <vector>

namespace
{
    bool g_demandee = false;
    bool g_autoFaite = false;

    std::wstring NomDeFichier()
    {
        const std::wstring dossier = Jeu::DossierRequiem() + L"\\captures";
        CreateDirectoryW(dossier.c_str(), nullptr);
        SYSTEMTIME t;
        GetLocalTime(&t);
        wchar_t nom[64];
        swprintf_s(nom, L"\\requiem_%04d%02d%02d_%02d%02d%02d_%03d.bmp", t.wYear, t.wMonth, t.wDay, t.wHour,
                   t.wMinute, t.wSecond, t.wMilliseconds);
        return dossier + nom;
    }

    bool EcrireBmp(const std::wstring& chemin, const D3DLOCKED_RECT& verrou, UINT largeur, UINT hauteur)
    {
        const UINT ligne = (largeur * 3 + 3) & ~3u;
        BITMAPFILEHEADER entete{};
        BITMAPINFOHEADER info{};
        entete.bfType = 0x4D42;
        entete.bfOffBits = sizeof(entete) + sizeof(info);
        entete.bfSize = entete.bfOffBits + ligne * hauteur;
        info.biSize = sizeof(info);
        info.biWidth = static_cast<LONG>(largeur);
        info.biHeight = static_cast<LONG>(hauteur); // de bas en haut
        info.biPlanes = 1;
        info.biBitCount = 24;
        info.biCompression = BI_RGB;

        FILE* f = _wfopen(chemin.c_str(), L"wb");
        if (!f)
            return false;
        fwrite(&entete, sizeof(entete), 1, f);
        fwrite(&info, sizeof(info), 1, f);
        std::vector<uint8_t> tampon(ligne, 0);
        for (UINT y = hauteur; y-- > 0;)
        {
            const auto* source = static_cast<const uint8_t*>(verrou.pBits) + size_t(y) * verrou.Pitch;
            for (UINT x = 0; x < largeur; ++x)
            {
                tampon[x * 3 + 0] = source[x * 4 + 0];
                tampon[x * 3 + 1] = source[x * 4 + 1];
                tampon[x * 3 + 2] = source[x * 4 + 2];
            }
            fwrite(tampon.data(), 1, ligne, f);
        }
        fclose(f);
        return true;
    }

    void Prendre(IDirect3DDevice9* peripherique, IDirect3DSurface9* tampon)
    {
        D3DSURFACE_DESC desc{};
        tampon->GetDesc(&desc);
        if (desc.Format != D3DFMT_X8R8G8B8 && desc.Format != D3DFMT_A8R8G8B8)
        {
            Journal::Ecrire("Capture : format %d non pris en charge", desc.Format);
            return;
        }

        // Un tampon anticrénelé ne se lit pas directement : on le résout d'abord.
        IDirect3DSurface9* source = tampon;
        IDirect3DSurface9* resolu = nullptr;
        if (desc.MultiSampleType != D3DMULTISAMPLE_NONE)
        {
            if (FAILED(peripherique->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE, 0,
                                                        FALSE, &resolu, nullptr)) ||
                FAILED(peripherique->StretchRect(tampon, nullptr, resolu, nullptr, D3DTEXF_NONE)))
            {
                Journal::Ecrire("Capture : résolution de l'anticrénelage impossible");
                if (resolu)
                    resolu->Release();
                return;
            }
            source = resolu;
        }

        IDirect3DSurface9* memoire = nullptr;
        if (SUCCEEDED(peripherique->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format,
                                                                D3DPOOL_SYSTEMMEM, &memoire, nullptr)) &&
            SUCCEEDED(peripherique->GetRenderTargetData(source, memoire)))
        {
            D3DLOCKED_RECT verrou{};
            if (SUCCEEDED(memoire->LockRect(&verrou, nullptr, D3DLOCK_READONLY)))
            {
                const std::wstring chemin = NomDeFichier();
                const bool ok = EcrireBmp(chemin, verrou, desc.Width, desc.Height);
                memoire->UnlockRect();
                Journal::Ecrire("Capture %ux%u : %s", desc.Width, desc.Height, ok ? "enregistrée" : "écriture impossible");
            }
        }
        else
            Journal::Ecrire("Capture : lecture du tampon impossible");

        if (memoire)
            memoire->Release();
        if (resolu)
            resolu->Release();
    }
}

void Capture::Demander()
{
    g_demandee = true;
}

void Capture::ApresImage(IDirect3DDevice9* peripherique, IDirect3DSurface9* tampon, unsigned long long numero)
{
    const int imageAuto = Config::Lire().captureAutoImage;
    if (imageAuto > 0 && !g_autoFaite && numero >= static_cast<unsigned long long>(imageAuto))
    {
        g_autoFaite = true;
        g_demandee = true;
    }
    if (!g_demandee || !tampon)
        return;
    g_demandee = false;
    Prendre(peripherique, tampon);
}
