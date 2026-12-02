// Camra Software - logiciel de macros clavier / souris / molette pour Windows
// Hooks bas niveau (WH_KEYBOARD_LL / WH_MOUSE_LL) + moteur haute précision (QPC + timer haute résolution)
// Interface : Dear ImGui (Win32 + DirectX 11)

#ifndef UNICODE
#define UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <d3d11.h>
#include <shellapi.h>
#include <commdlg.h>
#include <tlhelp32.h>
#include <dwmapi.h>
#include <map>
#include <algorithm>

#include <atomic>
#include <mutex>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <cstdio>
#include <cstring>
#include <cmath>

#ifdef MF_TEST
#define wWinMain MF_unused_wWinMain
#endif
#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#include "macui.h"          // third_party/camra-ui (code commun)
#include "camra_update_ui.h"   // mises à jour : bouton Installer / Redémarrer

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

#include "model.h"
#include "input.h"
#include "engine.h"
#include "config.h"
#include "window.h"
#include "ui.h"

// ============================================================================
//  main
// ============================================================================
int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    g_hInst = hInst;
    const bool silent = wcsstr(GetCommandLineW(), L"--silent") != nullptr;
    HANDLE mtx = CreateMutexW(nullptr, TRUE, L"CamraSoftware_SingleInstance_Mutex");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // Déjà lancé (souvent caché dans la zone de notification) : on ré-affiche cette fenêtre-là
        HWND other = FindWindowW(L"CamraSoftwareWnd", nullptr);
        if (other && !silent) { ShowWindow(other, SW_SHOW); ShowWindow(other, SW_RESTORE); SetForegroundWindow(other); }
        return 0;
    }

    LARGE_INTEGER f; QueryPerformanceFrequency(&f); g_qpf = f.QuadPart;
    for (int i = 0; i < MAX_MACROS; i++) { g_slotActive[i] = false; g_slotCount[i] = 0; g_slotRate[i] = 0.f; }
    g_qEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    // Config
    if (!LoadConfig(g_edit)) {
        MacroCfg m;
        strcpy(m.name, "Autoclic 150/s");
        m.trigger = Bind{ BK_MOUSE, MSB_X2 };
        m.output = Bind{ BK_MOUSE, MSB_LEFT };
        g_edit.macros.push_back(m);
    }
    g_masterOn = g_edit.masterOn;
    g_sendMode = g_edit.sendMode;
    { std::lock_guard<std::mutex> l(g_cfgMx); g_cfg = std::make_shared<Config>(g_edit); }
    g_startup = StartupEnabled();
    if (g_startup) SetStartup(true); // met à jour le chemin si l'exe a été déplacé

    std::thread engine(EngineThread);
    std::thread hooks([] { g_hookTid = GetCurrentThreadId(); HookThread(); });
    while (!g_hookTid) Sleep(1);

    ImGui_ImplWin32_EnableDpiAwareness();
    g_scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY));
    if (g_scale < 1.0f) g_scale = 1.0f;

    WNDCLASSEXW wc = { sizeof(wc), CS_CLASSDC, WndProc, 0, 0, hInst,
                       LoadIconW(hInst, MAKEINTRESOURCEW(1)), LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr, L"CamraSoftwareWnd",
                       LoadIconW(hInst, MAKEINTRESOURCEW(1)) };
    RegisterClassExW(&wc);
    int W = (int)(1080 * g_scale), H = (int)(760 * g_scale);
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    if (W > wa.right - wa.left) W = wa.right - wa.left;
    if (H > wa.bottom - wa.top) H = wa.bottom - wa.top;
    g_hwnd = CreateWindowW(wc.lpszClassName, L"Camra Software", WS_OVERLAPPEDWINDOW,
                           wa.left + ((wa.right - wa.left) - W) / 2, wa.top + ((wa.bottom - wa.top) - H) / 2, W, H,
                           nullptr, nullptr, hInst, nullptr);
    mac::SetupWindow(g_hwnd); // fenêtre sans cadre Windows, coins arrondis, ombre

    if (!CreateDevice(g_hwnd)) {
        CleanupDevice();
        MessageBoxW(nullptr, L"Impossible d'initialiser DirectX 11.", L"Camra Software", MB_ICONERROR);
        return 1;
    }
    g_wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    TrayAdd();
    if (!silent || !g_trayAdded) { ShowWindow(g_hwnd, SW_SHOWDEFAULT); UpdateWindow(g_hwnd); }
    camra::Updates().Start("camraa/macro");   // nouvelle version ? (après 15 s, puis toutes les 6 h)

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ApplyStyle();
    ImGui::GetStyle().FontScaleDpi = g_scale;

    // Polices façon Mac : Segoe UI Variable (proche de SF Pro), semi-gras pour les titres, icônes Fluent
    ImFont* regular = mac::LoadFonts(16.0f, &g_fontSmall, &g_fontBig);
    ImGui::GetStyle().FontSizeBase = regular->LegacySize;

    ImGui_ImplWin32_Init(g_hwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);

    Config published = g_edit;
    bool dirty = false;
    ULONGLONG lastChange = 0;

    bool done = false;
    while (!done) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) done = true;
        }
        if (done) break;

        // Publication des changements vers le moteur et les hooks + sauvegarde (même fenêtre cachée)
        g_edit.masterOn = g_masterOn.load();
        if (!(g_edit == published)) {
            published = g_edit;
            g_sendMode = published.sendMode;
            { std::lock_guard<std::mutex> l(g_cfgMx); g_cfg = std::make_shared<Config>(published); }
            PushCmd(-1, CMD_RELOAD);
            PostThreadMessageW(g_hookTid, WM_APP_REEVAL, 0, 0);
            dirty = true;
            lastChange = GetTickCount64();
        }
        if (dirty && GetTickCount64() - lastChange > 500) { SaveConfig(published); dirty = false; }
        TrayUpdate();

        // Fenêtre cachée / réduite : on ne dessine pas (zéro charge GPU pendant que tu joues)
        if (!IsWindowVisible(g_hwnd) || IsIconic(g_hwnd) || (g_occluded && g_swap->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED)) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 100, QS_ALLINPUT);
            continue;
        }
        g_occluded = false;

        if (g_resizeW && g_resizeH) {
            CleanupRT();
            g_swap->ResizeBuffers(0, g_resizeW, g_resizeH, DXGI_FORMAT_UNKNOWN, 0);
            g_resizeW = g_resizeH = 0;
            CreateRT();
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        DrawUI();
        ImGui::Render();

        const float clear[4] = { 0.067f, 0.071f, 0.086f, 1.0f };
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_ctx->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        HRESULT hr = g_swap->Present(1, 0);
        g_occluded = (hr == DXGI_STATUS_OCCLUDED);

        // En arrière-plan : on ralentit l'interface à ~20 i/s pour ne rien voler au jeu
        if (GetForegroundWindow() != g_hwnd) MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
    }

    g_edit.masterOn = g_masterOn.load();
    SaveConfig(g_edit);
    TrayRemove();
    camra::Updates().Stop();

    g_quit = true;
    SetEvent(g_qEvent);
    PostThreadMessageW(g_hookTid, WM_QUIT, 0, 0);
    engine.join();
    hooks.join();

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDevice();
    DestroyWindow(g_hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    if (mtx) CloseHandle(mtx);
    camra::Updates().FinishAtExit();   // mise à jour prête : relance la nouvelle version
    return 0;
}
