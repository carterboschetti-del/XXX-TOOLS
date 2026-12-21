// Games (Roblox, Valorant, Fortnite): install detection, FPS caps, GPU choice.
// Plus the app list for "apps to close" and the Auto Boost engine.
#include "winutil.h"
#include "backup.h"
#include "internal.h"
#include "../core/games.h"
#include "../core/system.h"
#include "../core/tweaks.h"
#include "../core/network.h"
#include "../core/settings.h"
#include <shellapi.h>
#include <thread>
#include <algorithm>
#include <map>
#include <set>

namespace sp {

using namespace win;

// ================================================================== tiny JSON reader
namespace {
struct JVal {
    enum T { Null, Bool, Num, Str, Arr, Obj } t = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<JVal> a;
    std::vector<std::pair<std::string, JVal>> o;
    const JVal* Get(const std::string& k) const {
        for (auto& kv : o) if (kv.first == k) return &kv.second;
        return nullptr;
    }
    std::string GetStr(const std::string& k) const {
        const JVal* v = Get(k);
        return v && v->t == Str ? v->s : std::string();
    }
};

struct JParser {
    const char* p;
    const char* e;
    void Ws() { while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++; }
    bool ParseString(std::string& out) {
        if (p >= e || *p != '"') return false;
        p++;
        while (p < e && *p != '"') {
            if (*p == '\\' && p + 1 < e) {
                p++;
                switch (*p) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'u': {
                    if (p + 4 >= e) return false;
                    unsigned cp = (unsigned)strtoul(std::string(p + 1, 4).c_str(), nullptr, 16);
                    p += 4;
                    if (cp < 0x80) out += (char)cp;
                    else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
                    else { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
                    break;
                }
                default: out += *p; break;
                }
                p++;
            } else out += *p++;
        }
        if (p >= e) return false;
        p++;
        return true;
    }
    bool Parse(JVal& v, int depth = 0) {
        if (depth > 64) return false;
        Ws();
        if (p >= e) return false;
        if (*p == '{') {
            v.t = JVal::Obj;
            p++;
            Ws();
            if (p < e && *p == '}') { p++; return true; }
            for (;;) {
                Ws();
                std::string k;
                if (!ParseString(k)) return false;
                Ws();
                if (p >= e || *p != ':') return false;
                p++;
                JVal child;
                if (!Parse(child, depth + 1)) return false;
                v.o.push_back({k, child});
                Ws();
                if (p < e && *p == ',') { p++; continue; }
                if (p < e && *p == '}') { p++; return true; }
                return false;
            }
        }
        if (*p == '[') {
            v.t = JVal::Arr;
            p++;
            Ws();
            if (p < e && *p == ']') { p++; return true; }
            for (;;) {
                JVal child;
                if (!Parse(child, depth + 1)) return false;
                v.a.push_back(child);
                Ws();
                if (p < e && *p == ',') { p++; continue; }
                if (p < e && *p == ']') { p++; return true; }
                return false;
            }
        }
        if (*p == '"') { v.t = JVal::Str; return ParseString(v.s); }
        if (!strncmp(p, "true", 4)) { v.t = JVal::Bool; v.b = true; p += 4; return true; }
        if (!strncmp(p, "false", 5)) { v.t = JVal::Bool; p += 5; return true; }
        if (!strncmp(p, "null", 4)) { p += 4; return true; }
        char* end = nullptr;
        v.t = JVal::Num;
        v.n = strtod(p, &end);
        if (end == p) return false;
        p = end;
        return true;
    }
};

bool ParseJson(const std::string& text, JVal& out) {
    size_t start = 0;
    if (text.size() >= 3 && (unsigned char)text[0] == 0xEF) start = 3;   // UTF-8 BOM
    JParser jp{text.data() + start, text.data() + text.size()};
    return jp.Parse(out);
}
} // namespace

// ================================================================== games
namespace {

std::mutex g_gm;
std::vector<GameInfo> g_games;
std::atomic<bool> g_gamesScanning{false};

const wchar_t* kGpuPrefs = L"Software\\Microsoft\\DirectX\\UserGpuPreferences";

std::wstring RobloxSettingsPath() { return JoinPath(LocalAppData(), L"Roblox\\GlobalBasicSettings_13.xml"); }
std::wstring FortniteSettingsPath() {
    return JoinPath(LocalAppData(), L"FortniteGame\\Saved\\Config\\WindowsClient\\GameUserSettings.ini");
}

std::vector<std::wstring> FindRobloxExes() {
    std::vector<std::wstring> out;
    std::vector<std::wstring> roots = {
        JoinPath(LocalAppData(), L"Roblox\\Versions"),
        JoinPath(EnvVar(L"ProgramFiles(x86)"), L"Roblox\\Versions"),
        JoinPath(EnvVar(L"ProgramFiles"), L"Roblox\\Versions"),
        JoinPath(LocalAppData(), L"Bloxstrap\\Versions"),
        JoinPath(LocalAppData(), L"Fishstrap\\Versions"),
        JoinPath(LocalAppData(), L"Voidstrap\\Versions"),
    };
    for (auto& r : roots) {
        if (!DirExistsW(r)) continue;
        for (auto& d : ListSubdirs(r)) {
            std::wstring exe = JoinPath(JoinPath(r, d), L"RobloxPlayerBeta.exe");
            if (FileExistsW(exe)) out.push_back(exe);
        }
    }
    return out;
}

std::wstring FindFortniteExe() {
    std::string text;
    if (!ReadFileBytes(JoinPath(ProgramData(), L"Epic\\UnrealEngineLauncher\\LauncherInstalled.dat"), text)) return L"";
    JVal root;
    if (!ParseJson(text, root)) return L"";
    const JVal* list = root.Get("InstallationList");
    if (!list || list->t != JVal::Arr) return L"";
    for (auto& item : list->a) {
        if (item.GetStr("AppName") == "Fortnite" || item.GetStr("ArtifactId") == "Fortnite") {
            std::wstring loc = W(item.GetStr("InstallLocation"));
            for (auto& c : loc) if (c == L'/') c = L'\\';
            std::wstring exe = JoinPath(loc, L"FortniteGame\\Binaries\\Win64\\FortniteClient-Win64-Shipping.exe");
            if (FileExistsW(exe)) return exe;
        }
    }
    return L"";
}

std::wstring FindValorantExe() {
    std::string text;
    std::wstring yaml = JoinPath(ProgramData(), L"Riot Games\\Metadata\\valorant.live\\valorant.live.product_settings.yaml");
    if (ReadFileBytes(yaml, text)) {
        for (auto& line : Split(text, '\n')) {
            std::string l = Trim(line);
            if (l.rfind("product_install_full_path:", 0) != 0) continue;
            std::string v = Trim(l.substr(strlen("product_install_full_path:")));
            if (v.size() >= 2 && (v.front() == '"' || v.front() == '\'')) v = v.substr(1, v.size() - 2);
            std::wstring dir = W(v);
            for (auto& c : dir) if (c == L'/') c = L'\\';
            std::wstring exe = JoinPath(dir, L"ShooterGame\\Binaries\\Win64\\VALORANT-Win64-Shipping.exe");
            if (FileExistsW(exe)) return exe;
        }
    }
    std::wstring def = L"C:\\Riot Games\\VALORANT\\live\\ShooterGame\\Binaries\\Win64\\VALORANT-Win64-Shipping.exe";
    return FileExistsW(def) ? def : L"";
}

bool GpuPrefIsHigh(const std::wstring& exe) {
    std::wstring v;
    if (!RegGetString(HKEY_CURRENT_USER, kGpuPrefs, exe, v)) return false;
    return LowerW(v).find(L"gpupreference=2") != std::wstring::npos;
}

int ReadRobloxCap() {
    std::string xml;
    if (!ReadFileBytes(RobloxSettingsPath(), xml)) return -2;
    size_t p = xml.find("name=\"FramerateCap\"");
    if (p == std::string::npos) return -2;
    size_t gt = xml.find('>', p);
    if (gt == std::string::npos) return -2;
    return atoi(xml.c_str() + gt + 1);
}

int ReadFortniteCap() {
    std::string ini;
    if (!ReadFileBytes(FortniteSettingsPath(), ini)) return -2;
    for (auto& line : Split(ini, '\n')) {
        std::string l = Trim(line);
        if (IStartsWith(l, "FrameRateLimit=")) return (int)(atof(l.c_str() + 15) + 0.5);
    }
    return -2;
}

bool IsRunning(const std::vector<ProcEntry>& procs, GameKind k) {
    for (auto& p : procs) {
        if (k == GameKind::Roblox && p.exe == L"robloxplayerbeta.exe") return true;
        if (k == GameKind::Valorant && p.exe == L"valorant-win64-shipping.exe") return true;
        if (k == GameKind::Fortnite && p.exe.rfind(L"fortniteclient-win64-shipping", 0) == 0) return true;
    }
    return false;
}

std::vector<GameInfo> ScanGamesSync() {
    auto procs = ListProcesses();
    std::vector<GameInfo> out;
    {
        GameInfo g;
        g.kind = GameKind::Roblox;
        g.name = "Roblox";
        for (auto& e : FindRobloxExes()) g.exePaths.push_back(U(e));
        g.configPath = U(RobloxSettingsPath());
        g.installed = !g.exePaths.empty() || FileExistsW(RobloxSettingsPath());
        g.fpsCap = ReadRobloxCap();
        g.running = IsRunning(procs, g.kind);
        g.gpuHighPerf = !g.exePaths.empty();
        for (auto& e : g.exePaths) if (!GpuPrefIsHigh(W(e))) g.gpuHighPerf = false;
        if (g.installed && g.fpsCap == -2) g.note = "Open Roblox once so it creates its settings file.";
        if (g.installed && g.exePaths.empty()) g.note = "Microsoft Store version: set the FPS cap in Roblox's own settings.";
        out.push_back(g);
    }
    {
        GameInfo g;
        g.kind = GameKind::Valorant;
        g.name = "Valorant";
        std::wstring exe = FindValorantExe();
        if (!exe.empty()) g.exePaths.push_back(U(exe));
        g.installed = !exe.empty();
        g.running = IsRunning(procs, g.kind);
        g.gpuHighPerf = !exe.empty() && GpuPrefIsHigh(exe);
        g.note = "Valorant saves video settings to your Riot account, so set its FPS limit inside the game.";
        out.push_back(g);
    }
    {
        GameInfo g;
        g.kind = GameKind::Fortnite;
        g.name = "Fortnite";
        std::wstring exe = FindFortniteExe();
        if (!exe.empty()) g.exePaths.push_back(U(exe));
        std::wstring cfg = FortniteSettingsPath();
        g.configPath = U(cfg);
        g.installed = !exe.empty() || FileExistsW(cfg);
        g.fpsCap = ReadFortniteCap();
        g.running = IsRunning(procs, g.kind);
        g.gpuHighPerf = !exe.empty() && GpuPrefIsHigh(exe);
        DWORD a = GetFileAttributesW(cfg.c_str());
        g.configReadOnly = a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY);
        if (g.installed && g.fpsCap == -2) g.note = "Open Fortnite once so it creates its settings file.";
        out.push_back(g);
    }
    return out;
}

void ScanGamesIntoCache() {
    auto g = ScanGamesSync();
    std::lock_guard<std::mutex> lk(g_gm);
    g_games = g;
}

bool AnyRunning(GameKind k) {
    return IsRunning(ListProcesses(), k);
}

} // namespace

