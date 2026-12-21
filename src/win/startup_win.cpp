// Startup apps. Turning an app off works exactly like Task Manager's Startup
// tab (the "StartupApproved" registry flags), so nothing is deleted and you
// can turn it back on here or in Task Manager at any time.
#include "winutil.h"
#include "backup.h"
#include "internal.h"
#include "../core/cleaner.h"
#include <shlobj.h>
#include <shobjidl.h>
#include <thread>
#include <algorithm>

namespace sp {

using namespace win;

namespace {

const wchar_t* kRun = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* kApproved = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\";
const wchar_t* kAppModel = L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\SystemAppData";

std::mutex g_sm;
std::vector<StartupItem> g_items;
std::atomic<bool> g_loading{false};

// Where an item lives. Encoded into StartupItem::id as "<kind>|<name>".
enum Kind { HkcuRun = 1, HklmRun = 2, HklmRun32 = 3, UserFolder = 4, CommonFolder = 5, StoreApp = 6 };

struct Loc { HKEY approvedRoot; std::wstring approvedKey; };

Loc ApprovedFor(int kind) {
    switch (kind) {
    case HkcuRun: return {HKEY_CURRENT_USER, std::wstring(kApproved) + L"Run"};
    case HklmRun: return {HKEY_LOCAL_MACHINE, std::wstring(kApproved) + L"Run"};
    case HklmRun32: return {HKEY_LOCAL_MACHINE, std::wstring(kApproved) + L"Run32"};
    case UserFolder: return {HKEY_CURRENT_USER, std::wstring(kApproved) + L"StartupFolder"};
    case CommonFolder: return {HKEY_LOCAL_MACHINE, std::wstring(kApproved) + L"StartupFolder"};
    default: return {nullptr, L""};
    }
}

bool ApprovedEnabled(int kind, const std::wstring& name) {
    Loc l = ApprovedFor(kind);
    DWORD type = 0;
    std::vector<BYTE> d;
    if (!RegGetRaw(l.approvedRoot, l.approvedKey, name, type, d) || d.empty()) return true;   // no flag = enabled
    return (d[0] & 1) == 0;   // 02/06 = enabled, 03/07 = disabled
}

bool WriteApproved(int kind, const std::wstring& name, bool enabled) {
    Loc l = ApprovedFor(kind);
    BYTE data[12] = {0};
    data[0] = enabled ? 0x02 : 0x03;
    if (!enabled) {
        FILETIME ft;
        GetSystemTimeAsFileTime(&ft);
        memcpy(data + 4, &ft, sizeof(ft));
    }
    return RegSetRaw(l.approvedRoot, l.approvedKey, name, REG_BINARY, data, sizeof(data));
}

struct Rule { const wchar_t* match; StartupAdvice advice; const char* text; };

const Rule kRules[] = {
    // Keep: security, drivers, input devices
    {L"securityhealth", StartupAdvice::Keep, "Windows Security icon"},
    {L"msmpeng", StartupAdvice::Keep, "Antivirus"},
    {L"avast", StartupAdvice::Keep, "Antivirus"}, {L"avg", StartupAdvice::Keep, "Antivirus"},
    {L"norton", StartupAdvice::Keep, "Antivirus"}, {L"mcafee", StartupAdvice::Keep, "Antivirus"},
    {L"bitdefender", StartupAdvice::Keep, "Antivirus"}, {L"kaspersky", StartupAdvice::Keep, "Antivirus"},
    {L"malwarebytes", StartupAdvice::Keep, "Antivirus"}, {L"eset", StartupAdvice::Keep, "Antivirus"},
    {L"rtkaud", StartupAdvice::Keep, "Sound driver"}, {L"realtek", StartupAdvice::Keep, "Sound driver"},
    {L"ravcpl", StartupAdvice::Keep, "Sound driver"}, {L"ravbg", StartupAdvice::Keep, "Sound driver"},
    {L"nahimic", StartupAdvice::Keep, "Sound software"}, {L"waves", StartupAdvice::Keep, "Sound driver"},
    {L"syntp", StartupAdvice::Keep, "Touchpad driver"}, {L"etdctrl", StartupAdvice::Keep, "Touchpad driver"},
    {L"elan", StartupAdvice::Keep, "Touchpad driver"},
    {L"lghub", StartupAdvice::Keep, "Mouse/keyboard settings (DPI, lighting)"},
    {L"razer", StartupAdvice::Keep, "Mouse/keyboard settings (DPI, lighting)"},
    {L"icue", StartupAdvice::Keep, "Mouse/keyboard settings (DPI, lighting)"},
    {L"steelseries", StartupAdvice::Keep, "Mouse/keyboard settings (DPI, lighting)"},
    {L"wooting", StartupAdvice::Keep, "Keyboard settings"}, {L"glorious", StartupAdvice::Keep, "Mouse settings"},
    {L"bluetooth", StartupAdvice::Keep, "Bluetooth"}, {L"igfx", StartupAdvice::Keep, "Graphics driver helper"},
    {L"nvcontainer", StartupAdvice::Keep, "Graphics driver helper"}, {L"nvbackend", StartupAdvice::YourChoice, "NVIDIA app helper"},
    {L"vpn", StartupAdvice::Keep, "VPN"}, {L"onedrive", StartupAdvice::YourChoice, "Turn off only if you don't use OneDrive sync"},
    {L"discord", StartupAdvice::YourChoice, "Turn off if you open Discord yourself"},
    {L"vanguard", StartupAdvice::Keep, "Riot Vanguard, Valorant's anti-cheat. Leave it on so Valorant starts without errors"},
    {L"vgtray", StartupAdvice::Keep, "Riot Vanguard, Valorant's anti-cheat. Leave it on so Valorant starts without errors"},
    {L"xxx-tools", StartupAdvice::Keep, "This app (Auto Boost and Shaders need it running)"},
    {L"xxx", StartupAdvice::Keep, "This app (auto-boost needs it running)"},
    {L"smoothplay", StartupAdvice::Keep, "This app (auto-boost needs it running)"},
    // Usually safe to turn off
    {L"spotify", StartupAdvice::SafeToDisable, "Opens itself; start it when you want music"},
    {L"steam", StartupAdvice::SafeToDisable, "Game launcher; opens when you start a game"},
    {L"epicgameslauncher", StartupAdvice::SafeToDisable, "Game launcher; opens when you start a game"},
    {L"riotclient", StartupAdvice::SafeToDisable, "Game launcher (Vanguard is separate and still starts)"},
    {L"battle.net", StartupAdvice::SafeToDisable, "Game launcher"}, {L"eadesktop", StartupAdvice::SafeToDisable, "Game launcher"},
    {L"origin", StartupAdvice::SafeToDisable, "Game launcher"}, {L"upc", StartupAdvice::SafeToDisable, "Game launcher"},
    {L"galaxyclient", StartupAdvice::SafeToDisable, "Game launcher"},
    {L"teams", StartupAdvice::SafeToDisable, "Chat app"}, {L"skype", StartupAdvice::SafeToDisable, "Chat app"},
    {L"slack", StartupAdvice::SafeToDisable, "Chat app"}, {L"zoom", StartupAdvice::SafeToDisable, "Video call app"},
    {L"msedge", StartupAdvice::SafeToDisable, "Edge \"startup boost\""}, {L"opera", StartupAdvice::SafeToDisable, "Browser"},
    {L"chrome", StartupAdvice::SafeToDisable, "Browser"}, {L"brave", StartupAdvice::SafeToDisable, "Browser"},
    {L"firefox", StartupAdvice::SafeToDisable, "Browser"}, {L"cortana", StartupAdvice::SafeToDisable, "Assistant"},
    {L"adobe", StartupAdvice::SafeToDisable, "Adobe updater"}, {L"acrotray", StartupAdvice::SafeToDisable, "Adobe helper"},
    {L"ccxprocess", StartupAdvice::SafeToDisable, "Adobe helper"}, {L"creative cloud", StartupAdvice::SafeToDisable, "Adobe app"},
    {L"itunes", StartupAdvice::SafeToDisable, "Apple helper"}, {L"medal", StartupAdvice::SafeToDisable, "Clip recorder"},
    {L"overwolf", StartupAdvice::SafeToDisable, "Overlay app"}, {L"ccleaner", StartupAdvice::SafeToDisable, "Cleaner app"},
    {L"wallpaper", StartupAdvice::YourChoice, "Animated wallpapers use GPU power"},
    {L"dropbox", StartupAdvice::YourChoice, "Turn off only if you don't need file sync"},
    {L"googledrive", StartupAdvice::YourChoice, "Turn off only if you don't need file sync"},
    {L"update", StartupAdvice::SafeToDisable, "Updater; the app still updates when you open it"},
    {L"helper", StartupAdvice::YourChoice, "Helper for another app"},
};

void Advise(StartupItem& it, const std::wstring& exePath, const std::wstring& extra = L"") {
    std::wstring hay = LowerW(FileNameOf(exePath) + L" " + W(it.name) + L" " + W(it.publisher) + L" " + extra);
    for (auto& r : kRules) {
        if (hay.find(r.match) != std::wstring::npos) {
            it.advice = r.advice;
            it.adviceText = r.text;
            return;
        }
    }
    it.advice = StartupAdvice::YourChoice;
    it.adviceText = "";
}

std::wstring ResolveShortcut(const std::wstring& lnk) {
    std::wstring out;
    IShellLinkW* link = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&link))) {
        IPersistFile* pf = nullptr;
        if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, (void**)&pf))) {
            if (SUCCEEDED(pf->Load(lnk.c_str(), STGM_READ))) {
                wchar_t target[MAX_PATH * 2] = {};
                if (SUCCEEDED(link->GetPath(target, MAX_PATH * 2, nullptr, SLGP_RAWPATH))) out = ExpandEnv(target);
            }
            pf->Release();
        }
        link->Release();
    }
    return out;
}

