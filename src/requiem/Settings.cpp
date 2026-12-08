#include "Settings.h"
#include "Log.h"

#include <windows.h>
#include <algorithm>
#include <utility>
#include <string>

namespace
{
    Settings g_settings;
    std::wstring g_path;

    int ReadInt(const wchar_t* section, const wchar_t* key, int fallback)
    {
        return static_cast<int>(GetPrivateProfileIntW(section, key, fallback, g_path.c_str()));
    }

    float ReadFloat(const wchar_t* section, const wchar_t* key, float fallback)
    {
        wchar_t text[64] = {};
        GetPrivateProfileStringW(section, key, L"", text, 64, g_path.c_str());
        if (!text[0])
            return fallback;
        return static_cast<float>(_wtof(text));
    }

    std::string ReadText(const wchar_t* section, const wchar_t* key, const std::string& fallback)
    {
        wchar_t text[512] = {};
        GetPrivateProfileStringW(section, key, L"\x01", text, 512, g_path.c_str());
        if (text[0] == L'\x01')
            return fallback;
        char utf8[1024] = {};
        WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, sizeof(utf8), nullptr, nullptr);
        return utf8;
    }

    std::wstring Wide(const std::string& text)
    {
        wchar_t wide[512] = {};
        MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wide, 512);
        return wide;
    }

    void WriteValue(const wchar_t* section, const wchar_t* key, const std::wstring& value)
    {
        WritePrivateProfileStringW(section, key, value.c_str(), g_path.c_str());
    }
}

namespace
{
    const KeyBinding BINDINGS[] = {
        {L"Overlay", L"key", "Open / close the menu", &Settings::overlayKey},
        {L"Screenshot", L"key", "Screenshot", &Settings::screenshotKey},
        {L"Keys", L"god_mode", "God mode", &Settings::keyGodMode},
        {L"Keys", L"invisible", "Invisible", &Settings::keyInvisible},
        {L"Keys", L"infinite_ammo", "Infinite ammo", &Settings::keyInfiniteAmmo},
        {L"Keys", L"teleport", "Teleport where the camera looks", &Settings::keyTeleport},
        {L"Keys", L"slow_motion", "Slow motion", &Settings::keySlowMotion},
        {L"Keys", L"give_all", "Give every weapon", &Settings::keyGiveAll},
        {L"Keys", L"noclip", "No clip", &Settings::keyNoclip},
        {L"Keys", L"hide_hud", "Hide the HUD", &Settings::keyHideHud},
        {L"Keys", L"free_camera", "Free camera", &Settings::keyFreeCam},
        {L"Keys", L"photo", "Photo mode", &Settings::keyPhoto},
        {L"Keys", L"instinct", "Instinct (held)", &Settings::keyInstinct},
    };
}

const KeyBinding* Config::Bindings(int& count)
{
    count = static_cast<int>(sizeof(BINDINGS) / sizeof(BINDINGS[0]));
    return BINDINGS;
}

