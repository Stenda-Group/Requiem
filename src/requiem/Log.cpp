#include "Log.h"

#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <mutex>

namespace
{
    constexpr size_t KEPT_LINES = 500;

    FILE* g_file = nullptr;
    std::deque<std::string> g_recent;
    std::mutex g_lock;
}

void Log::Open(const std::wstring& folder)
{
    std::lock_guard lock(g_lock);
    if (g_file)
        return;
    const std::wstring path = folder + L"\\requiem.log";
    // The last session's log kept aside: after a crash the game is started again, and the lines
    // that said where it crashed would be gone.
    MoveFileExW(path.c_str(), (folder + L"\\requiem.previous.log").c_str(), MOVEFILE_REPLACE_EXISTING);
    g_file = _wfsopen(path.c_str(), L"w", _SH_DENYWR);
}

void Log::Write(const char* format, ...)
{
    char text[2048];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);

    SYSTEMTIME t;
    GetLocalTime(&t);
    char line[2100];
    snprintf(line, sizeof(line), "%02d:%02d:%02d.%03d  %s", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, text);

    std::lock_guard lock(g_lock);
    g_recent.emplace_back(line);
    if (g_recent.size() > KEPT_LINES)
        g_recent.pop_front();
    if (!g_file)
        return;
    fprintf(g_file, "%s\n", line);
    fflush(g_file); // a game crash must not take the last lines with it
}

std::vector<std::string> Log::Recent()
{
    std::lock_guard lock(g_lock);
    return { g_recent.begin(), g_recent.end() };
}
