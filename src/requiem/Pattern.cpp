#include "Pattern.h"
#include "Log.h"

#include <windows.h>
#include <algorithm>
#include <string>
#include <vector>

namespace
{
    // Parsed pattern: one byte per position, -1 for "??".
    std::vector<int> Parse(std::string_view pattern)
    {
        std::vector<int> bytes;
        size_t i = 0;
        while (i < pattern.size())
        {
            if (pattern[i] == ' ')
            {
                ++i;
                continue;
            }
            if (pattern[i] == '?')
            {
                bytes.push_back(-1);
                i += (i + 1 < pattern.size() && pattern[i + 1] == '?') ? 2 : 1;
                continue;
            }
            auto digit = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            if (i + 1 >= pattern.size())
                break;
            const int high = digit(pattern[i]);
            const int low = digit(pattern[i + 1]);
            if (high < 0 || low < 0)
                return {};
            bytes.push_back(high * 16 + low);
            i += 2;
        }
        return bytes;
    }
}

Pattern::Region Pattern::GameImage()
{
    const auto* base = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    return { base, nt->OptionalHeader.SizeOfImage };
}

const uint8_t* Pattern::Find(Region region, std::string_view pattern, const char* name)
{
    const std::vector<int> bytes = Parse(pattern);
    if (bytes.empty() || bytes.size() > region.size)
    {
        Log::Write("Pattern \"%s\" is malformed", name);
        return nullptr;
    }

    const size_t end = region.size - bytes.size();
    for (size_t i = 0; i <= end; ++i)
    {
        size_t j = 0;
        while (j < bytes.size() && (bytes[j] < 0 || region.start[i + j] == bytes[j]))
            ++j;
        if (j == bytes.size())
            return region.start + i;
    }
    Log::Write("Pattern \"%s\" not found", name);
    return nullptr;
}

const uint8_t* Pattern::FindBytes(Region region, std::span<const uint8_t> bytes)
{
    const auto* end = region.start + region.size;
    const auto* found = std::search(region.start, end, bytes.begin(), bytes.end());
    return found == end ? nullptr : found;
}

void* const* Pattern::Vtable(Region region, const char* className)
{
    std::string name = std::string(".?AV") + className + "@@";
    const auto* text = FindBytes(region, std::span(reinterpret_cast<const uint8_t*>(name.c_str()), name.size() + 1));
    if (!text)
    {
        Log::Write("Class %s not found", className);
        return nullptr;
    }
    // TypeDescriptor: vtable pointer, spare, then the name.
    const uint32_t descriptor = uint32_t(reinterpret_cast<uintptr_t>(text - 8));
    const uint8_t* end = region.start + region.size;
    for (const uint8_t* p = region.start; p + 20 <= end; p += 4)
    {
        // RTTICompleteObjectLocator: signature 0, offset 0, cdOffset, pTypeDescriptor, pClassDescriptor.
        const auto* col = reinterpret_cast<const uint32_t*>(p);
        if (col[3] != descriptor || col[0] != 0 || col[1] != 0)
            continue;
        const uint32_t address = uint32_t(reinterpret_cast<uintptr_t>(p));
        for (const uint8_t* q = region.start; q + 8 <= end; q += 4)
            if (*reinterpret_cast<const uint32_t*>(q) == address)
                return reinterpret_cast<void* const*>(q + 4);
    }
    Log::Write("Vtable of %s not found", className);
    return nullptr;
}