void RefreshGames() {
    bool expected = false;
    if (!g_gamesScanning.compare_exchange_strong(expected, true)) return;
    std::thread([] {
        ScanGamesIntoCache();
        g_gamesScanning = false;
        RequestRedraw();
    }).detach();
}
bool GamesScanning() { return g_gamesScanning.load(); }
std::vector<GameInfo> GetGames() { std::lock_guard<std::mutex> lk(g_gm); return g_games; }

bool MultiGpuSystem() {
    SysInfo si = GetSysInfo();
    int real = 0;
    for (auto& g : si.gpus) if (!g.basicDisplayDriver && g.vendorId != 0x1414) real++;
    return real >= 2;
}

// Edits only the FPS value in Roblox's settings file. value == nullptr removes the line XXX-TOOLS added.
static bool EditRobloxCap(const std::string* value, std::string& err) {
    std::wstring path = RobloxSettingsPath();
    std::string xml;
    if (!ReadFileBytes(path, xml)) { err = "Roblox's settings file wasn't found. Open Roblox once, close it, then try again."; return false; }
    size_t p = xml.find("name=\"FramerateCap\"");
    if (p == std::string::npos && !value) return true;   // nothing to remove
    if (p != std::string::npos) {
        size_t gt = xml.find('>', p), lt = gt == std::string::npos ? gt : xml.find('<', gt);
        if (gt == std::string::npos || lt == std::string::npos) { err = "Roblox's settings file looks unusual, so it was left alone."; return false; }
        if (value) {
            xml.replace(gt + 1, lt - gt - 1, *value);
        } else {
            size_t open = xml.rfind('<', p), close = xml.find('>', lt);
            if (open == std::string::npos || close == std::string::npos) { err = "Roblox's settings file looks unusual, so it was left alone."; return false; }
            size_t from = open;
            while (from > 0 && (xml[from - 1] == ' ' || xml[from - 1] == '\t' || xml[from - 1] == '\r' || xml[from - 1] == '\n')) from--;
            xml.erase(from, close + 1 - from);
        }
    } else if (value) {
        size_t props = xml.find("<Properties>");
        if (props == std::string::npos) { err = "Roblox's settings file looks unusual, so it was left alone."; return false; }
        xml.insert(props + 12, "\n\t\t\t<int name=\"FramerateCap\">" + *value + "</int>");
    }
    DWORD attrs = GetFileAttributesW(path.c_str());
    bool readOnly = attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY);
    if (readOnly) SetFileAttributesW(path.c_str(), attrs & ~FILE_ATTRIBUTE_READONLY);
    bool ok = WriteFileBytes(path, xml);
    if (readOnly) {
        DWORD now = GetFileAttributesW(path.c_str());
        if (now != INVALID_FILE_ATTRIBUTES) SetFileAttributesW(path.c_str(), now | FILE_ATTRIBUTE_READONLY);
    }
    if (!ok) { err = "Couldn't save Roblox's settings file."; return false; }
    return true;
}

