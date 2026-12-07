#include "Studio.h"
#include "Actors.h"
#include "Awareness.h"
#include "Log.h"
#include "FreeCam.h"
#include "Player.h"

#include <windows.h>
#include <oleauto.h>
#include <wincodec.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace
{
    // How a photo is framed. The camera stands where the person looks, at the height of what is
    // photographed, and the projection is narrowed (a longer lens flattens the face as a
    // portrait does, and keeps the background out). The middle of the frame is then cut out:
    // "crop" is the share of the frame's height kept.
    struct Lens
    {
        float distance; // cm from what is aimed at
        float zoom;     // the projection, narrowed
        float crop;     // share of the frame's height cut out
    };
    constexpr Lens FACE = {130.f, 2.2f, 0.72f};
    constexpr Lens BODY = {240.f, 1.0f, 0.92f};
    // An object: seen from above at an angle, from a distance after its length.
    constexpr Lens ITEM = {1.25f, 1.3f, 0.9f}; // distance: times the object's length
    constexpr float ITEM_PITCH = 0.85f;        // radians below the horizon
    // A view of the level: the whole frame, a little wider than the game's.
    constexpr Lens SCENE = {0.f, 0.85f, 1.f};
    // Frames before a view is taken: the camera may have gone far, the level fills in more.
    constexpr int SCENE_SETTLE_FRAMES = 12;
    // The head bone is the base of the skull. Aimed a little below it, the head sits near the
    // top of the portrait and the shoulders fill the rest, as on a card.
    constexpr float FACE_LIFT = 6.f;
    // Frames drawn with the camera in place before the photo: the level fills in the room the
    // camera stands in, and the game's HUD is gone.
    constexpr int SETTLE_FRAMES = 4;
    // A photo that comes out flat (the camera in a wall, a room the level does not draw) or
    // nearly black is taken again from either side; the best of the tries is kept.
    constexpr float SIDE_ANGLES[] = {0.f, 0.7f, -0.7f}; // radians around the person
    constexpr float GOOD_PHOTO = 14.f;
    constexpr float USELESS_PHOTO = 6.f;
    // Below this mean brightness (of 255) a photo is lit up, by MAX_GAIN at most.
    constexpr float DARK_PHOTO = 70.f;
    constexpr float MAX_GAIN = 2.6f;

    struct Shot
    {
        int ticket = 0;
        void* actor = nullptr; // nullptr: 47
        Studio::Framing framing = Studio::Framing::Face;
        int width = 0, height = 0;
        std::wstring path;
        float size = 0.f;   // an object's length, in cm (Framing::Item)
        int attempt = 0;    // SIDE_ANGLES
        float yaw = 0.f;    // the side asked for (fixed)
        float pitch = 0.f;  // radians: the camera lower, looking up (positive), or higher
        bool fixed = false; // one try, from "yaw"
        float best = -1.f;  // the score of the photo written (-1: none yet)
        float eye[3]{}, at[3]{}; // Framing::Scene
    };

    std::mutex g_lock;
    std::deque<Shot> g_queue;
    std::unordered_map<int, int> g_states; // ticket -> 0 waiting, 1 written, -1 failed
    int g_nextTicket = 1;

    // The game's thread only.
    bool g_current = false;
    Shot g_shot;
    int g_frames = 0;
    float g_mat[9]{}, g_pos[3]{};
    bool g_poseValid = false;
    std::atomic<bool> g_shooting = false;
    IDirect3DSurface9* g_still = nullptr; // what the screen showed before the first photo
    unsigned g_taken = 0, g_failed = 0;

    void Finish(int ticket, int state)
    {
        std::lock_guard lock(g_lock);
        g_states[ticket] = state;
        // A mod that never asks again keeps no more than this.
        if (g_states.size() > 4096)
            for (auto it = g_states.begin(); it != g_states.end();)
                it = it->second != 0 ? g_states.erase(it) : std::next(it);
    }

    // The camera's matrix as the free camera builds it: it looks along row 0, row 1 is its up,
    // row 2 its right.
    void Matrix(float yaw, float pitch, float m[9])
    {
        const float f[3] = {std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
        const float r[3] = {std::cos(yaw), 0.f, -std::sin(yaw)};
        const float u[3] = {f[1] * r[2] - f[2] * r[1], f[2] * r[0] - f[0] * r[2], f[0] * r[1] - f[1] * r[0]};
        std::memcpy(m, f, sizeof(f));
        std::memcpy(m + 3, u, sizeof(u));
        std::memcpy(m + 6, r, sizeof(r));
    }

    // Where the camera stands for the shot, read again each frame (a person still breathes).
    bool AimAtObject(const Shot& shot)
    {
        float m[9], at[3];
        if (!FreeCam::RootTM(shot.actor, m, at) || (at[0] == 0.f && at[1] == 0.f && at[2] == 0.f))
            return false;
        // From the side of its length (row 0, as for people and the camera): its right, flattened.
        float sx = m[6], sz = m[8];
        float flat = std::sqrt(sx * sx + sz * sz);
        if (flat < 0.2f)
            sx = m[3], sz = m[5], flat = std::sqrt(sx * sx + sz * sz);
        if (flat < 0.01f)
            sx = 1.f, sz = 0.f, flat = 1.f;
        sx /= flat, sz /= flat;
        // The tries: one side, the other, then the end of it.
        static constexpr float AROUND[] = {0.f, 3.14159265f, 1.5707963f};
        if (const float a = AROUND[shot.attempt]; a != 0.f)
        {
            const float c = std::cos(a), sn = std::sin(a), x = sx;
            sx = x * c - sz * sn;
            sz = x * sn + sz * c;
        }
        const float distance = std::max(30.f, shot.size * ITEM.distance);
        g_pos[0] = at[0] + sx * distance * std::cos(ITEM_PITCH);
        g_pos[1] = at[1] + distance * std::sin(ITEM_PITCH);
        g_pos[2] = at[2] + sz * distance * std::cos(ITEM_PITCH);
        const float to[3] = {at[0] - g_pos[0], at[1] - g_pos[1], at[2] - g_pos[2]};
        Matrix(std::atan2(to[0], to[2]), std::atan2(to[1], std::sqrt(to[0] * to[0] + to[2] * to[2])), g_mat);
        return true;
    }

    bool Aim(const Shot& shot)
    {
        if (shot.framing == Studio::Framing::Item)
            return AimAtObject(shot);
        if (shot.framing == Studio::Framing::Scene)
        {
            std::memcpy(g_pos, shot.eye, sizeof(g_pos));
            const float to[3] = {shot.at[0] - shot.eye[0], shot.at[1] - shot.eye[1], shot.at[2] - shot.eye[2]};
            const float flat = std::sqrt(to[0] * to[0] + to[2] * to[2]);
            if (flat + std::fabs(to[1]) < 1.f)
                return false;
            Matrix(std::atan2(to[0], to[2]), std::atan2(to[1], flat), g_mat);
            return true;
        }
        // 47 is not one of the actors: his place is the player's (feet below the centre).
        Actors::Group g;
        float head[3];
        if (shot.actor)
        {
            if (!Actors::GroupOf(shot.actor, g))
                return false;
            if (!Awareness::Head(shot.actor, head))
                head[0] = g.pos[0], head[1] = g.pos[1] + 160.f, head[2] = g.pos[2];
        }
        else
        {
            float centre[3], half = 0.f;
            if (!Player::HitmanPlacement(g.mat, centre, &half))
                return false;
            g.pos[0] = centre[0], g.pos[1] = centre[1] - half, g.pos[2] = centre[2];
            head[0] = g.pos[0], head[1] = g.pos[1] + 160.f, head[2] = g.pos[2];
        }
        // People look along -row 0 of their root matrix.
        float fx = -g.mat[0], fz = -g.mat[2];
        const float flat = std::sqrt(fx * fx + fz * fz);
        if (flat < 0.01f)
            fx = 0.f, fz = 1.f;
        else
            fx /= flat, fz /= flat;
        if (const float a = shot.fixed ? shot.yaw : SIDE_ANGLES[shot.attempt]; a != 0.f)
        {
            const float c = std::cos(a), sn = std::sin(a), x = fx;
            fx = x * c - fz * sn;
            fz = x * sn + fz * c;
        }

        const bool face = shot.framing == Studio::Framing::Face;
        const Lens& lens = face ? FACE : BODY;
        float aim[3];
        float distance = lens.distance;
        if (face)
            aim[0] = head[0], aim[1] = head[1] + FACE_LIFT, aim[2] = head[2];
        else
        {
            // Half-way between his feet and the top of his head, the distance after his height.
            const float tall = std::clamp(head[1] - g.pos[1] + 22.f, 120.f, 230.f);
            aim[0] = (g.pos[0] + head[0]) * 0.5f;
            aim[1] = g.pos[1] + tall * 0.5f;
            aim[2] = (g.pos[2] + head[2]) * 0.5f;
            distance *= tall / 182.f;
        }
        // From below for a head bowed over a table, a counter or a book: the game does not say
        // where a face looks, only where the head is.
        const float level = distance * std::cos(shot.pitch);
        g_pos[0] = aim[0] + fx * level;
        g_pos[1] = aim[1] - distance * std::sin(shot.pitch);
        g_pos[2] = aim[2] + fz * level;
        const float to[3] = {aim[0] - g_pos[0], aim[1] - g_pos[1], aim[2] - g_pos[2]};
        Matrix(std::atan2(to[0], to[2]), std::atan2(to[1], std::sqrt(to[0] * to[0] + to[2] * to[2])), g_mat);
        return true;
    }


    bool MakeFolders(const std::wstring& path)
    {
        for (size_t at = path.find_first_of(L"\\/", 3); at != std::wstring::npos; at = path.find_first_of(L"\\/", at + 1))
        {
            const std::wstring folder = path.substr(0, at);
            if (!CreateDirectoryW(folder.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
                return false;
        }
        return true;
    }

    // The cut-out, scaled to the photo's size and written as a JPEG, through Windows' own codecs.
    bool WriteJpeg(const std::wstring& path, const uint8_t* pixels, UINT width, UINT height, UINT pitch, UINT outWidth,
                   UINT outHeight)
    {
        if (!MakeFolders(path))
            return false;
        const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IWICImagingFactory* factory = nullptr;
        IWICBitmap* bitmap = nullptr;
        IWICBitmapScaler* scaler = nullptr;
        IWICFormatConverter* converter = nullptr;
        IWICStream* stream = nullptr;
        IWICBitmapEncoder* encoder = nullptr;
        IWICBitmapFrameEncode* frame = nullptr;
        IPropertyBag2* options = nullptr;
        bool ok =
            SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppBGR, pitch, pitch * height,
                                                      const_cast<BYTE*>(pixels), &bitmap)) &&
            SUCCEEDED(factory->CreateBitmapScaler(&scaler)) &&
            SUCCEEDED(scaler->Initialize(bitmap, outWidth, outHeight, WICBitmapInterpolationModeFant)) &&
            SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
            SUCCEEDED(converter->Initialize(scaler, GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr, 0.0,
                                            WICBitmapPaletteTypeCustom)) &&
            SUCCEEDED(factory->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
            SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder)) &&
            SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) &&
            SUCCEEDED(encoder->CreateNewFrame(&frame, &options));
        if (ok && options)
        {
            PROPBAG2 option{};
            option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
            VARIANT value;
            VariantInit(&value);
            value.vt = VT_R4;
            value.fltVal = 0.9f;
            options->Write(1, &option, &value);
        }
        WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
        ok = ok && SUCCEEDED(frame->Initialize(options)) && SUCCEEDED(frame->SetSize(outWidth, outHeight)) &&
             SUCCEEDED(frame->SetPixelFormat(&format)) && SUCCEEDED(frame->WriteSource(converter, nullptr)) &&
             SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
        for (IUnknown* object : {static_cast<IUnknown*>(options), static_cast<IUnknown*>(frame),
                                 static_cast<IUnknown*>(encoder), static_cast<IUnknown*>(stream),
                                 static_cast<IUnknown*>(converter), static_cast<IUnknown*>(scaler),
                                 static_cast<IUnknown*>(bitmap), static_cast<IUnknown*>(factory)})
            if (object)
                object->Release();
        if (SUCCEEDED(init))
            CoUninitialize();
        if (!ok)
            DeleteFileW(path.c_str());
        return ok;
    }

    // How much a photo shows: the spread of its brightness, less for a dark one.
    float Score(const uint8_t* pixels, UINT width, UINT height, UINT pitch, float& mean)
    {
        mean = 0.f;
        double sum = 0.0, squares = 0.0;
        unsigned count = 0;
        for (UINT y = 0; y < height; y += 4)
            for (UINT x = 0; x < width; x += 4)
            {
                const uint8_t* p = pixels + size_t(y) * pitch + size_t(x) * 4;
                const double l = 0.114 * p[0] + 0.587 * p[1] + 0.299 * p[2];
                sum += l, squares += l * l, ++count;
            }
        if (!count)
            return 0.f;
        const double average = sum / count;
        mean = float(average);
        // Judged as it will be written: a dark photo is lit up first (DARK_PHOTO).
        const double gain = average > 1.0 && average < DARK_PHOTO ? std::min<double>(MAX_GAIN, DARK_PHOTO / average) : 1.0;
        const double spread = std::sqrt(std::max(0.0, squares / count - average * average)) * gain;
        return float(spread * std::min(1.0, average * gain / 40.0));
    }

    // The middle of the frame drawn, as the shot frames it, written if it is better than the
    // shot's photo written so far. "score": what it is worth; false if it could not be read.
    bool Capture(IDirect3DDevice9* device, IDirect3DSurface9* backBuffer, Shot& shot, float& score)
    {
        score = 0.f;
        D3DSURFACE_DESC desc{};
        backBuffer->GetDesc(&desc);
        if (desc.Format != D3DFMT_X8R8G8B8 && desc.Format != D3DFMT_A8R8G8B8)
            return false;
        const Lens& lens = shot.framing == Studio::Framing::Face   ? FACE
                           : shot.framing == Studio::Framing::Body   ? BODY
                           : shot.framing == Studio::Framing::Scene  ? SCENE
                                                                      : ITEM;
        UINT h = std::min<UINT>(desc.Height, UINT(desc.Height * lens.crop));
        UINT w = UINT(float(h) * shot.width / shot.height);
        if (w > desc.Width)
            h = UINT(float(desc.Width) * shot.height / shot.width), w = desc.Width;
        RECT cut{LONG(desc.Width - w) / 2, LONG(desc.Height - h) / 2, 0, 0};
        cut.right = cut.left + LONG(w), cut.bottom = cut.top + LONG(h);

        // Copied to a surface of the cut's size (which also resolves antialiasing), then read.
        IDirect3DSurface9* part = nullptr;
        IDirect3DSurface9* memory = nullptr;
        bool ok = SUCCEEDED(device->CreateRenderTarget(w, h, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &part, nullptr)) &&
                  SUCCEEDED(device->StretchRect(backBuffer, &cut, part, nullptr, D3DTEXF_NONE)) &&
                  SUCCEEDED(device->CreateOffscreenPlainSurface(w, h, desc.Format, D3DPOOL_SYSTEMMEM, &memory, nullptr)) &&
                  SUCCEEDED(device->GetRenderTargetData(part, memory));
        if (ok)
        {
            D3DLOCKED_RECT locked{};
            ok = SUCCEEDED(memory->LockRect(&locked, nullptr, D3DLOCK_READONLY));
            if (ok)
            {
                const auto* pixels = static_cast<const uint8_t*>(locked.pBits);
                float mean = 0.f;
                score = Score(pixels, w, h, UINT(locked.Pitch), mean);
                if (score > shot.best)
                {
                    // A dark room gives a dark photo: brought up to a readable brightness.
                    std::vector<uint8_t> lit;
                    UINT pitch = UINT(locked.Pitch);
                    if (mean > 1.f && mean < DARK_PHOTO)
                    {
                        const float gain = std::min(MAX_GAIN, DARK_PHOTO / mean);
                        lit.resize(size_t(w) * 4 * h);
                        for (UINT y = 0; y < h; ++y)
                            for (UINT x = 0; x < w * 4; ++x)
                                lit[size_t(y) * w * 4 + x] =
                                    uint8_t(std::min(255.f, pixels[size_t(y) * locked.Pitch + x] * gain));
                        pixels = lit.data();
                        pitch = w * 4;
                    }
                    ok = WriteJpeg(shot.path, pixels, w, h, pitch, UINT(shot.width), UINT(shot.height));
                    if (ok)
                        shot.best = score;
                }
                memory->UnlockRect();
            }
        }
        if (memory)
            memory->Release();
        if (part)
            part->Release();
        return ok;
    }

    // The still picture: kept from the frame before the first photo, put back over every frame
    // the camera spends on the photos.
    void KeepStill(IDirect3DDevice9* device, IDirect3DSurface9* backBuffer)
    {
        D3DSURFACE_DESC desc{};
        backBuffer->GetDesc(&desc);
        if (g_still)
        {
            D3DSURFACE_DESC have{};
            g_still->GetDesc(&have);
            if (have.Width != desc.Width || have.Height != desc.Height || have.Format != desc.Format)
                g_still->Release(), g_still = nullptr;
        }
        if (!g_still &&
            FAILED(device->CreateRenderTarget(desc.Width, desc.Height, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &g_still,
                                              nullptr)))
            g_still = nullptr;
        if (g_still && FAILED(device->StretchRect(backBuffer, nullptr, g_still, nullptr, D3DTEXF_NONE)))
            g_still->Release(), g_still = nullptr;
    }

    void ShowStill(IDirect3DDevice9* device, IDirect3DSurface9* backBuffer)
    {
        if (!g_still || FAILED(device->StretchRect(g_still, nullptr, backBuffer, nullptr, D3DTEXF_NONE)))
            device->ColorFill(backBuffer, nullptr, D3DCOLOR_XRGB(0, 0, 0));
    }

    // The next photo of the queue, or none.
    bool Next()
    {
        std::lock_guard lock(g_lock);
        if (g_queue.empty())
            return false;
        g_shot = std::move(g_queue.front());
        g_queue.pop_front();
        g_frames = 0;
        return true;
    }

    void FailAll()
    {
        std::deque<Shot> left;
        {
            std::lock_guard lock(g_lock);
            left.swap(g_queue);
        }
        if (g_current)
            left.push_front(g_shot);
        for (const Shot& shot : left)
            Finish(shot.ticket, -1), ++g_failed;
        g_current = false;
    }

    void End()
    {
        g_current = false;
        g_poseValid = false;
        g_shooting = false;
        Log::Write("Studio: %u photos taken, %u failed", g_taken, g_failed);
        g_taken = g_failed = 0;
    }
}

