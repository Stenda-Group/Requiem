#include "Muffle.h"
#include "Instinct.h"
#include "Log.h"
#include "Settings.h"

#include <MinHook.h>
#include <windows.h>
#include <audioclient.h>
#include <intrin.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <cmath>
#include <cstring>
#include <mutex>

#pragma intrinsic(_ReturnAddress)

namespace
{
    // Slots in the tables of IAudioClient and IAudioRenderClient.
    constexpr int VT_CLIENT_INITIALIZE = 3;
    constexpr int VT_CLIENT_GET_SERVICE = 14;
    constexpr int VT_RENDER_GET_BUFFER = 3;
    constexpr int VT_RENDER_RELEASE_BUFFER = 4;

    // At full strength: the highs cut above this frequency, and the volume this much lower.
    constexpr float CUTOFF_FULL = 900.f;    // Hz
    constexpr float CUTOFF_OPEN = 20000.f;  // Hz, no audible effect
    constexpr float GAIN_FULL = 0.5f;       // -6 dB
    constexpr int MAX_CHANNELS = 8;

    struct Format
    {
        int channels = 0;
        int rate = 0;
        bool floating = false; // 32-bit float, else 16-bit integer
        bool Known() const { return channels > 0 && channels <= MAX_CHANNELS && rate > 0; }
    };

    // The stream DirectSound renders to: its client, its render client, its format, and the
    // filter's state (one biquad per channel).
    struct Stream
    {
        void* client = nullptr;
        void* render = nullptr;
        Format format;
        BYTE* data = nullptr;
        float z1[MAX_CHANNELS] = {};
        float z2[MAX_CHANNELS] = {};
        bool active = false;
    };

    std::mutex g_lock;
    Stream g_streams[4];
    Format g_mixFormat; // the device's, for a stream opened before Requiem was there
    bool g_toldUnknown = false;

    using FnInitialize = HRESULT(STDMETHODCALLTYPE*)(void*, AUDCLNT_SHAREMODE, DWORD, REFERENCE_TIME, REFERENCE_TIME,
                                                     const WAVEFORMATEX*, LPCGUID);
    using FnGetService = HRESULT(STDMETHODCALLTYPE*)(void*, REFIID, void**);
    using FnGetBuffer = HRESULT(STDMETHODCALLTYPE*)(void*, UINT32, BYTE**);
    using FnReleaseBuffer = HRESULT(STDMETHODCALLTYPE*)(void*, UINT32, DWORD);
    FnInitialize o_Initialize = nullptr;
    FnGetService o_GetService = nullptr;
    FnGetBuffer o_GetBuffer = nullptr;
    FnReleaseBuffer o_ReleaseBuffer = nullptr;

