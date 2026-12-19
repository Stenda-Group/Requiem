// Updates from Requiem's GitHub releases.
//
// - At start-up, a few seconds in and on a thread of its own, the latest release is read
//   (one request to api.github.com, nothing is sent). "[Update] check=0" turns it off.
// - A newer one is announced in the menu (Overview, About). "Install" downloads its two
//   DLLs, published as files of the release, and checks each against the SHA-256 written
//   in the release notes by tools\publish.py; a file that does not match is not used.
// - Both DLLs are loaded while the game runs: Windows lets a loaded DLL be renamed, so
//   each goes to "<name>.old" and the new one takes its place. Nothing changes for the
//   game in progress; the next start runs the new version and deletes the ".old" files.
#pragma once
#include <string>

namespace Update
{
    // At start-up: deletes what an update left behind, then starts the check.
    void Install();

    enum class Stage
    {
        Off,         // checking is turned off
        Checking,    // reading the latest release
        UpToDate,    // this is the latest (or the releases could not be read: see error)
        Available,   // a newer version is published
        Downloading, // being installed
        Installed,   // installed: active at the next start
        Failed,      // the install failed (see error); the current version is untouched
    };

    struct State
    {
        Stage stage = Stage::Off;
        std::string current;    // this version, "0.1.0"
        std::string latest;     // the latest published, "0.2.0"
        std::string page;       // its release page
        std::string error;      // why the check or the install failed, for the menu
        bool installable = false; // both files and their checksums were found
        bool offline = false;     // the Nexus Mods build: never goes online
    };
    State Get();

    // Installs the version announced, on a thread of its own.
    void Download();

    // Opens the release page in the browser.
    void OpenPage();

    // "v0.2.0" newer than "0.1.0"? (exposed for tests)
    bool IsNewer(const std::string& remote, const std::string& local);

    // The checksum tools\publish.py writes in the notes: "`Requiem.dll` — SHA-256 `…`".
    std::string ChecksumInNotes(const std::string& notes, const std::string& file);
}
