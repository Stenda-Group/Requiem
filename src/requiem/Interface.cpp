#include "Interface.h"
#include "Capture.h"
#include "Jeu.h"
#include "Journal.h"
#include "Reglages.h"
#include "Rendu.h"

#include <imgui.h>
#include <imgui_impl_dx9.h>
#include <imgui_impl_win32.h>
#include <windows.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace
{
    bool g_pret = false;
    bool g_ouverte = false;
    HWND g_fenetre = nullptr;
    WNDPROC g_procedureJeu = nullptr;
    IDirect3DDevice9* g_peripherique = nullptr;

    bool g_toucheInterface = false;
    bool g_toucheCapture = false;

    // Latin-1 (accents français, « ») plus ’ – — … œ.
    const ImWchar PLAGES[] = { 0x0020, 0x00FF, 0x0152, 0x0153, 0x2013, 0x2014, 0x2018, 0x201E, 0x2026, 0x2026, 0 };

    bool EstEntree(UINT message)
    {
        return (message >= WM_KEYFIRST && message <= WM_KEYLAST) || (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST);
    }

    LRESULT CALLBACK ProcedureFenetre(HWND fenetre, UINT message, WPARAM w, LPARAM l)
    {
        if (message == WM_ACTIVATE)
            Journal::Ecrire("Fenêtre du jeu %s", LOWORD(w) ? "activée" : "désactivée");
        else if (message == WM_KILLFOCUS)
            Journal::Ecrire("Fenêtre du jeu : premier plan perdu (au profit de %p)", reinterpret_cast<HWND>(w));

        if (g_ouverte)
        {
            ImGui_ImplWin32_WndProcHandler(fenetre, message, w, l);
            // L'interface ouverte garde le clavier pour elle (sauf la touche qui la ferme).
            if (EstEntree(message) && !(message == WM_KEYDOWN && static_cast<int>(w) == Config::Lire().toucheInterface))
                return 0;
        }
        return CallWindowProcW(g_procedureJeu, fenetre, message, w, l);
    }

    float Echelle()
    {
        const float reglee = Config::Lire().echelleInterface;
        if (reglee > 0.f)
            return reglee;
        const UINT hauteur = Rendu::Lire().parametres.BackBufferHeight;
        return hauteur ? static_cast<float>(hauteur) / 1080.f : 1.f;
    }

    void Initialiser(IDirect3DDevice9* peripherique)
    {
        D3DDEVICE_CREATION_PARAMETERS creation{};
        peripherique->GetCreationParameters(&creation);
        g_fenetre = creation.hFocusWindow ? creation.hFocusWindow : Rendu::Lire().fenetre;
        if (!g_fenetre)
            return;

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr; // la disposition ne s'enregistre pas
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

        const float echelle = Echelle();
        char police[MAX_PATH];
        GetWindowsDirectoryA(police, MAX_PATH);
        strcat_s(police, "\\Fonts\\segoeui.ttf");
        if (!io.Fonts->AddFontFromFileTTF(police, 17.f * echelle, nullptr, PLAGES))
            io.Fonts->AddFontDefault();

        ImGui::StyleColorsDark();
        ImGuiStyle& style = ImGui::GetStyle();
        style.WindowRounding = 6.f;
        style.FrameRounding = 4.f;
        style.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.45f, 0.05f, 0.05f, 1.f); // rouge Blood Money
        style.Colors[ImGuiCol_CheckMark] = ImVec4(0.85f, 0.15f, 0.15f, 1.f);
        style.Colors[ImGuiCol_SliderGrab] = ImVec4(0.75f, 0.12f, 0.12f, 1.f);
        style.ScaleAllSizes(echelle);

        ImGui_ImplWin32_Init(g_fenetre);
        ImGui_ImplDX9_Init(peripherique);
        g_procedureJeu = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(g_fenetre, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&ProcedureFenetre)));
        g_peripherique = peripherique;
        g_pret = true;
        g_ouverte = Config::Lire().interfaceOuverte;
        Journal::Ecrire("Interface prête (fenêtre %p, échelle %.2f)%s", g_fenetre, echelle, g_ouverte ? ", ouverte" : "");
    }

    // Front montant d'une touche, seulement quand le jeu a le premier plan.
    bool Appui(int touche, bool& etaitEnfoncee)
    {
        const bool enfoncee = GetForegroundWindow() == g_fenetre && (GetAsyncKeyState(touche) & 0x8000) != 0;
        const bool appui = enfoncee && !etaitEnfoncee;
        etaitEnfoncee = enfoncee;
        return appui;
    }

    void Ligne(const char* nom, const char* format, ...)
    {
        ImGui::TextDisabled("%s", nom);
        ImGui::SameLine(ImGui::GetFontSize() * 9.f);
        va_list args;
        va_start(args, format);
        ImGui::TextV(format, args);
        va_end(args);
    }

    void FenetrePrincipale()
    {
        const Rendu::Etat& rendu = Rendu::Lire();
        const D3DPRESENT_PARAMETERS& p = rendu.parametres;
        Reglages& reglages = Config::Lire();

        ImGui::SetNextWindowPos(ImVec2(40.f, 40.f), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 30.f, 0.f), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin("Requiem " REQUIEM_VERSION, &g_ouverte, ImGuiWindowFlags_NoCollapse))
        {
            ImGui::End();
            return;
        }

        ImGui::SeparatorText("Jeu");
        if (Jeu::EstBuildConnue())
            Ligne("Build", "%s", Jeu::Build().c_str());
        else
        {
            ImGui::TextDisabled("Build");
            ImGui::SameLine(ImGui::GetFontSize() * 9.f);
            ImGui::TextColored(ImVec4(1.f, 0.6f, 0.2f, 1.f), "%s (inconnue)",
                               Jeu::Build().empty() ? "?" : Jeu::Build().c_str());
        }

        ImGui::SeparatorText("Rendu");
        Ligne("Carte", "%s", rendu.carte.c_str());
        Ligne("Résolution", "%u × %u", p.BackBufferWidth, p.BackBufferHeight);
        Ligne("Affichage", "%s", p.Windowed ? "fenêtré" : "plein écran");
        if (!p.Windowed && p.FullScreen_RefreshRateInHz)
        {
            ImGui::SameLine();
            ImGui::Text("à %u Hz", p.FullScreen_RefreshRateInHz);
        }
        Ligne("Anticrénelage", p.MultiSampleType ? "%dx" : "aucun", p.MultiSampleType);
        Ligne("Images/s", "%.0f (%.2f ms)", rendu.fps, rendu.msParImage);

        ImGui::SeparatorText("Réglages");
        ImGui::Checkbox("Compteur d'images permanent", &reglages.afficherFps);
        if (ImGui::Checkbox("Continuer en arrière-plan", &reglages.arrierePlan))
            Jeu::ContinuerEnArrierePlan(reglages.arrierePlan);
        if (ImGui::Button("Capture d'écran (F12)"))
            Capture::Demander();
        ImGui::SameLine();
        if (ImGui::Button("Enregistrer les réglages"))
        {
            Config::Enregistrer();
            Journal::Ecrire("Réglages enregistrés depuis l'interface");
        }

        ImGui::Spacing();
        ImGui::TextDisabled("F9 : fermer · flèches et Espace pour naviguer");
        ImGui::End();
    }

    void CompteurPermanent()
    {
        ImGui::SetNextWindowPos(ImVec2(8.f, 8.f));
        ImGui::SetNextWindowBgAlpha(0.45f);
        const ImGuiWindowFlags drapeaux = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
        if (ImGui::Begin("##compteur", nullptr, drapeaux))
            ImGui::Text("%.0f i/s", Rendu::Lire().fps);
        ImGui::End();
    }
}

