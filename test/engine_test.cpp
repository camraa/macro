// Banc de test du moteur : SendInput est intercepté et horodaté
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <vector>
struct Ev { long long t; int type; DWORD flags; DWORD data; WORD vk; };
static std::vector<Ev> g_log;
static UINT WINAPI MF_TestSendInput(UINT n, LPINPUT in, int) {
    LARGE_INTEGER q; QueryPerformanceCounter(&q);
    for (UINT i = 0; i < n; i++) g_log.push_back({ q.QuadPart, (int)in[i].type, in[i].type == INPUT_KEYBOARD ? in[i].ki.dwFlags : in[i].mi.dwFlags, in[i].type == INPUT_MOUSE ? in[i].mi.mouseData : in[i].ki.wScan, in[i].type == INPUT_KEYBOARD ? in[i].ki.wVk : (WORD)0 });
    return n;
}
#define SendInput MF_TestSendInput
#define MF_TEST
#include "../src/main.cpp"
#include <cstdio>

static void SetCfg(const MacroCfg& m) {
    auto c = std::make_shared<Config>(); c->macros.push_back(m);
    std::lock_guard<std::mutex> l(g_cfgMx); g_cfg = c;
}
static int Downs(bool keyboard, bool wheel) {
    int n = 0;
    for (auto& e : g_log) {
        if (wheel) { if (e.flags & MOUSEEVENTF_WHEEL) n++; }
        else if (keyboard) { if (e.type == INPUT_KEYBOARD && !(e.flags & KEYEVENTF_KEYUP)) n++; }
        else if (e.flags & MOUSEEVENTF_LEFTDOWN) n++;
    }
    return n;
}
static bool EndsUp() {
    int bal = 0;
    for (auto& e : g_log) {
        if (e.type == INPUT_KEYBOARD) bal += (e.flags & KEYEVENTF_KEYUP) ? -1 : 1;
        else if (e.flags & MOUSEEVENTF_LEFTDOWN) bal++; else if (e.flags & MOUSEEVENTF_LEFTUP) bal--;
    }
    return bal == 0;
}
static void Jitter(const char* name, double expectedMs) {
    std::vector<double> iv; long long prev = -1;
    for (auto& e : g_log) {
        bool down = e.type == INPUT_KEYBOARD ? !(e.flags & KEYEVENTF_KEYUP) : (e.flags & (MOUSEEVENTF_LEFTDOWN | MOUSEEVENTF_WHEEL)) != 0;
        if (!down) continue;
        if (prev >= 0) iv.push_back((e.t - prev) * 1000.0 / g_qpf);
        prev = e.t;
    }
    double sum = 0, mx = 0; for (double v : iv) { sum += v; if (fabs(v - expectedMs) > mx) mx = fabs(v - expectedMs); }
    printf("   %s: intervalle moyen %.3f ms (attendu %.3f) | écart max %.3f ms\n", name, iv.empty() ? 0 : sum / iv.size(), expectedMs, mx);
}