int Studio::Request(void* actor, Framing framing, int width, int height, const std::wstring& path, float size, float yaw,
                    float pitch)
{
    if (!Player::InMission() || width < 16 || height < 16 || width > 1024 || height > 1024 || path.empty())
        return 0;
    std::lock_guard lock(g_lock);
    Shot shot;
    shot.ticket = g_nextTicket++;
    shot.actor = actor;
    shot.framing = framing;
    shot.width = width;
    shot.height = height;
    shot.path = path;
    shot.size = size;
    shot.fixed = !std::isnan(yaw) && framing != Framing::Item;
    shot.yaw = shot.fixed ? yaw : 0.f;
    shot.pitch = framing == Framing::Item || !std::isfinite(pitch) ? 0.f : pitch;
    g_states[shot.ticket] = 0;
    g_queue.push_back(std::move(shot));
    return g_nextTicket - 1;
}

int Studio::RequestScene(const float eye[3], const float at[3], int width, int height, const std::wstring& path)
{
    if (!Player::InMission() || !eye || !at || width < 16 || height < 16 || width > 1024 || height > 1024 || path.empty())
        return 0;
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(eye[i]) || !std::isfinite(at[i]))
            return 0;
    std::lock_guard lock(g_lock);
    Shot shot;
    shot.ticket = g_nextTicket++;
    shot.framing = Framing::Scene;
    shot.width = width;
    shot.height = height;
    shot.path = path;
    shot.fixed = true;
    std::memcpy(shot.eye, eye, sizeof(shot.eye));
    std::memcpy(shot.at, at, sizeof(shot.at));
    g_states[shot.ticket] = 0;
    g_queue.push_back(std::move(shot));
    return g_nextTicket - 1;
}

