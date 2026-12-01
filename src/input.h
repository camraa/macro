// Camra Software - Noms des touches, envoi d'entrées, programmes au premier plan.
// Fragment de main.cpp : inclus par main.cpp (dans cet ordre), jamais compilé seul.
#pragma once

// ============================================================================
//  Noms des touches
// ============================================================================
static std::string W2U(const wchar_t* w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    return s;
}

static std::string BindName(const Bind& b) {
    switch (b.kind) {
    case BK_NONE: return "Aucune";
    case BK_MOUSE:
        switch (b.code) {
        case MSB_LEFT: return "Clic gauche";
        case MSB_RIGHT: return "Clic droit";
        case MSB_MIDDLE: return "Clic molette";
        case MSB_X1: return "Souris 4 (arrière)";
        case MSB_X2: return "Souris 5 (avant)";
        }
        break;
    case BK_WHEEL:
        switch (b.code) {
        case WD_UP: return "Molette vers le haut";
        case WD_DOWN: return "Molette vers le bas";
        case WD_LEFT: return "Molette à gauche";
        case WD_RIGHT: return "Molette à droite";
        }
        break;
    case BK_KEY: {
        int vk = b.code;
        struct { int vk; const char* n; } special[] = {
            { VK_LWIN, "Windows gauche" }, { VK_RWIN, "Windows droite" }, { VK_APPS, "Menu" },
            { VK_VOLUME_UP, "Volume +" }, { VK_VOLUME_DOWN, "Volume -" }, { VK_VOLUME_MUTE, "Muet" },
            { VK_MEDIA_PLAY_PAUSE, "Lecture/Pause" }, { VK_MEDIA_NEXT_TRACK, "Piste suivante" },
            { VK_MEDIA_PREV_TRACK, "Piste précédente" }, { VK_MEDIA_STOP, "Stop média" },
            { VK_SNAPSHOT, "Impr. écran" }, { VK_PAUSE, "Pause" }, { VK_LSHIFT, "Maj gauche" },
            { VK_RSHIFT, "Maj droite" }, { VK_LCONTROL, "Ctrl gauche" }, { VK_RCONTROL, "Ctrl droite" },
            { VK_LMENU, "Alt" }, { VK_RMENU, "Alt Gr" },
        };
        for (auto& s : special) if (s.vk == vk) return s.n;
        UINT sc = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC_EX);
        if (sc) {
            LONG lp = (LONG)((sc & 0xFF) << 16);
            if ((sc >> 8) == 0xE0 || (sc >> 8) == 0xE1) lp |= (1 << 24);
            wchar_t buf[64] = {};
            if (GetKeyNameTextW(lp, buf, 64) > 0) {
                std::string s = W2U(buf);
                // Première lettre en majuscule, reste tel quel (Windows renvoie souvent "MAJ", "ENTRÉE"...)
                return s;
            }
        }
        char tmp[32]; snprintf(tmp, sizeof tmp, "Touche 0x%02X", vk);
        return tmp;
    }
    }
    return "?";
}

static const char* ModeName(int m) {
    switch (m) { case MODE_HOLD: return "Maintenir"; case MODE_TOGGLE: return "Basculer"; default: return "Rafale"; }
}

// ============================================================================
//  Envoi d'entrées
// ============================================================================
// Scancode d'une touche : celui capturé sur ton clavier si on l'a, sinon calculé avec
// la disposition (AZERTY...) de la fenêtre au premier plan, c.-à-d. celle du jeu.
static UINT ScanFor(int vk, int captured, bool* ext) {
    if (captured & 0xFF) { *ext = (captured & 0x100) != 0; return (UINT)(captured & 0xFF); }
    HWND fg = GetForegroundWindow();
    HKL hkl = GetKeyboardLayout(fg ? GetWindowThreadProcessId(fg, nullptr) : 0);
    UINT sc = MapVirtualKeyExW((UINT)vk, MAPVK_VK_TO_VSC_EX, hkl);
    *ext = (sc >> 8) == 0xE0 || (sc >> 8) == 0xE1;
    return sc & 0xFF;
}

static void SendKey(int vk, int capturedScan, bool down) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    bool ext = false;
    UINT sc = ScanFor(vk, capturedScan, &ext);
    if (g_sendMode.load() == 1 && sc) {
        // Scancode seul (certains jeux DirectInput)
        in.ki.wScan = (WORD)sc;
        in.ki.dwFlags = KEYEVENTF_SCANCODE;
    } else {
        // Standard, comme AutoHotkey : code de touche + scancode
        in.ki.wVk = (WORD)vk;
        in.ki.wScan = (WORD)sc;
    }
    if (ext) in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    if (!down) in.ki.dwFlags |= KEYEVENTF_KEYUP;
    in.ki.dwExtraInfo = MF_MAGIC;
    SendInput(1, &in, sizeof(INPUT));
}

