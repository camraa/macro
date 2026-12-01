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
#include "macui.h"

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

// ============================================================================
//  Modèle de données
// ============================================================================
enum BindKind : int { BK_NONE = 0, BK_KEY = 1, BK_MOUSE = 2, BK_WHEEL = 3 };
enum MouseBtn : int { MSB_LEFT = 1, MSB_RIGHT, MSB_MIDDLE, MSB_X1, MSB_X2 };
enum WheelDir : int { WD_UP = 1, WD_DOWN, WD_LEFT, WD_RIGHT };
enum Mode : int { MODE_HOLD = 0, MODE_TOGGLE = 1, MODE_BURST = 2 };

struct Bind {
    int kind = BK_NONE;
    int code = 0;
    int scan = 0;   // clavier : scancode physique capturé (bit 0x100 = touche étendue), 0 = inconnu
    bool operator==(const Bind& o) const { return kind == o.kind && code == o.code; }
    bool operator!=(const Bind& o) const { return !(*this == o); }
    bool valid() const { return kind != BK_NONE; }
};

struct MacroCfg {
    char  name[64] = "Macro";
    bool  enabled = true;
    Bind  trigger;
    Bind  output{ BK_MOUSE, MSB_LEFT };
    int   mode = MODE_HOLD;
    float rate = 150.0f;          // répétitions par seconde
    bool  limitDuration = false;
    int   durationMs = 1000;
    bool  limitCount = false;
    int   maxCount = 100;
    bool  blockTrigger = false;   // le jeu ne reçoit pas la touche déclencheur
    int   pressMs = 0;            // durée d'appui, 0 = auto
    char  apps[1024] = "";        // programmes où la macro marche ("spotify.exe;code.exe"), vide = partout
    // Séquence : étapes envoyées après « output », une par répétition (output, seq[0], seq[1]..., puis on recommence)
    static const int MAX_SEQ = 7;
    Bind  seq[MAX_SEQ];
    int   seqLen = 0;

    int steps() const { return 1 + seqLen; }
    const Bind& step(int i) const { return i <= 0 || i > seqLen ? output : seq[i - 1]; }
    bool sameSeq(const MacroCfg& o) const {
        if (seqLen != o.seqLen) return false;
        for (int i = 0; i < seqLen; i++) if (seq[i] != o.seq[i] || seq[i].scan != o.seq[i].scan) return false;
        return true;
    }
    bool sameBehavior(const MacroCfg& o) const {
        return enabled == o.enabled && trigger == o.trigger && output == o.output && mode == o.mode && sameSeq(o) &&
               rate == o.rate && limitDuration == o.limitDuration && durationMs == o.durationMs &&
               limitCount == o.limitCount && maxCount == o.maxCount && blockTrigger == o.blockTrigger &&
               pressMs == o.pressMs && strcmp(apps, o.apps) == 0;
    }
    bool operator==(const MacroCfg& o) const { return sameBehavior(o) && strcmp(name, o.name) == 0; }
};

struct Config {
    std::vector<MacroCfg> macros;
    Bind masterKey{ BK_KEY, VK_F8 };
    bool masterOn = true;        // état On/Off restauré au lancement
    int  sendMode = 0;           // 0 = standard (comme AutoHotkey : VK + scancode), 1 = scancode seul
    bool closeToTray = true;     // la croix réduit dans la zone de notification
    bool trayHintShown = false;
    bool operator==(const Config& o) const {
        return masterKey == o.masterKey && macros == o.macros && masterOn == o.masterOn && sendMode == o.sendMode &&
               closeToTray == o.closeToTray && trayHintShown == o.trayHintShown;
    }
};

static const int MAX_MACROS = 64;
static const ULONG_PTR MF_MAGIC = 0x4D466F72ull; // marque nos entrées simulées ("MFor")

// ----------------------------------------------------------------------------
//  État partagé
// ----------------------------------------------------------------------------
static std::mutex                     g_cfgMx;
static std::shared_ptr<const Config>  g_cfg = std::make_shared<Config>();
static Config g_edit; // config éditée par l'interface (thread UI uniquement)
static std::shared_ptr<const Config> GetCfg() { std::lock_guard<std::mutex> l(g_cfgMx); return g_cfg; }

static std::atomic<bool>  g_masterOn{ true };
static std::atomic<bool>  g_quit{ false };

// Capture d'une touche pour un bind (0 = rien, 1 = déclencheur, 2 = action, 3 = touche on/off)
static std::atomic<int>      g_captureTarget{ 0 };
static std::atomic<bool>     g_captureDone{ false };
static std::atomic<int>      g_capturedKind{ 0 };
static std::atomic<int>      g_capturedCode{ 0 };
static std::atomic<int>      g_capturedScan{ 0 };
static std::atomic<int>      g_sendMode{ 0 };

// Retour d'état du moteur vers l'UI
static std::atomic<bool>     g_slotActive[MAX_MACROS];
static std::atomic<uint32_t> g_slotCount[MAX_MACROS];
static std::atomic<float>    g_slotRate[MAX_MACROS];

// File de commandes hook/UI -> moteur
enum CmdType { CMD_PRESS, CMD_RELEASE, CMD_TICK, CMD_STOPALL, CMD_RELOAD, CMD_FOCUS };
struct Cmd { int slot; int type; };
static std::mutex        g_qMx;
static std::vector<Cmd>  g_q;
static std::atomic<bool> g_qPending{ false };
static HANDLE            g_qEvent = nullptr;

static void PushCmd(int slot, int type) {
    { std::lock_guard<std::mutex> l(g_qMx); g_q.push_back({ slot, type }); }
    g_qPending = true;
    SetEvent(g_qEvent);
}

static HWND  g_hwnd = nullptr;
static std::atomic<DWORD> g_hookTid{ 0 };
#define WM_APP_REEVAL (WM_APP + 1)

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

// ============================================================================
//  Moteur (un thread, timing haute précision)
// ============================================================================
static int64_t g_qpf = 1;
static std::atomic<int> g_wakeMarginUs{ 0 };   // marge de réveil mesurée (µs), affichée dans les réglages
static inline int64_t Qpc() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }

struct Slot {
    bool     active = false;
    bool     keyDown = false;
    MacroCfg cfg;
    int      stepIdx = 0;     // étape de la séquence à envoyer
    Bind     held;            // ce qui est enfoncé en ce moment (relâché à l'arrêt)
    int64_t  start = 0, hitStart = 0, next = 0, period = 1, downTicks = 0, durTicks = 0;
    int64_t  firstHit = 0, lastHit = 0;
    uint32_t count = 0;
};
static Slot S[MAX_MACROS];

static void StopSlot(int i) {
    Slot& s = S[i];
    if (!s.active) return;
    if (s.keyDown) { SendBind(s.held, false); s.keyDown = false; }
    s.active = false;
    g_slotActive[i] = false;
}

static void StartSlot(int i, const MacroCfg& c) {
    Slot& s = S[i];
    if (s.active && s.keyDown) SendBind(s.held, false);
    s.cfg = c;
    s.stepIdx = 0;
    float rate = c.rate < 0.1f ? 0.1f : (c.rate > 1000.f ? 1000.f : c.rate);
    s.period = (int64_t)((double)g_qpf / rate);
    if (s.period < 1) s.period = 1;
    if (c.pressMs > 0) s.downTicks = (int64_t)((double)g_qpf * c.pressMs / 1000.0);
    else {
        // auto : moitié de l'intervalle, plafonnée à 25 ms
        int64_t cap = (int64_t)(g_qpf * 0.025);
        s.downTicks = s.period / 2 < cap ? s.period / 2 : cap;
    }
    if (s.downTicks >= s.period) s.downTicks = s.period * 9 / 10;
    if (s.downTicks < 1) s.downTicks = 1;
    bool limitDur = c.limitDuration;
    int durMs = c.durationMs;
    if (c.mode == MODE_BURST && !c.limitDuration && !c.limitCount) { limitDur = true; durMs = 1000; }
    s.durTicks = limitDur ? (int64_t)((double)g_qpf * durMs / 1000.0) : 0;
    s.start = s.hitStart = s.next = Qpc();
    s.count = 0;
    s.keyDown = false;
    s.active = true;
    g_slotActive[i] = true;
    g_slotCount[i] = 0;
    g_slotRate[i] = 0.f;
}

static void RecordHit(int i, int64_t now) {
    Slot& s = S[i];
    s.count++;
    if (s.count == 1) s.firstHit = now;
    s.lastHit = now;
    g_slotCount[i] = s.count;
    if (s.count >= 2 && s.lastHit > s.firstHit)
        g_slotRate[i] = (float)((double)(s.count - 1) * g_qpf / (double)(s.lastHit - s.firstHit));
}

