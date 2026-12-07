#include "Cues.h"
#include "Log.h"
#include "Settings.h"
#include "Sound.h"

#include <windows.h>
#include <algorithm>

namespace
{
    constexpr int COUNT = int(Cues::Cue::Count);
    constexpr int FIRST_RESOURCE = 102; // Requiem.rc: suspicious, spotted, trespass, hostile, objective

    Sound::Clip g_clips[COUNT];
    bool g_loaded = false;
    // Two voices, so that an objective ticked off as 47 is spotted keeps both sounds. Made on the
    // game's thread and never freed (no thread at unload), like Instinct's.
    Sound::Voice* g_voices[2] = {};
    ULONGLONG g_heardAt[COUNT] = {};

    void Load()
    {
        g_loaded = true;
        int read = 0;
        for (int i = 0; i < COUNT; ++i)
            read += Sound::FromResource(FIRST_RESOURCE + i, g_clips[i]) ? 1 : 0;
        Log::Write("Cues: %d of %d interface sounds", read, COUNT);
    }
}

void Cues::Play(Cue cue, float gap)
{
    const Settings& s = Config::Get();
    const int i = int(cue);
    if (!s.uiSounds || s.uiVolume <= 0.f || i < 0 || i >= COUNT)
        return;
    if (!g_loaded)
        Load();
    const ULONGLONG now = GetTickCount64();
    if (g_clips[i].samples.empty() || (g_heardAt[i] && now - g_heardAt[i] < ULONGLONG(gap * 1000.f)))
        return;
    g_heardAt[i] = now;
    Sound::Voice*& voice = !g_voices[0] || !g_voices[0]->Playing() ? g_voices[0] : g_voices[1];
    if (!voice)
        voice = new Sound::Voice();
    voice->Play(&g_clips[i], 0, std::clamp(s.uiVolume, 0.f, 1.f));
}