// Edits only the FrameRateLimit line in Fortnite's settings file (value == nullptr removes the line
// XXX-TOOLS added). If the player made the file read-only on purpose, it's made read-only again after.
static bool EditFortniteCap(const std::string* value, std::string& err) {
    std::wstring path = FortniteSettingsPath();
    std::string ini;
    if (!ReadFileBytes(path, ini)) { err = "Fortnite's settings file wasn't found. Open Fortnite once, close it, then try again."; return false; }
    bool crlf = ini.find("\r\n") != std::string::npos;
    std::vector<std::string> lines = Split(ini, '\n');
    bool done = false;
    for (size_t i = 0; i < lines.size(); i++) {
        if (IStartsWith(Trim(lines[i]), "FrameRateLimit=")) {
            if (value) lines[i] = "FrameRateLimit=" + *value + (crlf ? "\r" : "");
            else lines.erase(lines.begin() + (long)i);
            done = true;
            break;
        }
    }
    if (!done && !value) return true;   // nothing to remove
    if (!done && value) {
        for (size_t i = 0; i < lines.size(); i++) {
            if (Trim(lines[i]) == "[/Script/FortniteGame.FortGameUserSettings]") {
                lines.insert(lines.begin() + (long)i + 1, "FrameRateLimit=" + *value + (crlf ? "\r" : ""));
                done = true;
                break;
            }
        }
        if (!done) { err = "Fortnite's settings file looks unusual, so it was left alone."; return false; }
    }
    DWORD attrs = GetFileAttributesW(path.c_str());
    bool readOnly = attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY);
    if (readOnly) SetFileAttributesW(path.c_str(), attrs & ~FILE_ATTRIBUTE_READONLY);
    bool ok = WriteFileBytes(path, Join(lines, "\n"));
    if (readOnly) {
        DWORD now = GetFileAttributesW(path.c_str());
        if (now != INVALID_FILE_ATTRIBUTES) SetFileAttributesW(path.c_str(), now | FILE_ATTRIBUTE_READONLY);
    }
    if (!ok) { err = "Couldn't save Fortnite's settings file."; return false; }
    return true;
}

