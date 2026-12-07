#include "Profiles.h"
#include "Campaign.h"
#include "Log.h"
#include "MainMenu.h"
#include "Pattern.h"
#include "Settings.h"

#include <MinHook.h>
#include <intrin.h>
#include <windows.h>
#include <shlobj.h>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>

#pragma intrinsic(_ReturnAddress)

namespace
{
    // ZGuiManager::OpenWindow(const char* name, bool, bool) (__thiscall): every window of the
    // menus is opened by its name in frontend.xml, through this one function.
    using FnOpenWindow = void(__fastcall*)(void* gui, void* edx, const char* name, bool a, bool b);
    FnOpenWindow o_OpenWindow = nullptr;

    // ZLevelLinking (the profile in memory, at g_pGameData + linking):
    //  - SetProfileName(const char* range[2]) (__thiscall on the name, linking + 8): what a
    //    click in the profile list does with the profile it names;
    //  - NewProfile(int difficulty, const char* name, bool reset) (__thiscall on linking): what
    //    the "Create profile" button does with the name typed.
    using FnSetName = void(__fastcall*)(void* name, void* edx, const void* entry);
    using FnNewProfile = void(__fastcall*)(void* linking, void* edx, int difficulty, const char* name, bool reset);
    FnSetName g_setName = nullptr;
    FnNewProfile g_newProfile = nullptr;
    uint8_t** g_gameData = nullptr;
    uint32_t g_nameOffset = 0;    // the profile's name in the game data (linking + 8)
    uint32_t g_deviceOffset = 0;  // from the name: where the list's entry + 0x0C is copied
    uint32_t g_profileStore = 0;  // in the game data: the profile store (ZGuiManager owner)
    uint32_t g_storeList = 0;     // in the store: the object that holds the profiles found
    uint32_t g_listSlot = 0;      // its virtual function that returns them

    // One profile found by the game: its name (a range of characters), a number the game
    // copies with it, and whether the file is damaged.
    struct Entry
    {
        const char* begin;
        const char* end;
        uint32_t capacity;
        uint32_t device;
        uint8_t damaged;
        uint8_t pad[3];
    };
    static_assert(sizeof(Entry) == 0x14);

    enum class Step
    {
        Off,          // setting off, or already done for this start
        WaitScreen,   // the profile screen has not opened yet
        WaitSearch,   // the profile search runs
    };
    Step g_step = Step::Off;
    bool g_hiding = false;
    ULONGLONG g_hidingSince = 0;
    std::mutex g_lock;

    // The window the menus show now (the last one opened, as the game opened it), for
    // Profiles::ReopenWindow.
    void* g_shownGui = nullptr;
    char g_shownName[64] = {};
    bool g_shownA = false, g_shownB = false;
    std::string g_chosen;