void Config::Load(const std::wstring& folder)
{
    g_path = folder + L"\\requiem.ini";
    const bool exists = GetFileAttributesW(g_path.c_str()) != INVALID_FILE_ATTRIBUTES;

    Settings& s = g_settings;
    s.runInBackground = ReadInt(L"Game", L"run_in_background", s.runInBackground) != 0;
    s.borderless = ReadInt(L"Display", L"borderless", s.borderless) != 0;
    s.unlockMissions = ReadInt(L"Game", L"unlock_missions", s.unlockMissions) != 0;
    s.autoProfile = ReadInt(L"Game", L"auto_profile", s.autoProfile) != 0;
    s.freeSaves = ReadInt(L"Game", L"free_saves", s.freeSaves) != 0;
    s.trespassHud = ReadInt(L"Game", L"trespass_hud", s.trespassHud) != 0;
    s.escort = ReadInt(L"Game", L"escort", s.escort) != 0;
    s.escortTest = ReadInt(L"Test", L"escort", s.escortTest);
    s.suspicionHud = ReadInt(L"Game", L"suspicion_hud", s.suspicionHud) != 0;
    s.uiSounds = ReadInt(L"Game", L"ui_sounds", s.uiSounds) != 0;
    s.uiVolume = std::clamp(ReadFloat(L"Game", L"ui_volume", s.uiVolume), 0.f, 1.f);
    s.ratingHud = ReadInt(L"Game", L"rating_hud", s.ratingHud) != 0;
    s.objectivesHud = ReadInt(L"Game", L"objectives_hud", s.objectivesHud) != 0;
    s.unlockWeapons = ReadInt(L"Game", L"unlock_weapons", s.unlockWeapons) != 0;
    s.horPlus = ReadInt(L"Display", L"hor_plus", s.horPlus) != 0;
    s.uiScale = ReadFloat(L"Display", L"ui_scale", s.uiScale);
    s.nativeResolutionSet = ReadInt(L"Display", L"native_resolution_set", s.nativeResolutionSet) != 0;
    s.uiProbe = ReadInt(L"Display", L"ui_probe", s.uiProbe) != 0;
    s.anisotropy = ReadInt(L"Graphics", L"anisotropy", s.anisotropy);
    s.antialiasing = ReadInt(L"Graphics", L"antialiasing", s.antialiasing) != 0;
    s.ambientOcclusion = ReadInt(L"Graphics", L"ambient_occlusion", s.ambientOcclusion) != 0;
    s.aoStrength = ReadInt(L"Graphics", L"ao_strength_percent", s.aoStrength);
    s.aoResolution = std::clamp(ReadInt(L"Graphics", L"ao_resolution", s.aoResolution), 0, 2);
    s.colourGrading = ReadInt(L"Graphics", L"colour_grading", s.colourGrading) != 0;
    s.gradingStrength = ReadInt(L"Graphics", L"grading_strength_percent", s.gradingStrength);
    s.sharpen = ReadInt(L"Graphics", L"sharpen", s.sharpen) != 0;
    s.sharpenStrength = std::clamp(ReadInt(L"Graphics", L"sharpen_strength_percent", s.sharpenStrength), 0, 100);
    s.bloom = ReadInt(L"Graphics", L"bloom", s.bloom) != 0;
    s.bloomStrength = std::clamp(ReadInt(L"Graphics", L"bloom_strength_percent", s.bloomStrength), 0, 200);
    s.engineBlur = ReadInt(L"Graphics", L"engine_blur", s.engineBlur) != 0;
    s.levelFilter = std::clamp(ReadInt(L"Graphics", L"level_filter_percent", s.levelFilter), 0, 100);
    s.tone = ReadInt(L"Graphics", L"tone", s.tone) != 0;
    s.clarity = std::clamp(ReadInt(L"Graphics", L"clarity_percent", s.clarity), 0, 100);
    s.vibrance = std::clamp(ReadInt(L"Graphics", L"vibrance_percent", s.vibrance), 0, 100);
    s.contrast = std::clamp(ReadInt(L"Graphics", L"contrast_percent", s.contrast), 0, 100);
    s.postTest = ReadText(L"Graphics", L"test_post", s.postTest);
    s.shadowResolution = ReadInt(L"Graphics", L"shadow_resolution", s.shadowResolution);
    s.detailDistance = ReadInt(L"Graphics", L"detail_distance_percent", int(s.detailDistance * 100.f)) / 100.f;
    s.replaceTextures = ReadInt(L"Textures", L"replace", s.replaceTextures) != 0;
    s.dumpTextures = ReadInt(L"Textures", L"dump", s.dumpTextures) != 0;
    s.textureBudget = ReadInt(L"Textures", L"video_budget_mb", s.textureBudget);
    s.skipVideos = ReadText(L"Videos", L"skip", s.skipVideos);
    s.godMode = ReadInt(L"Player", L"god_mode", s.godMode) != 0;
    s.invisible = ReadInt(L"Player", L"invisible", s.invisible) != 0;
    s.infiniteAmmo = ReadInt(L"Player", L"infinite_ammo", s.infiniteAmmo) != 0;
    s.infiniteClip = ReadInt(L"Player", L"infinite_clip", s.infiniteClip) != 0;
    s.timeScale = ReadFloat(L"Player", L"time_scale", s.timeScale);
    s.slowMotion = ReadFloat(L"Player", L"slow_motion", s.slowMotion);
    // In metres a second since the WOA SDK's speed became the default (the old noclip_speed was
    // in centimetres, 400 by default: left aside).
    s.noclipSpeed = std::clamp(ReadFloat(L"Player", L"noclip_metres_per_second", s.noclipSpeed), 0.5f, 50.f);
    s.freeCamSpeed = ReadFloat(L"Player", L"free_camera_speed", s.freeCamSpeed);
    s.freeCamSensitivity = ReadFloat(L"Player", L"free_camera_sensitivity", s.freeCamSensitivity);
    s.freeCamFreeze = ReadInt(L"Player", L"free_camera_freeze", s.freeCamFreeze) != 0;
    s.checkUpdates = ReadInt(L"Update", L"check", s.checkUpdates) != 0;
    s.gamepad = ReadInt(L"Gamepad", L"enabled", s.gamepad) != 0;
    s.gamepadLookSpeed = ReadInt(L"Gamepad", L"look_speed_percent", s.gamepadLookSpeed);
    s.gamepadInvertY = ReadInt(L"Gamepad", L"invert_y", s.gamepadInvertY) != 0;
    s.gamepadTestScript = ReadText(L"Gamepad", L"test_script", s.gamepadTestScript);
    s.displayTestSwitch = ReadText(L"Display", L"test_switch", s.displayTestSwitch);
    s.playerTestNoclip = ReadText(L"Player", L"test_noclip", s.playerTestNoclip);
    s.ratingTest = ReadText(L"Game", L"test_rating", s.ratingTest);
    s.overlayTestTab = ReadText(L"Overlay", L"test_tab", s.overlayTestTab);
    s.photoDof = ReadInt(L"Photo", L"depth_of_field", s.photoDof) != 0;
    s.photoAutoFocus = ReadInt(L"Photo", L"auto_focus", s.photoAutoFocus) != 0;
    s.photoFocus = std::clamp(ReadFloat(L"Photo", L"focus", s.photoFocus), 0.3f, 200.f);
    s.photoAperture = std::clamp(ReadFloat(L"Photo", L"aperture", s.photoAperture), 0.f, 1.f);
    s.photoFilter = std::clamp(ReadInt(L"Photo", L"filter", s.photoFilter), 0, 5);
    s.photoExposure = std::clamp(ReadFloat(L"Photo", L"exposure", s.photoExposure), -2.f, 2.f);
    s.photoContrast = std::clamp(ReadFloat(L"Photo", L"contrast", s.photoContrast), -1.f, 1.f);
    s.photoSaturation = std::clamp(ReadFloat(L"Photo", L"saturation", s.photoSaturation), -1.f, 1.f);
    s.photoTemperature = std::clamp(ReadFloat(L"Photo", L"temperature", s.photoTemperature), -1.f, 1.f);
    s.photoVignette = std::clamp(ReadFloat(L"Photo", L"vignette", s.photoVignette), 0.f, 1.f);
    s.photoGrain = std::clamp(ReadFloat(L"Photo", L"grain", s.photoGrain), 0.f, 1.f);
    s.photoBars = std::clamp(ReadInt(L"Photo", L"bars", s.photoBars), 0, 4);
    s.photoGrid = ReadInt(L"Photo", L"grid", s.photoGrid) != 0;
    s.actorLabels = ReadInt(L"Actors", L"labels", s.actorLabels) != 0;
    s.actorLabelRange = ReadFloat(L"Actors", L"label_range", s.actorLabelRange);
    s.instinct = ReadInt(L"Instinct", L"enabled", s.instinct) != 0;
    s.instinctRange = ReadFloat(L"Instinct", L"range", s.instinctRange);
    s.instinctVolume = ReadFloat(L"Instinct", L"volume", s.instinctVolume);
    s.instinctMuffle = ReadFloat(L"Instinct", L"muffle", s.instinctMuffle);
    s.instinctEnforcers = ReadInt(L"Instinct", L"enforcers", s.instinctEnforcers) != 0;
    s.spatialSound = ReadInt(L"Sound", L"spatial", s.spatialSound) != 0;
    s.hrtf = ReadText(L"Sound", L"hrtf", s.hrtf);
    if (s.hrtf != "auto" && s.hrtf != "on" && s.hrtf != "off")
        s.hrtf = "auto";
    s.gamepadInstinct = ReadText(L"Gamepad", L"instinct", s.gamepadInstinct);
    for (const KeyBinding& b : BINDINGS)
        s.*b.key = ReadInt(b.section, b.name, s.*b.key);
    s.overlayKey = ReadInt(L"Overlay", L"key", s.overlayKey);
    s.showFps = ReadInt(L"Overlay", L"show_fps", s.showFps) != 0;
    s.overlayScale = ReadFloat(L"Overlay", L"scale", s.overlayScale);
    s.overlayOpen = ReadInt(L"Overlay", L"open", s.overlayOpen) != 0;
    // One start only: an automated test interrupted before it put the file back must not
    // leave the menu open at every start.
    if (s.overlayOpen)
        WriteValue(L"Overlay", L"open", L"0");
    s.screenshotKey = ReadInt(L"Screenshot", L"key", s.screenshotKey);
    s.autoScreenshotFrame = ReadInt(L"Screenshot", L"auto_frame", s.autoScreenshotFrame);

    if (!exists)
        Save();
    Log::Write("Settings loaded (%s)", exists ? "requiem.ini" : "defaults, requiem.ini created");
}

