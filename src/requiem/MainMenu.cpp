#include "MainMenu.h"
#include "GameText.h"
#include "Log.h"
#include "Mods.h"
#include "Pattern.h"
#include "Profiles.h"

#include <MinHook.h>
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

namespace
{
    // The engine's XML reader, Parse(const char* text, int size, bool) (__thiscall): reads the
    // text through, building what it describes as it goes; the text is not kept (the caller's
    // buffer is on its stack).
    using FnParse = int(__fastcall*)(void* reader, void* edx, const char* text, int size, int flag);
    FnParse o_Parse = nullptr;

    struct Button
    {
        std::string label; // as the menu shows it (the game's encoding)
        int owner = 0, button = 0;
    };
    std::vector<Button> g_buttons;
    bool g_read = false; // the menus have been read once: no button can be added any more

    std::mutex g_openLock;
    std::vector<std::string> g_toOpen;

    constexpr const char* WINDOW_PREFIX = "RequiemModButton";

    // UTF-8 to Windows-1252 when every character has a place in it (the encoding of the game's
    // own menu texts); otherwise left as it is.
    std::string GameEncoding(const char* utf8)
    {
        const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, nullptr, 0);
        if (size <= 1)
            return utf8;
        std::wstring wide(size, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wide.data(), size);
        BOOL lost = FALSE;
        const int out = WideCharToMultiByte(1252, WC_NO_BEST_FIT_CHARS, wide.c_str(), -1, nullptr, 0, nullptr, &lost);
        if (lost || out <= 1)
            return utf8;
        std::string text(out - 1, '\0');
        WideCharToMultiByte(1252, WC_NO_BEST_FIT_CHARS, wide.c_str(), -1, text.data(), out, nullptr, nullptr);
        return text;
    }

    std::string XmlAttribute(const std::string& text)
    {
        std::string out;
        for (char c : text)
            switch (c)
            {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out += c;
            }
        return out;
    }

    // Whether a position of the text lies inside an XML comment.
    bool InComment(const std::string& text, size_t at)
    {
        const size_t open = text.rfind("<!--", at);
        if (open == std::string::npos)
            return false;
        const size_t close = text.rfind("-->", at);
        return close == std::string::npos || close < open;
    }

    // The game's main menu window, outside comments; npos if the text has none.
    size_t FindMainMenu(const std::string& text)
    {
        for (size_t at = text.find("<Window Name=\"MainMenu\""); at != std::string::npos;
             at = text.find("<Window Name=\"MainMenu\"", at + 1))
            if (!InComment(text, at))
                return at;
        return std::string::npos;
    }

    // Labels written as the game writes "Start game": in capitals, unless its own text is already
    // known and has small letters.
    std::string AsTheMenuWrites(const std::string& label)
    {
        // The texts are often not read yet when the menus are: capitals then, as every button of
        // the main menu is written in every language of the game.
        std::string start;
        if (GameText::Get("Frontend", "StartGame", start))
            for (char c : start)
                if (c >= 'a' && c <= 'z')
                    return label;
        std::string upper = label;
        for (char& c : upper)
        {
            const unsigned char u = static_cast<unsigned char>(c);
            if (u >= 'a' && u <= 'z')
                c = static_cast<char>(u - 'a' + 'A');
            else if (u >= 0xE0 && u <= 0xFE && u != 0xF7) // Windows-1252: à..þ
                c = static_cast<char>(u - 0x20);
        }
        return upper;
    }

    // frontend.xml with the buttons added; empty if the text is not that file's.
    std::string WithButtons(const char* data, int size)
    {
        const std::string text(data, size);
        const size_t window = FindMainMenu(text);
        if (window == std::string::npos)
            return {};
        const size_t end = text.find("</Window>", window);
        size_t start = text.find("Window=\"DifficultySelectMenu\"", window);
        while (start != std::string::npos && start < end && InComment(text, start))
            start = text.find("Window=\"DifficultySelectMenu\"", start + 1);
        if (end == std::string::npos || start == std::string::npos || start > end)
        {
            Log::Write("Main menu: no \"Start game\" button in the main menu's window: no button added");
            return {};
        }
        const size_t after = text.find("/>", start);
        if (after == std::string::npos || after > end)
            return {};

        std::string lines, windows;
        for (size_t i = 0; i < g_buttons.size(); ++i)
        {
            const std::string name = WINDOW_PREFIX + std::to_string(i);
            lines += "\r\n\t\t<GuiElement Type=\"OpenWindow\" Text=\"%" + XmlAttribute(AsTheMenuWrites(g_buttons[i].label)) +
                     "\" Window=\"" + name + "\" Template=\"LeftPosX\" />";
            windows += "<Window Name=\"" + name + "\" Template=\"Window\" PopOnBack=\"True\">\r\n\t</Window>\r\n\t";
        }
        std::string out;
        out.reserve(text.size() + lines.size() + windows.size());
        out.append(text, 0, window);
        out += windows;
        out.append(text, window, after + 2 - window);
        out += lines;
        out.append(text, after + 2, std::string::npos);
        return out;
    }

    // The pause menu's buttons a mod asked to hide (MainMenu::HidePauseButtons): the pause menu,
    // window "IngameMenu", is in menu\ingame.xml of each mission, read as the mission loads.
    std::atomic<int> g_pauseHidden{0};

    // ingame.xml without those buttons; empty if the text is not that file's or nothing is hidden.
    std::string WithoutPauseButtons(const char* data, int size, int hidden)
    {
        const std::string text(data, size);
        size_t window = std::string::npos;
        for (size_t at = text.find("<Window Name=\"IngameMenu\""); at != std::string::npos;
             at = text.find("<Window Name=\"IngameMenu\"", at + 1))
            if (!InComment(text, at))
            {
                window = at;
                break;
            }
        if (window == std::string::npos)
            return {};
        size_t end = text.find("</Window>", window);
        if (end == std::string::npos)
            return {};
        struct Hide
        {
            int flag;
            const char* text;
        };
        static const Hide HIDE[] = {{MainMenu::PAUSE_RESTART, "Text=\"Buttons/Restart\""},
                                    {MainMenu::PAUSE_LOAD, "Text=\"SaveLoad/LoadGame\""},
                                    {MainMenu::PAUSE_SAVE, "Text=\"SaveLoad/SaveGame\""}};
        std::string out = text;
        int removed = 0;
        for (const Hide& h : HIDE)
        {
            if (!(hidden & h.flag))
                continue;
            // Every element of the window that carries it (one per platform), the line with it.
            for (size_t at = out.find(h.text, window); at != std::string::npos && at < end; at = out.find(h.text, at))
            {
                const size_t open = out.rfind("<GuiElement", at);
                const size_t close = out.find("/>", at);
                if (open == std::string::npos || open < window || close == std::string::npos || close > end)
                    break;
                size_t from = open;
                while (from > 0 && (out[from - 1] == ' ' || out[from - 1] == '\t'))
                    --from;
                if (from > 0 && out[from - 1] == '\n')
                    --from;
                if (from > 0 && out[from - 1] == '\r')
                    --from;
                out.erase(from, close + 2 - from);
                end -= close + 2 - from;
                at = from;
                ++removed;
            }
        }
        if (!removed)
            return {};
        Log::Write("Pause menu: %d button(s) hidden for a mod (restart %s, load %s, save %s)", removed,
                   hidden & MainMenu::PAUSE_RESTART ? "hidden" : "kept", hidden & MainMenu::PAUSE_LOAD ? "hidden" : "kept",
                   hidden & MainMenu::PAUSE_SAVE ? "hidden" : "kept");
        return out;
    }

    int __fastcall h_Parse(void* reader, void* edx, const char* text, int size, int flag)
    {
        if (const int hidden = g_pauseHidden.load(); text && size > 0 && hidden)
        {
            const std::string changed = WithoutPauseButtons(text, size, hidden);
            if (!changed.empty())
                return o_Parse(reader, edx, changed.data(), int(changed.size()), flag);
        }
        if (text && size > 0 && !g_buttons.empty())
        {
            const std::string changed = WithButtons(text, size);
            if (!changed.empty())
            {
                g_read = true;
                Log::Write("Main menu: %u button(s) of the mods added to the main menu", unsigned(g_buttons.size()));
                return o_Parse(reader, edx, changed.data(), int(changed.size()), flag);
            }
        }
        // frontend.xml read without a button to add: none can come later.
        if (text && size > 0 && std::string_view(text, size).find("<Window Name=\"MainMenu\"") != std::string_view::npos)
            g_read = true;
        return o_Parse(reader, edx, text, size, flag);
    }
}