// Exécute l'événement dû du slot i
static void StepSlot(int i, int64_t now) {
    Slot& s = S[i];
    // Fin par durée (on ne coupe jamais une touche enfoncée sans la relâcher)
    if (s.durTicks > 0 && !s.keyDown && now - s.start >= s.durTicks) { StopSlot(i); return; }
    if (s.cfg.limitCount && !s.keyDown && (int)s.count >= s.cfg.maxCount) { StopSlot(i); return; }

    auto nextHit = [&] {
        s.stepIdx = (s.stepIdx + 1) % s.cfg.steps();          // séquence : étape suivante
        s.hitStart += s.period;
        if (now - s.hitStart > s.period * 2) s.hitStart = now; // rattrapage si on a pris du retard
        s.next = s.hitStart;
    };
    const Bind& cur = s.cfg.step(s.stepIdx);
    if (!s.keyDown && cur.kind == BK_WHEEL) {               // un cran de molette ne se relâche pas
        SendWheel(cur.code);
        RecordHit(i, now);
        nextHit();
        return;
    }
    if (!s.keyDown) {
        SendBind(cur, true);
        s.held = cur;
        s.keyDown = true;
        RecordHit(i, now);
        s.next = s.hitStart + s.downTicks;
        if (s.next < now) s.next = now;
    } else {
        SendBind(s.held, false);
        s.keyDown = false;
        nextHit();
    }
}

static void HandleCmd(const Cmd& c, const std::shared_ptr<const Config>& cfg) {
    if (c.type == CMD_STOPALL) { for (int i = 0; i < MAX_MACROS; i++) StopSlot(i); return; }
    if (c.type == CMD_FOCUS) {
        std::string fg; { std::lock_guard<std::mutex> l(g_fgMx); fg = g_fgShared; }
        for (int i = 0; i < MAX_MACROS; i++)
            if (S[i].active && !AppMatch(S[i].cfg.apps, fg)) StopSlot(i);
        return;
    }
    if (c.type == CMD_RELOAD) {
        for (int i = 0; i < MAX_MACROS; i++) {
            if (!S[i].active) continue;
            if (i >= (int)cfg->macros.size() || !cfg->macros[i].enabled || !S[i].cfg.sameBehavior(cfg->macros[i]))
                StopSlot(i);
        }
        return;
    }
    if (c.slot < 0 || c.slot >= (int)cfg->macros.size() || c.slot >= MAX_MACROS) return;
    const MacroCfg& m = cfg->macros[c.slot];
    if (!m.enabled || !m.output.valid()) return;
    int i = c.slot;
    switch (c.type) {
    case CMD_PRESS:
        if (m.mode == MODE_HOLD) StartSlot(i, m);
        else if (m.mode == MODE_TOGGLE) { if (S[i].active) StopSlot(i); else StartSlot(i, m); }
        else StartSlot(i, m); // rafale : (re)démarre
        break;
    case CMD_RELEASE:
        if (m.mode == MODE_HOLD) StopSlot(i);
        break;
    case CMD_TICK: // cran de molette en déclencheur
        if (m.mode == MODE_TOGGLE) { if (S[i].active) StopSlot(i); else StartSlot(i, m); }
        else {
            MacroCfg b = m; b.mode = MODE_BURST;
            StartSlot(i, b);
        }
        break;
    }
}

static void EngineThread() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    timeBeginPeriod(1);
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    bool hiRes = timer != nullptr;
    if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    int64_t spinThreshold = hiRes ? g_qpf / 1000 : g_qpf * 2 / 1000;   // 1 ms (ou 2 ms)
    int64_t wakeMargin    = hiRes ? g_qpf * 6 / 10000 : g_qpf * 15 / 10000;
    if (hiRes) {
        // Calibrage : de combien le minuteur se réveille en retard sur CE PC ? Plus il est précis, moins on
        // tourne à vide avant chaque envoi (avant : 1 ms d'attente active par envoi, ~30 % d'un cœur à 150/s).
        // Le moteur reste ponctuel : on se réveille avant l'échéance avec la marge mesurée, puis attente active.
        int64_t lateMax[16];
        for (int k = 0; k < 16; k++) {
            LARGE_INTEGER due; due.QuadPart = -5000;            // 0,5 ms
            int64_t t0 = Qpc();
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
            WaitForSingleObject(timer, 20);
            lateMax[k] = Qpc() - t0 - g_qpf / 2000;
        }
        std::sort(lateMax, lateMax + 16);
        int64_t late = lateMax[14];                             // presque le pire (on ignore un seul raté)
        if (late < 0) late = 0;
        wakeMargin = late + g_qpf / 10000;                      // + 0,1 ms de sécurité
        if (wakeMargin < g_qpf / 5000) wakeMargin = g_qpf / 5000;               // au moins 0,2 ms
        if (wakeMargin > g_qpf * 6 / 10000) wakeMargin = g_qpf * 6 / 10000;     // au plus l'ancienne valeur
        spinThreshold = wakeMargin + g_qpf / 5000;                              // dormir seulement si ça vaut le coup
        if (spinThreshold > g_qpf / 1000) spinThreshold = g_qpf / 1000;
        g_wakeMarginUs = (int)(wakeMargin * 1000000 / g_qpf);
    }
    HANDLE waits[2] = { g_qEvent, timer };
    std::vector<Cmd> local;

    while (!g_quit) {
        if (g_qPending.exchange(false)) {
            { std::lock_guard<std::mutex> l(g_qMx); local.swap(g_q); }
            auto cfg = GetCfg();
            for (auto& c : local) HandleCmd(c, cfg);
            local.clear();
        }
        int64_t now = Qpc();
        int64_t nextWake = INT64_MAX;
        for (int i = 0; i < MAX_MACROS; i++) {
            if (!S[i].active) continue;
            if (S[i].durTicks > 0 && !S[i].keyDown && now - S[i].start >= S[i].durTicks) { StopSlot(i); continue; }
            int guard = 0;
            while (S[i].active && S[i].next <= now && guard++ < 4) StepSlot(i, now);
            if (S[i].active) {
                int64_t n = S[i].next;
                if (S[i].durTicks > 0 && !S[i].keyDown) {
                    int64_t end = S[i].start + S[i].durTicks;
                    if (end < n) n = end;
                }
                if (n < nextWake) nextWake = n;
            }
        }
        if (nextWake == INT64_MAX) { WaitForSingleObject(g_qEvent, 200); continue; }
        int64_t remain = nextWake - Qpc();
        if (remain > spinThreshold) {
            LARGE_INTEGER due;
            due.QuadPart = -(LONGLONG)((double)(remain - wakeMargin) * 10000000.0 / (double)g_qpf);
            if (due.QuadPart >= 0) due.QuadPart = -1;
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
            WaitForMultipleObjects(2, waits, FALSE, 100);
        } else {
            while (Qpc() < nextWake && !g_qPending.load(std::memory_order_relaxed)) YieldProcessor();
        }
    }
    for (int i = 0; i < MAX_MACROS; i++) StopSlot(i);
    CloseHandle(timer);
    timeEndPeriod(1);
}

// ============================================================================
//  Hooks bas niveau (thread dédié, ne fait que trier et transmettre)
// ============================================================================
static HHOOK g_kbHook = nullptr, g_msHook = nullptr;
static bool  g_keyState[256];
static bool  g_mouseState[8];
static Bind  g_swallowUp; // relâchement à avaler après une capture

enum EvType { EV_DOWN, EV_UP, EV_TICK };

