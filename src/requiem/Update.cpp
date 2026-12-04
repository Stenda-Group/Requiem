#include "Update.h"
#include "Game.h"
#include "Log.h"
#include "Settings.h"

#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>

#include <algorithm>
#include <mutex>
#include <regex>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")

namespace
{
    using json = nlohmann::json;

    constexpr const char* OWNER_REPO = "Stenda-Group/Requiem";
    constexpr const char* LATEST = "https://api.github.com/repos/Stenda-Group/Requiem/releases/latest";
    constexpr const char* RELEASES = "https://github.com/Stenda-Group/Requiem/releases";
    constexpr size_t MAX_DOWNLOAD = 32u * 1024 * 1024;

    // The files an update replaces: published under their own name, and where they go.
    struct Target
    {
        const char* name;
        bool inRequiemFolder; // Requiem\ (true) or the game folder (false)
    };
    const Target TARGETS[] = {{"Requiem.dll", true}, {"nvCPL.dll", false}};

    std::mutex g_lock;
    Update::State g_state;
    std::string g_urls[2], g_sums[2];

    std::wstring Wide(const std::string& text)
    {
        if (text.empty())
            return {};
        const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
        std::wstring out(n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
        return out;
    }

    std::wstring PathOf(const Target& target)
    {
        return (target.inRequiemFolder ? Game::RequiemFolder() : Game::Folder()) + L"\\" + Wide(target.name);
    }

    // An HTTPS GET; WinHTTP follows GitHub's redirection to its download host. False
    // unless the answer is 200 with a body.
    bool Get(const std::string& url, std::string& body, DWORD& status)
    {
        body.clear();
        status = 0;
        const std::wstring wide = Wide(url);
        URL_COMPONENTS parts{};
        parts.dwStructSize = sizeof(parts);
        wchar_t host[256] = {}, path[4096] = {};
        parts.lpszHostName = host;
        parts.dwHostNameLength = static_cast<DWORD>(std::size(host));
        parts.lpszUrlPath = path;
        parts.dwUrlPathLength = static_cast<DWORD>(std::size(path));
        if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS)
            return false;

        const std::wstring agent = Wide(std::string("Requiem/") + REQUIEM_VERSION);
        HINTERNET session = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
        HINTERNET connection = session ? WinHttpConnect(session, host, parts.nPort, 0) : nullptr;
        HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                                             WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                       : nullptr;
        bool ok = false;
        if (request)
        {
            DWORD timeout = 20000;
            WinHttpSetOption(request, WINHTTP_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
            const wchar_t* headers = L"Accept: application/vnd.github+json, application/octet-stream\r\n";
            if (WinHttpSendRequest(request, headers, static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(request, nullptr))
            {
                DWORD size = sizeof(status);
                WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
                if (status == 200)
                {
                    ok = true;
                    DWORD available = 0;
                    while (WinHttpQueryDataAvailable(request, &available) && available > 0)
                    {
                        const size_t start = body.size();
                        if (start + available > MAX_DOWNLOAD)
                        {
                            ok = false;
                            break;
                        }
                        body.resize(start + available);
                        DWORD read = 0;
                        if (!WinHttpReadData(request, body.data() + start, available, &read))
                        {
                            ok = false;
                            break;
                        }
                        body.resize(start + read);
                    }
                }
            }
        }
        if (request)
            WinHttpCloseHandle(request);
        if (connection)
            WinHttpCloseHandle(connection);
        if (session)
            WinHttpCloseHandle(session);
        return ok && !body.empty();
    }

    std::string Sha256(const std::string& data)
    {
        BCRYPT_ALG_HANDLE algorithm = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        unsigned char digest[32] = {};
        const bool ok =
            BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
            BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) == 0 &&
            BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),
                           static_cast<ULONG>(data.size()), 0) == 0 &&
            BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0;
        if (hash)
            BCryptDestroyHash(hash);
        if (algorithm)
            BCryptCloseAlgorithmProvider(algorithm, 0);
        if (!ok)
            return {};
        static const char* HEX = "0123456789abcdef";
        std::string out;
        for (unsigned char c : digest)
        {
            out += HEX[c >> 4];
            out += HEX[c & 15];
        }
        return out;
    }

    // Puts a DLL that may be loaded in place: the current one becomes "<name>.old".
    bool Replace(const std::wstring& target, const std::string& bytes)
    {
        const std::wstring fresh = target + L".new", old = target + L".old";
        HANDLE file = CreateFileW(fresh.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return false;
        DWORD written = 0;
        const bool wrote = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
                           written == bytes.size();
        CloseHandle(file);
        if (!wrote)
        {
            DeleteFileW(fresh.c_str());
            return false;
        }
        if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            // An ".old" from an update installed earlier in this same session is still
            // loaded and cannot be deleted; the target, then, is not loaded.
            DeleteFileW(old.c_str());
            if (GetFileAttributesW(old.c_str()) != INVALID_FILE_ATTRIBUTES)
            {
                if (!DeleteFileW(target.c_str()))
                {
                    DeleteFileW(fresh.c_str());
                    return false;
                }
            }
            else if (!MoveFileExW(target.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING))
            {
                DeleteFileW(fresh.c_str());
                return false;
            }
        }
        if (MoveFileExW(fresh.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
            return true;
        MoveFileExW(old.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING); // the old one goes back
        return false;
    }

    void Fail(const std::string& error)
    {
        Log::Write("Update: %s", error.c_str());
        std::lock_guard<std::mutex> guard(g_lock);
        g_state.stage = Update::Stage::Failed;
        g_state.error = error;
    }

    void Installing()
    {
        std::string urls[2], sums[2], version;
        {
            std::lock_guard<std::mutex> guard(g_lock);
            for (int i = 0; i < 2; ++i)
            {
                urls[i] = g_urls[i];
                sums[i] = g_sums[i];
            }
            version = g_state.latest;
        }
        // Both downloaded and checked before anything is touched.
        std::string files[2];
        for (int i = 0; i < 2; ++i)
        {
            DWORD status = 0;
            if (!Get(urls[i], files[i], status))
                return Fail(std::string(TARGETS[i].name) + " not downloaded (HTTP " + std::to_string(status) + ")");
            if (Sha256(files[i]) != sums[i])
                return Fail(std::string(TARGETS[i].name) + ": checksum differs from the release notes");
        }
        // The core first: an update whose loader failed still runs with the old loader,
        // which only loads Requiem\Requiem.dll.
        for (int i = 0; i < 2; ++i)
            if (!Replace(PathOf(TARGETS[i]), files[i]))
                return Fail(std::string("could not replace ") + TARGETS[i].name);
        Log::Write("Update: %s installed, active the next time the game starts", version.c_str());
        std::lock_guard<std::mutex> guard(g_lock);
        g_state.stage = Update::Stage::Installed;
    }

    void Checking()
    {
        Sleep(5000); // out of the way of the start-up
        std::string body;
        DWORD status = 0;
        if (!Get(LATEST, body, status))
        {
            Log::Write("Update: latest release not read (HTTP %lu)", status);
            std::lock_guard<std::mutex> guard(g_lock);
            g_state.stage = Update::Stage::UpToDate;
            g_state.error = status == 404 ? "no public release found" : "releases not reachable";
            return;
        }
        const json release = json::parse(body, nullptr, false);
        if (!release.is_object())
            return;
        const std::string tag = release.value("tag_name", std::string());
        if (!Update::IsNewer(tag, REQUIEM_VERSION))
        {
            Log::Write("Update: up to date (latest published: %s)", tag.empty() ? "?" : tag.c_str());
            std::lock_guard<std::mutex> guard(g_lock);
            g_state.stage = Update::Stage::UpToDate;
            g_state.latest = tag.substr(tag.rfind('v', 0) == 0 ? 1 : 0);
            return;
        }
        const std::string notes = release.value("body", std::string());
        const std::string prefix = std::string("https://github.com/") + OWNER_REPO + "/";
        std::string urls[2], sums[2];
        if (release.contains("assets") && release["assets"].is_array())
            for (const json& asset : release["assets"])
                for (int i = 0; i < 2; ++i)
                    if (asset.value("name", std::string()) == TARGETS[i].name)
                    {
                        const std::string url = asset.value("browser_download_url", std::string());
                        if (url.rfind(prefix, 0) == 0)
                            urls[i] = url;
                    }
        for (int i = 0; i < 2; ++i)
            sums[i] = Update::ChecksumInNotes(notes, TARGETS[i].name);
        std::string page = release.value("html_url", std::string());
        if (page.rfind(prefix, 0) != 0)
            page = RELEASES;

        std::lock_guard<std::mutex> guard(g_lock);
        g_state.stage = Update::Stage::Available;
        g_state.latest = tag.substr(tag.rfind('v', 0) == 0 ? 1 : 0);
        g_state.page = page;
        g_state.installable = true;
        for (int i = 0; i < 2; ++i)
        {
            g_urls[i] = urls[i];
            g_sums[i] = sums[i];
            if (urls[i].empty() || sums[i].empty())
                g_state.installable = false;
        }
        Log::Write("Update: %s available (this is %s)%s", g_state.latest.c_str(), REQUIEM_VERSION,
                   g_state.installable ? "" : ", without files that can be checked: its page only");
    }

    std::vector<int> Numbers(const std::string& text)
    {
        std::vector<int> numbers;
        int n = -1;
        for (size_t i = 0; i < text.size(); ++i)
        {
            const char c = text[i];
            if (c >= '0' && c <= '9')
                n = (n < 0 ? 0 : n * 10) + (c - '0');
            else if (c == '.')
            {
                numbers.push_back((std::max)(n, 0));
                n = -1;
            }
            else if (c == 'v' && i == 0)
                continue;
            else
                break;
        }
        if (n >= 0)
            numbers.push_back(n);
        return numbers;
    }
}

void Update::Install()
{
    // What the previous update replaced is no longer loaded.
    for (const Target& target : TARGETS)
        DeleteFileW((PathOf(target) + L".old").c_str());
    std::lock_guard<std::mutex> guard(g_lock);
    g_state.current = REQUIEM_VERSION;
    if (!Config::Get().checkUpdates)
    {
        g_state.stage = Stage::Off;
        Log::Write("Update: checking is off");
        return;
    }
    g_state.stage = Stage::Checking;
    std::thread(Checking).detach();
}

Update::State Update::Get()
{
    std::lock_guard<std::mutex> guard(g_lock);
    return g_state;
}

void Update::Download()
{
    {
        std::lock_guard<std::mutex> guard(g_lock);
        if ((g_state.stage != Stage::Available && g_state.stage != Stage::Failed) || !g_state.installable)
            return;
        g_state.stage = Stage::Downloading;
        g_state.error.clear();
    }
    std::thread(Installing).detach();
}

void Update::OpenPage()
{
    std::string page;
    {
        std::lock_guard<std::mutex> guard(g_lock);
        page = g_state.page.empty() ? RELEASES : g_state.page;
    }
    ShellExecuteW(nullptr, L"open", Wide(page).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool Update::IsNewer(const std::string& remote, const std::string& local)
{
    std::vector<int> a = Numbers(remote), b = Numbers(local);
    if (a.empty() || b.empty())
        return false;
    const size_t n = (std::max)(a.size(), b.size());
    a.resize(n, 0);
    b.resize(n, 0);
    return a > b;
}

std::string Update::ChecksumInNotes(const std::string& notes, const std::string& file)
{
    const size_t at = notes.find("`" + file + "`");
    if (at == std::string::npos)
        return {};
    static const std::regex SUM("SHA-256 `([0-9a-f]{64})`");
    std::smatch match;
    const std::string after = notes.substr(at, 200);
    return std::regex_search(after, match, SUM) ? match[1].str() : std::string();
}
