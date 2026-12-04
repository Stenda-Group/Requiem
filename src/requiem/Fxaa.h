#pragma once
#include <d3d9.h>

// Antialiasing for a game that cannot take multisampling (forced MSAA loses the projected
// shadows and blurs the whole image: the engine draws its scene into a texture of its own and
// builds the picture from copies of it). FXAA works on that finished scene instead: it runs at
// the first copy the game makes of it in a frame, so the game's own effects start from the
// smoothed image and the HUD, drawn later, stays crisp.
namespace Fxaa
{
    struct Originals
    {
        HRESULT(STDMETHODCALLTYPE* SetTexture)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);
        HRESULT(STDMETHODCALLTYPE* SetSamplerState)(IDirect3DDevice9*, DWORD, D3DSAMPLERSTATETYPE, DWORD);
        HRESULT(STDMETHODCALLTYPE* StretchRect)(IDirect3DDevice9*, IDirect3DSurface9*, const RECT*,
                                                IDirect3DSurface9*, const RECT*, D3DTEXTUREFILTERTYPE);
    };

    // Called before every StretchRect of the game; acts once per frame, on the back buffer.
    void BeforeCopy(IDirect3DDevice9* device, IDirect3DSurface9* source, unsigned long long frame,
                    const Originals& originals);
    void BeforeReset(); // releases what lives in video memory
    bool Active();      // applied during the last frames
}
