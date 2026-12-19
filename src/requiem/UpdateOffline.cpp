// The Nexus Mods build (REQUIEM_NEXUS): Requiem never goes online. Nexus forbids a mod that
// downloads files, an update included; this file takes the place of Update.cpp, so the DLL
// does not even import WinHTTP. New versions are taken from Nexus by hand.
#include "Update.h"

#include <string>

namespace Update
{
    void Install()
    {
    }

    State Get()
    {
        State s;
        s.stage = Stage::Off;
        s.current = REQUIEM_VERSION;
        s.offline = true;
        return s;
    }

    void Download()
    {
    }

    void OpenPage()
    {
    }

    bool IsNewer(const std::string&, const std::string&)
    {
        return false;
    }

    std::string ChecksumInNotes(const std::string&, const std::string&)
    {
        return {};
    }
}