static bool HandleInput(const Bind& b, int ev, int scan = 0) {
    bool* state = nullptr;
    if (b.kind == BK_KEY && b.code >= 0 && b.code < 256) state = &g_keyState[b.code];
    else if (b.kind == BK_MOUSE && b.code >= 0 && b.code < 8) state = &g_mouseState[b.code];
    bool repeat = false;
    if (state) {
        if (ev == EV_DOWN) { repeat = *state; *state = true; }
        else if (ev == EV_UP) *state = false;
    }

    // Capture d'un bind depuis l'interface
    if (g_captureTarget.load() != 0) {
        if (ev == EV_DOWN || ev == EV_TICK) {
            if (!repeat) {
                if (b.kind == BK_KEY && b.code == VK_ESCAPE) { g_capturedKind = BK_NONE; g_capturedCode = -1; }
                else { g_capturedKind = b.kind; g_capturedCode = b.code; g_capturedScan = scan; }
                if (ev == EV_DOWN) g_swallowUp = b;
                g_captureDone = true;
                if (g_hwnd) PostMessageW(g_hwnd, WM_NULL, 0, 0);
            }
            return true;
        }
        if (ev == EV_UP && b == g_swallowUp) { g_swallowUp = Bind{}; return true; }
        return false;
    }
    if (ev == EV_UP && g_swallowUp.valid() && b == g_swallowUp) { g_swallowUp = Bind{}; return true; }

    auto cfg = GetCfg();
    if (ev != EV_UP && !repeat && cfg->masterKey.valid() && b == cfg->masterKey) {
        bool on = !g_masterOn.load();
        g_masterOn = on;
        if (!on) PushCmd(-1, CMD_STOPALL);
        if (g_hwnd) PostMessageW(g_hwnd, WM_NULL, 0, 0);
        return false;
    }
    if (!g_masterOn.load()) return false;

    bool block = false;
    int n = (int)cfg->macros.size();
    for (int i = 0; i < n && i < MAX_MACROS; i++) {
        const MacroCfg& m = cfg->macros[i];
        if (!m.enabled || m.trigger != b) continue;
        // Filtre par programme : hors des programmes choisis, la touche est laissée tranquille
        if (ev != EV_UP && m.apps[0] && !AppMatch(m.apps, CurrentFgExe())) continue;
        if (m.blockTrigger) block = true;
        if (repeat) continue; // auto-répétition du clavier : ignorée
        PushCmd(i, ev == EV_DOWN ? CMD_PRESS : ev == EV_UP ? CMD_RELEASE : CMD_TICK);
    }
    return block;
}

static LRESULT CALLBACK KbProc(int nCode, WPARAM wp, LPARAM lp) {
    if (nCode == HC_ACTION) {
        auto* k = (KBDLLHOOKSTRUCT*)lp;
        if (k->dwExtraInfo != MF_MAGIC) {
            bool down = (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN);
            int scan = (int)(k->scanCode & 0xFF) | ((k->flags & LLKHF_EXTENDED) ? 0x100 : 0);
            if (HandleInput(Bind{ BK_KEY, (int)k->vkCode }, down ? EV_DOWN : EV_UP, scan)) return 1;
        }
    }
    return CallNextHookEx(nullptr, nCode, wp, lp);
}

static LRESULT CALLBACK MsProc(int nCode, WPARAM wp, LPARAM lp) {
    if (nCode == HC_ACTION && wp != WM_MOUSEMOVE) {
        auto* m = (MSLLHOOKSTRUCT*)lp;
        if (m->dwExtraInfo != MF_MAGIC) {
            Bind b{ BK_MOUSE, 0 }; int ev = EV_DOWN;
            switch (wp) {
            case WM_LBUTTONDOWN: b.code = MSB_LEFT; break;
            case WM_LBUTTONUP:   b.code = MSB_LEFT; ev = EV_UP; break;
            case WM_RBUTTONDOWN: b.code = MSB_RIGHT; break;
            case WM_RBUTTONUP:   b.code = MSB_RIGHT; ev = EV_UP; break;
            case WM_MBUTTONDOWN: b.code = MSB_MIDDLE; break;
            case WM_MBUTTONUP:   b.code = MSB_MIDDLE; ev = EV_UP; break;
            case WM_XBUTTONDOWN: b.code = (HIWORD(m->mouseData) == XBUTTON1) ? MSB_X1 : MSB_X2; break;
            case WM_XBUTTONUP:   b.code = (HIWORD(m->mouseData) == XBUTTON1) ? MSB_X1 : MSB_X2; ev = EV_UP; break;
            case WM_MOUSEWHEEL:  b.kind = BK_WHEEL; b.code = ((short)HIWORD(m->mouseData) > 0) ? WD_UP : WD_DOWN; ev = EV_TICK; break;
            case WM_MOUSEHWHEEL: b.kind = BK_WHEEL; b.code = ((short)HIWORD(m->mouseData) > 0) ? WD_RIGHT : WD_LEFT; ev = EV_TICK; break;
            default: b.kind = BK_NONE;
            }
            if (b.kind != BK_NONE && HandleInput(b, ev)) return 1;
        }
    }
    return CallNextHookEx(nullptr, nCode, wp, lp);
}

// Le hook souris n'est installé que s'il sert (évite toute latence souris inutile)
static void ReevalMouseHook() {
    bool need = g_captureTarget.load() != 0;
    auto cfg = GetCfg();
    if (cfg->masterKey.kind == BK_MOUSE || cfg->masterKey.kind == BK_WHEEL) need = true;
    for (auto& m : cfg->macros)
        if (m.enabled && (m.trigger.kind == BK_MOUSE || m.trigger.kind == BK_WHEEL)) need = true;
    if (need && !g_msHook) g_msHook = SetWindowsHookExW(WH_MOUSE_LL, MsProc, GetModuleHandleW(nullptr), 0);
    if (!need && g_msHook) { UnhookWindowsHookEx(g_msHook); g_msHook = nullptr; memset(g_mouseState, 0, sizeof g_mouseState); }
}

static void CALLBACK FgEventProc(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) { CurrentFgExe(); }

static void HookThread() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    MSG msg;
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE); // crée la file de messages
    g_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, KbProc, GetModuleHandleW(nullptr), 0);
    HWINEVENTHOOK fgHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, FgEventProc, 0, 0, WINEVENT_OUTOFCONTEXT);
    CurrentFgExe();
    ReevalMouseHook();
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_APP_REEVAL) { ReevalMouseHook(); continue; }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (g_kbHook) UnhookWindowsHookEx(g_kbHook);
    if (fgHook) UnhookWinEvent(fgHook);
    if (g_msHook) UnhookWindowsHookEx(g_msHook);
}

// ============================================================================
//  Sauvegarde (%APPDATA%\Camra Software\macros.ini)
// ============================================================================
static std::wstring ConfigPath() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    std::wstring dir = (n > 0 && n < MAX_PATH) ? std::wstring(buf) : std::wstring(L".");
    std::wstring base = dir;
    dir += L"\\Camra Software";
    std::wstring path = dir + L"\\macros.ini";
    if (GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES) {
        CreateDirectoryW(dir.c_str(), nullptr);
        CopyFileW((base + L"\\MacroForge\\macros.ini").c_str(), path.c_str(), TRUE); // reprend les anciens réglages
    }
    return path;
}

static std::string SeqText(const MacroCfg& m) {
    std::string s;
    for (int i = 0; i < m.seqLen; i++) {
        char b[48]; snprintf(b, sizeof b, "%s%d:%d:%d", i ? ";" : "", m.seq[i].kind, m.seq[i].code, m.seq[i].scan);
        s += b;
    }
    return s;
}
static void ParseSeq(MacroCfg& m, const char* v) {
    m.seqLen = 0;
    for (const char* p = v; *p && m.seqLen < MacroCfg::MAX_SEQ;) {
        int a = 0, b = 0, sc = 0;
        if (sscanf(p, "%d:%d:%d", &a, &b, &sc) >= 2 && a > BK_NONE && a <= BK_WHEEL) m.seq[m.seqLen++] = Bind{ a, b, sc };
        const char* e = strchr(p, ';');
        if (!e) break;
        p = e + 1;
    }
}

// Écrit les réglages dans un fichier (macros.ini, ou un export choisi par l'utilisateur)
static bool SaveConfigTo(const Config& c, const std::wstring& path) {
    std::wstring tmp = path + L".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) return false;
    fprintf(f, "# Camra Software\nversion=2\nmaster=%d:%d:%d\nmasterOn=%d\nsendMode=%d\ncloseToTray=%d\ntrayHintShown=%d\n",
            c.masterKey.kind, c.masterKey.code, c.masterKey.scan, c.masterOn, c.sendMode, c.closeToTray, c.trayHintShown);
    for (auto& m : c.macros) {
        std::string name = m.name;
        for (auto& ch : name) if (ch == '\n' || ch == '\r') ch = ' ';
        fprintf(f, "[macro]\nname=%s\nenabled=%d\ntrigger=%d:%d:%d\noutput=%d:%d:%d\nmode=%d\nrate=%.3f\n"
                   "limitDuration=%d\ndurationMs=%d\nlimitCount=%d\nmaxCount=%d\nblock=%d\npressMs=%d\napps=%s\n",
                name.c_str(), m.enabled, m.trigger.kind, m.trigger.code, m.trigger.scan, m.output.kind, m.output.code, m.output.scan, m.mode,
                m.rate, m.limitDuration, m.durationMs, m.limitCount, m.maxCount, m.blockTrigger, m.pressMs, m.apps);
        if (m.seqLen) fprintf(f, "seq=%s\n", SeqText(m).c_str());
    }
    bool ok = !ferror(f);
    fclose(f);
    return ok && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}
static void SaveConfig(const Config& c) { SaveConfigTo(c, ConfigPath()); }