void AddRunItems(std::vector<StartupItem>& out, HKEY root, REGSAM view, int kind, const char* where) {
    for (auto& name : RegValueNames(root, kRun, view)) {
        std::wstring cmd;
        if (!RegGetString(root, kRun, name, cmd, view)) continue;
        StartupItem it;
        it.id = std::to_string(kind) + "|" + U(name);
        it.command = U(cmd);
        it.location = where;
        it.enabled = ApprovedEnabled(kind, name);
        std::wstring exe = ExeFromCommand(cmd);
        std::wstring desc = FileExistsW(exe) ? VersionField(exe, L"FileDescription") : L"";
        // Squirrel-style apps (Discord, Slack...) start through a generic Update.exe: use the entry's own name.
        if (IEqualsW(FileNameOf(exe), L"update.exe")) desc.clear();
        it.name = U(desc.empty() ? name : desc);
        if (FileExistsW(exe)) it.publisher = U(VersionField(exe, L"CompanyName"));
        Advise(it, exe, name + L" " + cmd);
        out.push_back(it);
    }
}

void AddFolderItems(std::vector<StartupItem>& out, const GUID& folderId, int kind, const char* where) {
    std::wstring dir = KnownFolder(folderId);
    if (dir.empty()) return;
    for (auto& f : ListFiles(dir)) {
        if (IEqualsW(f, L"desktop.ini")) continue;
        std::wstring full = JoinPath(dir, f);
        std::wstring target = LowerW(f).size() > 4 && LowerW(f).compare(f.size() - 4, 4, L".lnk") == 0 ? ResolveShortcut(full) : full;
        StartupItem it;
        it.id = std::to_string(kind) + "|" + U(f);
        it.command = U(target.empty() ? full : target);
        it.location = where;
        it.enabled = ApprovedEnabled(kind, f);
        std::wstring nice = f;
        if (nice.size() > 4 && LowerW(nice).compare(nice.size() - 4, 4, L".lnk") == 0) nice = nice.substr(0, nice.size() - 4);
        std::wstring desc = FileExistsW(target) ? VersionField(target, L"FileDescription") : L"";
        it.name = U(desc.empty() ? nice : desc);
        if (FileExistsW(target)) it.publisher = U(VersionField(target, L"CompanyName"));
        Advise(it, target);
        out.push_back(it);
    }
}

