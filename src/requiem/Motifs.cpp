#include "Motifs.h"
#include "Journal.h"

#include <windows.h>
#include <algorithm>
#include <vector>

namespace
{
    // Motif lu : un octet par position, -1 pour « ?? ».
    std::vector<int> Analyser(std::string_view motif)
    {
        std::vector<int> octets;
        size_t i = 0;
        while (i < motif.size())
        {
            if (motif[i] == ' ')
            {
                ++i;
                continue;
            }
            if (motif[i] == '?')
            {
                octets.push_back(-1);
                i += (i + 1 < motif.size() && motif[i + 1] == '?') ? 2 : 1;
                continue;
            }
            auto chiffre = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            if (i + 1 >= motif.size())
                break;
            const int haut = chiffre(motif[i]);
            const int bas = chiffre(motif[i + 1]);
            if (haut < 0 || bas < 0)
                return {};
            octets.push_back(haut * 16 + bas);
            i += 2;
        }
        return octets;
    }
}

Motifs::Zone Motifs::ImageDuJeu()
{
    const auto* base = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    return { base, nt->OptionalHeader.SizeOfImage };
}

const uint8_t* Motifs::Chercher(Zone zone, std::string_view motif, const char* nom)
{
    const std::vector<int> octets = Analyser(motif);
    if (octets.empty() || octets.size() > zone.taille)
    {
        Journal::Ecrire("Motif « %s » illisible", nom);
        return nullptr;
    }

    const size_t fin = zone.taille - octets.size();
    for (size_t i = 0; i <= fin; ++i)
    {
        size_t j = 0;
        while (j < octets.size() && (octets[j] < 0 || zone.debut[i + j] == octets[j]))
            ++j;
        if (j == octets.size())
            return zone.debut + i;
    }
    Journal::Ecrire("Motif « %s » introuvable", nom);
    return nullptr;
}

const uint8_t* Motifs::ChercherOctets(Zone zone, std::span<const uint8_t> octets)
{
    const auto* fin = zone.debut + zone.taille;
    const auto* trouve = std::search(zone.debut, fin, octets.begin(), octets.end());
    return trouve == fin ? nullptr : trouve;
}
