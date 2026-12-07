#include "GameText.h"
#include "Log.h"
#include "Pattern.h"

#include <windows.h>
#include <cstdint>
#include <cstring>

namespace
{
    // const char* ResourceCollection::GetResourceText(const char* base, const char* key): the
    // first entry of its table in this build (ReHitman lists the one-argument overload first).
    using FnText = const char*(__thiscall*)(void* self, const char* base, const char* key);

    uint8_t** g_sysInterface = nullptr; // &g_pSysInterface
    uint32_t g_engineOffset = 0;        // ZSysInterface::m_pEngineData
    uint32_t g_localeOffset = 0;        // ZEngineData::m_pLocaleResources

    void* Table()
    {
        __try
        {
            uint8_t* sys = g_sysInterface ? *g_sysInterface : nullptr;
            uint8_t* engine = sys ? *reinterpret_cast<uint8_t**>(sys + g_engineOffset) : nullptr;
            return engine ? *reinterpret_cast<void**>(engine + g_localeOffset) : nullptr;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return nullptr;
        }
    }

    // The game's answer, copied out (no C++ object here: __try).
    bool Lookup(const char* base, const char* key, char* out, size_t size)
    {
        out[0] = 0;
        void* table = Table();
        if (!table)
            return false;
        __try
        {
            const FnText text = *reinterpret_cast<FnText*>(*reinterpret_cast<void**>(table));
            const char* found = text(table, base, key);
            if (!found || found == key || found == base)
                return false;
            size_t i = 0;
            for (; i + 1 < size && found[i]; ++i)
                out[i] = found[i];
            out[i] = 0;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            out[0] = 0;
            return false;
        }
    }

    bool ValidUtf8(const char* s)
    {
        const auto* p = reinterpret_cast<const unsigned char*>(s);
        while (*p)
        {
            int follow = 0;
            if (*p < 0x80)
                follow = 0;
            else if ((*p & 0xE0) == 0xC0 && *p >= 0xC2)
                follow = 1;
            else if ((*p & 0xF0) == 0xE0)
                follow = 2;
            else if ((*p & 0xF8) == 0xF0 && *p <= 0xF4)
                follow = 3;
            else
                return false;
            ++p;
            for (int i = 0; i < follow; ++i, ++p)
                if ((*p & 0xC0) != 0x80)
                    return false;
        }
        return true;
    }

    std::string ToUtf8(const char* s)
    {
        if (ValidUtf8(s))
            return s;
        const int wide = MultiByteToWideChar(1252, 0, s, -1, nullptr, 0);
        if (wide <= 1)
            return {};
        std::wstring w(size_t(wide), L'\0');
        MultiByteToWideChar(1252, 0, s, -1, w.data(), wide);
        const int size = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string out(size_t(size > 1 ? size - 1 : 0), '\0');
        if (size > 1)
            WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, out.data(), size, nullptr, nullptr);
        return out;
    }
}

bool GameText::Install()
{
    // Every text of the game's screens is asked this way (ZHM3ClothBundle::PostClassInit,
    // ZHM3Actor::EnablePickupClothes...):
    //   mov eax, [g_pSysInterface] / mov ecx, [eax+m_pEngineData] / mov ecx, [ecx+m_pLocaleResources] /
    //   mov edx, [ecx] / push key / push base / call [edx]
    const uint8_t* code = Pattern::Find(Pattern::GameImage(),
        "A1 ?? ?? ?? ?? 8B 88 ?? ?? ?? ?? 8B 89 ?? ?? ?? ?? 8B 11 68 ?? ?? ?? ?? 68 ?? ?? ?? ?? FF 12",
        "ResourceCollection::GetResourceText (call)");
    if (!code)
        return false;
    g_sysInterface = *reinterpret_cast<uint8_t** const*>(code + 1);
    g_engineOffset = *reinterpret_cast<const uint32_t*>(code + 7);
    g_localeOffset = *reinterpret_cast<const uint32_t*>(code + 13);
    Log::Write("Game texts: g_pSysInterface %p, engine data +0x%X, locale table +0x%X",
               static_cast<void*>(g_sysInterface), g_engineOffset, g_localeOffset);
    return true;
}

bool GameText::Available()
{
    return g_sysInterface != nullptr;
}

bool GameText::Get(const char* base, const char* key, std::string& out)
{
    out.clear();
    // The game joins them in a buffer of 208 characters and stops at an assertion beyond.
    if (!g_sysInterface || !base || !key || std::strlen(base) + std::strlen(key) + 2 >= 200)
        return false;
    char text[1024];
    if (!Lookup(base, key, text, sizeof(text)) || !text[0])
        return false;
    out = ToUtf8(text);
    return !out.empty();
}

void* GameText::LookupCode()
{
    void* table = Table();
    if (!table)
        return nullptr;
    __try
    {
        return **reinterpret_cast<void***>(table);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return nullptr;
    }
}