static std::string CurrentRobloxCapText() {
    std::string xml;
    if (!ReadFileBytes(RobloxSettingsPath(), xml)) return "";
    size_t p = xml.find("name=\"FramerateCap\"");
    if (p == std::string::npos) return "missing";
    size_t gt = xml.find('>', p), lt = gt == std::string::npos ? gt : xml.find('<', gt);
    if (gt == std::string::npos || lt == std::string::npos) return "";
    return xml.substr(gt + 1, lt - gt - 1);
}

static std::string CurrentFortniteCapText() {
    std::string ini;
    if (!ReadFileBytes(FortniteSettingsPath(), ini)) return "";
    for (auto& l : Split(ini, '\n')) {
        std::string t = Trim(l);
        if (IStartsWith(t, "FrameRateLimit=")) return t.substr(15);
    }
    return "missing";
}

bool SetGameFpsCap(GameKind kind, int fps, std::string* msg) {
    auto fail = [&](const std::string& m) { if (msg) *msg = m; Log("FPS cap: %s", m.c_str()); return false; };
    std::string err;
    if (kind == GameKind::Roblox) {
        if (AnyRunning(kind)) return fail("Close Roblox first. It overwrites its settings file when it exits.");
        fps = std::max(30, std::min(240, fps));
        std::string before = CurrentRobloxCapText();
        if (before.empty()) return fail("Roblox's settings file wasn't found. Open Roblox once, close it, then try again.");
        backup::SetExtra("fps:roblox", before);            // the original is kept only the first time
        std::string v = std::to_string(fps);
        if (!EditRobloxCap(&v, err)) return fail(err);
        if (msg) *msg = Fmt("Roblox FPS cap set to %d. It applies next time you open Roblox.", fps);
        Log("Roblox FPS cap -> %d", fps);
        ScanGamesIntoCache();
        return true;
    }
    if (kind == GameKind::Fortnite) {
        if (AnyRunning(kind)) return fail("Close Fortnite first. It overwrites its settings file when it exits.");
        std::string before = CurrentFortniteCapText();
        if (before.empty()) return fail("Fortnite's settings file wasn't found. Open Fortnite once, close it, then try again.");
        backup::SetExtra("fps:fortnite", before);
        std::string v = Fmt("%d.000000", std::max(0, fps));
        if (!EditFortniteCap(&v, err)) return fail(err);
        if (msg) *msg = fps == 0 ? std::string("Fortnite FPS cap set to Unlimited.") : Fmt("Fortnite FPS cap set to %d.", fps);
        Log("Fortnite FPS cap -> %d", fps);
        ScanGamesIntoCache();
        return true;
    }
    return fail("Valorant keeps this setting in your Riot account: set it in Settings > Video > General.");
}

bool FixFortniteReadOnly(std::string* msg) {
    std::wstring path = FortniteSettingsPath();
    DWORD a = GetFileAttributesW(path.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) { if (msg) *msg = "Fortnite's settings file wasn't found."; return false; }
    bool ok = SetFileAttributesW(path.c_str(), a & ~FILE_ATTRIBUTE_READONLY) != 0;
    if (msg) *msg = ok ? "Fortnite's settings file can be saved again." : "Couldn't change the file.";
    Log("Fortnite settings file read-only flag removed: %s", ok ? "ok" : "failed");
    ScanGamesIntoCache();
    return ok;
}

// Which games the player wants on the fast GPU. Remembered so a game update (Roblox installs every
// version in a new folder) gets the same setting again on the next boost.
static std::string GpuWantKey(GameKind k) {
    return k == GameKind::Roblox ? "gpuwant:roblox" : k == GameKind::Fortnite ? "gpuwant:fortnite" : "gpuwant:valorant";
}

bool SetGameGpuHigh(GameKind kind, bool on, std::string* msg) {
    auto games = ScanGamesSync();
    int n = 0;
    for (auto& g : games) {
        if (g.kind != kind) continue;
        for (auto& e : g.exePaths) {
            if (on) {
                if (backup::SetString("gpuprefs", HKEY_CURRENT_USER, kGpuPrefs, W(e), L"GpuPreference=2;")) n++;
            } else {
                // Put back what was there before XXX-TOOLS (or clear it if XXX-TOOLS never touched it).
                if (!backup::RestoreValue(HKEY_CURRENT_USER, kGpuPrefs, W(e))) RegDelValue(HKEY_CURRENT_USER, kGpuPrefs, W(e));
                n++;
            }
        }
    }
    if (on) backup::SetExtra(GpuWantKey(kind), "1", false);
    else backup::ClearExtra(GpuWantKey(kind));
    {
        std::lock_guard<std::mutex> lk(g_gm);
        g_games = ScanGamesSync();
    }
    if (msg) *msg = n ? (on ? "This game will use your fastest graphics card (restart the game)." : "Graphics choice handed back to Windows.")
                      : "Game files weren't found.";
    return n > 0;
}

bool SetAllGamesGpuHigh(std::string* msg) {
    int n = 0;
    for (auto& g : ScanGamesSync()) {
        if (g.exePaths.empty()) continue;
        backup::SetExtra(GpuWantKey(g.kind), "1", false);
        for (auto& e : g.exePaths)
            if (!GpuPrefIsHigh(W(e)) && backup::SetString("gpuprefs", HKEY_CURRENT_USER, kGpuPrefs, W(e), L"GpuPreference=2;")) n++;
    }
    ScanGamesIntoCache();
    if (msg) *msg = n ? Fmt("%d game file(s) set to use your fastest graphics card.", n) : "Your games already use the fastest graphics card.";
    Log("GPU preference set for %d game exe(s)", n);
    return true;
}

