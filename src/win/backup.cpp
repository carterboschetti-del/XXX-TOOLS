#include "backup.h"
#include "../core/common.h"
#include <map>
#include <mutex>

namespace sp {
namespace backup {

using namespace win;

struct RegEntry {
    std::string group;
    int root = 0;            // 1 = HKCU, 2 = HKLM
    REGSAM view = 0;
    std::wstring sub, name;
    bool existed = false;
    DWORD type = 0;
    std::vector<BYTE> data;
};

static std::recursive_mutex g_m;
static bool g_loaded = false;
static std::vector<RegEntry> g_reg;
static std::map<std::string, std::string> g_extra;

static HKEY RootKey(int code) { return code == 2 ? HKEY_LOCAL_MACHINE : code == 3 ? HKEY_USERS : HKEY_CURRENT_USER; }
static int RootCode(HKEY h) { return h == HKEY_LOCAL_MACHINE ? 2 : h == HKEY_USERS ? 3 : 1; }

static std::string Esc(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '\\') o += "\\\\";
        else if (c == '\t') o += "\\t";
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else o += c;
    }
    return o;
}
static std::string Unesc(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            char n = s[++i];
            o += n == 't' ? '\t' : n == 'n' ? '\n' : n == 'r' ? '\r' : n;
        } else o += s[i];
    }
    return o;
}
static std::string Hex(const std::vector<BYTE>& d) {
    static const char* h = "0123456789abcdef";
    std::string o;
    for (BYTE b : d) { o += h[b >> 4]; o += h[b & 15]; }
    return o;
}
static std::vector<BYTE> Unhex(const std::string& s) {
    std::vector<BYTE> o;
    auto v = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return 0;
    };
    for (size_t i = 0; i + 1 < s.size(); i += 2) o.push_back((BYTE)(v(s[i]) * 16 + v(s[i + 1])));
    return o;
}

static std::wstring FilePath() { return JoinPath(W(AppDataDir()), L"backup.txt"); }

static void SaveLocked() {
    std::string out = "# XXX-TOOLS backup of original settings. Used by \"Undo all changes\". Do not edit.\n";
    for (auto& e : g_reg) {
        out += "R\t" + Esc(e.group) + "\t" + std::to_string(e.root) + "\t" + std::to_string((unsigned)e.view) + "\t" +
               Esc(U(e.sub)) + "\t" + Esc(U(e.name)) + "\t" + (e.existed ? "1" : "0") + "\t" +
               std::to_string((unsigned)e.type) + "\t" + Hex(e.data) + "\n";
    }
    for (auto& kv : g_extra) out += "X\t" + Esc(kv.first) + "\t" + Esc(kv.second) + "\n";
    WriteFileBytes(FilePath(), out);
}

void Load() {
    std::lock_guard<std::recursive_mutex> lk(g_m);
    if (g_loaded) return;
    g_loaded = true;
    std::string text;
    if (!ReadFileBytes(FilePath(), text)) return;
    for (auto& line : Split(text, '\n')) {
        std::string l = line;
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (l.empty() || l[0] == '#') continue;
        auto f = Split(l, '\t');
        if (f[0] == "R" && f.size() >= 9) {
            RegEntry e;
            e.group = Unesc(f[1]);
            e.root = atoi(f[2].c_str());
            e.view = (REGSAM)strtoul(f[3].c_str(), nullptr, 10);
            e.sub = W(Unesc(f[4]));
            e.name = W(Unesc(f[5]));
            e.existed = f[6] == "1";
            e.type = (DWORD)strtoul(f[7].c_str(), nullptr, 10);
            e.data = Unhex(f[8]);
            g_reg.push_back(e);
        } else if (f[0] == "X" && f.size() >= 3) {
            g_extra[Unesc(f[1])] = Unesc(f[2]);
        }
    }
}

static RegEntry* Find(int root, REGSAM view, const std::wstring& sub, const std::wstring& name) {
    std::wstring ls = LowerW(sub), ln = LowerW(name);
    for (auto& e : g_reg)
        if (e.root == root && e.view == view && LowerW(e.sub) == ls && LowerW(e.name) == ln) return &e;
    return nullptr;
}

bool SetRaw(const char* group, HKEY root, const std::wstring& sub, const std::wstring& name, DWORD type,
            const BYTE* data, DWORD size, REGSAM view) {
    std::lock_guard<std::recursive_mutex> lk(g_m);
    Load();
    int rc = RootCode(root);
    if (!Find(rc, view, sub, name)) {
        RegEntry e;
        e.group = group;
        e.root = rc;
        e.view = view;
        e.sub = sub;
        e.name = name;
        e.existed = RegGetRaw(root, sub, name, e.type, e.data, view);
        g_reg.push_back(e);
        SaveLocked();
    }
    bool ok = RegSetRaw(root, sub, name, type, data, size, view);
    if (!ok) Log("Could not write registry value %s", U(name).c_str());
    return ok;
}

