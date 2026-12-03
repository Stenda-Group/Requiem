#include "Textures.h"
#include "Game.h"
#include "Log.h"
#include "Settings.h"

#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace
{
    // Private data attached to the game's textures: "seen" (the hash, the work is done)
    // and the replacement (an IUnknown: released with the texture).
    const GUID GUID_SEEN = {0x5265716d, 0x6969, 0x4e01, {0x9a, 0x01, 0x52, 0x45, 0x51, 0x55, 0x49, 0x45}};
    const GUID GUID_REPLACEMENT = {0x5265716d, 0x6969, 0x4e02, {0x9a, 0x02, 0x52, 0x45, 0x51, 0x55, 0x49, 0x45}};

    std::mutex g_lock;
    std::wstring g_dumpFolder, g_replaceFolder;
    std::unordered_set<uint64_t> g_available; // hashes found in the replace folder
    std::unordered_set<uint64_t> g_dumped;    // hashes already in the dump folder
    Textures::Stats g_stats;

    // ---------------------------------------------------------------- DDS

    constexpr uint32_t DDS_MAGIC = 0x20534444; // "DDS "
    constexpr uint32_t DDSD_CAPS = 0x1, DDSD_HEIGHT = 0x2, DDSD_WIDTH = 0x4, DDSD_PITCH = 0x8,
                       DDSD_PIXELFORMAT = 0x1000, DDSD_MIPMAPCOUNT = 0x20000, DDSD_LINEARSIZE = 0x80000;
    constexpr uint32_t DDPF_ALPHAPIXELS = 0x1, DDPF_ALPHA = 0x2, DDPF_FOURCC = 0x4, DDPF_RGB = 0x40,
                       DDPF_LUMINANCE = 0x20000;
    constexpr uint32_t DDSCAPS_TEXTURE = 0x1000, DDSCAPS_COMPLEX = 0x8, DDSCAPS_MIPMAP = 0x400000;

#pragma pack(push, 1)
    struct DdsPixelFormat
    {
        uint32_t size, flags, fourCC, bitCount, rMask, gMask, bMask, aMask;
    };
    struct DdsHeader
    {
        uint32_t size, flags, height, width, pitchOrLinearSize, depth, mipMapCount, reserved1[11];
        DdsPixelFormat format;
        uint32_t caps, caps2, caps3, caps4, reserved2;
    };
#pragma pack(pop)
    static_assert(sizeof(DdsHeader) == 124, "DDS header");

    // How a format is laid out: block-compressed (4x4 blocks of "block" bytes) or
    // "bytes" per pixel, and how a DDS file describes it.
    struct Layout
    {
        D3DFORMAT format;
        uint32_t block;       // bytes per 4x4 block, 0 if not compressed
        uint32_t bytes;       // bytes per pixel otherwise
        DdsPixelFormat dds;
    };
    const Layout LAYOUTS[] = {
        {D3DFMT_DXT1, 8, 0, {32, DDPF_FOURCC, MAKEFOURCC('D', 'X', 'T', '1'), 0, 0, 0, 0, 0}},
        {D3DFMT_DXT2, 16, 0, {32, DDPF_FOURCC, MAKEFOURCC('D', 'X', 'T', '2'), 0, 0, 0, 0, 0}},
        {D3DFMT_DXT3, 16, 0, {32, DDPF_FOURCC, MAKEFOURCC('D', 'X', 'T', '3'), 0, 0, 0, 0, 0}},
        {D3DFMT_DXT4, 16, 0, {32, DDPF_FOURCC, MAKEFOURCC('D', 'X', 'T', '4'), 0, 0, 0, 0, 0}},
        {D3DFMT_DXT5, 16, 0, {32, DDPF_FOURCC, MAKEFOURCC('D', 'X', 'T', '5'), 0, 0, 0, 0, 0}},
        {D3DFMT_A8R8G8B8, 0, 4, {32, DDPF_RGB | DDPF_ALPHAPIXELS, 0, 32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000}},
        {D3DFMT_X8R8G8B8, 0, 4, {32, DDPF_RGB, 0, 32, 0xFF0000, 0xFF00, 0xFF, 0}},
        {D3DFMT_R5G6B5, 0, 2, {32, DDPF_RGB, 0, 16, 0xF800, 0x7E0, 0x1F, 0}},
        {D3DFMT_X1R5G5B5, 0, 2, {32, DDPF_RGB, 0, 16, 0x7C00, 0x3E0, 0x1F, 0}},
        {D3DFMT_A1R5G5B5, 0, 2, {32, DDPF_RGB | DDPF_ALPHAPIXELS, 0, 16, 0x7C00, 0x3E0, 0x1F, 0x8000}},
        {D3DFMT_A4R4G4B4, 0, 2, {32, DDPF_RGB | DDPF_ALPHAPIXELS, 0, 16, 0xF00, 0xF0, 0xF, 0xF000}},
        {D3DFMT_L8, 0, 1, {32, DDPF_LUMINANCE, 0, 8, 0xFF, 0, 0, 0}},
        {D3DFMT_A8L8, 0, 2, {32, DDPF_LUMINANCE | DDPF_ALPHAPIXELS, 0, 16, 0xFF, 0, 0, 0xFF00}},
        {D3DFMT_A8, 0, 1, {32, DDPF_ALPHA, 0, 8, 0, 0, 0, 0xFF}},
    };

    const Layout* LayoutOf(D3DFORMAT format)
    {
        for (const auto& layout : LAYOUTS)
            if (layout.format == format)
                return &layout;
        return nullptr;
    }

    const Layout* LayoutOf(const DdsPixelFormat& pf)
    {
        for (const auto& layout : LAYOUTS)
        {
            const DdsPixelFormat& l = layout.dds;
            if ((pf.flags & DDPF_FOURCC) && (l.flags & DDPF_FOURCC) && pf.fourCC == l.fourCC)
                return &layout;
            if (!(pf.flags & DDPF_FOURCC) && !(l.flags & DDPF_FOURCC) && pf.bitCount == l.bitCount &&
                pf.rMask == l.rMask && pf.gMask == l.gMask && pf.bMask == l.bMask &&
                (pf.flags & DDPF_ALPHAPIXELS ? pf.aMask : 0) == l.aMask)
                return &layout;
        }
        return nullptr;
    }

    // Rows of a level and bytes per row (a row of 4x4 blocks when compressed).
    void Rows(const Layout& layout, uint32_t width, uint32_t height, uint32_t& rows, uint32_t& rowBytes)
    {
        if (layout.block)
        {
            rows = (std::max)(1u, (height + 3) / 4);
            rowBytes = (std::max)(1u, (width + 3) / 4) * layout.block;
        }
        else
        {
            rows = height;
            rowBytes = width * layout.bytes;
        }
    }

    std::wstring HashName(uint64_t hash)
    {
        wchar_t name[32];
        swprintf_s(name, L"%016llx.dds", static_cast<unsigned long long>(hash));
        return name;
    }

    bool ParseHashName(const wchar_t* file, uint64_t& hash)
    {
        if (wcslen(file) != 20 || _wcsicmp(file + 16, L".dds") != 0)
            return false;
        wchar_t* end = nullptr;
        hash = _wcstoui64(file, &end, 16);
        return end == file + 16;
    }

    void Index(const std::wstring& folder, std::unordered_set<uint64_t>& into)
    {
        WIN32_FIND_DATAW found{};
        HANDLE search = FindFirstFileW((folder + L"\\*.dds").c_str(), &found);
        if (search == INVALID_HANDLE_VALUE)
            return;
        do
        {
            uint64_t hash = 0;
            if (ParseHashName(found.cFileName, hash))
                into.insert(hash);
        } while (FindNextFileW(search, &found));
        FindClose(search);
    }

    // ---------------------------------------------------------------- dump

    void Dump(uint64_t hash, const Layout& layout, uint32_t width, uint32_t height, const std::vector<uint8_t>& data)
    {
        DdsHeader header{};
        header.size = sizeof(header);
        header.flags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT |
                       (layout.block ? DDSD_LINEARSIZE : DDSD_PITCH);
        header.width = width;
        header.height = height;
        uint32_t rows = 0, rowBytes = 0;
        Rows(layout, width, height, rows, rowBytes);
        header.pitchOrLinearSize = layout.block ? rows * rowBytes : rowBytes;
        header.mipMapCount = 1;
        header.format = layout.dds;
        header.caps = DDSCAPS_TEXTURE;
        const std::wstring path = g_dumpFolder + L"\\" + HashName(hash);
        FILE* file = nullptr;
        if (_wfopen_s(&file, path.c_str(), L"wb") != 0 || !file)
            return;
        fwrite(&DDS_MAGIC, 4, 1, file);
        fwrite(&header, sizeof(header), 1, file);
        fwrite(data.data(), 1, data.size(), file);
        fclose(file);
        ++g_stats.dumped;
    }

    // ---------------------------------------------------------------- replace

    std::vector<uint8_t> ReadFile(const std::wstring& path)
    {
        std::vector<uint8_t> bytes;
        FILE* file = nullptr;
        if (_wfopen_s(&file, path.c_str(), L"rb") != 0 || !file)
            return bytes;
        fseek(file, 0, SEEK_END);
        const long size = ftell(file);
        fseek(file, 0, SEEK_SET);
        if (size > 0)
        {
            bytes.resize(size);
            if (fread(bytes.data(), 1, size, file) != static_cast<size_t>(size))
                bytes.clear();
        }
        fclose(file);
        return bytes;
    }

    // A DDS file (DXT1/3/5 or an uncompressed format of the table, with its mip levels)
    // as a managed texture.
    IDirect3DTexture9* Load(IDirect3DDevice9* device, uint64_t hash, double& megabytes)
    {
        const std::wstring path = g_replaceFolder + L"\\" + HashName(hash);
        const std::vector<uint8_t> file = ReadFile(path);
        if (file.size() < 4 + sizeof(DdsHeader) || *reinterpret_cast<const uint32_t*>(file.data()) != DDS_MAGIC)
        {
            Log::Write("Texture %016llx: not a DDS file", static_cast<unsigned long long>(hash));
            return nullptr;
        }
        const auto* header = reinterpret_cast<const DdsHeader*>(file.data() + 4);
        const Layout* layout = LayoutOf(header->format);
        if (!layout || header->width == 0 || header->height == 0)
        {
            Log::Write("Texture %016llx: unsupported DDS format", static_cast<unsigned long long>(hash));
            return nullptr;
        }
        const uint32_t levels = (std::max)(1u, header->mipMapCount);
        IDirect3DTexture9* texture = nullptr;
        if (FAILED(device->CreateTexture(header->width, header->height, levels, 0, layout->format, D3DPOOL_MANAGED,
                                         &texture, nullptr)))
        {
            Log::Write("Texture %016llx: CreateTexture failed (%ux%u)", static_cast<unsigned long long>(hash),
                       header->width, header->height);
            return nullptr;
        }
        size_t offset = 4 + sizeof(DdsHeader);
        uint32_t width = header->width, height = header->height;
        for (uint32_t level = 0; level < levels; ++level)
        {
            uint32_t rows = 0, rowBytes = 0;
            Rows(*layout, width, height, rows, rowBytes);
            if (offset + size_t(rows) * rowBytes > file.size())
            {
                Log::Write("Texture %016llx: file too short at level %u", static_cast<unsigned long long>(hash), level);
                texture->Release();
                return nullptr;
            }
            D3DLOCKED_RECT locked{};
            if (SUCCEEDED(texture->LockRect(level, &locked, nullptr, 0)))
            {
                for (uint32_t row = 0; row < rows; ++row)
                    std::memcpy(static_cast<uint8_t*>(locked.pBits) + size_t(row) * locked.Pitch,
                                file.data() + offset + size_t(row) * rowBytes, rowBytes);
                texture->UnlockRect(level);
            }
            offset += size_t(rows) * rowBytes;
            width = (std::max)(1u, width / 2);
            height = (std::max)(1u, height / 2);
        }
        megabytes = (file.size() - 4 - sizeof(DdsHeader)) / (1024.0 * 1024.0);
        return texture;
    }

    // ---------------------------------------------------------------- identify

    void MarkSeen(IDirect3DBaseTexture9* texture, uint64_t hash)
    {
        texture->SetPrivateData(GUID_SEEN, &hash, sizeof(hash), 0);
    }

    void Examine(IDirect3DBaseTexture9* base)
    {
        if (base->GetType() != D3DRTYPE_TEXTURE)
        {
            MarkSeen(base, 0);
            return;
        }
        auto* texture = static_cast<IDirect3DTexture9*>(base);
        D3DSURFACE_DESC desc{};
        const Layout* layout = nullptr;
        if (FAILED(texture->GetLevelDesc(0, &desc)) || desc.Pool == D3DPOOL_DEFAULT ||
            (desc.Usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL | D3DUSAGE_DYNAMIC)) ||
            !(layout = LayoutOf(desc.Format)))
        {
            // Render targets and the like change every frame: never identified.
            MarkSeen(base, 0);
            return;
        }
        uint32_t rows = 0, rowBytes = 0;
        Rows(*layout, desc.Width, desc.Height, rows, rowBytes);
        D3DLOCKED_RECT locked{};
        if (FAILED(texture->LockRect(0, &locked, nullptr, D3DLOCK_READONLY | D3DLOCK_NOSYSLOCK)))
        {
            MarkSeen(base, 0);
            return;
        }
        // FNV-1a 64 over the size, the format and the pixels (rows without their padding).
        uint64_t hash = 0xcbf29ce484222325ull;
        auto mix = [&hash](const uint8_t* p, size_t n) {
            for (size_t i = 0; i < n; ++i)
                hash = (hash ^ p[i]) * 0x100000001b3ull;
        };
        const uint32_t key[3] = {desc.Width, desc.Height, static_cast<uint32_t>(desc.Format)};
        mix(reinterpret_cast<const uint8_t*>(key), sizeof(key));
        std::vector<uint8_t> copy;
        const bool dump = Config::Get().dumpTextures;
        std::unique_lock<std::mutex> guard(g_lock);
        const bool wantCopy = dump; // decided again below once the hash is known
        if (wantCopy)
            copy.reserve(size_t(rows) * rowBytes);
        for (uint32_t row = 0; row < rows; ++row)
        {
            const uint8_t* p = static_cast<const uint8_t*>(locked.pBits) + size_t(row) * locked.Pitch;
            mix(p, rowBytes);
            if (wantCopy)
                copy.insert(copy.end(), p, p + rowBytes);
        }
        texture->UnlockRect(0);
        if (hash == 0)
            hash = 1;
        ++g_stats.seen;

        if (dump && g_dumped.insert(hash).second)
            Dump(hash, *layout, desc.Width, desc.Height, copy);

        static bool budgetReached = false;
        if (Config::Get().replaceTextures && g_available.count(hash) && !budgetReached &&
            g_stats.replacedMegabytes >= Config::Get().textureBudget)
        {
            budgetReached = true;
            ++g_stats.overBudget;
            Log::Write("Textures: budget of %d MB reached, the next ones keep the game's own picture",
                       Config::Get().textureBudget);
        }
        else if (budgetReached && g_available.count(hash))
            ++g_stats.overBudget;
        if (Config::Get().replaceTextures && g_available.count(hash) && !budgetReached)
        {
            IDirect3DDevice9* device = nullptr;
            texture->GetDevice(&device);
            double megabytes = 0.0;
            IDirect3DTexture9* replacement = device ? Load(device, hash, megabytes) : nullptr;
            if (device)
                device->Release();
            if (replacement)
            {
                // With D3DSPD_IUNKNOWN, the data IS the interface pointer (Direct3D AddRefs
                // it, and Releases it with the texture), not the address of a pointer.
                IUnknown* unknown = replacement;
                if (SUCCEEDED(base->SetPrivateData(GUID_REPLACEMENT, unknown, sizeof(unknown), D3DSPD_IUNKNOWN)))
                {
                    ++g_stats.replaced;
                    g_stats.replacedMegabytes += megabytes;
                    if (g_stats.replaced <= 400)
                        Log::Write("Texture %016llx (%ux%u, format %u) replaced (%.1f MB)",
                                   static_cast<unsigned long long>(hash), desc.Width, desc.Height,
                                   static_cast<unsigned>(desc.Format), megabytes);
                }
                replacement->Release(); // the private data holds it now
            }
        }
        guard.unlock();
        MarkSeen(base, hash);
    }
}

