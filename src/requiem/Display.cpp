#include "Display.h"
#include "Photo.h"
#include "Game.h"
#include "Log.h"
#include "Pattern.h"
#include "Player.h"
#include "Profiles.h"
#include "Render.h"
#include "Settings.h"

#include <MinHook.h>
#include <windows.h>
#include <intrin.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>

// Aspect labels, read by the game's Options menu instead of its table of four
// (see AspectLabel). The first four keep the engine's numbering.
extern "C" const char* g_requiemAspects[8] = {"4:3", "5:4", "16:9", "16:10", "21:9", "32:9", "3:2", "5:3"};

namespace
{
    // An entry of ZRenderWintel::m_Resolutions (Steam build).
    struct Entry
    {
        uint32_t width;
        uint32_t height;
        uint32_t bits;
        uint32_t aspect;     // index into g_requiemAspects
        uint32_t fullscreen; // read by ChangeResolution
    };
    static_assert(sizeof(Entry) == 20);

    constexpr size_t LIST_OFFSET = 0x1380; // ZRenderWintel::GetResolutions: lea eax, [ecx+1380h]
    constexpr size_t LIST_SIZE = 20;       // including a zeroed entry that ends the list

    constexpr float RATIOS[8] = {4.f / 3.f, 5.f / 4.f, 16.f / 9.f, 16.f / 10.f, 2.38f, 32.f / 9.f, 3.f / 2.f, 5.f / 3.f};

    // Order of preference when the screen offers more modes than the list can hold.
    constexpr Display::Mode PREFERRED[] = {
        {1920, 1080}, {2560, 1440}, {3840, 2160}, {3440, 1440}, {2560, 1080}, {3840, 1600}, {5120, 1440},
        {1920, 1200}, {2560, 1600}, {1280, 720},  {1600, 900},  {1366, 768},  {1680, 1050}, {1440, 900},
        {1280, 800},  {5120, 2160}, {1024, 768},  {1280, 1024}, {1600, 1200}, {800, 600},
    };

    using FnProjection = void(__fastcall*)(void* engine, void* edx, float* matrix, void* camera,
                                            const uint32_t* viewport, int infiniteFar, int firstPerson);
    using FnChangeResolution = void(__fastcall*)(void* engine, void* edx, const Entry* entry);
    FnProjection o_Projection = nullptr;
    FnChangeResolution g_ChangeResolution = nullptr;
    FnChangeResolution o_ChangeResolution = nullptr;
    bool g_changingForRequiem = false;

    // Who asks for a new resolution: the game's own Options menu lays its pages out again
    // afterwards, which Requiem's change from the profile screen does not do yet. The log
    // names the caller, to find that step.
    void __fastcall h_ChangeResolution(void* engine, void* edx, const Entry* entry)
    {
        if (!g_changingForRequiem)
            Log::Write("ChangeResolution asked by the game from %p", _ReturnAddress());
        o_ChangeResolution(engine, edx, entry);
    }

    std::mutex g_lock;
    std::vector<Display::Mode> g_modes;   // offered list, sorted
    Entry g_list[LIST_SIZE]{};            // as written into the engine
    bool g_listBuilt = false;
    bool g_engineListLogged = false;
    bool g_requestPending = false;
    Display::Mode g_request;
    // The world view's projection scales (1 / tan of the half angles), as last drawn.
    float g_projection[2] = {};
    // Its depth terms (z' = z * m10 + m14, w' = z): what turns a depth buffer value back into a distance.
    float g_depthTerms[2] = {};

    uint32_t AspectIndex(uint32_t width, uint32_t height)
    {
        if (!height)
            return 0;
        const float ratio = float(width) / float(height);
        uint32_t best = 0;
        for (uint32_t i = 1; i < 8; ++i)
            if (std::fabs(RATIOS[i] - ratio) < std::fabs(RATIOS[best] - ratio))
                best = i;
        return best;
    }

    // Replaces "mov ecx, [esp+edx*4+28h] ; mov edx, [eax+4]" (7 bytes) in the menu: the
    // label comes from g_requiemAspects. Reached through a CALL, so esp is off by 4,
    // which is why nothing is read from the stack any more.
    __declspec(naked) void AspectLabel()
    {
        __asm {
            and edx, 7
            mov ecx, dword ptr g_requiemAspects[edx * 4]
            mov edx, dword ptr [eax + 4]
            ret
        }
    }