// Re-applies the fast-GPU setting only to games the player turned it on for (new versions included).
static void EnsureWantedGpuPrefs() {
    int n = 0;
    for (auto& g : ScanGamesSync()) {
        std::string v;
        if (!backup::GetExtra(GpuWantKey(g.kind), v)) continue;
        for (auto& e : g.exePaths)
            if (!GpuPrefIsHigh(W(e)) && backup::SetString("gpuprefs", HKEY_CURRENT_USER, kGpuPrefs, W(e), L"GpuPreference=2;")) n++;
    }
    if (n) Log("GPU preference re-applied to %d updated game file(s)", n);
}

static void RestoreGpuPrefs(std::vector<std::string>& log) {
    backup::RestoreGroup("gpuprefs", &log);
    for (auto& kv : backup::ExtrasWithPrefix("gpuwant:")) backup::ClearExtra(kv.first);
}

void internal::RevertGameChanges(std::vector<std::string>& log) {
    RestoreGpuPrefs(log);
    struct G { GameKind kind; const char* key; const char* name; bool (*edit)(const std::string*, std::string&); };
    const G games[] = {{GameKind::Roblox, "fps:roblox", "Roblox", EditRobloxCap}, {GameKind::Fortnite, "fps:fortnite", "Fortnite", EditFortniteCap}};
    for (auto& g : games) {
        std::string v;
        if (!backup::GetExtra(g.key, v)) continue;
        if (AnyRunning(g.kind)) {   // keep the backup: try again next time
            log.push_back(std::string(g.name) + " is running, so its FPS cap wasn't restored. Close it and click Undo all changes again.");
            continue;
        }
        std::string err;
        bool ok = v == "missing" ? g.edit(nullptr, err) : g.edit(&v, err);
        if (ok) {
            log.push_back(std::string(g.name) + (v == "missing" ? " FPS cap setting removed (back to the game's default)." : " FPS cap restored to " + v + "."));
            backup::ClearExtra(g.key);
        } else {
            log.push_back(std::string(g.name) + " FPS cap: " + err);
        }
    }
    ScanGamesIntoCache();
}

