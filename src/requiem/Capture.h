// Captures d'écran : touche F12, ou une image donnée (essais automatiques).
// Fichiers BMP dans Requiem\captures\, image telle qu'elle part à l'écran
// (interface de Requiem comprise si elle est ouverte).
#pragma once
#include <d3d9.h>

namespace Capture
{
    void Demander();
    void ApresImage(IDirect3DDevice9* peripherique, IDirect3DSurface9* tampon, unsigned long long numero);
}
