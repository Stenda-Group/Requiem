// Byte pattern search in the game image.
//
// The Steam build (blood-build3-20060601-26089) is not the one ReHitman
// describes (20060616-26123): their "PC 0x…" addresses do not apply here.
// Every game function is therefore found by a pattern, never by a hardcoded
// address.
//
// Syntax: hexadecimal bytes separated by spaces, "??" for any byte.
// Example: "8B 0D ?? ?? ?? ?? 85 C9 74".
#pragma once
#include <cstdint>
#include <span>
#include <string_view>

namespace Pattern
{
    struct Region
    {
        const uint8_t* start = nullptr;
        size_t size = 0;
    };

    // The whole HitmanBloodMoney.exe image (headers and sections), once unpacked.
    Region GameImage();

    // First match of the pattern in the region, or nullptr. Failures are logged.
    const uint8_t* Find(Region region, std::string_view pattern, const char* name);

    // First match of an exact byte sequence (strings, constants).
    const uint8_t* FindBytes(Region region, std::span<const uint8_t> bytes);

    // The virtual function table of a class, found through the run-time type information the
    // game was built with (".?AV<name>@@", its type descriptor, the complete object locator
    // that names it, the table that follows the locator). Only for classes without multiple
    // inheritance; nullptr if not found.
    void* const* Vtable(Region region, const char* className);

    // Target of a relative call or jump (E8/E9 xx xx xx xx) located at "instruction".
    inline const uint8_t* RelativeTarget(const uint8_t* instruction)
    {
        const int32_t offset = *reinterpret_cast<const int32_t*>(instruction + 1);
        return instruction + 5 + offset;
    }
}
