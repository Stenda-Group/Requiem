#include "Screenshot.h"
#include "UiScale.h"
#include "Game.h"
#include "Log.h"
#include "Settings.h"

#include <windows.h>
#include <cstdio>
#include <string>
#include <vector>

namespace
{
    bool g_requested = false;
    bool g_autoDone = false;

    std::wstring FileName()
    {
        const std::wstring folder = Game::RequiemFolder() + L"\\screenshots";
        CreateDirectoryW(folder.c_str(), nullptr);
        SYSTEMTIME t;
        GetLocalTime(&t);
        wchar_t name[64];
        swprintf_s(name, L"\\requiem_%04d%02d%02d_%02d%02d%02d_%03d.bmp", t.wYear, t.wMonth, t.wDay, t.wHour,
                   t.wMinute, t.wSecond, t.wMilliseconds);
        return folder + name;
    }

    bool WriteBmp(const std::wstring& path, const D3DLOCKED_RECT& locked, UINT width, UINT height)
    {
        const UINT row = (width * 3 + 3) & ~3u;
        BITMAPFILEHEADER header{};
        BITMAPINFOHEADER info{};
        header.bfType = 0x4D42;
        header.bfOffBits = sizeof(header) + sizeof(info);
        header.bfSize = header.bfOffBits + row * height;
        info.biSize = sizeof(info);
        info.biWidth = static_cast<LONG>(width);
        info.biHeight = static_cast<LONG>(height); // bottom-up
        info.biPlanes = 1;
        info.biBitCount = 24;
        info.biCompression = BI_RGB;

        FILE* f = _wfopen(path.c_str(), L"wb");
        if (!f)
            return false;
        fwrite(&header, sizeof(header), 1, f);
        fwrite(&info, sizeof(info), 1, f);
        std::vector<uint8_t> buffer(row, 0);
        for (UINT y = height; y-- > 0;)
        {
            const auto* source = static_cast<const uint8_t*>(locked.pBits) + size_t(y) * locked.Pitch;
            for (UINT x = 0; x < width; ++x)
            {
                buffer[x * 3 + 0] = source[x * 4 + 0];
                buffer[x * 3 + 1] = source[x * 4 + 1];
                buffer[x * 3 + 2] = source[x * 4 + 2];
            }
            fwrite(buffer.data(), 1, row, f);
        }
        fclose(f);
        return true;
    }

    void Take(IDirect3DDevice9* device, IDirect3DSurface9* backBuffer)
    {
        D3DSURFACE_DESC desc{};
        backBuffer->GetDesc(&desc);
        if (desc.Format != D3DFMT_X8R8G8B8 && desc.Format != D3DFMT_A8R8G8B8)
        {
            Log::Write("Screenshot: format %d is not supported", desc.Format);
            return;
        }

        // A multisampled buffer cannot be read directly: resolve it first.
        IDirect3DSurface9* source = backBuffer;
        IDirect3DSurface9* resolved = nullptr;
        if (desc.MultiSampleType != D3DMULTISAMPLE_NONE)
        {
            if (FAILED(device->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE, 0,
                                                  FALSE, &resolved, nullptr)) ||
                FAILED(device->StretchRect(backBuffer, nullptr, resolved, nullptr, D3DTEXF_NONE)))
            {
                Log::Write("Screenshot: could not resolve antialiasing");
                if (resolved)
                    resolved->Release();
                return;
            }
            source = resolved;
        }

        IDirect3DSurface9* memory = nullptr;
        if (SUCCEEDED(device->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM,
                                                          &memory, nullptr)) &&
            SUCCEEDED(device->GetRenderTargetData(source, memory)))
        {
            D3DLOCKED_RECT locked{};
            if (SUCCEEDED(memory->LockRect(&locked, nullptr, D3DLOCK_READONLY)))
            {
                const std::wstring path = FileName();
                const bool ok = WriteBmp(path, locked, desc.Width, desc.Height);
                memory->UnlockRect();
                Log::Write("Screenshot %ux%u: %s", desc.Width, desc.Height, ok ? "saved" : "could not write the file");
            }
        }
        else
            Log::Write("Screenshot: could not read the back buffer");

        if (memory)
            memory->Release();
        if (resolved)
            resolved->Release();
    }
}

void Screenshot::Request()
{
    UiScale::Probe();
    g_requested = true;
}

void Screenshot::AfterFrame(IDirect3DDevice9* device, IDirect3DSurface9* backBuffer, unsigned long long frame)
{
    // tools\test.ps1 asks for its screenshot through this event, not a key: any key it
    // pressed (F12, Scroll Lock…) was also taken by Steam or a capture tool running alongside.
    static const HANDLE testRequest = CreateEventW(nullptr, FALSE, FALSE, L"Local\\RequiemScreenshot");
    if (testRequest && WaitForSingleObject(testRequest, 0) == WAIT_OBJECT_0)
        Request();
    const int autoFrame = Config::Get().autoScreenshotFrame;
    if (autoFrame > 0 && !g_autoDone && frame >= static_cast<unsigned long long>(autoFrame))
    {
        g_autoDone = true;
        g_requested = true;
    }
    if (!g_requested || !backBuffer)
        return;
    g_requested = false;
    Take(device, backBuffer);
}