    std::wstring ProfilesFolder()
    {
        wchar_t documents[MAX_PATH] = {};
        if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, SHGFP_TYPE_CURRENT, documents)))
            return {};
        return std::wstring(documents) + L"\\Hitman Blood Money\\Profiles\\";
    }

    // When the profile's file was last written (0 if unknown).
    ULONGLONG LastWritten(const std::string& name)
    {
        const std::wstring folder = ProfilesFolder();
        if (folder.empty() || name.empty())
            return 0;
        const int size = MultiByteToWideChar(CP_ACP, 0, name.c_str(), int(name.size()), nullptr, 0);
        std::wstring wide(size, L'\0');
        MultiByteToWideChar(CP_ACP, 0, name.c_str(), int(name.size()), wide.data(), size);
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (!GetFileAttributesExW((folder + wide + L"\\Profile.pro").c_str(), GetFileExInfoStandard, &data))
            return 0;
        return (ULONGLONG(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
    }

    // The profiles the game found, copied (the list lives in the game): how many, 0 if unreadable.
    size_t ReadEntries(Entry* entries, size_t room)
    {
        __try
        {
            uint8_t* store = *reinterpret_cast<uint8_t**>(*g_gameData + g_profileStore);
            void* holder = *reinterpret_cast<void**>(store + g_storeList);
            using FnList = const Entry* const*(__fastcall*)(void* holder, void* edx);
            const auto list = (*reinterpret_cast<FnList* const*>(holder))[g_listSlot / 4](holder, nullptr);
            if (!list || !list[0] || list[1] < list[0])
                return 0;
            size_t count = 0;
            for (const Entry* e = list[0]; e < list[1] && count < room; ++e)
                entries[count++] = *e;
            return count;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return 0;
        }
    }

    void CopyName(const Entry& entry, char* name, size_t room)
    {
        size_t n = 0;
        __try
        {
            for (const char* c = entry.begin; c < entry.end && *c && n + 1 < room; ++c)
                name[n++] = *c;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        name[n] = 0;
    }

    std::string NameOf(const Entry& entry)
    {
        char name[64];
        CopyName(entry, name, sizeof(name));
        return name;
    }

    // The name a new profile gets: the Windows user name in capitals, letters and figures
    // only (accents dropped), 20 characters at most, as the game's name box allows.
    std::string NewName()
    {
        wchar_t user[256] = {};
        DWORD size = ARRAYSIZE(user);
        if (!GetUserNameW(user, &size))
            user[0] = 0;
        // Decomposed, an accented letter is the letter followed by its accent, dropped below.
        wchar_t plain[512] = {};
        const int length = FoldStringW(MAP_COMPOSITE, user, -1, plain, ARRAYSIZE(plain));
        const wchar_t* source = length > 0 ? plain : user;
        std::string name;
        for (const wchar_t* c = source; *c && name.size() < 20; ++c)
        {
            const wchar_t ch = *c;
            if ((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9'))
                name.push_back(char(ch >= L'a' && ch <= L'z' ? ch - 32 : ch));
            else if ((ch == L' ' || ch == L'-' || ch == L'_' || ch == L'.') && !name.empty() && name.back() != ' ')
                name.push_back(' ');
        }
        while (!name.empty() && name.back() == ' ')
            name.pop_back();
        return name.empty() ? "PLAYER" : name;
    }

    bool Is(const char* name, const char* expected)
    {
        __try
        {
            return name && _stricmp(name, expected) == 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // The game found profiles: the one played last is loaded, as a click on it would.
    const char* LoadLast()
    {
        Entry entries[64];
        const size_t count = ReadEntries(entries, 64);
        if (!count)
        {
            Log::Write("Profiles: the game's list of profiles could not be read: its own screen is shown");
            return nullptr;
        }
        int best = -1;
        ULONGLONG bestTime = 0;
        for (int i = 0; i < int(count); ++i)
        {
            if (entries[i].damaged)
                continue;
            const ULONGLONG time = LastWritten(NameOf(entries[i]));
            if (best < 0 || time > bestTime)
            {
                best = i;
                bestTime = time;
            }
        }
        if (best < 0)
        {
            Log::Write("Profiles: every profile found is damaged: the game's own screen is shown");
            return nullptr;
        }
        const Entry entry = entries[best];
        uint8_t* name = *g_gameData + g_nameOffset;
        g_setName(name, nullptr, &entry);
        *reinterpret_cast<uint32_t*>(name + g_deviceOffset) = entry.device;
        g_chosen = NameOf(entry);
        Log::Write("Profiles: %zu found, \"%s\" loaded (written last)", count, g_chosen.c_str());
        return "LoadProfileMenu";
    }

    // No profile yet: one is created, as the "Create profile" button would.
    const char* CreateOne()
    {
        g_chosen = NewName();
        g_newProfile(*g_gameData + g_nameOffset - 8, nullptr, 0, g_chosen.c_str(), true);
        Log::Write("Profiles: none found, \"%s\" created", g_chosen.c_str());
        return "CreateNewProfileCheckMenu";
    }

    // The profiles' folder and file are named in the game's language: Documents\Hitman Blood
    // Money\<"Profiles" translated>\<name>\<"Profile" translated>.pro, asked from the localizer
    // (g_pSysInterface->engine data->localizer, its first virtual function: (category, key)).
    // Played in English once, then in French, the game no longer sees its profiles. Requiem
    // keeps the English names, unless only the translated folder exists (a player who has
    // always played in that language keeps the profiles he has).
    using FnLookup = const char*(__fastcall*)(void* localizer, void* edx, const char* category, const char* key);
    FnLookup o_Lookup = nullptr;
    uint8_t** g_sys = nullptr;
    uint32_t g_engineData = 0, g_localizer = 0;
    const char* g_category = nullptr;      // "AllLevels/Interface", the literal the game passes
    const char* g_folderKey = nullptr;     // "Profiles"
    const char* g_fileKey = nullptr;       // "Profile"
    bool g_lookupHooked = false;
    int g_english = -1;                    // -1 not decided yet, 1 English names, 0 the translation

    // How many profile folders under "folder" hold "file".
    int CountProfiles(const std::wstring& folder, const std::wstring& file)
    {
        WIN32_FIND_DATAW found{};
        const HANDLE search = FindFirstFileW((folder + L"\\*").c_str(), &found);
        if (search == INVALID_HANDLE_VALUE)
            return 0;
        int count = 0;
        do
        {
            if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && wcscmp(found.cFileName, L".") != 0 &&
                wcscmp(found.cFileName, L"..") != 0 &&
                GetFileAttributesW((folder + L"\\" + found.cFileName + L"\\" + file).c_str()) != INVALID_FILE_ATTRIBUTES)
                ++count;
        } while (FindNextFileW(search, &found));
        FindClose(search);
        return count;
    }

    std::wstring Wide(const char* text)
    {
        const int size = MultiByteToWideChar(CP_ACP, 0, text, -1, nullptr, 0);
        std::wstring wide(size > 1 ? size - 1 : 0, L' ');
        if (size > 1)
            MultiByteToWideChar(CP_ACP, 0, text, -1, wide.data(), size);
        return wide;
    }

    // Where the lookups that build the path return to (the same words may be shown on screen,
    // translated: only these calls are changed).
    const void* g_pathCalls[8] = {};
    int g_pathCallCount = 0;

    bool FromPath(const void* returnAddress)
    {
        for (int i = 0; i < g_pathCallCount; ++i)
            if (g_pathCalls[i] == returnAddress)
                return true;
        return false;
    }

    // push key; push category; call [reg] (FF 10 to FF 17): every such call for these keys.
    void FindPathCalls(Pattern::Region image, const char* category, const char* const* keys, int keyCount)
    {
        const uint32_t cat = uint32_t(uintptr_t(category));
        for (size_t i = 0; i + 12 <= image.size && g_pathCallCount < 8; ++i)
        {
            const uint8_t* c = image.start + i;
            if (c[0] != 0x68 || c[5] != 0x68 || c[10] != 0xFF || c[11] < 0x10 || c[11] > 0x17 ||
                *reinterpret_cast<const uint32_t*>(c + 6) != cat)
                continue;
            const uint32_t key = *reinterpret_cast<const uint32_t*>(c + 1);
            for (int k = 0; k < keyCount; ++k)
                if (key == uint32_t(uintptr_t(keys[k])))
                    g_pathCalls[g_pathCallCount++] = c + 12;
        }
    }

    const char* __fastcall h_Lookup(void* localizer, void* edx, const char* category, const char* key)
    {
        const char* text = o_Lookup(localizer, edx, category, key);
        if (category != g_category || !text || !FromPath(_ReturnAddress()))
            return text;
        if (g_english < 0)
        {
            // Copied: the localizer may hand out the same buffer from one call to the next.
            const char* asked = o_Lookup(localizer, edx, category, g_folderKey);
            const std::string folderText = asked ? asked : "";
            const char* folder = asked ? folderText.c_str() : nullptr;
            const char* file = g_fileKey ? o_Lookup(localizer, edx, category, g_fileKey) : g_fileKey;
            if (!folder || !file || (strcmp(folder, g_folderKey) == 0 && strcmp(file, g_fileKey) == 0))
                g_english = 1;
            else
            {
                // ProfilesFolder() ends with "Profiles\": the game's own folder above it.
                std::wstring base = ProfilesFolder();
                if (base.size() > 9)
                    base.resize(base.size() - 9);
                const int english = CountProfiles(base + L"Profiles", L"Profile.pro");
                const int translated = CountProfiles(base + Wide(folder), Wide(file) + L".pro");
                g_english = translated > 0 && english == 0 ? 0 : 1;
                Log::Write("Profiles: in the game's language, \"%s\\<name>\\%s.pro\" (%d there), in English "
                           "\"Profiles\\<name>\\Profile.pro\" (%d there): the %s names are used",
                           folder, file, translated, english, g_english ? "English" : "translated");
            }
            if (!g_english)
                text = o_Lookup(localizer, edx, category, key); // the lookups above may have reused its buffer
        }
        return g_english ? key : text;
    }

    // The localizer exists once the menus do: hooked at the first window opened.
    void HookLookup()
    {
        g_lookupHooked = true;
        void* localizer = nullptr;
        __try
        {
            localizer = *reinterpret_cast<void**>(*reinterpret_cast<uint8_t**>(*g_sys + g_engineData) + g_localizer);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        if (!localizer)
        {
            Log::Write("Profiles: no localizer: the profiles' folder keeps the game's language");
            return;
        }
        void* lookup = (*reinterpret_cast<void* const* const*>(localizer))[0];
        MH_STATUS s = MH_CreateHook(lookup, reinterpret_cast<void*>(&h_Lookup), reinterpret_cast<void**>(&o_Lookup));
        if (s == MH_OK)
            s = MH_EnableHook(lookup);
        Log::Write("Hook %-34s %s (%s)", "ZLocalizer::Get", s == MH_OK ? "installed" : "FAILED", MH_StatusToString(s));
    }

    void __fastcall h_OpenWindow(void* gui, void* edx, const char* name, bool a, bool b)
    {
        if (!g_lookupHooked && g_sys)
            HookLookup();
        // A mod's button of the main menu: the mod is told, the main menu stays.
        if (MainMenu::Clicked(name))
            return;
        // A mission started straight away: the briefing becomes the weapon selection (Campaign.h).
        const char* instead = Campaign::WindowInstead(name);
        {
            std::lock_guard lock(g_lock);
            // The copyright screen (LegalScreenMenu, a few seconds before the profile screen)
            // is skipped too: straight from the start to the profile search.
            if (g_step == Step::WaitScreen && (Is(name, "LegalScreenMenu") || Is(name, "ProfileMenu")))
            {
                instead = "LoadEnumerateProfilesMenu";
                g_step = Step::WaitSearch;
            }
            // A window opened while another one is being drawn is queued, then opened again
            // by name: the search itself comes back here once.
            else if (g_step == Step::WaitSearch && !Is(name, "LoadEnumerateProfilesMenu"))
            {
                g_step = Step::Off;
                if (Is(name, "LoadSelectProfileMenu"))
                    instead = LoadLast();
                else if (Is(name, "NoSaveDataMenu"))
                    instead = CreateOne();
                else
                    Log::Write("Profiles: the profile search ended on \"%s\": left to the game", name);
            }
            // Nothing of the menus is drawn while the profile is found and loaded (or created):
            // the game's own windows only, until the main menu or any other window opens.
            const char* opened = instead ? instead : name;
            if (instead && (Is(instead, "LoadEnumerateProfilesMenu")))
            {
                g_hiding = true;
                g_hidingSince = GetTickCount64();
            }
            else if (g_hiding && !Is(opened, "LoadEnumerateProfilesMenu") && !Is(opened, "LoadProfileMenu") &&
                     !Is(opened, "CreateNewProfileCheckMenu") && !Is(opened, "SaveNewProfileMenu"))
            {
                g_hiding = false;
                Log::Write("Profiles: \"%s\" opened after %llu ms of loading, unseen", opened,
                           GetTickCount64() - g_hidingSince);
            }
            if (opened && std::strlen(opened) < sizeof(g_shownName))
            {
                std::strcpy(g_shownName, opened);
                g_shownGui = gui;
                g_shownA = a;
                g_shownB = b;
            }
        }
        o_OpenWindow(gui, edx, instead ? instead : name, a, b);
    }
}

void Profiles::ReopenWindow()
{
    char name[sizeof(g_shownName)];
    void* gui;
    bool a, b;
    {
        std::lock_guard lock(g_lock);
        if (!o_OpenWindow || !g_shownGui || !g_shownName[0] || g_hiding)
            return;
        std::strcpy(name, g_shownName);
        gui = g_shownGui;
        a = g_shownA;
        b = g_shownB;
    }
    // Windows that do something when they open (search, load, save, create, delete) are
    // left as they are: opened again, they would do it twice.
    for (const char* word : {"Load", "Save", "Create", "Delete", "Enumerate"})
        if (std::strstr(name, word))
        {
            Log::Write("Menus: \"%s\" not opened again after the resolution change", name);
            return;
        }
    Log::Write("Menus: \"%s\" opened again, laid out for the new resolution", name);
    h_OpenWindow(gui, nullptr, name, a, b);
}

bool Profiles::OpenNamed(const char* name)
{
    void* gui;
    {
        std::lock_guard lock(g_lock);
        if (!o_OpenWindow || !g_shownGui || g_hiding)
            return false;
        gui = g_shownGui;
    }
    // As a button of the menus opens its window (ZProfileList's click: true, false).
    h_OpenWindow(gui, nullptr, name, true, false);
    return true;
}

bool Profiles::Hiding()
{
    // Never more than 20 s: whatever happens, the game's screen comes back.
    if (g_hiding && GetTickCount64() - g_hidingSince > 20000)
    {
        g_hiding = false;
        Log::Write("Profiles: still loading after 20 s: the game's windows are shown again");
    }
    return g_hiding;
}

bool Profiles::Install()
{
    const Pattern::Region image = Pattern::GameImage();
    // ZProfileList: a click on a profile.
    //   if (!entry.damaged || ...) { name.SetProfileName(entry); name[device] = entry.device;
    //   gui->OpenWindow(m_window, true, false); }
    const uint8_t* click = Pattern::Find(image,
        "8B 44 24 04 53 55 8B E9 8B 4D 10 8D 14 80 8B 01 8D 1C 90 8A 43 10 84 C0 56 74 ?? 8B 75 04 57 "
        "BF ?? ?? ?? ?? B9 ?? ?? ?? ?? 33 D2 F3 A6 5F 75 ?? 8B 35 ?? ?? ?? ?? 81 C6 ?? ?? ?? ?? 53 8B CE "
        "E8 ?? ?? ?? ?? 8B 43 0C 89 86 ?? ?? ?? ?? 8B 4D 04 8B 15 ?? ?? ?? ?? 8B 82 ?? ?? ?? ?? 6A 00 6A 01 "
        "51 8B 48 04 E8",
        "ZProfileList::Click");
    // ZProfileList: the profiles found, from the profile store.
    const uint8_t* list = Pattern::Find(image,
        "A1 ?? ?? ?? ?? 56 8B F1 8B 88 ?? ?? ?? ?? 8B 89 ?? ?? ?? ?? 8B 11 FF 52 ?? 89 46 10 5E C3",
        "ZProfileList::Begin");
    // ZLevelLinking::NewProfile: if (reset) Reset(); m_difficulty = ...; strcpy(m_name, name)
    const uint8_t* create = Pattern::Find(image,
        "8A 44 24 0C 84 C0 53 56 57 8B D9 74 05 E8 ?? ?? ?? ?? 8B 44 24 10 8D 7B 08 89 83 ?? ?? ?? ?? "
        "8B 44 24 14",
        "ZLevelLinking::NewProfile");
    if (!click || !list || !create)
        return false;

    // The profiles' folder: g_pSysInterface->engine data->localizer->Get("AllLevels/Interface",
    // "Profiles"), appended to the documents folder.
    const uint8_t* folder = Pattern::Find(image,
        "8B 15 ?? ?? ?? ?? 8B 82 ?? ?? ?? ?? 8B 88 ?? ?? ?? ?? 8B 11 68 ?? ?? ?? ?? 68 ?? ?? ?? ?? FF 12 "
        "8B C8 8D 71 01",
        "Profiles folder name");
    if (folder && strcmp(*reinterpret_cast<const char* const*>(folder + 0x15), "Profiles") == 0)
    {
        g_sys = *reinterpret_cast<uint8_t** const*>(folder + 2);
        g_engineData = *reinterpret_cast<const uint32_t*>(folder + 8);
        g_localizer = *reinterpret_cast<const uint32_t*>(folder + 0x0E);
        g_folderKey = *reinterpret_cast<const char* const*>(folder + 0x15);
        g_category = *reinterpret_cast<const char* const*>(folder + 0x1A);
        // The file's name, "Profile": the literal right after "Profiles\0" and ".pro".
        static constexpr uint8_t PROFILE[] = {'P', 'r', 'o', 'f', 'i', 'l', 'e', 0, '%'};
        const uint8_t* file = Pattern::FindBytes(image, PROFILE);
        g_fileKey = reinterpret_cast<const char*>(file);
        const char* keys[] = {g_folderKey, reinterpret_cast<const char*>(file)};
        FindPathCalls(image, g_category, keys, file ? 2 : 1);
        Log::Write("Profiles: %d lookup(s) build the profiles' path", g_pathCallCount);
        if (!g_pathCallCount)
            g_sys = nullptr;
    }

    g_gameData = *reinterpret_cast<uint8_t** const*>(click + 0x32);
    g_nameOffset = *reinterpret_cast<const uint32_t*>(click + 0x38);
    g_setName = reinterpret_cast<FnSetName>(Pattern::RelativeTarget(click + 0x3F));
    g_deviceOffset = *reinterpret_cast<const uint32_t*>(click + 0x49);
    g_profileStore = *reinterpret_cast<const uint32_t*>(click + 0x58);
    const uint8_t* open = Pattern::RelativeTarget(click + 0x64);
    g_storeList = *reinterpret_cast<const uint32_t*>(list + 0x10);
    g_listSlot = list[0x18];
    g_newProfile = reinterpret_cast<FnNewProfile>(create);
    // The name sits 8 bytes into ZLevelLinking ("lea edi, [ebx+8]" in NewProfile).
    if (create[0x18] != 8 || *reinterpret_cast<const uint32_t*>(list + 0x0A) != g_profileStore ||
        *reinterpret_cast<uint8_t** const*>(list + 1) != g_gameData)
    {
        Log::Write("Profiles: the profile store does not read as expected: the profile screen stays");
        return false;
    }

    MH_STATUS s = MH_CreateHook(const_cast<uint8_t*>(open), reinterpret_cast<void*>(&h_OpenWindow),
                                reinterpret_cast<void**>(&o_OpenWindow));
    if (s == MH_OK)
        s = MH_EnableHook(const_cast<uint8_t*>(open));
    Log::Write("Hook %-34s %s (%s)", "ZGuiManager::OpenWindow", s == MH_OK ? "installed" : "FAILED",
               MH_StatusToString(s));
    if (s != MH_OK)
        return false;
    if (Config::Get().autoProfile)
        g_step = Step::WaitScreen;
    return true;
}

std::string Profiles::Chosen()
{
    std::lock_guard lock(g_lock);
    return g_chosen;
}