int main() {
    LARGE_INTEGER f; QueryPerformanceFrequency(&f); g_qpf = f.QuadPart;
    g_qEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::thread eng(EngineThread);
    int fails = 0;
    auto check = [&](const char* what, bool ok) { printf("%s %s\n", ok ? "[OK]  " : "[FAIL]", what); if (!ok) fails++; };

    // 1) Maintenir, clic gauche 150/s pendant 2 s
    { MacroCfg m; m.trigger = { BK_KEY, 'E' }; m.output = { BK_MOUSE, MSB_LEFT }; m.rate = 150; m.blockTrigger = true; SetCfg(m); g_log.clear();
      bool blocked = HandleInput(m.trigger, EV_DOWN);
      HandleInput(m.trigger, EV_DOWN); HandleInput(m.trigger, EV_DOWN); // auto-répétition clavier
      Sleep(2000); HandleInput(m.trigger, EV_UP); Sleep(100);
      int n = Downs(false, false); printf("   clics : %d (attendu ~300)\n", n);
      check("Maintenir 150/s pendant 2 s", n >= 290 && n <= 305); check("touche déclencheur bloquée", blocked);
      check("relâché proprement (aucun bouton coincé)", EndsUp()); Jitter("150/s", 1000.0 / 150); }

    // 2) Basculer, touche Z à 1000/s, limitée à 500 ms
    { MacroCfg m; m.trigger = { BK_MOUSE, MSB_X1 }; m.output = { BK_KEY, 'Z' }; m.mode = MODE_TOGGLE; m.rate = 1000; m.limitDuration = true; m.durationMs = 500; SetCfg(m); g_log.clear();
      HandleInput(m.trigger, EV_DOWN); HandleInput(m.trigger, EV_UP); Sleep(900);
      int n = Downs(true, false); printf("   appuis : %d (attendu ~500)\n", n);
      check("Basculer 1000/s limité à 500 ms", n >= 480 && n <= 502); check("touche relâchée à la fin", EndsUp()); Jitter("1000/s", 1.0); }

    // 3) Basculer : 2e appui arrête
    { MacroCfg m; m.trigger = { BK_KEY, 'F' }; m.output = { BK_KEY, VK_SPACE }; m.mode = MODE_TOGGLE; m.rate = 100; SetCfg(m); g_log.clear();
      HandleInput(m.trigger, EV_DOWN); HandleInput(m.trigger, EV_UP); Sleep(1000);
      HandleInput(m.trigger, EV_DOWN); HandleInput(m.trigger, EV_UP); Sleep(300);
      int n = Downs(true, false); printf("   appuis : %d (attendu ~100)\n", n);
      check("Basculer ON puis OFF après 1 s à 100/s", n >= 95 && n <= 103); check("Espace relâché", EndsUp()); }

    // 4) Rafale limitée à 10 répétitions
    { MacroCfg m; m.trigger = { BK_KEY, 'R' }; m.output = { BK_MOUSE, MSB_LEFT }; m.mode = MODE_BURST; m.rate = 50; m.limitCount = true; m.maxCount = 10; SetCfg(m); g_log.clear();
      HandleInput(m.trigger, EV_DOWN); HandleInput(m.trigger, EV_UP); Sleep(800);
      check("Rafale = exactement 10 clics", Downs(false, false) == 10); check("bouton relâché", EndsUp()); }

    // 5) Molette vers le bas 200/s pendant 1 s (déclenchée par un cran de molette)
    { MacroCfg m; m.trigger = { BK_WHEEL, WD_UP }; m.output = { BK_WHEEL, WD_DOWN }; m.mode = MODE_BURST; m.rate = 200; m.limitDuration = true; m.durationMs = 1000; SetCfg(m); g_log.clear();
      HandleInput(m.trigger, EV_TICK); Sleep(1300);
      int n = Downs(false, true); printf("   crans : %d (attendu ~200)\n", n);
      bool allDown = true; for (auto& e : g_log) if ((int)e.data != -WHEEL_DELTA) allDown = false;
      check("Molette 200/s pendant 1 s", n >= 195 && n <= 202); check("sens = vers le bas", allDown); Jitter("molette 200/s", 5.0); }

    // 6) Touche On/Off globale + STOP
    { MacroCfg m; m.trigger = { BK_KEY, 'E' }; m.output = { BK_MOUSE, MSB_LEFT }; m.mode = MODE_TOGGLE; m.rate = 100;
      auto c = std::make_shared<Config>(); c->macros.push_back(m); c->masterKey = { BK_KEY, VK_F8 };
      { std::lock_guard<std::mutex> l(g_cfgMx); g_cfg = c; } g_log.clear();
      HandleInput(m.trigger, EV_DOWN); HandleInput(m.trigger, EV_UP); Sleep(200);
      HandleInput({ BK_KEY, VK_F8 }, EV_DOWN); HandleInput({ BK_KEY, VK_F8 }, EV_UP); Sleep(100);
      size_t afterOff = g_log.size(); Sleep(300);
      check("F8 coupe tout et rien ne repart", g_log.size() == afterOff && EndsUp() && !g_masterOn);
      bool blockedWhenOff = HandleInput(m.trigger, EV_DOWN); HandleInput(m.trigger, EV_UP);
      check("macros off : la touche n'est plus bloquée", !blockedWhenOff);
      HandleInput({ BK_KEY, VK_F8 }, EV_DOWN); HandleInput({ BK_KEY, VK_F8 }, EV_UP);
      check("F8 réactive", g_masterOn.load()); }

    // 8) Méthodes d'envoi : standard (VK + scancode capturé) et scancode seul
    { MacroCfg m; m.trigger = { BK_KEY, 'A', 0x10 }; m.output = { BK_KEY, 'A', 0x10 }; m.mode = MODE_BURST; m.rate = 100; m.limitCount = true; m.maxCount = 3; SetCfg(m);
      g_sendMode = 0; g_log.clear(); bool passed = !HandleInput(m.trigger, EV_DOWN, 0x10); HandleInput(m.trigger, EV_UP, 0x10); Sleep(150);
      bool std_ok = !g_log.empty(); for (auto& e : g_log) if (e.vk != 'A' || e.data != 0x10 || (e.flags & KEYEVENTF_SCANCODE)) std_ok = false;
      check("standard : code touche A + scancode physique 0x10 (A en AZERTY)", std_ok && Downs(true, false) == 3);
      check("touche déclencheur non bloquée par défaut (le jeu la reçoit)", passed);
      g_sendMode = 1; g_log.clear(); HandleInput(m.trigger, EV_DOWN, 0x10); HandleInput(m.trigger, EV_UP, 0x10); Sleep(150);
      bool sc_ok = !g_log.empty(); for (auto& e : g_log) if (!(e.flags & KEYEVENTF_SCANCODE) || e.data != 0x10) sc_ok = false;
      check("scancode seul : scancode 0x10", sc_ok && Downs(true, false) == 3); g_sendMode = 0; }

    // 9) Filtre par programme
    { MacroCfg m; m.trigger = { BK_KEY, 'A', 0x10 }; m.output = { BK_MOUSE, MSB_LEFT }; m.mode = MODE_TOGGLE; m.rate = 100; m.blockTrigger = true;
      strcpy(m.apps, "fortniteclient-win64-shipping.exe;spotify.exe"); SetCfg(m);
      g_fakeFg = "code.exe"; g_log.clear();
      bool blk = HandleInput(m.trigger, EV_DOWN, 0x10); HandleInput(m.trigger, EV_UP, 0x10); Sleep(200);
      check("dans Code (pas choisi) : macro ignorée et touche laissée normale", g_log.empty() && !blk);
      g_fakeFg = "spotify.exe"; g_log.clear();
      blk = HandleInput(m.trigger, EV_DOWN, 0x10); HandleInput(m.trigger, EV_UP, 0x10); Sleep(300);
      size_t n1 = g_log.size();
      check("dans Spotify (choisi) : la macro tourne", n1 > 20 && blk);
      g_fakeFg = "chrome.exe"; CurrentFgExe(); /* = signal Windows « fenêtre au premier plan changée » */ Sleep(150);
      size_t n2 = g_log.size(); Sleep(200);
      check("changement de fenêtre : la macro s'arrête toute seule", g_log.size() == n2 && EndsUp());
      PushCmd(-1, CMD_STOPALL); Sleep(50); MacroCfg any = m; any.apps[0] = 0; SetCfg(any); g_fakeFg = "notepad.exe"; g_log.clear();
      HandleInput(any.trigger, EV_DOWN, 0x10); HandleInput(any.trigger, EV_UP, 0x10); Sleep(150);
      HandleInput(any.trigger, EV_DOWN, 0x10); HandleInput(any.trigger, EV_UP, 0x10); Sleep(100);
      check("aucun programme choisi : marche partout", !g_log.empty() && EndsUp());
      g_fakeFg = nullptr; }

    // 10) Séquence : A, B, C, A, B, C (une étape par répétition)
    { MacroCfg m; m.trigger = { BK_KEY, 'Q' }; m.output = { BK_KEY, 'A' }; m.seq[0] = { BK_KEY, 'B' }; m.seq[1] = { BK_KEY, 'C' }; m.seqLen = 2;
      m.mode = MODE_BURST; m.rate = 100; m.limitCount = true; m.maxCount = 6; SetCfg(m); g_log.clear();
      HandleInput(m.trigger, EV_DOWN); HandleInput(m.trigger, EV_UP); Sleep(300);
      std::string order; for (auto& e : g_log) if (e.type == INPUT_KEYBOARD && !(e.flags & KEYEVENTF_KEYUP)) order += (char)e.vk;
      printf("   séquence envoyée : %s\n", order.c_str());
      check("séquence A, B, C jouée dans l'ordre (ABCABC)", order == "ABCABC");
      check("séquence : chaque touche relâchée", EndsUp()); }

    // 11) Séquence avec un cran de molette : clic, molette, clic, molette
    { MacroCfg m; m.trigger = { BK_KEY, 'W' }; m.output = { BK_MOUSE, MSB_LEFT }; m.seq[0] = { BK_WHEEL, WD_DOWN }; m.seqLen = 1;
      m.mode = MODE_BURST; m.rate = 100; m.limitCount = true; m.maxCount = 4; SetCfg(m); g_log.clear();
      HandleInput(m.trigger, EV_DOWN); HandleInput(m.trigger, EV_UP); Sleep(200);
      std::string order; for (auto& e : g_log) { if (e.flags & MOUSEEVENTF_LEFTDOWN) order += 'C'; if (e.flags & MOUSEEVENTF_WHEEL) order += 'M'; }
      check("séquence clic + molette (CMCM), bouton relâché", order == "CMCM" && EndsUp()); }

    // 12) Minuteur calibré au démarrage du moteur
    if (g_wakeMarginUs.load() > 0) {
        printf("   marge de réveil mesurée : %d µs\n", g_wakeMarginUs.load());
        check("calibrage du minuteur : marge entre 0,2 et 0,6 ms", g_wakeMarginUs.load() >= 200 && g_wakeMarginUs.load() <= 600);
    } else printf("   (minuteur haute résolution absent : pas de calibrage)\n");

    // 13) Export / import des macros + longue liste de programmes + séquence (sauvegarde)
    { Config c; MacroCfg m; strcpy(m.name, "Édition rapide"); m.trigger = { BK_MOUSE, MSB_X1 }; m.output = { BK_KEY, 'G', 0x22 };
      m.seq[0] = { BK_MOUSE, MSB_LEFT }; m.seq[1] = { BK_KEY, 'G', 0x22 }; m.seqLen = 2;
      std::string apps; for (int k = 0; k < 60; k++) apps += (k ? ";" : "") + std::string("programme") + std::to_string(k) + ".exe";
      strncpy(m.apps, apps.c_str(), sizeof m.apps - 1);
      c.macros.push_back(m); c.macros.push_back(m); strcpy(c.macros[1].name, "Deuxième");
      wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp); std::wstring path = std::wstring(tmp) + L"camra_export_test.cfmacros";
      check("export : fichier écrit", SaveConfigTo(c, path));
      Config r; bool loaded = LoadConfigFrom(r, path);
      printf("   liste de programmes : %zu caractères\n", strlen(m.apps));
      check("export puis rechargement identiques (séquence + longue liste de programmes, > 512 caractères)",
            loaded && r == c && strlen(r.macros[0].apps) > 600);
      Config dst; dst.macros.push_back(MacroCfg{});
      int n = ImportMacros(dst, path);
      check("import : 2 macros ajoutées après celle déjà là", n == 2 && dst.macros.size() == 3 && dst.macros[1] == c.macros[0] && dst.macros[2] == c.macros[1]);
      Config full; for (int k = 0; k < MAX_MACROS - 1; k++) full.macros.push_back(MacroCfg{});
      check("import : jamais plus de 64 macros", ImportMacros(full, path) == 1 && (int)full.macros.size() == MAX_MACROS);
      check("import : fichier introuvable refusé", ImportMacros(dst, path + L".absent") == -1);
      DeleteFileW(path.c_str()); }

    // 7) Sauvegarde / rechargement
    { Config c; c.masterOn = false; c.sendMode = 1; c.closeToTray = false; c.trayHintShown = true; MacroCfg m; strcpy(m.name, "Test éàù"); m.trigger = { BK_MOUSE, MSB_X2 }; m.output = { BK_WHEEL, WD_LEFT }; m.rate = 333.5f; m.mode = MODE_BURST; m.limitCount = true; m.maxCount = 42; m.output = { BK_KEY, 'A', 0x10 }; strcpy(m.apps, "fortniteclient-win64-shipping.exe;code.exe"); c.macros.push_back(m); c.masterKey = { BK_KEY, VK_F9, 0x43 };
      SaveConfig(c); Config r; LoadConfig(r);
      check("sauvegarde puis rechargement identiques (réglages + On/Off)", r == c && !r.masterOn && r.sendMode == 1 && r.macros[0].output.scan == 0x10 && r.masterKey.scan == 0x43 && !strcmp(r.macros[0].apps, "fortniteclient-win64-shipping.exe;code.exe")); }

    g_quit = true; SetEvent(g_qEvent); eng.join();
    printf("\n%s (%d échec(s))\n", fails ? "ÉCHEC" : "TOUT EST OK", fails);
    return fails;
}
