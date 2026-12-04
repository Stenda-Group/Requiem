#include "Detail.h"
#include "Log.h"
#include "Settings.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <windows.h>

namespace
{
    constexpr size_t TABLE = 256;

    struct Table
    {
        size_t offset;      // in ZRender
        uint8_t maxLevel;   // what SetLOD clamps to
        const char* name;
        uint8_t original[TABLE];
        uint8_t written[TABLE];
        bool known = false;
        bool refused = false;
        float factor = 0.f; // the factor "written" was made with
    };

    Table g_tables[2] = {{0x10, 7, "scenery"}, {0x110, 6, "characters"}};

    // A table as SetLOD builds it: levels that only grow, none above the maximum.
    bool Plausible(const uint8_t* t, uint8_t maxLevel)
    {
        for (size_t i = 0; i < TABLE; ++i)
            if (t[i] > maxLevel || (i && t[i] < t[i - 1]))
                return false;
        return true;
    }

    void Describe(const Table& table)
    {
        // The distance at which each level starts, e.g. "0 m, 12 m, 25 m".
        char text[160] = "";
        size_t used = 0;
        for (size_t i = 0; i < TABLE && used < sizeof(text) - 16; ++i)
            if (i == 0 || table.original[i] != table.original[i - 1])
                used += sprintf_s(text + used, sizeof(text) - used, "%sL%u from %zu m", used ? ", " : "",
                                  table.original[i], i);
        Log::Write("Level of detail (%s), the engine's table: %s", table.name, text);
    }

    void Apply(uint8_t* engine, Table& table, float factor)
    {
        uint8_t* t = engine + table.offset;
        if (IsBadReadPtr(t, TABLE) || table.refused)
            return;
        if (!table.known || std::memcmp(t, table.written, TABLE) != 0)
        {
            // First sight, or the engine has built its table again (option changed).
            if (!Plausible(t, table.maxLevel))
            {
                table.refused = true;
                Log::Write("Level of detail (%s): the table does not look like one, left alone", table.name);
                return;
            }
            std::memcpy(table.original, t, TABLE);
            std::memcpy(table.written, t, TABLE);
            table.factor = 1.f;
            if (!table.known)
                Describe(table);
            table.known = true;
        }
        if (table.factor == factor)
            return;
        for (size_t i = 0; i < TABLE; ++i)
            table.written[i] = table.original[std::min(TABLE - 1, size_t(float(i) / factor))];
        DWORD old = 0;
        if (VirtualProtect(t, TABLE, PAGE_READWRITE, &old))
        {
            std::memcpy(t, table.written, TABLE);
            VirtualProtect(t, TABLE, old, &old);
        }
        table.factor = factor;
        Log::Write("Level of detail (%s): distances x %.2f", table.name, factor);
    }
}

void Detail::Frame(void* engine)
{
    if (!engine)
        return;
    const float factor = std::clamp(Config::Get().detailDistance, 1.f, 4.f);
    for (Table& table : g_tables)
        Apply(static_cast<uint8_t*>(engine), table, factor);
}

float Detail::Original(int table, int metres)
{
    if (table < 0 || table > 1 || metres < 0 || metres >= int(TABLE) || !g_tables[table].known)
        return -1.f;
    return g_tables[table].original[metres];
}