    bool WriteCall(uint8_t* where, size_t length, void* target)
    {
        DWORD protection = 0;
        if (!VirtualProtect(where, length, PAGE_EXECUTE_READWRITE, &protection))
            return false;
        where[0] = 0xE8;
        const int32_t relative = int32_t(reinterpret_cast<uint8_t*>(target) - (where + 5));
        std::memcpy(where + 1, &relative, 4);
        for (size_t i = 5; i < length; ++i)
            where[i] = 0x90;
        VirtualProtect(where, length, protection, &protection);
        FlushInstructionCache(GetCurrentProcess(), where, length);
        return true;
    }

    void __fastcall h_Projection(void* engine, void* edx, float* m, void* camera, const uint32_t* viewport,
                                 int infiniteFar, int firstPerson)
    {
        o_Projection(engine, edx, m, camera, viewport, infiniteFar, firstPerson);
        if (!m || !viewport || m[11] != 1.0f)
            return; // orthographic projection

        // Only views the size of the screen: a light's shadow map also goes through here,
        // with its own size, and must not be distorted.
        const auto& state = Render::Get();
        if (viewport[2] - viewport[0] != state.width || viewport[3] - viewport[1] != state.height)
            return;
        // Hor+ widens the sides; photo mode's zoom narrows or widens the whole view.
        const float k = Config::Get().horPlus ? Display::HorPlusFactor() : 1.f;
        const float zoom = Photo::Zoom();
        if (k <= 1.001f && std::fabs(zoom - 1.f) < 1e-4f)
        {
            if (!firstPerson)
                g_projection[0] = m[0], g_projection[1] = m[5], g_depthTerms[0] = m[10], g_depthTerms[1] = m[14];
            return;
        }

        // The camera of the UI windows ("Welcome to the training mission"…) also goes
        // through here: exactly 45° and a far plane at 3,000, while the game's cameras see
        // to 20,000 or 30,000. Widened, the UI shrank by as much; it is left alone.
        const auto* space = static_cast<const uint8_t*>(camera);
        const float angle = *reinterpret_cast<const float*>(space + (firstPerson ? 0x108 : 0x104));
        const float farPlane = *reinterpret_cast<const float*>(space + 0x100);
        if (std::fabs(angle - 0.7853982f) < 1e-4f && farPlane <= 3000.5f)
            return;

        static bool logged = false;
        if (!logged && k > 1.001f)
        {
            logged = true;
            Log::Write("Hor+: factor %.3f, angle %.1f° -> %.1f° (horizontal), %.1f° -> %.1f° (vertical)", k,
                       2.f * std::atan(1.f / m[0]) * 57.29578f, 2.f * std::atan(k / m[0]) * 57.29578f,
                       2.f * std::atan(1.f / m[5]) * 57.29578f, 2.f * std::atan(k / m[5]) * 57.29578f);
        }
        m[0] *= zoom / k; // 1 / tan(horizontal angle / 2)
        m[5] *= zoom / k; // 1 / tan(vertical angle / 2)
        if (!firstPerson)
            g_projection[0] = m[0], g_projection[1] = m[5], g_depthTerms[0] = m[10], g_depthTerms[1] = m[14];
    }

    // ZViewSpace::SetClipPlanesFromCameraSpace: what a camera draws is chosen with the planes of
    // its camera space (ZCameraSpace, 0x30: up to twelve planes, their count at 0x138), set
    // from the game's own angle. Widened by Hor+, the picture showed at its sides what those
    // planes had left out: blank strips, filled in only once the view turned. The side planes
    // go through the camera (no distance term): a plane of normal (nx, ny, nz) meets z = 1 at
    // -nz / nx (or -nz / ny), so multiplying nz by the factor widens it by as much. They are
    // put back afterwards: the camera space is read again for the projection.
    using FnClipPlanes = void(__fastcall*)(void* view, void* edx, uint8_t* space);
    FnClipPlanes o_ClipPlanes = nullptr;
    constexpr uint32_t SPACE_PLANES = 0x30;
    constexpr uint32_t SPACE_PLANE_COUNT = 0x138;
    constexpr uint32_t SPACE_ORTHOGONAL = 0x140;
    constexpr float CLIP_MARGIN = 1.03f; // a little more, for what stands at the very edge

