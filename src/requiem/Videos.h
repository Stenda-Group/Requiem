// Vidéos Bink du jeu (Movies\*.bik).
//
// On détourne _BinkOpen@8 de binkw32.dll (indépendant de la build du jeu) :
// chaque vidéo est journalisée, et une vidéo à sauter est placée sur son
// avant-dernière image (BinkGoto), ce que le jeu prend pour une fin normale.
// Refuser l'ouverture, comme le permettrait le code de ReHitman, fait planter
// l'exécutable Steam : il ne teste pas le retour de BinkOpen.
#pragma once

namespace Videos
{
    bool Installer();
}
