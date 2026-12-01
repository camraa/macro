// Camra Software - Moteur haute précision et hooks clavier / souris.
// Fragment de main.cpp : inclus par main.cpp (dans cet ordre), jamais compilé seul.
#pragma once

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