void Textures::Install()
{
    const std::wstring root = Game::RequiemFolder() + L"\\textures";
    g_dumpFolder = root + L"\\dump";
    g_replaceFolder = root + L"\\replace";
    CreateDirectoryW(root.c_str(), nullptr);
    CreateDirectoryW(g_replaceFolder.c_str(), nullptr);
    const Settings& settings = Config::Get();
    if (settings.dumpTextures)
    {
        CreateDirectoryW(g_dumpFolder.c_str(), nullptr);
        Index(g_dumpFolder, g_dumped);
    }
    Index(g_replaceFolder, g_available);
    g_stats.available = static_cast<unsigned>(g_available.size());
    Log::Write("Textures: %u replacement(s) in textures\\replace%s%s", g_stats.available,
               settings.replaceTextures ? "" : " (replacement off)",
               settings.dumpTextures ? ", dump on" : "");
}

IDirect3DBaseTexture9* Textures::Substitute(IDirect3DBaseTexture9* texture)
{
    if (!texture)
        return texture;
    IUnknown* replacement = nullptr;
    DWORD size = sizeof(replacement);
    if (SUCCEEDED(texture->GetPrivateData(GUID_REPLACEMENT, &replacement, &size)) && replacement)
    {
        replacement->Release(); // GetPrivateData added a reference; the texture keeps its own
        if (Config::Get().replaceTextures)
            return static_cast<IDirect3DBaseTexture9*>(static_cast<IDirect3DTexture9*>(replacement));
        return texture;
    }
    uint64_t hash = 0;
    size = sizeof(hash);
    if (SUCCEEDED(texture->GetPrivateData(GUID_SEEN, &hash, &size)))
        return texture;
    Examine(texture);
    replacement = nullptr;
    size = sizeof(replacement);
    if (SUCCEEDED(texture->GetPrivateData(GUID_REPLACEMENT, &replacement, &size)) && replacement)
    {
        replacement->Release();
        return static_cast<IDirect3DBaseTexture9*>(static_cast<IDirect3DTexture9*>(replacement));
    }
    return texture;
}

Textures::Stats Textures::GetStats()
{
    std::lock_guard<std::mutex> guard(g_lock);
    return g_stats;
}