int Studio::State(int ticket)
{
    std::lock_guard lock(g_lock);
    const auto it = g_states.find(ticket);
    return it == g_states.end() ? -1 : it->second;
}

bool Studio::Shooting()
{
    return g_shooting;
}

float Studio::Zoom()
{
    if (!g_shooting || !g_current)
        return 1.f;
    return g_shot.framing == Framing::Face    ? FACE.zoom
         : g_shot.framing == Framing::Body    ? BODY.zoom
         : g_shot.framing == Framing::Scene   ? SCENE.zoom
                                               : ITEM.zoom;
}

bool Studio::Pose(float mat[9], float pos[3])
{
    if (!g_shooting || !g_poseValid)
        return false;
    std::memcpy(mat, g_mat, sizeof(g_mat));
    std::memcpy(pos, g_pos, sizeof(g_pos));
    return true;
}

void Studio::AfterScene(IDirect3DDevice9* device, IDirect3DSurface9* backBuffer)
{
    if (!backBuffer)
        return;
    if (!Player::InMission())
    {
        if (g_shooting || g_current)
        {
            FailAll();
            End();
        }
        else
        {
            std::lock_guard lock(g_lock);
            if (!g_queue.empty())
            {
                for (const Shot& shot : g_queue)
                    g_states[shot.ticket] = -1;
                g_queue.clear();
            }
        }
        return;
    }

    if (!g_shooting)
    {
        // The first photo: what the screen shows now is kept, the camera moves from the next frame.
        if (!Next())
            return;
        KeepStill(device, backBuffer);
        g_current = true;
        g_shooting = true;
        g_poseValid = Aim(g_shot);
        Log::Write("Studio: photos start");
        if (!g_poseValid)
        {
            Finish(g_shot.ticket, -1), ++g_failed;
            g_current = Next();
            g_poseValid = g_current && Aim(g_shot);
        }
        return; // this frame is the game's own
    }

    // A frame drawn from the camera of the photos: taken when the level has settled.
    while (g_current)
    {
        if (!g_poseValid)
        {
            Finish(g_shot.ticket, -1), ++g_failed;
        }
        else if (++g_frames < (g_shot.framing == Framing::Scene ? SCENE_SETTLE_FRAMES : SETTLE_FRAMES))
        {
            g_poseValid = Aim(g_shot); // follows him while the level settles
            break;
        }
        else
        {
            float score = 0.f;
            Capture(device, backBuffer, g_shot, score);
            if (!g_shot.fixed && score < GOOD_PHOTO && g_shot.attempt + 1 < int(std::size(SIDE_ANGLES)))
            {
                // From the side: the next frames are drawn from there.
                ++g_shot.attempt;
                g_frames = 0;
                g_poseValid = Aim(g_shot);
                if (g_poseValid)
                    break;
            }
            // Nothing to see from any side (a wall, a dark corner): no photo rather than a blank
            // one, so that it is taken again another time.
            if (g_shot.best >= 0.f && g_shot.best < USELESS_PHOTO)
            {
                DeleteFileW(g_shot.path.c_str());
                Log::Write("Studio: nothing to see (%.0f) for %ls", g_shot.best, g_shot.path.c_str());
                g_shot.best = -1.f;
            }
            const bool ok = g_shot.best >= 0.f;
            Finish(g_shot.ticket, ok ? 1 : -1);
            ++(ok ? g_taken : g_failed);
        }
        g_current = Next();
        if (g_current)
        {
            g_poseValid = Aim(g_shot);
            if (g_poseValid)
                break; // the camera moves to the next person: drawn from the next frame
        }
    }
    ShowStill(device, backBuffer);
    if (!g_current)
        End();
}

void Studio::BeforeReset()
{
    if (g_still)
        g_still->Release(), g_still = nullptr;
}
