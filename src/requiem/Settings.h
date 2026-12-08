// Requiem settings: Requiem\requiem.ini (created with its defaults when missing).
#pragma once
#include <string>

struct Settings
{
    // [Game]
    bool runInBackground = false;  // the game keeps running when its window loses focus
    bool borderless = true;        // in a window: no title bar nor frame, centred on its screen
    bool unlockMissions = false;   // every mission in the mission list, whatever the profile has completed
    bool autoProfile = true;       // no profile screen: the last profile played (or a new one) is loaded
    bool freeSaves = true;         // saving in a mission as often as wanted, whatever the difficulty
    bool unlockWeapons = true;     // every weapon and upgrade, nothing written to the profile (Arsenal)
    bool trespassHud = true;       // "Trespassing" on the screen while 47's clothes do not allow where he is
    bool escort = true;            // a guard who catches 47 trespassing walks him out instead of shooting (Escort)
    int escortTest = 0;            // [Test] escort: 47 sent into a guardhouse at the start of a mission (2: he then
                                   // follows the guard by himself); never saved
    bool ratingHud = true;         // "Silent Assassin" on the screen, and what loses it, live
    bool objectivesHud = true;     // the mission's objectives top right: the targets' names, the rest, ticked off
    bool suspicionHud = true;      // "Suspicious" / "Spotted" on the screen, from the game's suspicion meter
    bool uiSounds = true;          // a sound when 47 is suspected, spotted, trespassing, and for each objective ticked off
    float uiVolume = 0.35f;        // their volume, 0 to 1 (kept as discreet as Instinct's)

    // [Display]
    bool horPlus = true;           // Hor+ field of view on wide screens (otherwise the original Vert-)
    float uiScale = 0.f;           // size of the game's own interface: 0 = from the screen height, 1 = original
    bool nativeResolutionSet = false; // the screen's own resolution was given to the game on a first start
    bool uiProbe = false;          // log the interface elements drawn with each screenshot; never saved

    // [Graphics]
    float detailDistance = 2.f;    // the engine's level-of-detail distances multiplied by this (1 to 4)
    int shadowResolution = 1024;   // the engine's shadow maps, 256 originally: 256, 512, 1024 or 2048
    bool antialiasing = true;      // FXAA on the scene, before the game's interface is drawn
    bool ambientOcclusion = true;  // SSAO on the scene: corners and contacts darkened (Post)
    int aoStrength = 100;          // its strength, percent (0..200)
    int aoResolution = 0;          // 0 automatic (half size on a slow card), 1 full, 2 half
    bool colourGrading = true;     // softer light and colours on the scene (Post)
    int gradingStrength = 100;     // their strength, percent (0..200)
    bool sharpen = true;           // contrast adaptive sharpening, after the engine's own effects (Post)
    int sharpenStrength = 50;      // percent (0..100)
    bool bloom = true;             // a soft glow around bright light (Post)
    int bloomStrength = 50;        // percent (0..200)
    bool engineBlur = true;        // the levels' own blur of the distance (the engine's post filter)
    int levelFilter = 50;          // how much of each level's colour filter is kept, percent (0..100)
    bool tone = true;              // local contrast, contrast curve and vibrance, at the very end (Post)
    int clarity = 40;              // local contrast, percent (0..100)
    int vibrance = 30;             // percent (0..100)
    int contrast = 20;             // the S-curve, percent (0..100)
    std::string postTest;          // automated tests only: "ao" shows the occlusion alone (never saved)
    int anisotropy = 16;           // anisotropic filtering level (0 or 1 = the game's own filtering)

    // [Textures]
    bool replaceTextures = true;   // bind Requiem\textures\replace\<hash>.dds in place of the game's texture
    int textureBudget = 2048;      // MB of video memory for replacements at most
    bool dumpTextures = false;     // write every texture the game binds to Requiem\textures\dump

    // [Player] (taken from the game's own cheat menu)
    bool godMode = false;
    bool invisible = false;        // guards and civilians never notice 47
    bool infiniteAmmo = false;
    bool infiniteClip = false;     // no reloading
    float timeScale = 1.f;         // speed of the game (1 = normal)
    float slowMotion = 0.3f;       // speed of the slow-motion key
    bool noclip = false;           // fly through walls (never saved: off at every start)
    bool hideHud = false;          // the game's HUD hidden, for screenshots (never saved)
    float noclipSpeed = 5.f;       // metres per second, as the WOA SDK's no clip (Shift: four times faster)
    bool freeCam = false;          // the free camera flies (never saved: off at every start)
    float freeCamSpeed = 500.f;    // centimetres per second (Shift: x 4, Alt: / 4, wheel: changes it)
    float freeCamSensitivity = 0.1f; // degrees per mouse count
    bool freeCamFreeze = false;    // the game stands still while the free camera flies (photo mode); P switches it

