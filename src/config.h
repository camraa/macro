// Camra Software - Sauvegarde des macros (macros.ini), export / import.
// Fragment de main.cpp : inclus par main.cpp (dans cet ordre), jamais compilé seul.
#pragma once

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