    const uint8_t* g_lastSpace = nullptr;

    void __fastcall h_ClipPlanes(void* view, void* edx, uint8_t* space)
    {
        g_lastSpace = space;
        // As wide as the picture: Hor+, and photo mode's zoom when it widens the view.
        const float k = (Config::Get().horPlus ? Display::HorPlusFactor() : 1.f) * (std::max)(1.f, 1.f / Photo::Zoom());
        if (!space || k <= 1.001f || space[SPACE_ORTHOGONAL])
            return o_ClipPlanes(view, edx, space);
        auto* planes = reinterpret_cast<float*>(space + SPACE_PLANES);
        const uint32_t count = (std::min)(*reinterpret_cast<const uint32_t*>(space + SPACE_PLANE_COUNT), 12u);
        float saved[48];
        std::memcpy(saved, planes, sizeof(float) * 4 * count);
        for (uint32_t i = 0; i < count; ++i)
        {
            float* n = planes + 4 * i;
            if (std::fabs(n[3]) > 1e-3f || std::fabs(n[2]) > 0.999f)
                continue; // near and far, or a plane that does not go through the camera
            n[2] *= k * CLIP_MARGIN;
            const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (length > 0.f)
                n[0] /= length, n[1] /= length, n[2] /= length;
        }
        o_ClipPlanes(view, edx, space);
        std::memcpy(planes, saved, sizeof(float) * 4 * count);
    }

    // The screen's modes, without duplicates, within what the engine's list can hold.
    std::vector<Display::Mode> ReadScreenModes()
    {
        std::vector<Display::Mode> modes;
        const auto& state = Render::Get();
        if (!state.device)
            return modes;
        IDirect3D9* d3d = nullptr;
        D3DDEVICE_CREATION_PARAMETERS creation{};
        if (FAILED(state.device->GetDirect3D(&d3d)) || FAILED(state.device->GetCreationParameters(&creation)))
            return modes;

        D3DDISPLAYMODE desktop{};
        d3d->GetAdapterDisplayMode(creation.AdapterOrdinal, &desktop);
        const bool windowed = state.parameters.Windowed != FALSE;
        const UINT count = d3d->GetAdapterModeCount(creation.AdapterOrdinal, D3DFMT_X8R8G8B8);
        for (UINT i = 0; i < count; ++i)
        {
            D3DDISPLAYMODE m{};
            if (FAILED(d3d->EnumAdapterModes(creation.AdapterOrdinal, D3DFMT_X8R8G8B8, i, &m)))
                continue;
            if (m.Width < 800 || m.Height < 600)
                continue;
            // Narrower than 5:4 (1920x2160: half a DSR or picture-by-picture screen): no game
            // is shown that way, and the menu has no label for it.
            if (m.Width * 4 < m.Height * 5)
                continue;
            // In a window, nothing larger than the desktop (the engine's own rule).
            if (windowed && (m.Width > desktop.Width || m.Height > desktop.Height))
                continue;
            const bool known = std::any_of(modes.begin(), modes.end(), [&](const Display::Mode& x) {
                return x.width == m.Width && x.height == m.Height;
            });
            if (!known)
                modes.push_back({m.Width, m.Height});
        }
        d3d->Release();

        if (modes.size() > LIST_SIZE - 1)
        {
            // Too many modes: the desktop size, then the common formats, then the largest.
            auto rank = [&](const Display::Mode& x) -> int {
                if (x.width == desktop.Width && x.height == desktop.Height)
                    return -1;
                for (int i = 0; i < int(std::size(PREFERRED)); ++i)
                    if (PREFERRED[i].width == x.width && PREFERRED[i].height == x.height)
                        return i;
                return 1000 - int((x.width * x.height) / 100000);
            };
            std::stable_sort(modes.begin(), modes.end(),
                             [&](const Display::Mode& a, const Display::Mode& b) { return rank(a) < rank(b); });
            modes.resize(LIST_SIZE - 1);
        }
        std::sort(modes.begin(), modes.end(), [](const Display::Mode& a, const Display::Mode& b) {
            return a.width != b.width ? a.width < b.width : a.height < b.height;
        });
        return modes;
    }