// Lit une ligne entière, quelle que soit sa longueur (avant : 512 caractères, la liste des programmes était coupée)
static bool ReadLine(FILE* f, std::string& out) {
    out.clear();
    char buf[512];
    while (fgets(buf, sizeof buf, f)) {
        out += buf;
        if (!out.empty() && out.back() == '\n') break;
    }
    if (out.empty()) return false;
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return true;
}

static bool LoadConfigFrom(Config& c, const std::wstring& path) {
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    c.macros.clear();
    std::string lineStr;
    MacroCfg* cur = nullptr;
    while (ReadLine(f, lineStr)) {
        char* line = &lineStr[0];
        if (!strcmp(line, "[macro]")) {
            if (c.macros.size() >= (size_t)MAX_MACROS) { cur = nullptr; continue; }
            c.macros.emplace_back(); cur = &c.macros.back(); continue;
        }
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0; const char* k = line; const char* v = eq + 1;
        auto bind = [&](Bind& b) { int a = 0, bb = 0, sc = 0; if (sscanf(v, "%d:%d:%d", &a, &bb, &sc) >= 2) { b.kind = a; b.code = bb; b.scan = sc; } };
        if (!strcmp(k, "master")) { bind(c.masterKey); continue; }
        if (!strcmp(k, "masterOn")) { c.masterOn = atoi(v) != 0; continue; }
        if (!strcmp(k, "sendMode")) { c.sendMode = atoi(v); continue; }
        if (!strcmp(k, "closeToTray")) { c.closeToTray = atoi(v) != 0; continue; }
        if (!strcmp(k, "trayHintShown")) { c.trayHintShown = atoi(v) != 0; continue; }
        if (!cur) continue;
        if (!strcmp(k, "name")) { strncpy(cur->name, v, sizeof cur->name - 1); cur->name[sizeof cur->name - 1] = 0; }
        else if (!strcmp(k, "enabled")) cur->enabled = atoi(v) != 0;
        else if (!strcmp(k, "trigger")) bind(cur->trigger);
        else if (!strcmp(k, "output")) bind(cur->output);
        else if (!strcmp(k, "mode")) cur->mode = atoi(v);
        else if (!strcmp(k, "rate")) cur->rate = (float)atof(v);
        else if (!strcmp(k, "limitDuration")) cur->limitDuration = atoi(v) != 0;
        else if (!strcmp(k, "durationMs")) cur->durationMs = atoi(v);
        else if (!strcmp(k, "limitCount")) cur->limitCount = atoi(v) != 0;
        else if (!strcmp(k, "maxCount")) cur->maxCount = atoi(v);
        else if (!strcmp(k, "block")) cur->blockTrigger = atoi(v) != 0;
        else if (!strcmp(k, "pressMs")) cur->pressMs = atoi(v);
        else if (!strcmp(k, "apps")) { strncpy(cur->apps, v, sizeof cur->apps - 1); cur->apps[sizeof cur->apps - 1] = 0; }
        else if (!strcmp(k, "seq")) ParseSeq(*cur, v);
    }
    fclose(f);
    return true;
}
static bool LoadConfig(Config& c) { return LoadConfigFrom(c, ConfigPath()); }

// Ajoute à c les macros d'un fichier exporté (jusqu'à MAX_MACROS) ; renvoie le nombre ajouté, -1 si illisible
static int ImportMacros(Config& c, const std::wstring& path) {
    Config in;
    if (!LoadConfigFrom(in, path)) return -1;
    int n = 0;
    for (auto& m : in.macros) {
        if ((int)c.macros.size() >= MAX_MACROS) break;
        c.macros.push_back(m);
        n++;
    }
    return n;
}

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

// ============================================================================
//  Interface
// ============================================================================
static int    g_sel = 0;
static ImFont* g_fontBig = nullptr;
static ImFont* g_fontSmall = nullptr;
static float  g_scale = 1.0f;

static const ImVec4 C_ACCENT   = ImVec4(0.039f, 0.518f, 1.0f, 1.0f);
static const ImVec4 C_GREEN    = ImVec4(0.188f, 0.820f, 0.345f, 1.0f);
static const ImVec4 C_RED      = ImVec4(1.0f, 0.271f, 0.227f, 1.0f);
static const ImVec4 C_MUTED    = ImVec4(1.0f, 1.0f, 1.0f, 0.55f);

static void ApplyStyle() { mac::ApplyStyle(g_scale, C_ACCENT); }

static void SectionTitle(const char* t) { mac::Section(t); }

static bool ColoredButton(const char* label, ImVec4 col, ImVec2 size = ImVec2(0, 0)) { return mac::Pill(label, col, size); }

// ---------- Export / import des macros ----------
static std::string g_ioMsg;
static bool g_ioErr = false;
static const wchar_t* MACRO_FILTER = L"Macros Camra Software (*.cfmacros)\0*.cfmacros\0Tous les fichiers\0*.*\0";

static void ExportMacros() {
    wchar_t file[MAX_PATH] = L"Mes macros.cfmacros";
    OPENFILENAMEW of{}; of.lStructSize = sizeof of; of.hwndOwner = g_hwnd;
    of.lpstrFilter = MACRO_FILTER; of.lpstrFile = file; of.nMaxFile = MAX_PATH; of.lpstrDefExt = L"cfmacros";
    of.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (!GetSaveFileNameW(&of)) return;
    bool ok = SaveConfigTo(g_edit, file);
    g_ioErr = !ok;
    g_ioMsg = ok ? std::to_string(g_edit.macros.size()) + " macro(s) exportée(s) : " + W2U(file) : "Impossible d'écrire ce fichier.";
}

static void ImportMacrosDialog() {
    wchar_t file[MAX_PATH] = L"";
    OPENFILENAMEW of{}; of.lStructSize = sizeof of; of.hwndOwner = g_hwnd;
    of.lpstrFilter = MACRO_FILTER; of.lpstrFile = file; of.nMaxFile = MAX_PATH;
    of.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (!GetOpenFileNameW(&of)) return;
    size_t before = g_edit.macros.size();
    int n = ImportMacros(g_edit, file);
    g_ioErr = n <= 0;
    if (n < 0) g_ioMsg = "Fichier illisible.";
    else if (n == 0) g_ioMsg = before >= (size_t)MAX_MACROS ? "Déjà 64 macros : supprime-en avant d'importer." : "Aucune macro dans ce fichier.";
    else { g_ioMsg = std::to_string(n) + " macro(s) ajoutée(s) à ta liste."; g_sel = (int)before; }
}

// Fenêtre des réglages
static void DrawSettings() {
    const float S_ = g_scale;
    if (g_openSettings) { ImGui::OpenPopup("Réglages"); g_openSettings = false; g_startup = StartupEnabled(); }
    ImGui::SetNextWindowSize(ImVec2(640 * S_, 0));
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("Réglages", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) return;

    SectionTitle("DÉMARRAGE");
    bool st = g_startup;
    if (mac::Switch("Lancer Camra Software au démarrage de Windows", &st)) { SetStartup(st); g_startup = StartupEnabled(); }
    ImGui::TextColored(C_MUTED, "Il démarre en silence dans la zone de notification (flèche ^ en bas à droite),\navec tes macros et l'état On/Off que tu avais en le quittant.");
    mac::Switch("La croix rouge réduit dans la zone de notification (au lieu de quitter)", &g_edit.closeToTray);
    ImGui::Dummy(ImVec2(0, 4 * S_));

    SectionTitle("ENVOI DES TOUCHES");
    ImGui::RadioButton("Standard, comme AutoHotkey (recommandé)", &g_edit.sendMode, 0);
    ImGui::RadioButton("Scancode seul (à essayer si un jeu ne réagit pas en standard)", &g_edit.sendMode, 1);
    ImGui::Dummy(ImVec2(0, 4 * S_));

    SectionTitle("MES MACROS");
    if (ImGui::Button("Exporter mes macros...")) ExportMacros();
    ImGui::SameLine();
    if (ImGui::Button("Importer des macros...")) ImportMacrosDialog();
    if (!g_ioMsg.empty()) ImGui::TextColored(g_ioErr ? C_RED : C_GREEN, "%s", g_ioMsg.c_str());
    else ImGui::TextColored(C_MUTED, "Pour garder une copie, passer tes macros sur un autre PC ou les partager.\nL'import ajoute les macros à ta liste (rien n'est remplacé).");
    ImGui::Dummy(ImVec2(0, 4 * S_));

    SectionTitle("ZONE DE TEST");
    ImGui::TextColored(C_MUTED, "Clique dans la zone, puis utilise ton déclencheur : ce que la macro envoie s'écrit ici.");
    static char testBuf[8192];
    ImGui::InputTextMultiline("##test", testBuf, sizeof testBuf, ImVec2(-1, 110 * S_));
    if (ImGui::Button("Effacer")) testBuf[0] = 0;
    ImGui::SameLine();
    ImGui::TextColored(C_MUTED, "%d caractères reçus", (int)strlen(testBuf));
    if (strlen(testBuf) > sizeof testBuf - 64) testBuf[0] = 0;

    if (g_wakeMarginUs.load() > 0)
        ImGui::TextColored(C_MUTED, "Minuteur de ce PC : réveil précis à %d µs près.", g_wakeMarginUs.load());
    ImGui::Separator();
    if (ColoredButton("Fermer", C_ACCENT, ImVec2(130 * S_, 34 * S_))) { g_ioMsg.clear(); ImGui::CloseCurrentPopup(); }
    ImGui::EndPopup();
}

