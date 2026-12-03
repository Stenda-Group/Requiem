// Requiem log: Requiem\requiem.log, rewritten each time the game starts.
// The last lines are also kept in memory for the overlay's Console tab.
#pragma once
#include <string>
#include <vector>

namespace Log
{
    void Open(const std::wstring& folder);
    void Write(const char* format, ...);

    // The most recent lines (oldest first), with their time stamp.
    std::vector<std::string> Recent();
}
