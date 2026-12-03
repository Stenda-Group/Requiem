// Requiem settings: Requiem\requiem.ini (created with its defaults when missing).
#pragma once
#include <string>

struct Settings
{
    // [Game]
    bool runInBackground = false;  // the game keeps running when its window loses focus

    // [Display]
    bool horPlus = true;           // Hor+ field of view on wide screens (otherwise the original Vert-)
    float uiScale = 0.f;           // size of the game's own interface: 0 = from the screen height, 1 = original
    bool nativeResolutionSet = false; // the screen's own resolution was given to the game on a first start
    bool uiProbe = false;          // log the interface elements drawn with each screenshot; never saved

    // [Graphics]
    int anisotropy = 16;           // anisotropic filtering level (0 or 1 = the game's own filtering)

    // [Videos]
    std::string skipVideos;        // names without extension, comma-separated ("*": all of them)

    // [Overlay]
    int overlayKey = 0x78;         // F9 (Windows virtual-key code)
    bool showFps = false;          // frame counter in the top-left corner while the overlay is closed
    float overlayScale = 0.f;      // 0 = from the screen height (1.0 at 1080p)
    bool overlayOpen = false;      // open from the first frame (automated tests); never saved

    // [Screenshot]
    int screenshotKey = 0x7B;      // F12
    int autoScreenshotFrame = 0;   // > 0: take frame number N once (automated tests)
};

namespace Config
{
    void Load(const std::wstring& folder);
    Settings& Get();
    void Save();
}