// Bouton de bind : clic = attend la prochaine touche / bouton / cran de molette
static void BindButton(const char* id, Bind& b, int target, float width, bool allowWheel) {
    bool capturing = g_captureTarget.load() == target;
    std::string label = capturing ? std::string("Appuie sur une touche, un bouton ou la molette...  (Échap = effacer)")
                                  : BindName(b);
    label += "##"; label += id;
    if (capturing) {
        float t = (float)ImGui::GetTime();
        float a = 0.55f + 0.25f * sinf(t * 6.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(C_ACCENT.x * a, C_ACCENT.y * a, C_ACCENT.z * a, 1));
    } else ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyle().Colors[ImGuiCol_FrameBg]);
    if (ImGui::Button(label.c_str(), ImVec2(width, 38 * g_scale)) && !capturing) {
        g_captureDone = false;
        g_captureTarget = target;
        PostThreadMessageW(g_hookTid, WM_APP_REEVAL, 0, 0);
    }
    ImGui::PopStyleColor();
    if (capturing && g_captureDone.load()) {
        int k = g_capturedKind.load(), c = g_capturedCode.load();
        if (k == BK_NONE) b = Bind{};
        else if (k == BK_WHEEL && !allowWheel) { /* ignoré */ }
        else b = Bind{ k, c, k == BK_KEY ? g_capturedScan.load() : 0 };
        g_captureTarget = 0;
        g_captureDone = false;
        PostThreadMessageW(g_hookTid, WM_APP_REEVAL, 0, 0);
    }
}

static void MousePickerPopup(const char* id, Bind& b) {
    ImGui::SameLine();
    std::string bid = std::string("Souris / molette##") + id;
    if (ImGui::Button(bid.c_str(), ImVec2(0, 38 * g_scale))) ImGui::OpenPopup(id);
    if (ImGui::BeginPopup(id)) {
        const Bind opts[] = {
            { BK_MOUSE, MSB_LEFT }, { BK_MOUSE, MSB_RIGHT }, { BK_MOUSE, MSB_MIDDLE }, { BK_MOUSE, MSB_X1 }, { BK_MOUSE, MSB_X2 },
            { BK_WHEEL, WD_UP }, { BK_WHEEL, WD_DOWN }, { BK_WHEEL, WD_LEFT }, { BK_WHEEL, WD_RIGHT },
        };
        for (int i = 0; i < (int)(sizeof opts / sizeof opts[0]); i++) {
            if (i == 5) ImGui::Separator();
            if (ImGui::Selectable(BindName(opts[i]).c_str(), b == opts[i])) b = opts[i];
        }
        ImGui::EndPopup();
    }
}

// ---------- Scan des programmes ouverts ----------
struct AppEntry { std::string exe, desc, title; bool windowed; };
static std::vector<AppEntry> g_scan;
static std::map<std::string, std::string> g_descCache; // exe -> nom lisible ("Spotify", "Google Chrome"...)
static bool g_openApps = false;
static bool g_scanBackground = false;

static std::string FileDescription(const std::string& pathU) {
    int wn = MultiByteToWideChar(CP_UTF8, 0, pathU.c_str(), -1, nullptr, 0);
    std::wstring path(wn, 0); MultiByteToWideChar(CP_UTF8, 0, pathU.c_str(), -1, &path[0], wn);
    DWORD h = 0, sz = GetFileVersionInfoSizeW(path.c_str(), &h);
    if (!sz) return "";
    std::vector<BYTE> buf(sz);
    if (!GetFileVersionInfoW(path.c_str(), 0, sz, buf.data())) return "";
    struct LC { WORD lang, cp; } *tr = nullptr; UINT len = 0;
    if (!VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", (void**)&tr, &len) || len < sizeof(LC)) return "";
    wchar_t q[64]; swprintf(q, 64, L"\\StringFileInfo\\%04x%04x\\FileDescription", tr[0].lang, tr[0].cp);
    wchar_t* d = nullptr; UINT dl = 0;
    if (VerQueryValueW(buf.data(), q, (void**)&d, &dl) && d && dl > 1) return W2U(d);
    return "";
}

static BOOL CALLBACK ScanWndProc(HWND h, LPARAM lp) {
    auto* out = (std::vector<AppEntry>*)lp;
    if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    if (GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
    BOOL cloaked = FALSE;
    DwmGetWindowAttribute(h, 14 /* DWMWA_CLOAKED */, &cloaked, sizeof cloaked);
    if (cloaked) return TRUE;
    wchar_t title[256];
    if (GetWindowTextW(h, title, 256) <= 0) return TRUE;
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId()) return TRUE;
    std::string path = ExePathOfPid(pid);
    std::string exe = path.empty() ? ExeNameOfPid(pid) : Lower(BaseName(path));
    if (exe.empty() || exe == "applicationframehost.exe" || exe == "explorer.exe" || exe == "textinputhost.exe") return TRUE;
    for (auto& e : *out) if (e.exe == exe) return TRUE;
    AppEntry a; a.exe = exe; a.title = W2U(title); a.windowed = true;
    if (!path.empty()) a.desc = FileDescription(path);
    out->push_back(a);
    return TRUE;
}

static void ScanApps() {
    g_scan.clear();
    EnumWindows(ScanWndProc, (LPARAM)&g_scan);
    if (g_scanBackground) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W pe{}; pe.dwSize = sizeof pe;
            for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
                std::string exe = Lower(W2U(pe.szExeFile));
                if (exe.size() < 5 || exe.compare(exe.size() - 4, 4, ".exe") != 0) continue;
                bool dup = false; for (auto& e : g_scan) if (e.exe == exe) { dup = true; break; }
                if (dup || pe.th32ProcessID == GetCurrentProcessId()) continue;
                AppEntry a; a.exe = exe; a.windowed = false;
                std::string path = ExePathOfPid(pe.th32ProcessID);
                if (!path.empty()) a.desc = FileDescription(path);
                g_scan.push_back(a);
            }
            CloseHandle(snap);
        }
    }
    for (auto& e : g_scan) if (!e.desc.empty()) g_descCache[e.exe] = e.desc;
    std::sort(g_scan.begin(), g_scan.end(), [](const AppEntry& a, const AppEntry& b) {
        if (a.windowed != b.windowed) return a.windowed;
        return Lower(a.desc.empty() ? a.exe : a.desc) < Lower(b.desc.empty() ? b.exe : b.desc);
    });
}

static std::string AppLabel(const std::string& exe) {
    auto it = g_descCache.find(exe);
    return it != g_descCache.end() ? it->second : exe;
}

