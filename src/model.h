// Camra Software - Modèle de données et état partagé.
// Fragment de main.cpp : inclus par main.cpp (dans cet ordre), jamais compilé seul.
#pragma once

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