// ================================================================== apps to close
namespace {

std::mutex g_am;
std::vector<AppEntry> g_apps;
std::atomic<bool> g_appsScanning{false};
Job g_closeJob;
std::map<std::wstring, std::wstring> g_friendlyCache;   // path -> description
std::mutex g_friendlyMutex;                              // several threads look names up

bool NeverClose(const std::wstring& exe) {
    static const wchar_t* names[] = {
        L"explorer.exe", L"dwm.exe", L"csrss.exe", L"winlogon.exe", L"services.exe", L"lsass.exe", L"svchost.exe",
        L"smss.exe", L"wininit.exe", L"fontdrvhost.exe", L"sihost.exe", L"ctfmon.exe", L"taskhostw.exe",
        L"runtimebroker.exe", L"searchhost.exe", L"searchapp.exe", L"searchui.exe", L"startmenuexperiencehost.exe",
        L"shellexperiencehost.exe", L"textinputhost.exe", L"applicationframehost.exe", L"securityhealthsystray.exe",
        L"securityhealthservice.exe", L"msmpeng.exe", L"nissrv.exe", L"audiodg.exe", L"conhost.exe", L"dllhost.exe",
        L"spoolsv.exe", L"lockapp.exe", L"smartscreen.exe", L"widgets.exe", L"widgetservice.exe", L"nvcontainer.exe",
        L"nvdisplay.container.exe", L"amdrsserv.exe", L"atieclxx.exe", L"atiesrxx.exe", L"igfxem.exe", L"igfxhk.exe",
        L"rtkauduservice64.exe", L"rtkaudioservice64.exe", L"lghub.exe", L"lghub_agent.exe", L"lghub_system_tray.exe",
        L"icue.exe", L"steelseriesgg.exe", L"steelseriesengine.exe", L"smoothplay.exe", L"xxx.exe", L"xxx-tools.exe", L"system", L"registry",
        L"memory compression", L"secure system", L"taskmgr.exe", L"wmiprvse.exe", L"useroobebroker.exe",
        L"crossdeviceresume.exe", L"systemsettings.exe", L"msedgewebview2.exe", L"gamebar.exe", L"gamebarftserver.exe",
    };
    for (auto* n : names) if (exe == n) return true;
    if (exe.rfind(L"razer", 0) == 0) return true;   // mouse/keyboard settings
    return IsProtectedProcessName(exe);
}

bool SuggestedToClose(const std::wstring& exe) {
    static const wchar_t* names[] = {
        L"chrome.exe", L"msedge.exe", L"firefox.exe", L"opera.exe", L"brave.exe", L"vivaldi.exe", L"spotify.exe",
        L"onedrive.exe", L"teams.exe", L"ms-teams.exe", L"slack.exe", L"skype.exe", L"zoom.exe", L"steam.exe",
        L"steamwebhelper.exe", L"battle.net.exe", L"eadesktop.exe", L"upc.exe", L"galaxyclient.exe", L"itunes.exe",
        L"creative cloud.exe", L"adobe desktop service.exe", L"dropbox.exe", L"googledrivefs.exe", L"wallpaper32.exe",
        L"wallpaper64.exe", L"medal.exe", L"overwolf.exe", L"epicgameslauncher.exe", L"winword.exe", L"excel.exe",
        L"powerpnt.exe", L"outlook.exe", L"whatsapp.exe", L"telegram.exe", L"robloxstudiobeta.exe",
    };
    for (auto* n : names) if (exe == n) return true;
    return false;
}

std::wstring FriendlyName(const std::wstring& exe, const std::wstring& path) {
    if (!path.empty()) {
        bool cached = false;
        std::wstring d;
        {
            std::lock_guard<std::mutex> lk(g_friendlyMutex);
            auto it = g_friendlyCache.find(path);
            if (it != g_friendlyCache.end()) { cached = true; d = it->second; }
        }
        if (!cached) {
            d = VersionField(path, L"FileDescription");
            if (d.empty()) d = VersionField(path, L"ProductName");
            std::lock_guard<std::mutex> lk(g_friendlyMutex);
            g_friendlyCache[path] = d;
        }
        if (!d.empty()) return d;
    }
    std::wstring n = exe;
    if (n.size() > 4 && n.compare(n.size() - 4, 4, L".exe") == 0) n = n.substr(0, n.size() - 4);
    if (!n.empty()) n[0] = (wchar_t)towupper(n[0]);
    return n;
}

struct WinEnumCtx { std::set<DWORD> pids; };

BOOL CALLBACK CollectVisibleWindows(HWND h, LPARAM lp) {
    auto* ctx = (WinEnumCtx*)lp;
    if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    if (GetWindowTextLengthW(h) == 0) return TRUE;
    if (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    ctx->pids.insert(pid);
    return TRUE;
}

std::vector<AppEntry> BuildAppList() {
    Settings cfg = CfgSnapshot();
    std::set<std::string> selected(cfg.closeList.begin(), cfg.closeList.end());
    DWORD mySession = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &mySession);
    std::wstring winDir = LowerW(WindowsDir());
    WinEnumCtx ctx;
    EnumWindows(CollectVisibleWindows, (LPARAM)&ctx);
    bool fortnite = false;
    auto procs = ListProcessesWithMemory();
    for (auto& p : procs) if (p.exe.rfind(L"fortniteclient", 0) == 0) fortnite = true;

    std::map<std::wstring, AppEntry> groups;
    std::map<std::wstring, std::wstring> paths;
    for (auto& p : procs) {
        if (p.session != mySession || p.pid == GetCurrentProcessId()) continue;
        if (NeverClose(p.exe)) continue;
        if (fortnite && p.exe == L"epicgameslauncher.exe") continue;
        auto& g = groups[p.exe];
        g.exe = U(p.exe);
        g.count++;
        g.mem += p.privateBytes;
        g.running = true;
        if (ctx.pids.count(p.pid)) g.hasWindow = true;
        if (!paths.count(p.exe)) paths[p.exe] = ProcessPath(p.pid);
    }
    std::vector<AppEntry> out;
    for (auto& kv : groups) {
        AppEntry& a = kv.second;
        std::wstring path = paths[kv.first];
        if (!path.empty() && LowerW(path).rfind(winDir, 0) == 0) continue;   // part of Windows
        bool sel = selected.count(a.exe) > 0;
        if (!sel && !a.hasWindow && a.mem < (40ull << 20)) continue;          // tiny background helpers
        a.path = U(path);
        a.friendly = U(FriendlyName(kv.first, path));
        a.selected = sel;
        a.suggested = SuggestedToClose(kv.first);
        a.heavy = a.mem >= (400ull << 20);
        out.push_back(a);
    }
    // Apps on the user's list that aren't running right now still show up.
    for (auto& s : cfg.closeList) {
        bool found = false;
        for (auto& a : out) if (a.exe == s) found = true;
        if (!found) {
            AppEntry a;
            a.exe = s;
            a.friendly = U(FriendlyName(W(s), L""));
            a.selected = true;
            a.running = false;
            a.suggested = SuggestedToClose(W(s));
            out.push_back(a);
        }
    }
    std::sort(out.begin(), out.end(), [](const AppEntry& a, const AppEntry& b) {
        if (a.running != b.running) return a.running;
        return a.mem > b.mem;
    });
    return out;
}

// Closes the given apps. Returns the paths of apps that were closed (for re-opening later).
std::vector<std::wstring> CloseApps(const std::vector<std::string>& list, bool force, std::vector<std::string>& log) {
    std::vector<std::wstring> closedPaths;
    DWORD mySession = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &mySession);
    bool fortnite = AnyRunning(GameKind::Fortnite);
    auto procs = ListProcesses();
    for (auto& name : list) {
        std::wstring exe = LowerW(W(name));
        if (NeverClose(exe) || (fortnite && exe == L"epicgameslauncher.exe")) continue;
        std::vector<DWORD> pids;
        for (auto& p : procs)
            if (p.exe == exe && p.session == mySession && p.pid != GetCurrentProcessId()) pids.push_back(p.pid);
        if (pids.empty()) continue;
        std::wstring path = ProcessPath(pids[0]);
        std::string label = U(FriendlyName(exe, path));

        // 1) polite close
        if (exe == L"steam.exe" && !path.empty()) {
            ShellExecuteW(nullptr, L"open", path.c_str(), L"-shutdown", nullptr, SW_HIDE);
        } else if (exe == L"onedrive.exe" && !path.empty()) {
            ShellExecuteW(nullptr, L"open", path.c_str(), L"/shutdown", nullptr, SW_HIDE);
        } else {
            struct Ctx { std::set<DWORD> pids; } c;
            c.pids.insert(pids.begin(), pids.end());
            EnumWindows([](HWND h, LPARAM lp) -> BOOL {
                auto* cc = (Ctx*)lp;
                DWORD pid = 0;
                GetWindowThreadProcessId(h, &pid);
                if (cc->pids.count(pid) && IsWindowVisible(h) && !GetWindow(h, GW_OWNER)) PostMessageW(h, WM_CLOSE, 0, 0);
                return TRUE;
            }, (LPARAM)&c);
        }
        // 2) wait up to 5 s
        std::vector<HANDLE> hs;
        for (DWORD pid : pids) {
            HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (!h) h = OpenProcess(SYNCHRONIZE, FALSE, pid);
            if (h) hs.push_back(h);
        }
        ULONGLONG start = GetTickCount64();
        auto allExited = [&]() {
            for (HANDLE h : hs) if (WaitForSingleObject(h, 0) == WAIT_TIMEOUT) return false;
            return true;
        };
        while (!allExited() && GetTickCount64() - start < 5000) Sleep(100);
        bool exited = allExited();
        // 3) force close if allowed - but never apps that are probably asking "Save changes?"
        static const wchar_t* kAsksToSave[] = {L"winword.exe", L"excel.exe", L"powerpnt.exe", L"outlook.exe", L"onenote.exe",
                                               L"notepad.exe", L"wordpad.exe", L"mspaint.exe", L"acrobat.exe", L"photoshop.exe"};
        bool mightLoseWork = false;
        for (auto* n : kAsksToSave) if (exe == n) mightLoseWork = true;
        if (!exited && force && mightLoseWork) {
            log.push_back(label + " is still open (it may be asking you to save), so it was left alone.");
            for (HANDLE h : hs) CloseHandle(h);
            continue;
        }
        if (!exited && force) {
            for (HANDLE h : hs) if (WaitForSingleObject(h, 0) == WAIT_TIMEOUT) TerminateProcess(h, 0);
            Sleep(300);
            exited = allExited();
            if (exited) log.push_back("Force closed " + label);
        } else if (exited) {
            log.push_back("Closed " + label);
        }
        if (!exited) {
            log.push_back(force ? label + " couldn't be closed."
                                : label + " didn't close (it may be running in the system tray). Turn on \"Force close\" to close it anyway.");
        } else if (!path.empty()) {
            closedPaths.push_back(path);
        }
        for (HANDLE h : hs) CloseHandle(h);
    }
    for (auto& l : log) Log("%s", l.c_str());
    return closedPaths;
}

} // namespace