// Fenêtre de choix des programmes pour la macro sélectionnée
static void DrawAppsPopup(MacroCfg& m) {
    const float S_ = g_scale;
    if (g_openApps) { ImGui::OpenPopup("Programmes"); g_openApps = false; ScanApps(); }
    ImGui::SetNextWindowSize(ImVec2(680 * S_, 560 * S_));
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("Programmes", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) return;

    std::vector<std::string> sel = AppsList(m.apps);
    auto isSel = [&](const std::string& e) { return std::find(sel.begin(), sel.end(), e) != sel.end(); };
    bool changed = false;

    ImGui::TextWrapped("Coche les programmes où « %s » doit marcher. Aucun coché = partout.", m.name);
    if (ImGui::Button("Actualiser la liste")) ScanApps();
    ImGui::SameLine();
    if (mac::Switch("Afficher aussi les programmes sans fenêtre", &g_scanBackground)) ScanApps();

    float bottomH = 120 * S_;
    ImGui::BeginChild("##applist", ImVec2(0, -bottomH), ImGuiChildFlags_Borders);
    // Programmes choisis mais pas ouverts en ce moment (ex : le jeu est fermé)
    for (auto& e : sel) {
        bool running = false; for (auto& a : g_scan) if (a.exe == e) { running = true; break; }
        if (running) continue;
        bool v = true;
        ImGui::PushID(e.c_str());
        if (mac::Switch("##c", &v) && !v) { sel.erase(std::remove(sel.begin(), sel.end(), e), sel.end()); changed = true; ImGui::PopID(); break; }
        ImGui::SameLine(); ImGui::Text("%s", AppLabel(e).c_str());
        ImGui::SameLine(); ImGui::TextColored(C_MUTED, "%s(pas ouvert)", AppLabel(e) == e ? "" : (e + "  ").c_str());
        ImGui::PopID();
    }
    bool sepDone = false;
    for (auto& a : g_scan) {
        if (!a.windowed && !sepDone) { ImGui::Separator(); ImGui::TextColored(C_MUTED, "Sans fenêtre"); sepDone = true; }
        bool v = isSel(a.exe);
        ImGui::PushID(a.exe.c_str());
        if (mac::Switch("##c", &v)) {
            if (v) sel.push_back(a.exe); else sel.erase(std::remove(sel.begin(), sel.end(), a.exe), sel.end());
            changed = true;
        }
        ImGui::SameLine();
        ImGui::Text("%s", a.desc.empty() ? a.exe.c_str() : a.desc.c_str());
        ImGui::SameLine();
        std::string extra = a.desc.empty() ? std::string() : a.exe;
        if (!a.title.empty()) { if (!extra.empty()) extra += "  -  "; extra += a.title; }
        ImGui::PushClipRect(ImGui::GetCursorScreenPos(), ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - 10 * S_, ImGui::GetCursorScreenPos().y + 40 * S_), true);
        ImGui::TextColored(C_MUTED, "%s", extra.c_str());
        ImGui::PopClipRect();
        ImGui::PopID();
    }
    if (g_scan.empty()) ImGui::TextColored(C_MUTED, "Aucun programme trouvé.");
    ImGui::EndChild();

    static char manual[128] = "";
    ImGui::TextColored(C_MUTED, "Programme pas ouvert ? Tape le nom de son .exe (ex : FortniteClient-Win64-Shipping.exe)");
    ImGui::SetNextItemWidth(380 * S_);
    bool enter = ImGui::InputText("##manual", manual, sizeof manual, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if ((ImGui::Button("Ajouter") || enter) && manual[0]) {
        std::string e = Lower(manual);
        while (!e.empty() && e.back() == ' ') e.pop_back();
        if (e.size() < 4 || e.compare(e.size() - 4, 4, ".exe") != 0) e += ".exe";
        if (!isSel(e)) { sel.push_back(e); changed = true; }
        manual[0] = 0;
    }
    if (changed) SetAppsList(m.apps, sizeof m.apps, sel);

    ImGui::Separator();
    if (ImGui::Button("Tout décocher (= partout)", ImVec2(0, 34 * S_))) m.apps[0] = 0;
    ImGui::SameLine(ImGui::GetWindowWidth() - 150 * S_);
    if (ColoredButton("OK", C_ACCENT, ImVec2(130 * S_, 34 * S_))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

static std::string Summary(const MacroCfg& m) {
    char buf[200];
    std::string out = BindName(m.output);
    for (int k = 0; k < m.seqLen; k++) out += ", " + BindName(m.seq[k]);
    snprintf(buf, sizeof buf, "%s  >  %s  -  %g/s", BindName(m.trigger).c_str(), out.c_str(), m.rate);
    std::string r = buf;
    auto apps = AppsList(m.apps);
    if (apps.size() == 1) r += "  -  " + AppLabel(apps[0]);
    else if (apps.size() > 1) r += "  -  " + std::to_string(apps.size()) + " programmes";
    return r;
}

static void NewMacro() {
    if ((int)g_edit.macros.size() >= MAX_MACROS) return;
    MacroCfg m;
    snprintf(m.name, sizeof m.name, "Macro %d", (int)g_edit.macros.size() + 1);
    g_edit.macros.push_back(m);
    g_sel = (int)g_edit.macros.size() - 1;
}

static void DrawUI() {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float S_ = g_scale;
    const float listW = 290 * S_, footerH = 30 * S_, titleH = mac::TitleH * S_;
    mac::HitRects.clear();
    mac::SidebarW = listW;
    static const mac::Blob blobs[4] = {
        { 0.10f, 0.15f, 0.45f, ImVec4(0.04f, 0.52f, 1.00f, 0.9f) },
        { 0.85f, 0.20f, 0.40f, ImVec4(0.35f, 0.34f, 0.84f, 0.8f) },
        { 0.70f, 0.95f, 0.50f, ImVec4(0.25f, 0.78f, 0.88f, 0.6f) },
        { 0.15f, 0.90f, 0.35f, ImVec4(0.75f, 0.35f, 0.95f, 0.5f) },
    };
    mac::Background(ImVec4(0.06f, 0.07f, 0.10f, 1), ImVec4(0.09f, 0.08f, 0.14f, 1), blobs, 4);

    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar();

    // ---------- Barre latérale bord à bord : pastilles + liste des macros ----------
    mac::TrafficLights(g_hwnd, ImVec2(vp->Pos.x + 22 * S_, vp->Pos.y + 26 * S_));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12 * S_, 0));
    ImGui::BeginChild("##list", ImVec2(listW, 0), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar();
    ImGui::Dummy(ImVec2(0, titleH));
    SectionTitle("Mes macros");
    float btnH = 32 * S_;
    ImGui::BeginChild("##listInner", ImVec2(0, -(btnH * 2 + 34 * S_)), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    for (int i = 0; i < (int)g_edit.macros.size(); i++) {
        MacroCfg& m = g_edit.macros[i];
        ImGui::PushID(i);
        ImVec2 p = ImGui::GetCursorScreenPos();
        float h = 50 * S_, w = ImGui::GetContentRegionAvail().x;
        if (ImGui::InvisibleButton("##sel", ImVec2(w, h))) g_sel = i;
        bool hovRow = ImGui::IsItemHovered();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        bool selRow = g_sel == i;
        if (selRow) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::GetColorU32(ImVec4(C_ACCENT.x, C_ACCENT.y, C_ACCENT.z, 0.88f)), 9 * S_);
        else if (hovRow) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), IM_COL32(255, 255, 255, 18), 9 * S_);
        bool running = i < MAX_MACROS && g_slotActive[i].load();
        ImU32 dot = running ? ImGui::GetColorU32(C_GREEN) : (m.enabled && m.trigger.valid() ? IM_COL32(255, 255, 255, 120) : IM_COL32(255, 255, 255, 45));
        dl->AddCircleFilled(ImVec2(p.x + 14 * S_, p.y + h * 0.5f), 4.5f * S_, dot);
        if (running) dl->AddCircle(ImVec2(p.x + 14 * S_, p.y + h * 0.5f), 4.5f * S_ + 3 * S_ * (0.5f + 0.5f * sinf((float)ImGui::GetTime() * 8)), ImGui::GetColorU32(ImVec4(C_GREEN.x, C_GREEN.y, C_GREEN.z, 0.5f)));
        ImU32 tc = ImGui::GetColorU32(m.enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled);
        dl->AddText(ImVec2(p.x + 28 * S_, p.y + 7 * S_), tc, m.name[0] ? m.name : "(sans nom)");
        std::string sum = Summary(m);
        dl->PushClipRect(p, ImVec2(p.x + w - 6 * S_, p.y + h), true);
        dl->AddText(g_fontSmall, g_fontSmall->LegacySize * S_, ImVec2(p.x + 28 * S_, p.y + 27 * S_), selRow ? IM_COL32(255, 255, 255, 200) : ImGui::GetColorU32(C_MUTED), sum.c_str());
        dl->PopClipRect();
        ImGui::PopID();
    }
    if (g_edit.macros.empty()) {
        ImGui::TextWrapped("Aucune macro. Clique sur « Nouvelle macro » pour commencer.");
    }
    ImGui::EndChild();
    float bw = ImGui::GetContentRegionAvail().x;
    if (ColoredButton("+  Nouvelle macro", C_ACCENT, ImVec2(bw, btnH))) NewMacro();
    bool hasSel = g_sel >= 0 && g_sel < (int)g_edit.macros.size();
    ImGui::BeginDisabled(!hasSel || (int)g_edit.macros.size() >= MAX_MACROS);
    if (mac::Pill("Dupliquer", ImVec4(0, 0, 0, 0), ImVec2((bw - 8 * S_) * 0.5f, btnH)) && hasSel) {
        MacroCfg c = g_edit.macros[g_sel];
        std::string n = std::string(c.name) + " (copie)";
        strncpy(c.name, n.c_str(), sizeof c.name - 1); c.name[sizeof c.name - 1] = 0;
        g_edit.macros.insert(g_edit.macros.begin() + g_sel + 1, c);
        g_sel++;
        PushCmd(-1, CMD_STOPALL);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!hasSel);
    if (mac::Pill("Supprimer", ImVec4(0, 0, 0, 0), ImVec2((bw - 8 * S_) * 0.5f, btnH)) && hasSel) {
        PushCmd(-1, CMD_STOPALL);
        g_edit.macros.erase(g_edit.macros.begin() + g_sel);
        if (g_sel >= (int)g_edit.macros.size()) g_sel = (int)g_edit.macros.size() - 1;
    }
    ImGui::EndDisabled();
    ImGui::EndChild();

    ImGui::SameLine(0, 0);

    // ---------- Contenu : barre d'outils unifiée + éditeur ----------
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22 * S_, 0));
    ImGui::BeginChild("##content", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar();
    {
        float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        float rowY = (titleH - ImGui::GetFrameHeight()) * 0.5f;
        ImGui::SetCursorPosY(rowY - 3 * S_);
        ImGui::PushFont(g_fontBig, g_fontBig->LegacySize);
        ImGui::TextUnformatted("Camra Software");
        ImGui::PopFont();
        ImGui::SameLine(0, 10 * S_);
        ImGui::SetCursorPosY(rowY + 3 * S_);
        ImGui::TextColored(C_MUTED, "Macros");

        float wKey = 140 * S_, wStop = 76 * S_, wSet = 96 * S_;
        bool on = g_masterOn.load();
        const char* swl = on ? "Activées" : "Désactivées";
        float swW = ImGui::GetFrameHeight() * 0.78f * 1.72f + 9 * S_ + ImGui::CalcTextSize("Désactivées").x;
        ImGui::SameLine(right - (swW + wKey + wStop + wSet + 4 * 10 * S_));
        ImGui::SetCursorPosY(rowY);
        bool sw = on;
        if (mac::Switch(swl, &sw)) SetMaster(sw);
        mac::Hit();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Active / désactive toutes les macros");
        ImGui::SameLine(0, 10 * S_);
        ImGui::SetCursorPosY(rowY);
        {
            bool capturing = g_captureTarget.load() == 3;
            std::string lab = capturing ? std::string("Appuie...") : BindName(g_edit.masterKey);
            lab += "##master";
            if (mac::Pill(lab.c_str(), ImVec4(0, 0, 0, 0), ImVec2(wKey, 0)) && !capturing) {
                g_captureDone = false; g_captureTarget = 3; PostThreadMessageW(g_hookTid, WM_APP_REEVAL, 0, 0);
            }
            mac::Hit();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Touche qui active / désactive toutes les macros, même en jeu.\nClique puis appuie sur la touche voulue (Échap = aucune).");
            if (capturing && g_captureDone.load()) {
                int k = g_capturedKind.load(), c = g_capturedCode.load();
                g_edit.masterKey = (k == BK_NONE) ? Bind{} : Bind{ k, c, k == BK_KEY ? g_capturedScan.load() : 0 };
                g_captureTarget = 0; g_captureDone = false; PostThreadMessageW(g_hookTid, WM_APP_REEVAL, 0, 0);
            }
        }
        ImGui::SameLine(0, 10 * S_);
        ImGui::SetCursorPosY(rowY);
        if (mac::Pill("Stop", C_RED, ImVec2(wStop, 0))) PushCmd(-1, CMD_STOPALL);
        mac::Hit();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Arrête immédiatement toutes les macros en cours.");
        ImGui::SameLine(0, 10 * S_);
        ImGui::SetCursorPosY(rowY);
        if (mac::Pill("Réglages", ImVec4(0, 0, 0, 0), ImVec2(wSet, 0))) g_openSettings = true;
        mac::Hit();
        DrawSettings();
        ImGui::SetCursorPosY(titleH);
    }

    // ---------- Colonne droite : éditeur ----------
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * S_, 18 * S_));
    ImGui::BeginChild("##editor", ImVec2(0, -footerH), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    hasSel = g_sel >= 0 && g_sel < (int)g_edit.macros.size();
    if (!hasSel) {
        ImGui::Dummy(ImVec2(0, 80 * S_));
        ImGui::TextColored(C_MUTED, "Sélectionne ou crée une macro à gauche.");
    } else {
        MacroCfg& m = g_edit.macros[g_sel];
        float full = ImGui::GetContentRegionAvail().x;

        // Nom + activée + état en direct
        ImGui::SetNextItemWidth(full * 0.45f);
        ImGui::InputText("##name", m.name, sizeof m.name);
        ImGui::SameLine();
        mac::Switch("Activée", &m.enabled);
        ImGui::SameLine();
        bool running = g_slotActive[g_sel].load();
        uint32_t cnt = g_slotCount[g_sel].load();
        float measured = g_slotRate[g_sel].load();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 8 * S_);
        {
            ImVec2 dp = ImGui::GetCursorScreenPos();
            float r = 5 * S_, cy = dp.y + ImGui::GetFrameHeight() * 0.5f;
            if (running) ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(dp.x + r, cy), r, ImGui::GetColorU32(C_GREEN));
            else ImGui::GetWindowDrawList()->AddCircle(ImVec2(dp.x + r, cy), r, ImGui::GetColorU32(C_MUTED), 0, 1.5f * S_);
            ImGui::SetCursorScreenPos(ImVec2(dp.x + r * 2 + 8 * S_, dp.y));
            ImGui::AlignTextToFramePadding();
        }
        if (running) ImGui::TextColored(C_GREEN, "EN COURS   %u envois  -  %.1f/s réels", cnt, measured);
        else if (cnt) ImGui::TextColored(C_MUTED, "Arrêtée   (dernière : %u envois - %.1f/s)", cnt, measured);
        else ImGui::TextColored(C_MUTED, "Arrêtée");

        ImGui::Separator();

        // Déclencheur
        SectionTitle("1.  DÉCLENCHEUR  (la touche que TU appuies)");
        BindButton("trig", m.trigger, 1, full, true);
        mac::Switch("Bloquer la touche déclencheur (le jeu ne la reçoit pas)", &m.blockTrigger);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Décoché (conseillé) : le jeu reçoit aussi ta vraie touche, donc elle marche toujours même si la macro ne passe pas.\nCoché : seule la macro est envoyée au jeu.");
        if (m.trigger.valid() && m.trigger == g_edit.masterKey)
            ImGui::TextColored(C_RED, "Cette touche est déjà la touche On/Off globale.");
        ImGui::Dummy(ImVec2(0, 2 * S_));

        // Mode
        SectionTitle("2.  MODE");
        {
            const char* desc[3] = {
                "Tant que tu restes appuyé",
                "Appui = ON, 2e appui = OFF",
                "1 appui = joue la durée",
            };
            float w = (full - 16 * S_) / 3.0f;
            for (int k = 0; k < 3; k++) {
                if (k) ImGui::SameLine();
                bool selm = m.mode == k;
                ImGui::PushID(k);
                ImVec2 p = ImGui::GetCursorScreenPos();
                ImGui::PushStyleColor(ImGuiCol_Button, selm ? ImVec4(0.27f, 0.55f, 1.0f, 0.28f) : ImGui::GetStyle().Colors[ImGuiCol_FrameBg]);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, selm ? ImVec4(0.27f, 0.55f, 1.0f, 0.38f) : ImGui::GetStyle().Colors[ImGuiCol_FrameBgHovered]);
                if (ImGui::Button("##mode", ImVec2(w, 56 * S_))) {
                    m.mode = k;
                    if (k == MODE_BURST && !m.limitDuration && !m.limitCount) m.limitDuration = true;
                }
                ImGui::PopStyleColor(2);
                ImDrawList* dl = ImGui::GetWindowDrawList();
                if (selm) dl->AddRect(p, ImVec2(p.x + w, p.y + 56 * S_), ImGui::GetColorU32(C_ACCENT), 6 * S_, 0, 1.5f * S_);
                dl->AddText(ImVec2(p.x + 12 * S_, p.y + 8 * S_), ImGui::GetColorU32(ImGuiCol_Text), ModeName(k));
                dl->PushClipRect(p, ImVec2(p.x + w - 4 * S_, p.y + 56 * S_), true);
                dl->AddText(g_fontSmall, g_fontSmall->LegacySize * S_, ImVec2(p.x + 12 * S_, p.y + 31 * S_), ImGui::GetColorU32(C_MUTED), desc[k]);
                dl->PopClipRect();
                ImGui::PopID();
            }
            if (m.trigger.kind == BK_WHEEL && m.mode == MODE_HOLD)
                ImGui::TextColored(C_MUTED, "La molette ne se « maintient » pas : chaque cran lancera une rafale.");
        }
        ImGui::Dummy(ImVec2(0, 2 * S_));

        // Action
        SectionTitle("3.  ACTION  (ce qui est répété)");
        float pickW = ImGui::CalcTextSize("Souris / molette").x + ImGui::GetStyle().FramePadding.x * 2 + 8 * S_;
        BindButton("out", m.output, 2, full - pickW, true);
        MousePickerPopup("pickOut", m.output);
        {
            // Séquence : étapes suivantes, envoyées une par répétition (1, 2, 3, 1, 2, 3...)
            int removeStep = -1;
            const float numW = 70 * S_, delW = 44 * S_;
            for (int k = 0; k < m.seqLen; k++) {
                ImGui::PushID(100 + k);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(C_MUTED, "puis %d.", k + 2);
                ImGui::SameLine(numW);
                BindButton("seqb", m.seq[k], 10 + k, full - numW - pickW - delW - ImGui::GetStyle().ItemSpacing.x * 2, true);
                MousePickerPopup("pickSeq", m.seq[k]);
                ImGui::SameLine();
                if (ImGui::Button("×", ImVec2(delW, 38 * S_))) removeStep = k;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Retirer cette étape");
                ImGui::PopID();
            }
            // Étape retirée, ou vidée avec Échap (hors saisie en cours)
            for (int k = m.seqLen - 1; k >= 0; k--) {
                if (k != removeStep && (m.seq[k].valid() || g_captureTarget.load() == 10 + k)) continue;
                for (int j = k; j < m.seqLen - 1; j++) m.seq[j] = m.seq[j + 1];
                m.seq[--m.seqLen] = Bind{};
            }
            if (m.seqLen < MacroCfg::MAX_SEQ) {
                if (ImGui::Button("+  Ajouter une étape (séquence)")) {
                    m.seq[m.seqLen++] = Bind{};
                    g_captureDone = false;
                    g_captureTarget = 10 + m.seqLen - 1;          // saisie directe de la nouvelle étape
                    PostThreadMessageW(g_hookTid, WM_APP_REEVAL, 0, 0);
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ex. : touche d'édition, clic, touche d'édition.\nChaque répétition envoie l'étape suivante, puis la séquence recommence.");
            }
            if (m.seqLen) ImGui::TextColored(C_MUTED, "Séquence de %d étapes : chaque répétition envoie la suivante. La cadence compte chaque étape.", m.steps());
        }
        ImGui::Dummy(ImVec2(0, 2 * S_));

        // Cadence
        SectionTitle("4.  CADENCE  (fois par seconde)");
        {
            ImGui::SetNextItemWidth(full * 0.55f);
            ImGui::SliderFloat("##rate", &m.rate, 1.0f, 1000.0f, "%.0f / s", ImGuiSliderFlags_Logarithmic);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90 * S_);
            ImGui::InputFloat("##rateIn", &m.rate, 0, 0, "%.1f");
            if (m.rate < 0.1f) m.rate = 0.1f;
            if (m.rate > 1000.f) m.rate = 1000.f;
            ImGui::SameLine();
            ImGui::TextColored(C_MUTED, "= toutes les %.2f ms", 1000.0f / m.rate);
            const int presets[] = { 10, 20, 50, 100, 150, 250, 500, 1000 };
            for (int k = 0; k < 8; k++) {
                if (k) ImGui::SameLine();
                char lb[16]; snprintf(lb, sizeof lb, "%d", presets[k]);
                bool cur = fabsf(m.rate - presets[k]) < 0.01f;
                if (cur) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.27f, 0.55f, 1.0f, 0.35f));
                if (ImGui::Button(lb, ImVec2(56 * S_, 0))) m.rate = (float)presets[k];
                if (cur) ImGui::PopStyleColor();
            }
        }
        ImGui::Dummy(ImVec2(0, 2 * S_));

        // Durée / répétitions
        SectionTitle("5.  DURÉE D'APPLICATION");
        {
            mac::Switch("Limiter la durée", &m.limitDuration);
            ImGui::SameLine(200 * S_);
            ImGui::BeginDisabled(!m.limitDuration);
            ImGui::SetNextItemWidth(full * 0.40f);
            ImGui::SliderInt("##dur", &m.durationMs, 10, 60000, "%d ms", ImGuiSliderFlags_Logarithmic);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90 * S_);
            ImGui::InputInt("##durIn", &m.durationMs, 0, 0);
            if (m.durationMs < 1) m.durationMs = 1;
            if (m.durationMs > 3600000) m.durationMs = 3600000;
            ImGui::SameLine();
            ImGui::TextColored(C_MUTED, "(%.2f s)", m.durationMs / 1000.0f);
            ImGui::EndDisabled();

            mac::Switch("Limiter le nombre", &m.limitCount);
            ImGui::SameLine(200 * S_);
            ImGui::BeginDisabled(!m.limitCount);
            ImGui::SetNextItemWidth(full * 0.40f);
            ImGui::SliderInt("##cnt", &m.maxCount, 1, 10000, "%d fois", ImGuiSliderFlags_Logarithmic);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90 * S_);
            ImGui::InputInt("##cntIn", &m.maxCount, 0, 0);
            if (m.maxCount < 1) m.maxCount = 1;
            ImGui::EndDisabled();

            const char* hint;
            if (m.mode == MODE_HOLD) hint = m.limitDuration || m.limitCount ? "S'arrête quand tu relâches, ou à la limite si elle arrive avant." : "S'arrête quand tu relâches la touche.";
            else if (m.mode == MODE_TOGGLE) hint = m.limitDuration || m.limitCount ? "S'arrête au 2e appui, ou à la limite." : "Tourne jusqu'au 2e appui.";
            else hint = (m.limitDuration || m.limitCount) ? "Chaque appui relance la rafale depuis zéro." : "Rafale sans limite : 1 seconde par défaut.";
            if (m.limitDuration && m.limitCount == false && m.mode != MODE_HOLD) {
                char est[96]; snprintf(est, sizeof est, "   (~%d répétitions)", (int)(m.rate * m.durationMs / 1000.0f + 0.5f));
                ImGui::TextColored(C_MUTED, "%s%s", hint, est);
            } else ImGui::TextColored(C_MUTED, "%s", hint);
        }

        // Programmes
        ImGui::Dummy(ImVec2(0, 2 * S_));
        SectionTitle("6.  PROGRAMMES  (où la macro marche)");
        {
            auto apps = AppsList(m.apps);
            if (ImGui::Button(apps.empty() ? "Choisir des programmes..." : "Modifier...", ImVec2(0, 32 * S_))) g_openApps = true;
            ImGui::SameLine();
            if (apps.empty()) {
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(C_MUTED, "Partout (aucun programme choisi)");
            } else {
                std::string toRemove;
                float maxX = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
                for (size_t k = 0; k < apps.size(); k++) {
                    std::string lb = AppLabel(apps[k]) + "  ×##chip" + std::to_string(k);
                    float w = ImGui::CalcTextSize(lb.c_str(), nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2;
                    if (k > 0) {
                        ImGui::SameLine();
                        if (ImGui::GetCursorScreenPos().x + w > maxX) ImGui::NewLine();
                    }
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.27f, 0.55f, 1.0f, 0.25f));
                    if (ImGui::Button(lb.c_str(), ImVec2(0, 32 * S_))) toRemove = apps[k];
                    ImGui::PopStyleColor();
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nClique pour le retirer", apps[k].c_str());
                }
                if (!toRemove.empty()) {
                    apps.erase(std::remove(apps.begin(), apps.end(), toRemove), apps.end());
                    SetAppsList(m.apps, sizeof m.apps, apps);
                }
                ImGui::TextColored(C_MUTED, "Ailleurs, la touche déclencheur reste normale. Si tu changes de fenêtre, la macro s'arrête.");
            }
            DrawAppsPopup(m);
        }

        // Avancé
        ImGui::Dummy(ImVec2(0, 2 * S_));
        if (ImGui::CollapsingHeader("Réglages avancés")) {
            ImGui::SetNextItemWidth(full * 0.40f);
            ImGui::SliderInt("Durée d'appui (ms, 0 = auto)", &m.pressMs, 0, 200);
            ImGui::TextColored(C_MUTED, "Temps entre l'appui et le relâchement de chaque répétition. Auto = la moitié de l'intervalle (max 25 ms).\n"
                                        "Si un jeu rate des appuis à haute cadence, essaie une valeur fixe de 1 à 5 ms.");
        }
    }
    ImGui::EndChild();
    mac::GlassSheen();

    // ---------- Pied de page ----------
    ImGui::PushFont(g_fontSmall, g_fontSmall->LegacySize);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4 * S_);
    ImGui::TextColored(mac::Label3, "Tourne aussi fenêtre fermée (icône près de la flèche ^)  ·  Jeu lancé en admin ? Lance Camra Software en admin aussi");
    ImGui::PopFont();
    ImGui::EndChild(); // ##content

    ImGui::End();
}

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
    return 0;
}