    void LogList(const char* title, const Entry* list)
    {
        std::string text;
        for (size_t i = 0; i < LIST_SIZE && list[i].width; ++i)
        {
            char one[64];
            sprintf_s(one, "%s%ux%u (a%u f%u)", i ? ", " : "", list[i].width, list[i].height, list[i].aspect,
                      list[i].fullscreen);
            text += one;
        }
        Log::Write("%s: %s", title, text.empty() ? "(empty)" : text.c_str());
    }

    // A resolution chosen in Requiem's overlay is also written to HitmanBloodMoney.ini,
    // which the game reads at start-up ("Resolution 1920x1080").
    void SaveToGameIni(Display::Mode mode)
    {
        const std::wstring path = Game::Folder() + L"\\HitmanBloodMoney.ini";
        std::ifstream input(path, std::ios::binary);
        if (!input)
            return;
        std::stringstream buffer;
        buffer << input.rdbuf();
        input.close();
        std::string text = buffer.str();
        char line[64];
        sprintf_s(line, "Resolution %ux%u", mode.width, mode.height);
        size_t start = 0;
        bool replaced = false;
        while (start < text.size())
        {
            size_t end = text.find('\n', start);
            if (end == std::string::npos)
                end = text.size();
            if (text.compare(start, 11, "Resolution ") == 0)
            {
                size_t lineEnd = end;
                if (lineEnd > start && text[lineEnd - 1] == '\r')
                    --lineEnd;
                text.replace(start, lineEnd - start, line);
                replaced = true;
                break;
            }
            start = end + 1;
        }
        if (!replaced)
            text += std::string("\r\n") + line + "\r\n";
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << text;
    }
}

bool Display::Install()
{
    const Pattern::Region image = Pattern::GameImage();
    bool all = true;

    // ZRenderWintelD3D::CreateFrustumFromCameraSpace (0x488D10 in the Steam build).
    if (const uint8_t* projection = Pattern::Find(image,
            "83 EC 0C 8B 44 24 18 8B 10 56 8B F1 8B 48 08 2B CA 85 C9 89 4C 24 1C DB 44 24 1C 57 7D 06 D8 05 "
            "?? ?? ?? ?? 8B 50 0C D9 5C 24 08 2B 50 04",
            "ZRenderWintelD3D::CreateFrustumFromCameraSpace"))
    {
        MH_STATUS s = MH_CreateHook(const_cast<uint8_t*>(projection), reinterpret_cast<void*>(&h_Projection),
                                    reinterpret_cast<void**>(&o_Projection));
        if (s == MH_OK)
            s = MH_EnableHook(const_cast<uint8_t*>(projection));
        Log::Write("Hook %-34s %s (%s)", "CreateFrustumFromCameraSpace", s == MH_OK ? "installed" : "FAILED",
                   MH_StatusToString(s));
        all &= s == MH_OK;
    }
    else
        all = false;

    // ZViewSpace::SetClipPlanesFromCameraSpace (0x479790).
    if (const uint8_t* clip = Pattern::Find(image, "53 55 8B 6C 24 0C 56 8B F1 6A 0C 8D 46 18 50 8B CD E8",
                                            "ZViewSpace::SetClipPlanesFromCameraSpace"))
    {
        MH_STATUS s = MH_CreateHook(const_cast<uint8_t*>(clip), reinterpret_cast<void*>(&h_ClipPlanes),
                                    reinterpret_cast<void**>(&o_ClipPlanes));
        if (s == MH_OK)
            s = MH_EnableHook(const_cast<uint8_t*>(clip));
        Log::Write("Hook %-34s %s (%s)", "SetClipPlanesFromCameraSpace", s == MH_OK ? "installed" : "FAILED",
                   MH_StatusToString(s));
        all &= s == MH_OK;
    }
    else
        all = false;

    // ZRenderWintel::ChangeResolution (0x4847D0): for Requiem's overlay.
    g_ChangeResolution = reinterpret_cast<FnChangeResolution>(const_cast<uint8_t*>(Pattern::Find(image,
        "53 56 8B 35 ?? ?? ?? ?? 8B 96 84 00 00 00 57 8B 7C 24 10 8B 07 32 DB 3B D0 74 0A 89 86 94 00 00 00",
        "ZRenderWintel::ChangeResolution")));
    all &= g_ChangeResolution != nullptr;
    if (g_ChangeResolution)
    {
        MH_STATUS s = MH_CreateHook(reinterpret_cast<void*>(g_ChangeResolution), reinterpret_cast<void*>(&h_ChangeResolution),
                                    reinterpret_cast<void**>(&o_ChangeResolution));
        if (s == MH_OK)
            s = MH_EnableHook(reinterpret_cast<void*>(g_ChangeResolution));
        if (s != MH_OK)
            o_ChangeResolution = g_ChangeResolution = nullptr; // nothing to call through
        Log::Write("Hook %-34s %s (%s)", "ChangeResolution", s == MH_OK ? "installed" : "FAILED", MH_StatusToString(s));
        all &= s == MH_OK;
    }

    // The "1920x1080 - ( 16:9 )" text of the Resolution option (0x6952B0).
    if (const uint8_t* labels = Pattern::Find(image,
            "C7 44 24 28 ?? ?? ?? ?? C7 44 24 2C ?? ?? ?? ?? C7 44 24 30 ?? ?? ?? ?? C7 44 24 34 ?? ?? ?? ?? "
            "8B 4C 94 28 8B 50 04 8B 00",
            "menu aspect labels"))
    {
        const bool ok = WriteCall(const_cast<uint8_t*>(labels) + 32, 7, reinterpret_cast<void*>(&AspectLabel));
        Log::Write("Menu aspect labels: %s", ok ? "Requiem's" : "FAILED (VirtualProtect)");
        all &= ok;
    }
    else
        all = false;
    return all;
}