void RefreshApps() {
    bool expected = false;
    if (!g_appsScanning.compare_exchange_strong(expected, true)) return;
    std::thread([] {
        auto list = BuildAppList();
        {
            std::lock_guard<std::mutex> lk(g_am);
            g_apps = list;
        }
        g_appsScanning = false;
        RequestRedraw();
    }).detach();
}

std::vector<AppEntry> GetApps() { std::lock_guard<std::mutex> lk(g_am); return g_apps; }

void SetAppSelected(const std::string& exe, bool sel) {
    {
        std::lock_guard<std::recursive_mutex> lk(CfgMutex());
        auto& l = Cfg().closeList;
        auto it = std::find(l.begin(), l.end(), exe);
        if (sel && it == l.end()) l.push_back(exe);
        if (!sel && it != l.end()) l.erase(it);
    }
    MarkSettingsDirty();
    std::lock_guard<std::mutex> lk(g_am);
    for (auto& a : g_apps) if (a.exe == exe) a.selected = sel;
}

void SelectSuggestedApps() {
    std::vector<AppEntry> apps = GetApps();
    for (auto& a : apps) if (a.suggested && a.running && !a.selected) SetAppSelected(a.exe, true);
}

Job& CloseAppsJob() { return g_closeJob; }

void CloseSelectedAppsAsync() {
    g_closeJob.Start([](Job& job) {
        Settings c = CfgSnapshot();
        job.SetStatus("Closing apps...");
        std::vector<std::string> log;
        CloseApps(c.closeList, c.boostForceClose, log);
        for (auto& l : log) job.AddLine(l);
        job.SetStatus(log.empty() ? "None of the chosen apps were running." : "Done.");
        auto list = BuildAppList();
        std::lock_guard<std::mutex> lk(g_am);
        g_apps = list;
    });
}