bool MainMenu::Install()
{
    const Pattern::Region image = Pattern::GameImage();
    // The menus' file reader: size = files->Size(path); text = alloca(size);
    // files->Read(path, text, size, 0, 0); this->Parse(text, size, true); return true;
    const uint8_t* call = Pattern::Find(image, "FF 50 68 6A 01 57 53 8B CE E8 ?? ?? ?? ?? B0 01", "Menus' XML reader");
    if (!call)
        return false;
    void* parse = const_cast<uint8_t*>(Pattern::RelativeTarget(call + 9));
    MH_STATUS s = MH_CreateHook(parse, reinterpret_cast<void*>(&h_Parse), reinterpret_cast<void**>(&o_Parse));
    if (s == MH_OK)
        s = MH_EnableHook(parse);
    Log::Write("Hook %-34s %s (%s)", "XML reader (menus)", s == MH_OK ? "installed" : "FAILED", MH_StatusToString(s));
    return s == MH_OK;
}

bool MainMenu::AddButton(const char* label, int owner, int button)
{
    if (!o_Parse || g_read || !label || !label[0] || g_buttons.size() >= 8)
        return false;
    g_buttons.push_back({GameEncoding(label), owner, button});
    return true;
}

bool MainMenu::Clicked(const char* name)
{
    const size_t prefix = std::strlen(WINDOW_PREFIX);
    if (!name || std::strncmp(name, WINDOW_PREFIX, prefix) != 0)
        return false;
    const size_t i = std::strtoul(name + prefix, nullptr, 10);
    if (i < g_buttons.size())
    {
        Log::Write("Main menu: \"%s\" clicked", g_buttons[i].label.c_str());
        Mods::MainMenuClicked(g_buttons[i].owner, g_buttons[i].button);
    }
    return true;
}

void MainMenu::Open(const char* name)
{
    if (!name || !name[0])
        return;
    std::lock_guard lock(g_openLock);
    if (g_toOpen.size() < 8)
        g_toOpen.emplace_back(name);
}

void MainMenu::Frame()
{
    std::vector<std::string> names;
    {
        std::lock_guard lock(g_openLock);
        names.swap(g_toOpen);
    }
    for (const std::string& name : names)
        if (!Profiles::OpenNamed(name.c_str()))
            Log::Write("Main menu: \"%s\" not opened: no window of the menus is shown", name.c_str());
}

void MainMenu::HidePauseButtons(int hidden)
{
    const int was = g_pauseHidden.exchange(hidden & (PAUSE_RESTART | PAUSE_LOAD | PAUSE_SAVE));
    if (was != g_pauseHidden.load())
        Log::Write("Pause menu: buttons hidden from the next mission loaded: %d", g_pauseHidden.load());
}
