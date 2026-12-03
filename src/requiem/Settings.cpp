#include "Settings.h"
#include "Log.h"

#include <windows.h>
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

void Config::Load(const std::wstring& folder)
{
    g_path = folder + L"\\requiem.ini";
    const bool exists = GetFileAttributesW(g_path.c_str()) != INVALID_FILE_ATTRIBUTES;

    Settings& s = g_settings;
    s.runInBackground = ReadInt(L"Game", L"run_in_background", s.runInBackground) != 0;
    s.horPlus = ReadInt(L"Display", L"hor_plus", s.horPlus) != 0;
    s.uiScale = ReadFloat(L"Display", L"ui_scale", s.uiScale);
    s.nativeResolutionSet = ReadInt(L"Display", L"native_resolution_set", s.nativeResolutionSet) != 0;
    s.uiProbe = ReadInt(L"Display", L"ui_probe", s.uiProbe) != 0;
    s.anisotropy = ReadInt(L"Graphics", L"anisotropy", s.anisotropy);
    s.skipVideos = ReadText(L"Videos", L"skip", s.skipVideos);
    s.overlayKey = ReadInt(L"Overlay", L"key", s.overlayKey);
    s.showFps = ReadInt(L"Overlay", L"show_fps", s.showFps) != 0;
    s.overlayScale = ReadFloat(L"Overlay", L"scale", s.overlayScale);
    s.overlayOpen = ReadInt(L"Overlay", L"open", s.overlayOpen) != 0;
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
    WriteValue(L"Display", L"hor_plus", s.horPlus ? L"1" : L"0");
    wchar_t uiScale[16];
    swprintf_s(uiScale, L"%.2f", s.uiScale);
    WriteValue(L"Display", L"ui_scale", uiScale);
    WriteValue(L"Display", L"native_resolution_set", s.nativeResolutionSet ? L"1" : L"0");
    WriteValue(L"Graphics", L"anisotropy", std::to_wstring(s.anisotropy));
    WriteValue(L"Videos", L"skip", Wide(s.skipVideos));
    WriteValue(L"Overlay", L"key", std::to_wstring(s.overlayKey));
    WriteValue(L"Overlay", L"show_fps", s.showFps ? L"1" : L"0");
    wchar_t scale[32];
    swprintf_s(scale, L"%.2f", s.overlayScale);
    WriteValue(L"Overlay", L"scale", scale);
    WriteValue(L"Screenshot", L"key", std::to_wstring(s.screenshotKey));
    WriteValue(L"Screenshot", L"auto_frame", std::to_wstring(s.autoScreenshotFrame));
}