void AddStoreItems(std::vector<StartupItem>& out) {
    for (auto& pkg : RegSubkeys(HKEY_CURRENT_USER, kAppModel)) {
        std::wstring pkgKey = std::wstring(kAppModel) + L"\\" + pkg;
        for (auto& task : RegSubkeys(HKEY_CURRENT_USER, pkgKey)) {
            std::wstring taskKey = pkgKey + L"\\" + task;
            DWORD state = 0;
            if (!RegGetDword(HKEY_CURRENT_USER, taskKey, L"State", state)) continue;
            StartupItem it;
            it.id = std::to_string((int)StoreApp) + "|" + U(pkg) + "\\" + U(task);
            // "SpotifyAB.SpotifyMusic_zpdnekdrzrea0" -> "SpotifyMusic"
            std::wstring nice = pkg;
            size_t us = nice.find(L'_');
            if (us != std::wstring::npos) nice = nice.substr(0, us);
            size_t dot = nice.find(L'.');
            if (dot != std::wstring::npos && dot + 1 < nice.size()) nice = nice.substr(dot + 1);
            it.name = U(nice) + " (Store app)";
            it.command = U(pkg);
            it.location = "Microsoft Store app";
            it.enabled = state == 2 || state == 4;
            it.canToggle = state <= 2;   // 3/4 = controlled by policy
            Advise(it, nice);
            out.push_back(it);
        }
    }
}