namespace
{
    // The desktop's resolution on the game's screen (the registry mode: not the one a
    // fullscreen game may have switched to).
    Display::Mode DesktopMode()
    {
        Display::Mode mode;
        MONITORINFOEXW monitor{};
        monitor.cbSize = sizeof(monitor);
        const HWND window = Render::Get().window;
        if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &monitor))
            return mode;
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsW(monitor.szDevice, ENUM_REGISTRY_SETTINGS, &dm))
            mode = {dm.dmPelsWidth, dm.dmPelsHeight};
        return mode;
    }

    // First start with Requiem: the game is given the screen's own resolution, once, as if
    // it had been chosen in its Options menu (and saved to HitmanBloodMoney.ini). The game
    // starts at 800x600 or 1024x768 otherwise. A later choice of the player is never undone.
    void NativeResolutionOnce()
    {
        Settings& settings = Config::Get();
        const auto& state = Render::Get();
        if (settings.nativeResolutionSet || state.frames < 240)
            return;
        settings.nativeResolutionSet = true;
        Config::Save();
        const Display::Mode desktop = DesktopMode();
        if (!desktop.width)
            return;
        if (desktop.width == state.width && desktop.height == state.height)
        {
            Log::Write("First start: already at the screen's resolution (%ux%u)", desktop.width, desktop.height);
            return;
        }
        for (const auto& mode : g_modes)
            if (mode.width == desktop.width && mode.height == desktop.height)
            {
                Log::Write("First start: screen resolution %ux%u given to the game (was %ux%u)", desktop.width,
                           desktop.height, state.width, state.height);
                g_request = mode;
                g_requestPending = true;
                return;
            }
        Log::Write("First start: the screen's resolution %ux%u is not in the list", desktop.width, desktop.height);
    }
}

