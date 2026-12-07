// Requiem's own sounds (Instinct's), played beside the game's through waveOut: the game's
// sound engine is left alone. Each voice plays one clip at a time on a thread of its own, so
// that starting or cutting a sound never holds up a frame.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Sound
{
    struct Clip
    {
        std::vector<int16_t> samples; // interleaved
        int rate = 44100;
        int channels = 1;
        size_t Frames() const { return channels ? samples.size() / channels : 0; }
        float Seconds() const { return rate ? float(Frames()) / rate : 0.f; }
    };

    // A 16-bit PCM WAV embedded in Requiem.dll as RCDATA; false if absent or not that format.
    bool FromResource(int id, Clip& clip);
    // The same from a file, or from bytes in memory.
    bool FromFile(const std::wstring& path, Clip& clip);
    bool FromWav(const uint8_t* data, unsigned long size, Clip& clip);

    // The same clip played backwards.
    Clip Reversed(const Clip& clip);

    class Voice
    {
    public:
        Voice();
        ~Voice();
        // Plays "clip" (which must outlive the voice) from frame "from", at "volume" (0..1),
        // cutting what was playing.
        void Play(const Clip* clip, size_t from, float volume);
        void Stop();
        // The frame of the clip being heard now, and whether it is still playing.
        size_t Position() const;
        bool Playing() const;

    private:
        struct State;
        std::unique_ptr<State> m_state;
    };
}