void Interface::Dessiner(IDirect3DDevice9* peripherique)
{
    if (!g_pret)
    {
        Initialiser(peripherique);
        if (!g_pret)
            return;
    }

    const Reglages& reglages = Config::Lire();
    if (Appui(reglages.toucheInterface, g_toucheInterface))
    {
        g_ouverte = !g_ouverte;
        Journal::Ecrire("Interface %s", g_ouverte ? "ouverte" : "fermée");
    }
    if (Appui(reglages.toucheCapture, g_toucheCapture))
        Capture::Demander();

    if (!g_ouverte && !reglages.afficherFps)
        return;

    ImGui_ImplDX9_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    ImGui::GetIO().MouseDrawCursor = g_ouverte;
    if (g_ouverte)
        FenetrePrincipale();
    else
        CompteurPermanent();
    ImGui::EndFrame();
    ImGui::Render();

    if (SUCCEEDED(peripherique->BeginScene()))
    {
        ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
        peripherique->EndScene();
    }
}

void Interface::AvantReset()
{
    if (g_pret)
        ImGui_ImplDX9_InvalidateDeviceObjects();
}

void Interface::ApresReset()
{
    if (g_pret)
        ImGui_ImplDX9_CreateDeviceObjects();
}

bool Interface::EstOuverte()
{
    return g_ouverte;
}