Settings& Config::Get()
{
    return g_settings;
}

void Config::Save()
{
    const Settings& s = g_settings;
    WriteValue(L"Game", L"run_in_background", s.runInBackground ? L"1" : L"0");
    WriteValue(L"Display", L"borderless", s.borderless ? L"1" : L"0");
    WriteValue(L"Game", L"unlock_missions", s.unlockMissions ? L"1" : L"0");
    WriteValue(L"Game", L"auto_profile", s.autoProfile ? L"1" : L"0");
    WriteValue(L"Game", L"free_saves", s.freeSaves ? L"1" : L"0");
    WriteValue(L"Game", L"trespass_hud", s.trespassHud ? L"1" : L"0");
    WriteValue(L"Game", L"escort", s.escort ? L"1" : L"0");
    WriteValue(L"Game", L"suspicion_hud", s.suspicionHud ? L"1" : L"0");
    WriteValue(L"Game", L"ui_sounds", s.uiSounds ? L"1" : L"0");
    wchar_t uiVolume[16];
    swprintf_s(uiVolume, L"%.2f", s.uiVolume);
    WriteValue(L"Game", L"ui_volume", uiVolume);
    WriteValue(L"Game", L"rating_hud", s.ratingHud ? L"1" : L"0");
    WriteValue(L"Game", L"objectives_hud", s.objectivesHud ? L"1" : L"0");
    WriteValue(L"Game", L"unlock_weapons", s.unlockWeapons ? L"1" : L"0");
    WriteValue(L"Display", L"hor_plus", s.horPlus ? L"1" : L"0");
    wchar_t uiScale[16];
    swprintf_s(uiScale, L"%.2f", s.uiScale);
    WriteValue(L"Display", L"ui_scale", uiScale);
    WriteValue(L"Display", L"native_resolution_set", s.nativeResolutionSet ? L"1" : L"0");
    WriteValue(L"Graphics", L"anisotropy", std::to_wstring(s.anisotropy));
    WriteValue(L"Graphics", L"antialiasing", s.antialiasing ? L"1" : L"0");
    WriteValue(L"Graphics", L"ambient_occlusion", s.ambientOcclusion ? L"1" : L"0");
    WriteValue(L"Graphics", L"ao_strength_percent", std::to_wstring(s.aoStrength));
    WriteValue(L"Graphics", L"ao_resolution", std::to_wstring(s.aoResolution));
    WriteValue(L"Graphics", L"colour_grading", s.colourGrading ? L"1" : L"0");
    WriteValue(L"Graphics", L"grading_strength_percent", std::to_wstring(s.gradingStrength));
    WriteValue(L"Graphics", L"sharpen", s.sharpen ? L"1" : L"0");
    WriteValue(L"Graphics", L"sharpen_strength_percent", std::to_wstring(s.sharpenStrength));
    WriteValue(L"Graphics", L"bloom", s.bloom ? L"1" : L"0");
    WriteValue(L"Graphics", L"bloom_strength_percent", std::to_wstring(s.bloomStrength));
    WriteValue(L"Graphics", L"engine_blur", s.engineBlur ? L"1" : L"0");
    WriteValue(L"Graphics", L"level_filter_percent", std::to_wstring(s.levelFilter));
    WriteValue(L"Graphics", L"tone", s.tone ? L"1" : L"0");
    WriteValue(L"Graphics", L"clarity_percent", std::to_wstring(s.clarity));
    WriteValue(L"Graphics", L"vibrance_percent", std::to_wstring(s.vibrance));
    WriteValue(L"Graphics", L"contrast_percent", std::to_wstring(s.contrast));
    WriteValue(L"Graphics", L"shadow_resolution", std::to_wstring(s.shadowResolution));
    WriteValue(L"Graphics", L"detail_distance_percent", std::to_wstring(int(s.detailDistance * 100.f + 0.5f)));
    WriteValue(L"Textures", L"replace", s.replaceTextures ? L"1" : L"0");
    WriteValue(L"Textures", L"dump", s.dumpTextures ? L"1" : L"0");
    WriteValue(L"Textures", L"video_budget_mb", std::to_wstring(s.textureBudget));
    WriteValue(L"Videos", L"skip", Wide(s.skipVideos));
    WriteValue(L"Player", L"god_mode", s.godMode ? L"1" : L"0");
    WriteValue(L"Player", L"invisible", s.invisible ? L"1" : L"0");
    WriteValue(L"Player", L"infinite_ammo", s.infiniteAmmo ? L"1" : L"0");
    WriteValue(L"Player", L"infinite_clip", s.infiniteClip ? L"1" : L"0");
    wchar_t number[16];
    swprintf_s(number, L"%.2f", s.timeScale);
    WriteValue(L"Player", L"time_scale", number);
    swprintf_s(number, L"%.2f", s.slowMotion);
    WriteValue(L"Player", L"slow_motion", number);
    swprintf_s(number, L"%.1f", s.noclipSpeed);
    WriteValue(L"Player", L"noclip_metres_per_second", number);
    swprintf_s(number, L"%.0f", s.freeCamSpeed);
    WriteValue(L"Player", L"free_camera_speed", number);
    swprintf_s(number, L"%.3f", s.freeCamSensitivity);
    WriteValue(L"Player", L"free_camera_sensitivity", number);
    WriteValue(L"Player", L"free_camera_freeze", s.freeCamFreeze ? L"1" : L"0");
    WriteValue(L"Gamepad", L"enabled", s.gamepad ? L"1" : L"0");
    WriteValue(L"Gamepad", L"look_speed_percent", std::to_wstring(s.gamepadLookSpeed));
    WriteValue(L"Gamepad", L"invert_y", s.gamepadInvertY ? L"1" : L"0");
    WriteValue(L"Update", L"check", s.checkUpdates ? L"1" : L"0");
    WriteValue(L"Photo", L"depth_of_field", s.photoDof ? L"1" : L"0");
    WriteValue(L"Photo", L"auto_focus", s.photoAutoFocus ? L"1" : L"0");
    WriteValue(L"Photo", L"filter", std::to_wstring(s.photoFilter));
    WriteValue(L"Photo", L"bars", std::to_wstring(s.photoBars));
    WriteValue(L"Photo", L"grid", s.photoGrid ? L"1" : L"0");
    {
        const std::pair<const wchar_t*, float> photo[] = {
            {L"focus", s.photoFocus},           {L"aperture", s.photoAperture},     {L"exposure", s.photoExposure},
            {L"contrast", s.photoContrast},     {L"saturation", s.photoSaturation}, {L"temperature", s.photoTemperature},
            {L"vignette", s.photoVignette},     {L"grain", s.photoGrain}};
        for (const auto& [key, value] : photo)
        {
            swprintf_s(number, L"%.2f", value);
            WriteValue(L"Photo", key, number);
        }
    }
    WriteValue(L"Actors", L"labels", s.actorLabels ? L"1" : L"0");
    swprintf_s(number, L"%.0f", s.actorLabelRange);
    WriteValue(L"Actors", L"label_range", number);
    WriteValue(L"Instinct", L"enabled", s.instinct ? L"1" : L"0");
    swprintf_s(number, L"%.0f", s.instinctRange);
    WriteValue(L"Instinct", L"range", number);
    swprintf_s(number, L"%.2f", s.instinctVolume);
    WriteValue(L"Instinct", L"volume", number);
    swprintf_s(number, L"%.2f", s.instinctMuffle);
    WriteValue(L"Instinct", L"muffle", number);
    WriteValue(L"Instinct", L"enforcers", s.instinctEnforcers ? L"1" : L"0");
    WriteValue(L"Sound", L"spatial", s.spatialSound ? L"1" : L"0");
    WriteValue(L"Sound", L"hrtf", Wide(s.hrtf));
    WriteValue(L"Gamepad", L"instinct", Wide(s.gamepadInstinct));
    for (const KeyBinding& b : BINDINGS)
        WriteValue(b.section, b.name, std::to_wstring(s.*b.key));
    WriteValue(L"Overlay", L"key", std::to_wstring(s.overlayKey));
    WriteValue(L"Overlay", L"show_fps", s.showFps ? L"1" : L"0");
    wchar_t scale[32];
    swprintf_s(scale, L"%.2f", s.overlayScale);
    WriteValue(L"Overlay", L"scale", scale);
    WriteValue(L"Screenshot", L"key", std::to_wstring(s.screenshotKey));
    WriteValue(L"Screenshot", L"auto_frame", std::to_wstring(s.autoScreenshotFrame));
}