std::vector<StartupItem> LoadAll() {
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::vector<StartupItem> out;
    AddRunItems(out, HKEY_CURRENT_USER, 0, HkcuRun, "Registry (you)");
    AddRunItems(out, HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, HklmRun, "Registry (all users)");
    AddRunItems(out, HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY, HklmRun32, "Registry (all users, 32-bit)");
    AddFolderItems(out, FOLDERID_Startup, UserFolder, "Startup folder (you)");
    AddFolderItems(out, FOLDERID_CommonStartup, CommonFolder, "Startup folder (all users)");
    AddStoreItems(out);
    if (SUCCEEDED(co)) CoUninitialize();
    std::sort(out.begin(), out.end(), [](const StartupItem& a, const StartupItem& b) {
        if (a.enabled != b.enabled) return a.enabled;
        return ToLower(a.name) < ToLower(b.name);
    });
    return out;
}

bool Toggle(const std::string& id, bool enabled, std::string& msg) {
    size_t bar = id.find('|');
    if (bar == std::string::npos) return false;
    int kind = atoi(id.substr(0, bar).c_str());
    std::wstring name = W(id.substr(bar + 1));
    // Remember the original state once, so "Undo all changes" can put it back.
    std::string key = "startup:" + id;
    std::string dummy;
    if (!backup::GetExtra(key, dummy)) {
        if (kind == StoreApp) {
            // Store apps: keep the exact state number (0 = off by default, 1 = turned off by the user, 2 = on).
            DWORD st = 2;
            RegGetDword(HKEY_CURRENT_USER, std::wstring(kAppModel) + L"\\" + name, L"State", st);
            backup::SetExtra(key, "s" + std::to_string(st));
        } else {
            backup::SetExtra(key, ApprovedEnabled(kind, name) ? "1" : "0");
        }
    }
    bool ok;
    if (kind == StoreApp) ok = RegSetDword(HKEY_CURRENT_USER, std::wstring(kAppModel) + L"\\" + name, L"State", enabled ? 2 : 1);
    else ok = WriteApproved(kind, name, enabled);
    msg = ok ? (enabled ? "Will start with Windows again." : "Won't start with Windows anymore.") : "Windows didn't allow the change.";
    Log("Startup app %s -> %s (%s)", id.c_str(), enabled ? "on" : "off", ok ? "ok" : "failed");
    return ok;
}

} // namespace

void RefreshStartup() {
    bool expected = false;
    if (!g_loading.compare_exchange_strong(expected, true)) return;
    std::thread([] {
        auto items = LoadAll();
        {
            std::lock_guard<std::mutex> lk(g_sm);
            g_items = items;
        }
        g_loading = false;
        RequestRedraw();
    }).detach();
}

bool StartupLoading() { return g_loading.load(); }
std::vector<StartupItem> GetStartupItems() { std::lock_guard<std::mutex> lk(g_sm); return g_items; }

bool SetStartupEnabled(const std::string& id, bool enabled, std::string* msg) {
    std::string m;
    bool ok = Toggle(id, enabled, m);
    if (msg) *msg = m;
    if (ok) {
        std::lock_guard<std::mutex> lk(g_sm);
        for (auto& it : g_items) if (it.id == id) it.enabled = enabled;
    }
    return ok;
}

void internal::RevertStartupChanges(std::vector<std::string>& log) {
    for (auto& kv : backup::ExtrasWithPrefix("startup:")) {
        std::string id = kv.first.substr(8);
        size_t bar = id.find('|');
        if (bar == std::string::npos) { backup::ClearExtra(kv.first); continue; }
        int kind = atoi(id.substr(0, bar).c_str());
        std::wstring name = W(id.substr(bar + 1));
        bool ok;
        if (kind == StoreApp) {
            DWORD st = (kv.second.size() > 1 && kv.second[0] == 's') ? (DWORD)atoi(kv.second.c_str() + 1) : (kv.second == "1" ? 2u : 1u);
            ok = RegSetDword(HKEY_CURRENT_USER, std::wstring(kAppModel) + L"\\" + name, L"State", st);
        } else {
            ok = WriteApproved(kind, name, kv.second == "1");
        }
        if (ok) {
            log.push_back("Startup app restored: " + id.substr(bar + 1));
            backup::ClearExtra(kv.first);          // only forgotten once it's really back
        } else {
            log.push_back("Couldn't restore startup app " + id.substr(bar + 1) + " (try again later).");
        }
    }
}

} // namespace sp
