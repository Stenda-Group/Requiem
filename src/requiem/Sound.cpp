#include "Sound.h"
#include "Log.h"

#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>

#pragma comment(lib, "winmm.lib")

extern "C" IMAGE_DOS_HEADER __ImageBase; // this DLL, for its resources

bool Sound::FromResource(int id, Clip& clip)
{
    HMODULE self = reinterpret_cast<HMODULE>(&__ImageBase);
    HRSRC found = FindResourceW(self, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    HGLOBAL loaded = found ? LoadResource(self, found) : nullptr;
    const uint8_t* data = loaded ? static_cast<const uint8_t*>(LockResource(loaded)) : nullptr;
    const DWORD size = found ? SizeofResource(self, found) : 0;
    return FromWav(data, size, clip);
}

bool Sound::FromFile(const std::wstring& path, Clip& clip)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER size{};
    std::vector<uint8_t> data;
    // 64 MB at most: a mod's sounds are short.
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart < (64ll << 20))
    {
        data.resize(size_t(size.QuadPart));
        DWORD read = 0;
        if (!ReadFile(file, data.data(), DWORD(data.size()), &read, nullptr) || read != data.size())
            data.clear();
    }
    CloseHandle(file);
    return FromWav(data.data(), DWORD(data.size()), clip);
}

bool Sound::FromWav(const uint8_t* data, unsigned long size, Clip& clip)
{
    if (!data || size < 12 || memcmp(data, "RIFF", 4) || memcmp(data + 8, "WAVE", 4))
        return false;
    bool format = false;
    for (DWORD at = 12; at + 8 <= size;)
    {
        uint32_t length = 0;
        memcpy(&length, data + at + 4, 4);
        const uint8_t* body = data + at + 8;
        if (at + 8 + length > size)
            break;
        if (!memcmp(data + at, "fmt ", 4) && length >= 16)
        {
            uint16_t tag = 0, channels = 0, bits = 0;
            uint32_t rate = 0;
            memcpy(&tag, body, 2);
            memcpy(&channels, body + 2, 2);
            memcpy(&rate, body + 4, 4);
            memcpy(&bits, body + 14, 2);
            if (tag != WAVE_FORMAT_PCM || bits != 16 || !channels || channels > 2)
                return false;
            clip.channels = channels;
            clip.rate = int(rate);
            format = true;
        }
        else if (!memcmp(data + at, "data", 4) && format)
        {
            clip.samples.resize(length / 2);
            memcpy(clip.samples.data(), body, clip.samples.size() * 2);
            return !clip.samples.empty();
        }
        at += 8 + length + (length & 1);
    }
    return false;
}

Sound::Clip Sound::Reversed(const Clip& clip)
{
    Clip r = clip;
    const size_t frames = clip.Frames();
    for (size_t f = 0; f < frames; ++f)
        for (int c = 0; c < clip.channels; ++c)
            r.samples[f * clip.channels + c] = clip.samples[(frames - 1 - f) * clip.channels + c];
    return r;
}

struct Sound::Voice::State
{
    std::mutex lock;
    std::condition_variable wake;
    std::thread worker;
    bool quit = false;

    // What the game asked for last (read by the worker).
    bool pending = false;
    const Clip* clip = nullptr;
    size_t from = 0;
    float volume = 1.f;

    // What is being heard (read by the game: Position, Playing).
    const Clip* heard = nullptr;
    size_t heardFrom = 0;
    LARGE_INTEGER started{};

    // The worker's own.
    HWAVEOUT device = nullptr;
    WAVEFORMATEX format{};
    WAVEHDR header{};
    std::vector<int16_t> buffer;

    void Close()
    {
        if (!device)
            return;
        waveOutReset(device);
        if (header.dwFlags & WHDR_PREPARED)
            waveOutUnprepareHeader(device, &header, sizeof(header));
        waveOutClose(device);
        device = nullptr;
        header = {};
    }

    void Start(const Clip* c, size_t at, float gain)
    {
        if (device)
        {
            waveOutReset(device);
            if (header.dwFlags & WHDR_PREPARED)
                waveOutUnprepareHeader(device, &header, sizeof(header));
            header = {};
        }
        if (!c || at >= c->Frames())
            return;
        if (device && (format.nChannels != c->channels || int(format.nSamplesPerSec) != c->rate))
            Close();
        if (!device)
        {
            format.wFormatTag = WAVE_FORMAT_PCM;
            format.nChannels = WORD(c->channels);
            format.nSamplesPerSec = DWORD(c->rate);
            format.wBitsPerSample = 16;
            format.nBlockAlign = WORD(c->channels * 2);
            format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
            const MMRESULT r = waveOutOpen(&device, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL);
            if (r != MMSYSERR_NOERROR)
            {
                Log::Write("Sound: waveOutOpen failed (%u)", r);
                device = nullptr;
                return;
            }
        }
        const size_t first = at * c->channels;
        buffer.assign(c->samples.begin() + first, c->samples.end());
        for (int16_t& s : buffer)
            s = int16_t(std::clamp(int(s * gain), -32768, 32767));
        header.lpData = reinterpret_cast<LPSTR>(buffer.data());
        header.dwBufferLength = DWORD(buffer.size() * 2);
        if (waveOutPrepareHeader(device, &header, sizeof(header)) == MMSYSERR_NOERROR)
            waveOutWrite(device, &header, sizeof(header));
    }

    void Run()
    {
        std::unique_lock guard(lock);
        while (!quit)
        {
            wake.wait(guard, [this] { return quit || pending; });
            if (quit)
                break;
            pending = false;
            const Clip* c = clip;
            const size_t at = from;
            const float gain = volume;
            guard.unlock();
            Start(c, at, gain);
            guard.lock();
        }
        guard.unlock();
        Close();
    }
};

Sound::Voice::Voice() : m_state(std::make_unique<State>())
{
    m_state->worker = std::thread([s = m_state.get()] { s->Run(); });
}

Sound::Voice::~Voice()
{
    {
        std::lock_guard guard(m_state->lock);
        m_state->quit = true;
    }
    m_state->wake.notify_one();
    if (m_state->worker.joinable())
        m_state->worker.join();
}

void Sound::Voice::Play(const Clip* clip, size_t from, float volume)
{
    {
        std::lock_guard guard(m_state->lock);
        m_state->pending = true;
        m_state->clip = clip;
        m_state->from = from;
        m_state->volume = std::clamp(volume, 0.f, 1.f);
        m_state->heard = clip;
        m_state->heardFrom = from;
        QueryPerformanceCounter(&m_state->started);
    }
    m_state->wake.notify_one();
}

void Sound::Voice::Stop()
{
    Play(nullptr, 0, 0.f);
}

size_t Sound::Voice::Position() const
{
    std::lock_guard guard(m_state->lock);
    if (!m_state->heard)
        return 0;
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    const double seconds = double(now.QuadPart - m_state->started.QuadPart) / double(frequency.QuadPart);
    return (std::min)(m_state->heard->Frames(), m_state->heardFrom + size_t(seconds * m_state->heard->rate));
}

bool Sound::Voice::Playing() const
{
    const size_t at = Position();
    std::lock_guard guard(m_state->lock);
    return m_state->heard && at < m_state->heard->Frames();
}
