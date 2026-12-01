// Camra Software - DirectX 11, lancement au démarrage et zone de notification.
// Fragment de main.cpp : inclus par main.cpp (dans cet ordre), jamais compilé seul.
#pragma once

// ============================================================================
//  DirectX 11
// ============================================================================
static ID3D11Device*           g_dev = nullptr;
static ID3D11DeviceContext*    g_ctx = nullptr;
static IDXGISwapChain*         g_swap = nullptr;
static ID3D11RenderTargetView* g_rtv = nullptr;
static UINT g_resizeW = 0, g_resizeH = 0;
static bool g_occluded = false;

static void CreateRT() {
    ID3D11Texture2D* bb = nullptr;
    g_swap->GetBuffer(0, IID_PPV_ARGS(&bb));
    if (bb) { g_dev->CreateRenderTargetView(bb, nullptr, &g_rtv); bb->Release(); }
}
static void CleanupRT() { if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; } }

static bool CreateDevice(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate = { 60, 1 };
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    D3D_FEATURE_LEVEL fl;
    const D3D_FEATURE_LEVEL fls[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, fls, 2, D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &fl, &g_ctx);
    if (hr != S_OK)
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, fls, 2, D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &fl, &g_ctx);
    if (hr != S_OK) return false;
    CreateRT();
    return true;
}
static void CleanupDevice() {
    CleanupRT();
    if (g_swap) g_swap->Release();
    if (g_ctx) g_ctx->Release();
    if (g_dev) g_dev->Release();
}

// ============================================================================
//  Lancement au démarrage + zone de notification
// ============================================================================
#define WM_TRAY (WM_APP + 10)
static HINSTANCE        g_hInst = nullptr;
static UINT             g_wmTaskbarCreated = 0;
static NOTIFYICONDATAW  g_nid{};
static bool             g_trayAdded = false, g_trayOnShown = true;
static bool             g_quitRequested = false;
static bool             g_startup = false;
static bool             g_openSettings = false;

static const wchar_t* RUN_KEY  = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* RUN_NAME = L"Camra Software";

static std::wstring ExePath() {
    wchar_t b[1024]; DWORD n = GetModuleFileNameW(nullptr, b, 1024);
    return std::wstring(b, n);
}
static bool StartupEnabled() {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    LONG r = RegQueryValueExW(k, RUN_NAME, nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}
static void SetStartup(bool on) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    if (on) {
        std::wstring v = L"\"" + ExePath() + L"\" --silent";
        RegSetValueExW(k, RUN_NAME, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    } else RegDeleteValueW(k, RUN_NAME);
    RegCloseKey(k);
}

static HICON SmallIcon(int id) {
    return (HICON)LoadImageW(g_hInst, MAKEINTRESOURCEW(id), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
}
static void TraySetLook(bool on) {
    g_nid.hIcon = SmallIcon(on ? 1 : 2);
    wcsncpy(g_nid.szTip, on ? L"Camra Software - macros activées" : L"Camra Software - macros désactivées", 127);
    g_trayOnShown = on;
}
static void TrayAdd() {
    g_nid = NOTIFYICONDATAW{};
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    TraySetLook(g_masterOn.load());
    g_trayAdded = Shell_NotifyIconW(NIM_ADD, &g_nid) != FALSE;
}
static void TrayUpdate() {
    bool on = g_masterOn.load();
    if (!g_trayAdded || on == g_trayOnShown) return;
    g_nid.uFlags = NIF_ICON | NIF_TIP;
    TraySetLook(on);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}
static void TrayBalloon(const wchar_t* title, const wchar_t* text) {
    if (!g_trayAdded) return;
    NOTIFYICONDATAW n = g_nid;
    n.uFlags = NIF_INFO;
    wcsncpy(n.szInfoTitle, title, 63);
    wcsncpy(n.szInfo, text, 255);
    n.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &n);
}
static void TrayRemove() { if (g_trayAdded) Shell_NotifyIconW(NIM_DELETE, &g_nid); g_trayAdded = false; }

static void ShowMain() {
    ShowWindow(g_hwnd, SW_SHOW);
    if (IsIconic(g_hwnd)) ShowWindow(g_hwnd, SW_RESTORE);
    SetForegroundWindow(g_hwnd);
}
static void SetMaster(bool on) {
    g_masterOn = on;
    if (!on) PushCmd(-1, CMD_STOPALL);
}
static void ShowTrayMenu() {
    POINT pt; GetCursorPos(&pt);
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, L"Ouvrir Camra Software");
    SetMenuDefaultItem(m, 1, FALSE);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (g_masterOn.load() ? MF_CHECKED : 0), 2, L"Macros activées");
    AppendMenuW(m, MF_STRING, 3, L"Arrêter les macros en cours");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (g_startup ? MF_CHECKED : 0), 4, L"Lancer au démarrage de Windows");
    AppendMenuW(m, MF_STRING, 6, L"Réglages...");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 5, L"Quitter Camra Software");
    SetForegroundWindow(g_hwnd);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, g_hwnd, nullptr);
    PostMessageW(g_hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);
    switch (cmd) {
    case 1: ShowMain(); break;
    case 2: SetMaster(!g_masterOn.load()); break;
    case 3: PushCmd(-1, CMD_STOPALL); break;
    case 4: SetStartup(!g_startup); g_startup = StartupEnabled(); break;
    case 6: ShowMain(); g_openSettings = true; break;
    case 5: g_quitRequested = true; DestroyWindow(g_hwnd); break;
    }
}

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

static LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) return true;
    { LRESULT r; if (mac::HandleNc(hWnd, msg, wParam, lParam, &r)) return r; }
    if (g_wmTaskbarCreated && msg == g_wmTaskbarCreated) { TrayAdd(); return 0; } // l'explorateur a redémarré
    switch (msg) {
    case WM_TRAY:
        if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK) ShowMain();
        else if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) ShowTrayMenu();
        return 0;
    case WM_CLOSE:
        if (!g_quitRequested && g_edit.closeToTray && g_trayAdded) {
            ShowWindow(hWnd, SW_HIDE);
            if (!g_edit.trayHintShown) {
                TrayBalloon(L"Camra Software tourne toujours", L"Tes macros restent actives. Clic droit sur l'icône (flèche ^ en bas à droite) pour quitter.");
                g_edit.trayHintShown = true;
            }
            return 0;
        }
        break;
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) return 0;
        g_resizeW = LOWORD(lParam); g_resizeH = HIWORD(lParam);
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = (MINMAXINFO*)lParam;
        mm->ptMinTrackSize.x = 820; mm->ptMinTrackSize.y = 560;
        return 0;
    }
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU) return 0;
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}