static void SendMouseBtn(int btn, bool down) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    switch (btn) {
    case MSB_LEFT:   in.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP; break;
    case MSB_RIGHT:  in.mi.dwFlags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP; break;
    case MSB_MIDDLE: in.mi.dwFlags = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP; break;
    case MSB_X1:     in.mi.dwFlags = down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP; in.mi.mouseData = XBUTTON1; break;
    case MSB_X2:     in.mi.dwFlags = down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP; in.mi.mouseData = XBUTTON2; break;
    default: return;
    }
    in.mi.dwExtraInfo = MF_MAGIC;
    SendInput(1, &in, sizeof(INPUT));
}

static void SendWheel(int dir) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    switch (dir) {
    case WD_UP:    in.mi.dwFlags = MOUSEEVENTF_WHEEL;  in.mi.mouseData = (DWORD)WHEEL_DELTA; break;
    case WD_DOWN:  in.mi.dwFlags = MOUSEEVENTF_WHEEL;  in.mi.mouseData = (DWORD)(-WHEEL_DELTA); break;
    case WD_RIGHT: in.mi.dwFlags = MOUSEEVENTF_HWHEEL; in.mi.mouseData = (DWORD)WHEEL_DELTA; break;
    case WD_LEFT:  in.mi.dwFlags = MOUSEEVENTF_HWHEEL; in.mi.mouseData = (DWORD)(-WHEEL_DELTA); break;
    default: return;
    }
    in.mi.dwExtraInfo = MF_MAGIC;
    SendInput(1, &in, sizeof(INPUT));
}

static void SendBind(const Bind& b, bool down) {
    if (b.kind == BK_KEY) SendKey(b.code, b.scan, down);
    else if (b.kind == BK_MOUSE) SendMouseBtn(b.code, down);
}

// ============================================================================
//  Programmes : nom de l'exe au premier plan + filtre par macro
// ============================================================================
static std::string Lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }

static std::string ExePathOfPid(DWORD pid) {
    std::string r;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h) {
        wchar_t buf[1024]; DWORD n = 1024;
        if (QueryFullProcessImageNameW(h, 0, buf, &n)) r = W2U(buf);
        CloseHandle(h);
    }
    return r;
}
static std::string BaseName(const std::string& p) {
    size_t i = p.find_last_of("\\/");
    return i == std::string::npos ? p : p.substr(i + 1);
}
// Nom de l'exe d'un processus, en minuscules. Repli sur la liste des processus si le
// programme refuse qu'on l'ouvre (jeux avec anti-triche, programmes admin...).
static std::string ExeNameOfPid(DWORD pid) {
    std::string r = BaseName(ExePathOfPid(pid));
    if (r.empty()) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W pe{}; pe.dwSize = sizeof pe;
            for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
                if (pe.th32ProcessID == pid) { r = W2U(pe.szExeFile); break; }
            CloseHandle(snap);
        }
    }
    return Lower(r);
}

static bool AppMatch(const char* apps, const std::string& fg) {
    if (!apps[0]) return true; // aucun programme choisi = partout
    if (fg.empty()) return false;
    const char* p = apps;
    while (*p) {
        const char* e = strchr(p, ';');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len == fg.size() && strncmp(p, fg.c_str(), len) == 0) return true;
        if (!e) break;
        p = e + 1;
    }
    return false;
}
static std::vector<std::string> AppsList(const char* apps) {
    std::vector<std::string> v; std::string cur;
    for (const char* p = apps;; p++) {
        if (*p == ';' || *p == 0) { if (!cur.empty()) v.push_back(cur); cur.clear(); if (!*p) break; }
        else cur += *p;
    }
    return v;
}
static void SetAppsList(char* apps, size_t cap, const std::vector<std::string>& v) {
    std::string s;
    for (auto& a : v) { if (!s.empty()) s += ';'; s += a; }
    if (s.size() >= cap) s.resize(cap - 1);
    memcpy(apps, s.c_str(), s.size() + 1);
}

// Programme au premier plan : suivi par le thread des hooks, partagé avec le moteur
static std::mutex  g_fgMx;
static std::string g_fgShared;
static HWND        g_fgHwnd = nullptr;  // thread hooks uniquement
static std::string g_fgExe;             // thread hooks uniquement
#ifdef MF_TEST
static const char* g_fakeFg = nullptr;
#endif
static void PushCmd(int slot, int type);
static const std::string& CurrentFgExe() {
#ifdef MF_TEST
    if (g_fakeFg) {
        if (g_fgExe != g_fakeFg) { g_fgExe = g_fakeFg; { std::lock_guard<std::mutex> l(g_fgMx); g_fgShared = g_fgExe; } PushCmd(-1, CMD_FOCUS); }
        return g_fgExe;
    }
#endif
    HWND h = GetForegroundWindow();
    if (h != g_fgHwnd) {
        g_fgHwnd = h;
        DWORD pid = 0;
        if (h) GetWindowThreadProcessId(h, &pid);
        std::string e = pid ? ExeNameOfPid(pid) : std::string();
        if (e != g_fgExe) {
            g_fgExe = e;
            { std::lock_guard<std::mutex> l(g_fgMx); g_fgShared = e; }
            PushCmd(-1, CMD_FOCUS); // le moteur coupe les macros qui ne valent pas pour ce programme
        }
    }
    return g_fgExe;
}