void Display::BeforeFrame(void* engine)
{
    if (!engine || !Render::Get().device)
        return;
    auto* list = reinterpret_cast<Entry*>(static_cast<uint8_t*>(engine) + LIST_OFFSET);

    std::lock_guard lock(g_lock);
    if (!g_listBuilt)
    {
        g_modes = ReadScreenModes();
        g_listBuilt = !g_modes.empty();
        if (!g_listBuilt)
            return;
    }

    // The engine builds its list when the renderer starts (and again if it restarts it):
    // as soon as it is no longer ours, it is replaced.
    if (std::memcmp(list, g_list, sizeof(g_list)) != 0)
    {
        if (!g_engineListLogged)
        {
            g_engineListLogged = true;
            LogList("Engine list", list);
        }
        // The "fullscreen" field: the one the engine set (it follows the current mode).
        const uint32_t fullscreen = list[0].width ? list[0].fullscreen : (Render::Get().parameters.Windowed ? 0 : 1);
        std::memset(g_list, 0, sizeof(g_list));
        for (size_t i = 0; i < g_modes.size() && i < LIST_SIZE - 1; ++i)
            g_list[i] = {g_modes[i].width, g_modes[i].height, 32, AspectIndex(g_modes[i].width, g_modes[i].height),
                         fullscreen};
        std::memcpy(list, g_list, sizeof(g_list));
        LogList("Requiem list", g_list);
    }
    NativeResolutionOnce();
}

void Display::AfterFrame(void* engine)
{
    // [Display] test_switch="<seconds>:<width>x<height>": the automated tests change the
    // resolution as the menu's Apply button does, that many seconds after the first frame.
    static const DWORD firstFrame = GetTickCount();
    static bool testSwitchDone = false;
    if (!testSwitchDone && !Config::Get().displayTestSwitch.empty())
    {
        unsigned seconds = 0;
        Mode mode;
        if (sscanf_s(Config::Get().displayTestSwitch.c_str(), "%u:%ux%u", &seconds, &mode.width, &mode.height) != 3)
            testSwitchDone = true;
        else if (GetTickCount() - firstFrame >= seconds * 1000)
        {
            testSwitchDone = true;
            Request(mode);
        }
    }

    // ChangeResolution resizes the window and clears the renderer, which presents a
    // frame of its own: Flip runs again inside this call. It is therefore made after
    // the game's frame, without holding the lock, and never twice at once.
    static bool changing = false;
    if (changing || !engine || !g_ChangeResolution)
        return;
    const Entry* entry = nullptr;
    Mode mode;
    // The engine cannot change resolution during a mission: ChangeResolution then faults
    // inside the game (0x48FD43, reading a null pointer), Requiem's features on or off.
    // A choice made in a mission waits for the menus.
    if (Player::InMission())
        return;
    {
        std::lock_guard lock(g_lock);
        if (!g_requestPending)
            return;
        g_requestPending = false;
        auto* list = reinterpret_cast<Entry*>(static_cast<uint8_t*>(engine) + LIST_OFFSET);
        for (size_t i = 0; i < LIST_SIZE && g_list[i].width; ++i)
            if (g_list[i].width == g_request.width && g_list[i].height == g_request.height)
            {
                entry = &list[i];
                mode = g_request;
                break;
            }
    }
    if (!entry)
        return;
    Log::Write("Resolution requested by Requiem: %ux%u", mode.width, mode.height);
    changing = g_changingForRequiem = true;
    o_ChangeResolution(engine, nullptr, entry);
    changing = g_changingForRequiem = false;
    SaveToGameIni(mode);
    Log::Write("Resolution changed: %ux%u", mode.width, mode.height);
    Profiles::ReopenWindow();
}

std::vector<Display::Mode> Display::Modes()
{
    std::lock_guard lock(g_lock);
    return g_modes;
}

const char* Display::Aspect(uint32_t width, uint32_t height)
{
    return g_requiemAspects[AspectIndex(width, height)];
}

void Display::Request(Mode mode)
{
    std::lock_guard lock(g_lock);
    g_request = mode;
    g_requestPending = true;
}

float Display::HorPlusFactor()
{
    const auto& state = Render::Get();
    if (!state.height)
        return 1.f;
    const float k = (float(state.width) / float(state.height)) / (4.f / 3.f);
    return k > 1.f ? k : 1.f;
}

bool Display::Projection(float& sx, float& sy)
{
    sx = g_projection[0];
    sy = g_projection[1];
    return sx > 0.f && sy > 0.f;
}

bool Display::DepthTerms(float& scale, float& offset)
{
    scale = g_depthTerms[0];
    offset = g_depthTerms[1];
    return scale > 0.f && offset < 0.f;
}

const uint8_t* Display::LastCameraSpace()
{
    return g_lastSpace;
}
