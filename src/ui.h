// Camra Software - Interface (Dear ImGui).
// Fragment de main.cpp : inclus par main.cpp (dans cet ordre), jamais compilé seul.
#pragma once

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
    bool update = camra::Updates().Available();   // nouvelle version publiée dans les Releases
    ImGui::BeginChild("##listInner", ImVec2(0, -(btnH * (update ? 3 : 2) + (update ? 42 : 34) * S_)), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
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
    if (update) {
        std::string label = "Version " + camra::Updates().Latest() + " disponible";
        if (mac::Pill(label.c_str(), ImVec4(0.188f, 0.820f, 0.345f, 1.0f), ImVec2(bw, btnH))) camra::Updates().OpenPage();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ouvrir la page de téléchargement (tu as la %s)", camra::Updates().Current().c_str());
        ImGui::Dummy(ImVec2(0, 2 * S_));
    }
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