bool SetDword(const char* group, HKEY root, const std::wstring& sub, const std::wstring& name, DWORD v, REGSAM view) {
    return SetRaw(group, root, sub, name, REG_DWORD, (const BYTE*)&v, sizeof(v), view);
}

bool SetString(const char* group, HKEY root, const std::wstring& sub, const std::wstring& name, const std::wstring& v,
               REGSAM view) {
    return SetRaw(group, root, sub, name, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)), view);
}

bool RestoreGroup(const char* group, std::vector<std::string>* log) {
    std::lock_guard<std::recursive_mutex> lk(g_m);
    Load();
    bool allOk = true;
    std::vector<RegEntry> keep;
    for (auto& e : g_reg) {
        if (e.group != group) { keep.push_back(e); continue; }
        bool ok;
        if (!RegKeyExists(RootKey(e.root), e.sub, e.view)) ok = true;   // what it belonged to is gone (e.g. a removed adapter)
        else if (e.existed) ok = RegSetRaw(RootKey(e.root), e.sub, e.name, e.type, e.data.empty() ? nullptr : e.data.data(),
                                           (DWORD)e.data.size(), e.view);
        else ok = RegDelValue(RootKey(e.root), e.sub, e.name, e.view);
        if (!ok) { allOk = false; keep.push_back(e); }   // keep it, so a later undo can try again
        if (log) log->push_back(Fmt("%s %s\\%s", ok ? "Restored" : "Could not restore", U(e.sub).c_str(), U(e.name).c_str()));
    }
    g_reg = keep;
    SaveLocked();
    return allOk;
}

bool RestoreValue(HKEY root, const std::wstring& sub, const std::wstring& name, REGSAM view) {
    std::lock_guard<std::recursive_mutex> lk(g_m);
    Load();
    RegEntry* e = Find(RootCode(root), view, sub, name);
    if (!e) return false;
    bool ok = !RegKeyExists(root, e->sub, view) ? true
              : e->existed ? RegSetRaw(root, e->sub, e->name, e->type, e->data.empty() ? nullptr : e->data.data(), (DWORD)e->data.size(), view)
                           : RegDelValue(root, e->sub, e->name, view);
    if (ok) {
        for (size_t i = 0; i < g_reg.size(); i++)
            if (&g_reg[i] == e) { g_reg.erase(g_reg.begin() + (long)i); break; }
        SaveLocked();
    }
    return ok;
}

bool HasGroup(const char* group) {
    std::lock_guard<std::recursive_mutex> lk(g_m);
    Load();
    for (auto& e : g_reg) if (e.group == group) return true;
    return false;
}

std::vector<std::string> Groups() {
    std::lock_guard<std::recursive_mutex> lk(g_m);
    Load();
    std::vector<std::string> out;
    for (auto& e : g_reg) {
        bool seen = false;
        for (auto& g : out) if (g == e.group) seen = true;
        if (!seen) out.push_back(e.group);
    }
    return out;
}

int Count() {
    std::lock_guard<std::recursive_mutex> lk(g_m);
    Load();
    return (int)(g_reg.size() + g_extra.size());
}

void SetExtra(const std::string& key, const std::string& value, bool onlyIfMissing) {
    std::lock_guard<std::recursive_mutex> lk(g_m);
    Load();
    if (onlyIfMissing && g_extra.count(key)) return;
    g_extra[key] = value;
    SaveLocked();
}

bool GetExtra(const std::string& key, std::string& out) {
    std::lock_guard<std::recursive_mutex> lk(g_m);
    Load();
    auto it = g_extra.find(key);
    if (it == g_extra.end()) return false;
    out = it->second;
    return true;
}

void ClearExtra(const std::string& key) {
    std::lock_guard<std::recursive_mutex> lk(g_m);
    Load();
    if (g_extra.erase(key)) SaveLocked();
}

std::vector<std::pair<std::string, std::string>> ExtrasWithPrefix(const std::string& prefix) {
    std::lock_guard<std::recursive_mutex> lk(g_m);
    Load();
    std::vector<std::pair<std::string, std::string>> out;
    for (auto& kv : g_extra)
        if (kv.first.compare(0, prefix.size(), prefix) == 0) out.push_back(kv);
    return out;
}

} // namespace backup
} // namespace sp