    // Whether "address" lies in the module that mixes DirectSound: Windows' dsound.dll, or,
    // with the 3D sound on, OpenAL Soft (dsoal-aldrv.dll), which plays what DSOAL hands it.
    bool FromDirectSound(void* address)
    {
        HMODULE module = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                static_cast<LPCWSTR>(address), &module))
            return false;
        const HMODULE openal = GetModuleHandleW(L"dsoal-aldrv.dll");
        return module == (openal ? openal : GetModuleHandleW(L"dsound.dll"));
    }

    Format Read(const WAVEFORMATEX* f)
    {
        Format r;
        if (!f)
            return r;
        bool floating = f->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
        bool pcm = f->wFormatTag == WAVE_FORMAT_PCM;
        if (f->wFormatTag == WAVE_FORMAT_EXTENSIBLE && f->cbSize >= 22)
        {
            const auto* x = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(f);
            floating = x->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
            pcm = x->SubFormat == KSDATAFORMAT_SUBTYPE_PCM;
        }
        if ((floating && f->wBitsPerSample == 32) || (pcm && f->wBitsPerSample == 16))
        {
            r.channels = f->nChannels;
            r.rate = int(f->nSamplesPerSec);
            r.floating = floating;
        }
        return r;
    }

    Stream* Find(void* render) // under g_lock
    {
        for (Stream& s : g_streams)
            if (s.render && s.render == render)
                return &s;
        return nullptr;
    }

    HRESULT STDMETHODCALLTYPE h_Initialize(void* self, AUDCLNT_SHAREMODE mode, DWORD flags, REFERENCE_TIME duration,
                                           REFERENCE_TIME period, const WAVEFORMATEX* format, LPCGUID session)
    {
        void* caller = _ReturnAddress();
        const HRESULT hr = o_Initialize(self, mode, flags, duration, period, format, session);
        if (SUCCEEDED(hr) && FromDirectSound(caller))
        {
            std::lock_guard guard(g_lock);
            for (Stream& s : g_streams)
                if (!s.client || s.client == self || &s == &g_streams[3])
                {
                    s = Stream{};
                    s.client = self;
                    s.format = Read(format);
                    Log::Write("Muffle: DirectSound's stream, %d channel(s) at %d Hz, %s", s.format.channels,
                               s.format.rate, s.format.Known() ? (s.format.floating ? "float" : "16-bit") : "not handled");
                    break;
                }
        }
        return hr;
    }

    HRESULT STDMETHODCALLTYPE h_GetService(void* self, REFIID riid, void** service)
    {
        const HRESULT hr = o_GetService(self, riid, service);
        if (SUCCEEDED(hr) && service && *service && riid == __uuidof(IAudioRenderClient))
        {
            std::lock_guard guard(g_lock);
            for (Stream& s : g_streams)
                if (s.client == self)
                    s.render = *service;
        }
        return hr;
    }

    HRESULT STDMETHODCALLTYPE h_GetBuffer(void* self, UINT32 frames, BYTE** data)
    {
        void* caller = _ReturnAddress();
        const HRESULT hr = o_GetBuffer(self, frames, data);
        if (FAILED(hr) || !data)
            return hr;
        std::lock_guard guard(g_lock);
        Stream* s = Find(self);
        if (!s && FromDirectSound(caller))
        {
            // A stream opened before Requiem's hooks: the device's own format is DirectSound's.
            for (Stream& free : g_streams)
                if (!free.client && !free.render)
                {
                    free = Stream{};
                    free.render = self;
                    free.format = g_mixFormat;
                    s = &free;
                    Log::Write("Muffle: DirectSound's stream found playing, taken as %d channel(s) at %d Hz",
                               free.format.channels, free.format.rate);
                    break;
                }
        }
        if (s)
            s->data = *data;
        return hr;
    }

    // RBJ low-pass, Q = 1/sqrt(2), as transposed direct form II.
    void Filter(Stream& s, UINT32 frames, float strength)
    {
        const Format& f = s.format;
        const float cutoff = CUTOFF_OPEN * std::pow(CUTOFF_FULL / CUTOFF_OPEN, strength);
        const float w = 2.f * 3.14159265f * (std::min)(cutoff, 0.45f * f.rate) / f.rate;
        const float alpha = std::sin(w) / (2.f * 0.70710678f);
        const float c = std::cos(w);
        const float a0 = 1.f + alpha;
        const float b0 = (1.f - c) * 0.5f / a0, b1 = (1.f - c) / a0, b2 = b0;
        const float a1 = -2.f * c / a0, a2 = (1.f - alpha) / a0;
        const float gain = 1.f + (GAIN_FULL - 1.f) * strength;

        for (UINT32 i = 0; i < frames; ++i)
            for (int ch = 0; ch < f.channels; ++ch)
            {
                const size_t at = size_t(i) * f.channels + ch;
                float x;
                if (f.floating)
                    x = reinterpret_cast<float*>(s.data)[at];
                else
                    x = reinterpret_cast<int16_t*>(s.data)[at] / 32768.f;
                const float y = b0 * x + s.z1[ch];
                s.z1[ch] = b1 * x - a1 * y + s.z2[ch];
                s.z2[ch] = b2 * x - a2 * y;
                const float out = y * gain;
                if (f.floating)
                    reinterpret_cast<float*>(s.data)[at] = out;
                else
                    reinterpret_cast<int16_t*>(s.data)[at] =
                        int16_t((std::max)(-32768.f, (std::min)(32767.f, out * 32768.f)));
            }
    }

    HRESULT STDMETHODCALLTYPE h_ReleaseBuffer(void* self, UINT32 frames, DWORD flags)
    {
        const float strength = Instinct::Strength() * (std::max)(0.f, (std::min)(1.f, Config::Get().instinctMuffle));
        {
            std::lock_guard guard(g_lock);
            Stream* s = Find(self);
            if (s && s->data && frames)
            {
                if (!s->format.Known())
                {
                    if (!g_toldUnknown)
                        Log::Write("Muffle: DirectSound's format is not handled, the sound stays as it is");
                    g_toldUnknown = true;
                }
                else if (strength > 0.001f && !(flags & AUDCLNT_BUFFERFLAGS_SILENT))
                {
                    Filter(*s, frames, strength);
                    if (!s->active)
                        Log::Write("Muffle: on (%.2f)", strength);
                    s->active = true;
                }
                else if (s->active)
                {
                    // Back to the plain sound: the filter starts afresh next time.
                    std::memset(s->z1, 0, sizeof(s->z1));
                    std::memset(s->z2, 0, sizeof(s->z2));
                    s->active = false;
                }
            }
            if (s)
                s->data = nullptr;
        }
        return o_ReleaseBuffer(self, frames, flags);
    }

    bool Hook(void* target, void* detour, void** original, const char* name)
    {
        MH_STATUS st = MH_CreateHook(target, detour, original);
        if (st == MH_OK)
            st = MH_EnableHook(target);
        Log::Write("Hook %-34s %s (%s)", name, st == MH_OK ? "installed" : "FAILED", MH_StatusToString(st));
        return st == MH_OK;
    }
}