// ================================================================== Auto Boost
namespace {

std::mutex g_bm;
BoostStatus g_boost;
std::atomic<bool> g_boostChangedPower{false};
std::atomic<bool> g_boostWifi{false};
std::atomic<bool> g_boostShutdown{false};   // XXX-TOOLS is quitting: no new boosts
std::mutex g_boostOp;                 // one boost start/stop at a time (watcher, buttons, exit)
std::vector<std::wstring> g_closedPaths;
std::atomic<bool> g_watcherStarted{false};
Job g_boostJob;

std::string DetectGame(const std::vector<ProcEntry>& procs, const Settings& cfg) {
    for (auto& p : procs) {
        if (p.exe == L"robloxplayerbeta.exe") return "Roblox";
        if (p.exe == L"valorant-win64-shipping.exe") return "Valorant";
        if (p.exe.rfind(L"fortniteclient-win64-shipping", 0) == 0) return "Fortnite";
        for (auto& c : cfg.customGames)
            if (!c.empty() && p.exe == LowerW(W(c))) {
                std::string n = c;
                if (n.size() > 4 && n.compare(n.size() - 4, 4, ".exe") == 0) n = n.substr(0, n.size() - 4);
                return n;
            }
    }
    return "";
}

void ApplyBoost(const std::string& game, bool manual) {
    std::lock_guard<std::mutex> op(g_boostOp);
    if (g_boostShutdown) return;
    Settings c = CfgSnapshot();
    std::vector<std::string> actions;
    Log("Boost starting for %s", game.c_str());
    {
        std::lock_guard<std::mutex> lk(g_bm);
        g_boost = BoostStatus();
        g_boost.active = true;
        g_boost.manual = manual;
        g_boost.game = game;
        g_boost.since = UnixNow();
    }
    if (c.boostCloseApps && !c.closeList.empty()) {
        std::vector<std::string> log;
        auto closed = CloseApps(c.closeList, c.boostForceClose, log);
        for (auto& l : log) actions.push_back(l);
        std::lock_guard<std::mutex> lk(g_bm);
        g_closedPaths = closed;
    }
    if (c.boostPower && !IsBestPerformancePower()) {
        // Kept on after the game (and after a restart) - only "Undo all changes" puts the old plan back.
        std::string msg;
        if (SetBestPerformancePower(&msg)) actions.push_back(msg + " (stays on)");
    }
    if (c.boostWifi) {
        NetInfo ni = GetNetInfo();
        if (!ni.ready || ni.wifi) {
            std::string msg;
            if (SetWifiGamingMode(true, c.wifiStrongMode, &msg)) { g_boostWifi = true; actions.push_back(msg); }
        }
    }
    if (c.boostStandby) {
        std::string msg;
        ClearStandbyMemory(&msg);
        actions.push_back(msg);
    }
    // Keep new Roblox versions on the fast GPU, for the games the player turned this on for.
    if (MultiGpuSystem()) EnsureWantedGpuPrefs();
    {
        std::lock_guard<std::mutex> lk(g_bm);
        g_boost.actions = actions;
    }
    if (c.boostNotify) {
        int closedCount = 0;
        for (auto& a : actions) if (a.rfind("Closed", 0) == 0 || a.rfind("Force closed", 0) == 0) closedCount++;
        std::string body = Fmt("Closed %d app(s).", closedCount);
        if (g_boostWifi) body += " Wi-Fi Gaming Mode on.";
        if (g_boostChangedPower) body += " Best performance power on.";
        ShowTrayNotification("Boost on for " + game, body);
    }
    Log("Boost active for %s (%d actions)", game.c_str(), (int)actions.size());
    RequestRedraw();
}

void RevertBoost() {
    std::lock_guard<std::mutex> op(g_boostOp);
    Settings c = CfgSnapshot();
    std::string msg;
    if (g_boostWifi.exchange(false)) SetWifiGamingMode(false, false, &msg);
    if (g_boostChangedPower.exchange(false)) RestorePreviousPower(&msg);
    std::vector<std::wstring> reopen;
    {
        std::lock_guard<std::mutex> lk(g_bm);
        reopen.swap(g_closedPaths);
        g_boost.active = false;
    }
    if (c.boostReopen) {
        for (auto& p : reopen) {
            // Through Explorer, so the app runs as the user and not as administrator. If that's not
            // possible, it's left closed rather than started with admin rights.
            bool ok = ShellExecuteAsUser(p, L"", ParentDir(p), SW_SHOWMINNOACTIVE);
            Log("%s %s", ok ? "Re-opened" : "Couldn't re-open", U(FileNameOf(p)).c_str());
        }
    }
    Log("Boost ended");
    RequestRedraw();
}

void WatcherThread() {
    double lastSeen = 0, lastWifiRefresh = 0;
    for (;;) {
        Sleep(2000);
        if (g_boostShutdown) return;
        Settings c = CfgSnapshot();
        auto procs = ListProcesses();
        std::string game = DetectGame(procs, c);
        double now = NowSeconds();
        bool active, manual;
        {
            std::lock_guard<std::mutex> lk(g_bm);
            active = g_boost.active;
            manual = g_boost.manual;
        }
        if (!game.empty()) {
            lastSeen = now;
            if (!active && c.autoBoost && !g_boostJob.Running()) {
                ApplyBoost(game, false);
                lastWifiRefresh = now;
            } else if (active && g_boostWifi && now - lastWifiRefresh > 30) {
                // Some Wi-Fi drivers quietly switch streaming mode off again; re-apply it
                // (under the boost lock, so it can't undo a stop that just happened).
                std::lock_guard<std::mutex> op(g_boostOp);
                if (g_boostWifi && !g_boostShutdown) {
                    std::string msg;
                    SetWifiGamingMode(true, c.wifiStrongMode, &msg);
                }
                lastWifiRefresh = now;
            }
        } else if (active && !manual && now - lastSeen > 15) {
            RevertBoost();
        }
    }
}

} // namespace

void StartGameWatcher() {
    bool expected = false;
    if (!g_watcherStarted.compare_exchange_strong(expected, true)) return;
    std::thread(WatcherThread).detach();
}

BoostStatus GetBoostStatus() { std::lock_guard<std::mutex> lk(g_bm); return g_boost; }

void BoostNowAsync() {
    g_boostJob.Start([](Job& job) {
        job.SetStatus("Boosting...");
        Settings c = CfgSnapshot();
        std::string game = DetectGame(ListProcesses(), c);
        ApplyBoost(game.empty() ? std::string("manual boost") : game, true);
        job.SetStatus("Boost is on.");
    });
}

void StopBoostAsync() {
    g_boostJob.Start([](Job& job) {
        job.SetStatus("Stopping boost...");
        RevertBoost();
        job.SetStatus("Boost is off.");
    });
}

bool BoostOwnsPower() { return g_boostChangedPower.load(); }
void BoostKeepPower() { g_boostChangedPower = false; }

void ShutdownBoost() {
    g_boostShutdown = true;   // the watcher won't start a new boost while (or after) this one is undone
    StopBoostOnExit();
}

void StopBoostOnExit() {
    bool active;
    {
        std::lock_guard<std::mutex> lk(g_bm);
        active = g_boost.active;
    }
    if (active || g_boostWifi || g_boostChangedPower) RevertBoost();
}

std::vector<std::string> WatchedGameNames() {
    std::vector<std::string> out = {"Roblox", "Valorant", "Fortnite"};
    for (auto& c : CfgSnapshot().customGames) out.push_back(c);
    return out;
}

} // namespace sp
