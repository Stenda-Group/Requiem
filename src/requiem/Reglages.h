// Réglages de Requiem : Requiem\requiem.ini (créé avec ses valeurs par défaut s'il manque).
#pragma once
#include <string>

struct Reglages
{
    // [Jeu]
    bool arrierePlan = false;     // le jeu continue quand sa fenêtre n'a pas le premier plan

    // [Videos]
    std::string videosAPasser;    // noms sans extension séparés par des virgules (« * » : toutes)

    // [Interface]
    int toucheInterface = 0x78;   // F9 (code de touche virtuelle Windows)
    bool afficherFps = false;     // compteur d'images en haut à gauche, interface fermée
    float echelleInterface = 0.f; // 0 = d'après la hauteur de l'écran (1,0 en 1080p)
    bool interfaceOuverte = false; // ouverte dès la première image (essais) ; jamais enregistré

    // [Capture]
    int toucheCapture = 0x7B;     // F12
    int captureAutoImage = 0;     // > 0 : capture l'image n° N une fois (essais automatiques)
};

namespace Config
{
    void Charger(const std::wstring& dossier);
    Reglages& Lire();
    void Enregistrer();
}