bool Muffle::Install()
{
    // A client of Requiem's own, only to reach the tables every client of the process shares.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioClient* client = nullptr;
    IAudioRenderClient* render = nullptr;
    WAVEFORMATEX* mix = nullptr;
    bool ok = false;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                   reinterpret_cast<void**>(&enumerator))) &&
        SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) &&
        SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client))) &&
        SUCCEEDED(client->GetMixFormat(&mix)) &&
        SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 10000000, 0, mix, nullptr)) &&
        SUCCEEDED(client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&render))))
    {
        g_mixFormat = Read(mix);
        void** clientTable = *reinterpret_cast<void***>(client);
        void** renderTable = *reinterpret_cast<void***>(render);
        ok = Hook(clientTable[VT_CLIENT_INITIALIZE], reinterpret_cast<void*>(&h_Initialize),
                  reinterpret_cast<void**>(&o_Initialize), "IAudioClient::Initialize") &&
             Hook(clientTable[VT_CLIENT_GET_SERVICE], reinterpret_cast<void*>(&h_GetService),
                  reinterpret_cast<void**>(&o_GetService), "IAudioClient::GetService") &&
             Hook(renderTable[VT_RENDER_GET_BUFFER], reinterpret_cast<void*>(&h_GetBuffer),
                  reinterpret_cast<void**>(&o_GetBuffer), "IAudioRenderClient::GetBuffer") &&
             Hook(renderTable[VT_RENDER_RELEASE_BUFFER], reinterpret_cast<void*>(&h_ReleaseBuffer),
                  reinterpret_cast<void**>(&o_ReleaseBuffer), "IAudioRenderClient::ReleaseBuffer");
    }
    else
        Log::Write("Muffle: no audio device to reach WASAPI's tables");
    if (render)
        render->Release();
    if (client)
        client->Release();
    if (mix)
        CoTaskMemFree(mix);
    if (device)
        device->Release();
    if (enumerator)
        enumerator->Release();
    if (SUCCEEDED(com))
        CoUninitialize();
    return ok;
}
