// Recherche de motifs d'octets dans l'image du jeu.
//
// La build Steam (blood-build3-20060601-26089) n'est pas celle que décrit
// ReHitman (20060616-26123) : leurs adresses « PC 0x… » ne valent pas ici.
// Toute fonction du jeu se retrouve donc par un motif, jamais par une adresse
// écrite en dur.
//
// Syntaxe : octets en hexadécimal séparés par des espaces, « ?? » pour un octet
// quelconque. Exemple : "8B 0D ?? ?? ?? ?? 85 C9 74".
#pragma once
#include <cstdint>
#include <span>
#include <string_view>

namespace Motifs
{
    struct Zone
    {
        const uint8_t* debut = nullptr;
        size_t taille = 0;
    };

    // L'image entière de HitmanBloodMoney.exe (en-têtes et sections), une fois décompressée.
    Zone ImageDuJeu();

    // Premier emplacement du motif dans la zone, ou nullptr. Journalise les échecs.
    const uint8_t* Chercher(Zone zone, std::string_view motif, const char* nom);

    // Toutes les occurrences d'une suite d'octets exacte (chaînes, constantes).
    const uint8_t* ChercherOctets(Zone zone, std::span<const uint8_t> octets);

    // Cible d'un appel ou saut relatif (E8/E9 xx xx xx xx) situé à « instruction ».
    inline const uint8_t* CibleRelative(const uint8_t* instruction)
    {
        const int32_t decalage = *reinterpret_cast<const int32_t*>(instruction + 1);
        return instruction + 5 + decalage;
    }
}
