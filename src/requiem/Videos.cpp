#include "Videos.h"
#include "Game.h"
#include "Log.h"
#include "Settings.h"

#include <MinHook.h>
#include <windows.h>
#include <cctype>
#include <string>

namespace
{
    using FnBinkOpen = void*(__stdcall*)(const char*, unsigned int);
    FnBinkOpen o_BinkOpen = nullptr;
    using FnBinkGoto = void(__stdcall*)(void*, unsigned int, int);
    FnBinkGoto o_BinkGoto = nullptr; // called as is, not hooked

    // Video name without folder or extension, in lower case: "Movies/Intro_bi.bik" -> "intro_bi".
    std::string ShortName(const char* path)
    {
        std::string name = path ? path : "";
        const size_t slash = name.find_last_of("/\\");
        if (slash != std::string::npos)
            name.erase(0, slash + 1);
        const size_t dot = name.find_last_of('.');
        if (dot != std::string::npos)
            name.erase(dot);
        for (char& c : name)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return name;
    }

    bool ShouldSkip(const std::string& name)
    {
        // The [Videos] skip setting, comma-separated ("*": all of them).
        const std::string& list = Config::Get().skipVideos;
        size_t start = 0;
        while (start <= list.size())
        {
            size_t end = list.find(',', start);
            if (end == std::string::npos)
                end = list.size();
            std::string item = list.substr(start, end - start);
            item.erase(0, item.find_first_not_of(" \t"));
            item.erase(item.find_last_not_of(" \t") + 1);
            for (char& c : item)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (item == "*" || (!item.empty() && item == name))
                return true;
            start = end + 1;
        }
        return false;
    }

    void* __stdcall h_BinkOpen(const char* path, unsigned int flags)
    {
        void* bink = o_BinkOpen(path, flags);
        if (!bink)
        {
            Log::Write("Video \"%s\" not found", path ? path : "?");
            return bink;
        }

        // Bink structure: Width, Height, Frames, FrameNum (frames numbered from 1).
        auto* fields = static_cast<unsigned int*>(bink);
        const unsigned int frames = fields[2];
        if (ShouldSkip(ShortName(path)) && frames > 1 && o_BinkGoto)
        {
            // Moved to the second-to-last frame: the game shows one frame, BinkNextFrame
            // reaches the last one and ZWintelVideoBink::ShowNextFrame declares the end.
            // (Refusing to open it crashes the Steam executable, which does not check the result.)
            o_BinkGoto(bink, frames - 1, 0);
            Log::Write("Video \"%s\" skipped (%u frames)", path, frames);
        }
        else
            Log::Write("Video \"%s\" opened (%u frames)", path ? path : "?", frames);
        return bink;
    }
}

bool Videos::Install()
{
    // binkw32.dll sits next to the executable; the game will load it from there, we load it first.
    const std::wstring path = Game::Folder() + L"\\binkw32.dll";
    HMODULE bink = LoadLibraryW(path.c_str());
    void* target = bink ? reinterpret_cast<void*>(GetProcAddress(bink, "_BinkOpen@8")) : nullptr;
    if (!target)
    {
        Log::Write("binkw32.dll or _BinkOpen@8 not found: videos are not tracked");
        return false;
    }
    o_BinkGoto = reinterpret_cast<FnBinkGoto>(GetProcAddress(bink, "_BinkGoto@12"));
    if (!o_BinkGoto)
        Log::Write("_BinkGoto@12 not found: no video will be skipped");
    MH_STATUS s = MH_CreateHook(target, reinterpret_cast<void*>(&h_BinkOpen), reinterpret_cast<void**>(&o_BinkOpen));
    if (s == MH_OK)
        s = MH_EnableHook(target);
    Log::Write("Hook %-34s %s (%s)", "BinkOpen", s == MH_OK ? "installed" : "FAILED", MH_StatusToString(s));
    return s == MH_OK;
}