    // [Photo] (photo mode: the free camera, the game frozen, a panel; the look is kept)
    bool photoDof = false;         // depth of field
    bool photoAutoFocus = true;    // the focus where the centre of the picture is, else at photoFocus
    float photoFocus = 5.f;        // metres
    float photoAperture = 0.5f;    // how much what is out of focus blurs, 0 to 1
    int photoFilter = 0;           // 0 none, 1 black and white, 2 sepia, 3 red alone, 4 film, 5 cold
    float photoExposure = 0.f;     // stops, -2 to 2
    float photoContrast = 0.f;     // -1 to 1
    float photoSaturation = 0.f;   // -1 to 1
    float photoTemperature = 0.f;  // -1 (cold) to 1 (warm)
    float photoVignette = 0.f;     // 0 to 1
    float photoGrain = 0.f;        // 0 to 1
    int photoBars = 0;             // cinema bars: 0 none, 1 2.39:1, 2 1.85:1, 3 square, 4 4:5
    bool photoGrid = true;         // the rule-of-thirds grid on the panel's screen (never on the photo)

    // [Actors]
    bool actorLabels = false;      // every actor's name over his head, in the world
    float actorLabelRange = 40.f;  // metres

    // [Instinct] (held: the people of the mission seen through the walls, by what they are)
    bool instinct = true;
    float instinctRange = 50.f;    // metres
    float instinctVolume = 0.8f;   // its sound, 0 to 1
    float instinctMuffle = 0.8f;   // how muffled the game's sound gets, 0 (not at all) to 1
    bool instinctEnforcers = true; // a white dot over those who can see through 47's disguise

    // [Sound] (applied by the launcher, which puts DSOAL and OpenAL Soft next to the game)
    bool spatialSound = true;      // 3D sound and EAX, as on the sound cards of 2006
    std::string hrtf = "auto";     // headphones: auto (when Windows reports headphones), on, off

    // [Update]
    bool checkUpdates = true;      // read the latest GitHub release at start-up

    // [Gamepad]
    bool gamepad = true;           // an XInput controller plays the game as keyboard and mouse
    int gamepadLookSpeed = 100;    // right stick, in percent (100 = 1500 mouse counts a second at full tilt)
    bool gamepadInvertY = false;   // right stick pushed up looks down
    std::string gamepadInstinct = "left"; // the controller button held for Instinct ("" = none)
    std::string gamepadTestScript; // automated tests only: a scripted controller (never saved)
    std::string displayTestSwitch; // automated tests only: "<seconds>:<width>x<height>", a resolution change (never saved)
    std::string overlayTestTab;    // automated tests only: the menu opens on the tab of that name, a mod's included (never saved)
    std::string ratingTest;        // automated tests only: "<seconds>:<reason>:<count>", a cost shown that many seconds into a mission (never saved)
    std::string playerTestNoclip;  // automated tests only: "<seconds>:<up>", no clip that many seconds into a mission, going up (never saved)

    // [Keys] (Windows virtual-key codes, 0 = none)
    int keyGodMode = 0x61;         // numeric keypad 1
    int keyInvisible = 0x62;       // 2
    int keyInfiniteAmmo = 0x63;    // 3
    int keyTeleport = 0x64;        // 4: where the camera looks
    int keySlowMotion = 0x65;      // 5
    int keyGiveAll = 0x66;         // 6
    int keyNoclip = 0x67;          // 7
    int keyHideHud = 0x68;         // 8
    int keyFreeCam = 0x69;         // 9
    int keyPhoto = 0x60;           // 0: photo mode
    int keyInstinct = 0x06;        // mouse button 5 (VK_XBUTTON2), the upper side button, held

    // [Videos]
    std::string skipVideos;        // names without extension, comma-separated ("*": all of them)

    // [Overlay]
    int overlayKey = 0x78;         // F9 (Windows virtual-key code)
    bool showFps = false;          // frame counter in the top-left corner while the overlay is closed
    float overlayScale = 0.f;      // 0 = from the screen height (1.0 at 1080p)
    bool overlayOpen = false;      // open from the first frame (automated tests): for one start, then 0

    // [Screenshot]
    int screenshotKey = 0x7B;      // F12
    int autoScreenshotFrame = 0;   // > 0: take frame number N once (automated tests)
};

// A key of the settings, for the menu that sets them.
struct KeyBinding
{
    const wchar_t* section;
    const wchar_t* name;  // in requiem.ini
    const char* label;    // in the menu
    int Settings::* key;
};

namespace Config
{
    const KeyBinding* Bindings(int& count);
    void Load(const std::wstring& folder);
    Settings& Get();
    void Save();
}
