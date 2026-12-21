// Windows performance tweaks, power plans, refresh rate, memory, restore
// points and "Undo all changes".
#include "winutil.h"
#include "backup.h"
#include "internal.h"
#include "../core/tweaks.h"
#include "../core/system.h"
#include "../core/games.h"
#include "../core/network.h"
#include "../core/settings.h"
#include "../core/timer.h"
#include <powrprof.h>
#include <thread>
#include <algorithm>

namespace sp {

using namespace win;

namespace {
const wchar_t* kDoSettings = L"S-1-5-20\\Software\\Microsoft\\Windows\\CurrentVersion\\DeliveryOptimization\\Settings";

// ---- power GUIDs
const GUID kUltimate = {0xe9a42b02, 0xd5df, 0x448d, {0xaa, 0x00, 0x03, 0xf1, 0x47, 0x49, 0xeb, 0x61}};
const GUID kHighPerf = {0x8c5e7fda, 0xe8bf, 0x4a96, {0x9a, 0x85, 0xa6, 0xe2, 0x3a, 0x8c, 0x63, 0x5c}};
const GUID kBalanced = {0x381b4222, 0xf694, 0x41f0, {0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e}};
const GUID kOverlayBest = {0xded574b5, 0x45a0, 0x4f42, {0x87, 0x37, 0x46, 0x34, 0x5c, 0x09, 0xc2, 0x38}};
const GUID kOverlayNone = {0, 0, 0, {0, 0, 0, 0, 0, 0, 0, 0}};
const GUID kNoSubgroup = {0xfea3413e, 0x7e05, 0x4911, {0x9a, 0x71, 0x70, 0x03, 0x31, 0xf1, 0xc2, 0x94}};
const GUID kPersonality = {0x245d8541, 0x3943, 0x4422, {0xb0, 0x25, 0x13, 0xa7, 0x84, 0xf6, 0x79, 0xb7}};
const GUID kSubUsb = {0x2a737441, 0x1930, 0x4402, {0x8d, 0x77, 0xb2, 0xbe, 0xba, 0x30, 0x8a, 0x3d}};
const GUID kUsbSuspend = {0x48e6b7a6, 0x50f5, 0x4782, {0xa5, 0xd4, 0x53, 0xbb, 0x8f, 0x07, 0xe2, 0x26}};

const wchar_t* kGameBar = L"Software\\Microsoft\\GameBar";
const wchar_t* kGameConfig = L"System\\GameConfigStore";
const wchar_t* kGameDvr = L"Software\\Microsoft\\Windows\\CurrentVersion\\GameDVR";
const wchar_t* kGfxDrivers = L"SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers";
const wchar_t* kGpuPrefs = L"Software\\Microsoft\\DirectX\\UserGpuPreferences";
const wchar_t* kPersonalize = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
const wchar_t* kVisualFx = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VisualEffects";
const wchar_t* kExplorerAdv = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
const wchar_t* kDwm = L"Software\\Microsoft\\Windows\\DWM";

std::mutex g_tm;
std::vector<TweakInfo> g_tweaks;
std::atomic<bool> g_refreshing{false};
Job g_tweakJob, g_restoreJob, g_undoJob;

std::atomic<bool> g_restartNeeded{false};   // set when a change only applies after a restart
std::mutex g_prMutex;
std::vector<PendingRefresh> g_pendings;   // one per monitor waiting for "Keep it"

typedef DWORD(WINAPI* PfnSetOverlay)(const GUID*);
typedef DWORD(WINAPI* PfnGetOverlay)(GUID*);

PfnSetOverlay SetOverlayFn() {
    HMODULE m = LoadLibraryW(L"powrprof.dll");
    return m ? (PfnSetOverlay)(void*)GetProcAddress(m, "PowerSetActiveOverlayScheme") : nullptr;
}
bool GetOverlay(GUID& g) {
    HMODULE m = LoadLibraryW(L"powrprof.dll");
    if (!m) return false;
    auto fn = (PfnGetOverlay)(void*)GetProcAddress(m, "PowerGetActualOverlayScheme");
    if (!fn) fn = (PfnGetOverlay)(void*)GetProcAddress(m, "PowerGetEffectiveOverlayScheme");
    return fn && fn(&g) == ERROR_SUCCESS;
}

bool GetActiveScheme(GUID& g) {
    GUID* p = nullptr;
    if (PowerGetActiveScheme(nullptr, &p) != ERROR_SUCCESS || !p) return false;
    g = *p;
    LocalFree(p);
    return true;
}

bool SchemeExists(const GUID& g) {
    DWORD size = 0;
    return PowerReadFriendlyName(nullptr, &g, nullptr, nullptr, nullptr, &size) == ERROR_SUCCESS && size > 0;
}

std::string SchemeName(const GUID& g) {
    DWORD size = 0;
    if (PowerReadFriendlyName(nullptr, &g, nullptr, nullptr, nullptr, &size) != ERROR_SUCCESS || !size) return "";
    std::vector<UCHAR> b(size + 2, 0);
    if (PowerReadFriendlyName(nullptr, &g, nullptr, nullptr, b.data(), &size) != ERROR_SUCCESS) return "";
    return U((const wchar_t*)b.data());
}

int SchemePersonality(const GUID& g) {
    DWORD v = 99;
    if (PowerReadACValueIndex(nullptr, &g, &kNoSubgroup, &kPersonality, &v) != ERROR_SUCCESS) return -1;
    return (int)v;   // 0 power saver, 1 high performance, 2 balanced
}

bool ActivateScheme(const GUID& g) { return PowerSetActiveScheme(nullptr, &g) == ERROR_SUCCESS; }

bool DuplicateViaPowercfg(const GUID& src, GUID& out) {
    RunResult r = RunHidden(L"powercfg -duplicatescheme " + W(GuidToString(src)), 30000);
    if (!r.started || r.exitCode != 0) return false;
    // Output: "Power Scheme GUID: xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx  (Ultimate Performance)"
    const std::string& o = r.output;
    for (size_t i = 0; i + 36 <= o.size(); i++) {
        if (o[i + 8] == '-' && o[i + 13] == '-' && o[i + 18] == '-' && o[i + 23] == '-') {
            std::string cand = o.substr(i, 36);
            if (StringToGuid(cand, out)) return true;
        }
    }
    return false;
}

bool DuplicateScheme(const GUID& src, GUID& out) {
    GUID* p = nullptr;
    if (PowerDuplicateScheme(nullptr, &src, &p) == ERROR_SUCCESS && p) {
        out = *p;
        LocalFree(p);
        return true;
    }
    return DuplicateViaPowercfg(src, out);
}

bool IsHighPerfScheme(const GUID& g) {
    if (IsEqualGUID(g, kHighPerf) || IsEqualGUID(g, kUltimate)) return true;
    std::string ours;
    GUID og;
    if (backup::GetExtra("power:ours", ours) && StringToGuid(ours, og) && IsEqualGUID(og, g)) return true;
    return SchemePersonality(g) == 1;
}

// ---- settings that live inside each power plan
} // namespace
std::vector<GUID> internal::AllPowerSchemes() {
    std::vector<GUID> out;
    for (ULONG i = 0; i < 64; i++) {
        GUID g{};
        DWORD sz = sizeof(g);
        if (PowerEnumerate(nullptr, nullptr, nullptr, ACCESS_SCHEME, i, (UCHAR*)&g, &sz) != ERROR_SUCCESS) break;
        out.push_back(g);
    }
    return out;
}
namespace {

// ---- USB selective suspend. It's stored per power plan, so it's turned off in EVERY plan (and in any
// plan XXX-TOOLS switches to later): otherwise switching plans would quietly bring it back.
bool UsbSuspendOff() {
    GUID g;
    if (!GetActiveScheme(g)) return false;
    DWORD ac = 1;
    if (PowerReadACValueIndex(nullptr, &g, &kSubUsb, &kUsbSuspend, &ac) != ERROR_SUCCESS) return false;
    return ac == 0;
}

bool SetUsbSuspend(bool off, std::string& msg) {
    GUID g;
    if (!GetActiveScheme(g)) { msg = "Couldn't read the power plan."; return false; }
    if (off) {
        int n = 0;
        for (auto& s : internal::AllPowerSchemes()) {
            DWORD ac = 1, dc = 1;
            if (PowerReadACValueIndex(nullptr, &s, &kSubUsb, &kUsbSuspend, &ac) != ERROR_SUCCESS) continue;
            PowerReadDCValueIndex(nullptr, &s, &kSubUsb, &kUsbSuspend, &dc);
            backup::SetExtra("usb:" + GuidToString(s), Fmt("%lu,%lu", (unsigned long)ac, (unsigned long)dc));   // first time only
            PowerWriteACValueIndex(nullptr, &s, &kSubUsb, &kUsbSuspend, 0);
            PowerWriteDCValueIndex(nullptr, &s, &kSubUsb, &kUsbSuspend, 0);
            n++;
        }
        ActivateScheme(g);   // re-apply the active plan so it takes effect now
        msg = n > 1 ? "USB power saving turned off (in every power plan)." : "USB power saving turned off.";
        return true;
    }
    // Restore every plan we changed.
    for (auto& kv : backup::ExtrasWithPrefix("usb:")) {
        GUID sg;
        if (!StringToGuid(kv.first.substr(4), sg)) continue;
        auto parts = Split(kv.second, ',');
        DWORD ac = parts.size() > 0 ? (DWORD)atoi(parts[0].c_str()) : 1;
        DWORD dc = parts.size() > 1 ? (DWORD)atoi(parts[1].c_str()) : 1;
        PowerWriteACValueIndex(nullptr, &sg, &kSubUsb, &kUsbSuspend, ac);
        PowerWriteDCValueIndex(nullptr, &sg, &kSubUsb, &kUsbSuspend, dc);
        backup::ClearExtra(kv.first);
    }
    if (GetActiveScheme(g)) ActivateScheme(g);
    msg = "USB power saving restored.";
    return true;
}

// ---- visual effects (SystemParametersInfo)
struct SpiBool { const char* name; UINT get, set; };
const SpiBool kSpi[] = {
    {"clientanim", SPI_GETCLIENTAREAANIMATION, SPI_SETCLIENTAREAANIMATION},
    {"combo", SPI_GETCOMBOBOXANIMATION, SPI_SETCOMBOBOXANIMATION},
    {"cursorshadow", SPI_GETCURSORSHADOW, SPI_SETCURSORSHADOW},
    {"dropshadow", SPI_GETDROPSHADOW, SPI_SETDROPSHADOW},
    {"listbox", SPI_GETLISTBOXSMOOTHSCROLLING, SPI_SETLISTBOXSMOOTHSCROLLING},
    {"menuanim", SPI_GETMENUANIMATION, SPI_SETMENUANIMATION},
    {"selfade", SPI_GETSELECTIONFADE, SPI_SETSELECTIONFADE},
    {"tooltipanim", SPI_GETTOOLTIPANIMATION, SPI_SETTOOLTIPANIMATION},
};

bool VisualFxApplied() {
    BOOL client = TRUE, menu = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &client, 0);
    SystemParametersInfoW(SPI_GETMENUANIMATION, 0, &menu, 0);
    ANIMATIONINFO ai{};
    ai.cbSize = sizeof(ai);
    SystemParametersInfoW(SPI_GETANIMATION, sizeof(ai), &ai, 0);
    return !client && !menu && ai.iMinAnimate == 0;
}

void SetVisualFx(bool fast) {
    const UINT flags = SPIF_UPDATEINIFILE | SPIF_SENDCHANGE;
    if (fast) {
        for (auto& s : kSpi) {
            BOOL v = FALSE;
            SystemParametersInfoW(s.get, 0, &v, 0);
            backup::SetExtra(std::string("vfx:") + s.name, v ? "1" : "0");
            SystemParametersInfoW(s.set, 0, (PVOID)(INT_PTR)FALSE, flags);
        }
        ANIMATIONINFO ai{};
        ai.cbSize = sizeof(ai);
        SystemParametersInfoW(SPI_GETANIMATION, sizeof(ai), &ai, 0);
        backup::SetExtra("vfx:minanimate", ai.iMinAnimate ? "1" : "0");
        ai.iMinAnimate = 0;
        SystemParametersInfoW(SPI_SETANIMATION, sizeof(ai), &ai, flags);
        // Keep text smoothing on: it costs nothing and unreadable text helps nobody.
        BOOL smooth = TRUE;
        SystemParametersInfoW(SPI_GETFONTSMOOTHING, 0, &smooth, 0);
        backup::SetExtra("vfx:fontsmooth", smooth ? "1" : "0");
        SystemParametersInfoW(SPI_SETFONTSMOOTHING, TRUE, nullptr, flags);
        backup::SetDword("visualfx", HKEY_CURRENT_USER, kVisualFx, L"VisualFXSetting", 3);
        backup::SetDword("visualfx", HKEY_CURRENT_USER, kExplorerAdv, L"TaskbarAnimations", 0);
        backup::SetDword("visualfx", HKEY_CURRENT_USER, kExplorerAdv, L"ListviewAlphaSelect", 0);
        backup::SetDword("visualfx", HKEY_CURRENT_USER, kExplorerAdv, L"ListviewShadow", 0);
        backup::SetDword("visualfx", HKEY_CURRENT_USER, kDwm, L"EnableAeroPeek", 0);
    } else {
        for (auto& s : kSpi) {
            std::string v;
            if (backup::GetExtra(std::string("vfx:") + s.name, v)) {
                SystemParametersInfoW(s.set, 0, (PVOID)(INT_PTR)(v == "1" ? TRUE : FALSE), flags);
                backup::ClearExtra(std::string("vfx:") + s.name);
            }
        }
        std::string v;
        if (backup::GetExtra("vfx:minanimate", v)) {
            ANIMATIONINFO ai{};
            ai.cbSize = sizeof(ai);
            ai.iMinAnimate = v == "1" ? 1 : 0;
            SystemParametersInfoW(SPI_SETANIMATION, sizeof(ai), &ai, flags);
            backup::ClearExtra("vfx:minanimate");
        }
        if (backup::GetExtra("vfx:fontsmooth", v)) {
            SystemParametersInfoW(SPI_SETFONTSMOOTHING, v == "1" ? TRUE : FALSE, nullptr, flags);
            backup::ClearExtra("vfx:fontsmooth");
        }
        backup::RestoreGroup("visualfx", nullptr);
    }
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"WindowMetrics", SMTO_ABORTIFHUNG, 2000, nullptr);
}

// ---- windowed-game optimizations (DirectXUserGlobalSettings "SwapEffectUpgradeEnable=1;")
std::wstring SetKeyInSemicolonList(const std::wstring& list, const std::wstring& key, const std::wstring& value) {
    std::wstring out;
    bool found = false;
    size_t start = 0;
    while (start < list.size()) {
        size_t end = list.find(L';', start);
        std::wstring item = list.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
        if (!item.empty()) {
            size_t eq = item.find(L'=');
            std::wstring k = eq == std::wstring::npos ? item : item.substr(0, eq);
            if (IEqualsW(k, key)) { item = key + L"=" + value; found = true; }
            out += item + L";";
        }
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    if (!found) out += key + L"=" + value + L";";
    return out;
}

bool WindowedOptApplied() {
    std::wstring v;
    if (!RegGetString(HKEY_CURRENT_USER, kGpuPrefs, L"DirectXUserGlobalSettings", v)) return false;
    return LowerW(v).find(L"swapeffectupgradeenable=1") != std::wstring::npos;
}

// ---- SysMain service
bool ServiceStartType(const wchar_t* name, DWORD& type) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE svc = OpenServiceW(scm, name, SERVICE_QUERY_CONFIG);
    bool ok = false;
    if (svc) {
        DWORD need = 0;
        QueryServiceConfigW(svc, nullptr, 0, &need);
        std::vector<BYTE> buf(need ? need : 1);
        if (QueryServiceConfigW(svc, (LPQUERY_SERVICE_CONFIGW)buf.data(), need, &need)) {
            type = ((LPQUERY_SERVICE_CONFIGW)buf.data())->dwStartType;
            ok = true;
        }
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    return ok;
}

bool SetServiceState(const wchar_t* name, DWORD startType, bool running, std::string& msg) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) { msg = "Couldn't open the service manager."; return false; }
    SC_HANDLE svc = OpenServiceW(scm, name, SERVICE_CHANGE_CONFIG | SERVICE_STOP | SERVICE_START | SERVICE_QUERY_STATUS);
    if (!svc) { CloseServiceHandle(scm); msg = "Service not found."; return false; }
    bool ok = ChangeServiceConfigW(svc, SERVICE_NO_CHANGE, startType, SERVICE_NO_CHANGE, nullptr, nullptr, nullptr,
                                   nullptr, nullptr, nullptr, nullptr) != 0;
    SERVICE_STATUS st{};
    if (running) StartServiceW(svc, 0, nullptr);
    else ControlService(svc, SERVICE_CONTROL_STOP, &st);
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    if (!ok) msg = "Windows didn't allow the change.";
    return ok;
}

TweakInfo MakeInfo(TweakId id, const char* name, const char* desc) {
    TweakInfo t;
    t.id = id;
    t.name = name;
    t.desc = desc;
    return t;
}

std::vector<TweakInfo> ReadAllTweaks() {
    std::vector<TweakInfo> out;
    SysInfo si = GetSysInfo();
    DWORD build = BuildNumber();

    {   // Power
        TweakInfo t = MakeInfo(TweakId::PowerPlan, "Best performance power plan",
                               "Keeps your CPU and graphics at full speed instead of saving power.");
        t.applied = IsBestPerformancePower() && !BoostOwnsPower();   // Boost's temporary switch doesn't count
        t.status = "Current plan: " + ActivePowerSummary();
        out.push_back(t);
    }
    {
        TweakInfo t = MakeInfo(TweakId::UsbSuspend, "Turn off USB power saving",
                               "Stops Windows putting USB devices to sleep. Can fix mouse and keyboard stutter.");
        t.applied = UsbSuspendOff();
        out.push_back(t);
    }
    {
        TweakInfo t = MakeInfo(TweakId::GameMode, "Game Mode",
                               "Windows puts your game first and pauses some background work while you play.");
        DWORD v = 1;
        if (!RegGetDword(HKEY_CURRENT_USER, kGameBar, L"AutoGameModeEnabled", v)) v = 1;   // on by default
        t.applied = v != 0;
        out.push_back(t);
    }
    {
        TweakInfo t = MakeInfo(TweakId::GameDvr, "Turn off background recording",
                               "Stops Xbox Game Bar recording your gameplay in the background. Screenshots still work.");
        DWORD dvr = 1, cap = 0;
        RegGetDword(HKEY_CURRENT_USER, kGameConfig, L"GameDVR_Enabled", dvr);
        RegGetDword(HKEY_CURRENT_USER, kGameDvr, L"AppCaptureEnabled", cap);
        t.applied = dvr == 0 && cap == 0;
        out.push_back(t);
    }
    {
        TweakInfo t = MakeInfo(TweakId::Hags, "Hardware-accelerated GPU scheduling",
                               "Lets the graphics card manage its own memory. Can lower input delay. Needs a restart.");
        t.needsRestart = true;
        DWORD mode = 0;
        bool hasVal = RegGetDword(HKEY_LOCAL_MACHINE, kGfxDrivers, L"HwSchMode", mode);
        int sup = -1, en = -1;
        for (auto& g : si.gpus) {
            if (g.hagsSupported == 1) sup = 1;
            else if (g.hagsSupported == 0 && sup == -1) sup = 0;
            if (g.hagsEnabled == 1) en = 1;
            else if (g.hagsEnabled == 0 && en == -1) en = 0;
        }
        t.applied = hasVal ? mode == 2 : en == 1;
        if (build < 19041) { t.supported = false; t.status = "Needs Windows 10 version 2004 or newer"; }
        else if (sup == 0) { t.supported = false; t.status = "Your graphics card or driver doesn't support it"; }
        else if (sup == 1) t.status = "Supported by your graphics card";
        else t.status = "Support unknown (update your graphics driver)";
        if (t.supported && en >= 0 && (en == 1) != t.applied) {
            std::string b;
            bool changedThisSession = backup::GetExtra("hags:boot", b) && std::llabs(atoll(b.c_str()) - (long long)BootTime()) < 120;
            if (changedThisSession) t.status = "Restart your PC to finish this change";
            else if (t.applied) t.status = "On (your graphics driver decides when to use it)";
        }
        out.push_back(t);
    }
    {
        TweakInfo t = MakeInfo(TweakId::WindowedOpt, "Optimizations for windowed games",
                               "Lets borderless and windowed games (like Roblox) use a faster, lower-delay mode.");
        t.applied = WindowedOptApplied();
        if (build < 22621) { t.supported = false; t.status = "Needs Windows 11 (22H2 or newer)"; }
        out.push_back(t);
    }
    {
        TweakInfo t = MakeInfo(TweakId::VisualFx, "Turn off animations and shadows",
                               "Makes the desktop snappier on slower PCs. Text smoothing stays on.");
        t.applied = VisualFxApplied();
        out.push_back(t);
    }
    {
        TweakInfo t = MakeInfo(TweakId::Transparency, "Turn off transparency",
                               "Removes the see-through blur on the taskbar, Start menu and windows.");
        DWORD v = 1;
        RegGetDword(HKEY_CURRENT_USER, kPersonalize, L"EnableTransparency", v);
        t.applied = v == 0;
        out.push_back(t);
    }
    {
        TweakInfo t = MakeInfo(TweakId::SysMain, "Turn off SysMain",
                               "Stops Windows pre-loading apps into memory. Only worth it when Windows is on a hard drive.");
        DWORD type = SERVICE_AUTO_START;
        if (ServiceStartType(L"SysMain", type)) t.applied = type == SERVICE_DISABLED;
        else { t.supported = false; t.status = "SysMain isn't installed"; }
        bool hdd = false;
        for (auto& d : si.disks) if (d.system && d.ssd == 0) hdd = true;
        t.recommended = hdd;
        if (t.supported) t.status = hdd ? "Recommended: Windows is on a hard drive" : "Not needed: Windows is on an SSD";
        out.push_back(t);
    }
    bool hddSys = false;
    for (auto& d : si.disks) if (d.system && d.ssd == 0) hddSys = true;
    {
        TweakInfo t = MakeInfo(TweakId::SearchIndex, "Turn off search indexing",
                               "Stops Windows constantly reading your files to build its search index, which can keep a hard "
                               "drive busy. Searching still works, just a bit slower.");
        DWORD type = SERVICE_AUTO_START;
        if (ServiceStartType(L"WSearch", type)) t.applied = type == SERVICE_DISABLED;
        else { t.supported = false; t.status = "Windows Search isn't installed"; }
        t.recommended = hddSys;
        if (t.supported) t.status = hddSys ? "Recommended: Windows is on a hard drive" : "Not needed: Windows is on an SSD";
        out.push_back(t);
    }
    {
        TweakInfo t = MakeInfo(TweakId::DeliveryOpt, "Don't upload Windows updates to other PCs",
                               "Windows can share updates with other people's PCs over your internet, which uses your upload "
                               "and can cause lag spikes. Updates still download normally.");
        DWORD mode = 99;
        t.applied = RegGetDword(HKEY_USERS, kDoSettings, L"DownloadMode", mode) && mode == 0;
        out.push_back(t);
    }
    {
        TweakInfo t = MakeInfo(TweakId::MouseAccel, "Turn off mouse acceleration",
                               "Turns off \"Enhance pointer precision\", so the same hand movement always moves the cursor the same "
                               "distance. Aim feels more consistent. It's a feel thing, not FPS, so it's up to you.");
        int m[3] = {6, 10, 1};
        SystemParametersInfoW(SPI_GETMOUSE, 0, m, 0);
        t.applied = m[2] == 0;
        t.recommended = false;
        out.push_back(t);
    }
    return out;
}

bool ApplyOne(TweakId id, bool on, std::string& msg) {
    const char* group = "";
    bool ok = true;
    switch (id) {
    case TweakId::PowerPlan:
        if (BoostOwnsPower()) {
            // Auto Boost already switched the plan for this game session: make that permanent (or
            // undo it now) instead of letting Boost switch it back when the game closes.
            BoostKeepPower();
            if (on) { msg = "Best performance power plan is on (and stays on)."; ok = true; }
            else ok = RestorePreviousPower(&msg);
        } else {
            ok = on ? SetBestPerformancePower(&msg) : RestorePreviousPower(&msg);
        }
        break;
    case TweakId::UsbSuspend:
        ok = SetUsbSuspend(on, msg);
        break;
    case TweakId::GameMode:
        group = "gamemode";
        if (on) {
            ok = backup::SetDword(group, HKEY_CURRENT_USER, kGameBar, L"AutoGameModeEnabled", 1);
            backup::SetDword(group, HKEY_CURRENT_USER, kGameBar, L"AllowAutoGameMode", 1);
            msg = "Game Mode is on.";
        } else { ok = backup::RestoreGroup(group, nullptr); msg = "Game Mode setting restored."; }
        break;
    case TweakId::GameDvr:
        group = "gamedvr";
        if (on) {
            ok = backup::SetDword(group, HKEY_CURRENT_USER, kGameConfig, L"GameDVR_Enabled", 0);
            backup::SetDword(group, HKEY_CURRENT_USER, kGameDvr, L"AppCaptureEnabled", 0);
            backup::SetDword(group, HKEY_CURRENT_USER, kGameDvr, L"HistoricalCaptureEnabled", 0);
            msg = "Background recording is off.";
        } else { ok = backup::RestoreGroup(group, nullptr); msg = "Background recording setting restored."; }
        break;
    case TweakId::Hags:
        group = "hags";
        {
            DWORD before = 0;
            bool had = RegGetDword(HKEY_LOCAL_MACHINE, kGfxDrivers, L"HwSchMode", before);
            if (on) { ok = backup::SetDword(group, HKEY_LOCAL_MACHINE, kGfxDrivers, L"HwSchMode", 2); msg = "GPU scheduling turned on. Restart your PC to finish."; }
            else { ok = backup::RestoreGroup(group, nullptr); msg = "GPU scheduling restored. Restart your PC to finish."; }
            DWORD after = 0;
            bool has = RegGetDword(HKEY_LOCAL_MACHINE, kGfxDrivers, L"HwSchMode", after);
            if (ok && (had != has || before != after)) {
                g_restartNeeded = true;
                backup::SetExtra("hags:boot", Fmt("%lld", (long long)BootTime()), false);   // asked in this Windows session
            } else if (ok) {
                msg = on ? "GPU scheduling is already on." : "GPU scheduling setting restored.";
            }
        }
        break;
    case TweakId::WindowedOpt: {
        group = "windowedopt";
        if (on) {
            std::wstring cur;
            RegGetString(HKEY_CURRENT_USER, kGpuPrefs, L"DirectXUserGlobalSettings", cur);
            ok = backup::SetString(group, HKEY_CURRENT_USER, kGpuPrefs, L"DirectXUserGlobalSettings",
                                   SetKeyInSemicolonList(cur, L"SwapEffectUpgradeEnable", L"1"));
            msg = "Windowed game optimizations are on (restart the game).";
        } else { ok = backup::RestoreGroup(group, nullptr); msg = "Windowed game setting restored."; }
        break;
    }
    case TweakId::VisualFx:
        SetVisualFx(on);
        msg = on ? "Animations and shadows are off." : "Animations restored.";
        break;
    case TweakId::Transparency:
        group = "transparency";
        if (on) ok = backup::SetDword(group, HKEY_CURRENT_USER, kPersonalize, L"EnableTransparency", 0);
        else ok = backup::RestoreGroup(group, nullptr);
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet", SMTO_ABORTIFHUNG, 2000, nullptr);
        msg = on ? "Transparency is off." : "Transparency restored.";
        break;
    case TweakId::SysMain: {
        if (on) {
            DWORD type = SERVICE_AUTO_START;
            if (ServiceStartType(L"SysMain", type)) backup::SetExtra("svc:SysMain", std::to_string((unsigned long)type));
            ok = SetServiceState(L"SysMain", SERVICE_DISABLED, false, msg);
            if (ok) msg = "SysMain is off.";
        } else {
            std::string prev;
            DWORD type = SERVICE_AUTO_START;
            if (backup::GetExtra("svc:SysMain", prev)) type = (DWORD)strtoul(prev.c_str(), nullptr, 10);
            ok = SetServiceState(L"SysMain", type, type != SERVICE_DISABLED, msg);
            backup::ClearExtra("svc:SysMain");
            if (ok) msg = "SysMain restored.";
        }
        break;
    }
    case TweakId::SearchIndex: {
        if (on) {
            DWORD type = SERVICE_AUTO_START;
            if (ServiceStartType(L"WSearch", type)) backup::SetExtra("svc:WSearch", std::to_string((unsigned long)type));
            ok = SetServiceState(L"WSearch", SERVICE_DISABLED, false, msg);
            if (ok) msg = "Search indexing is off.";
        } else {
            std::string prev;
            DWORD type = SERVICE_AUTO_START;
            if (backup::GetExtra("svc:WSearch", prev)) type = (DWORD)strtoul(prev.c_str(), nullptr, 10);
            ok = SetServiceState(L"WSearch", type, type != SERVICE_DISABLED, msg);
            if (ok) { backup::ClearExtra("svc:WSearch"); msg = "Search indexing restored."; }
        }
        break;
    }
    case TweakId::DeliveryOpt:
        group = "deliveryopt";
        if (on) {
            // The same value the "Allow downloads from other devices" switch in Settings writes.
            ok = backup::SetDword(group, HKEY_USERS, kDoSettings, L"DownloadMode", 0);
            msg = "Windows won't upload updates to other PCs.";
        } else { ok = backup::RestoreGroup(group, nullptr); msg = "Update sharing setting restored."; }
        break;
    case TweakId::MouseAccel: {
        int m[3] = {6, 10, 1};
        if (on) {
            SystemParametersInfoW(SPI_GETMOUSE, 0, m, 0);
            backup::SetExtra("mouse:accel", Fmt("%d,%d,%d", m[0], m[1], m[2]));   // first time only
            int off[3] = {0, 0, 0};
            ok = SystemParametersInfoW(SPI_SETMOUSE, 0, off, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE) != 0;
            msg = "Mouse acceleration is off.";
        } else {
            std::string v;
            if (backup::GetExtra("mouse:accel", v)) {
                auto p = Split(v, ',');
                for (int i = 0; i < 3 && i < (int)p.size(); i++) m[i] = atoi(p[i].c_str());
            }
            ok = SystemParametersInfoW(SPI_SETMOUSE, 0, m, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE) != 0;
            if (ok) backup::ClearExtra("mouse:accel");
            msg = "Mouse acceleration restored.";
        }
        break;
    }
    default:
        break;
    }
    Log("%s: %s", on ? "Applied" : "Reverted", msg.c_str());
    return ok;
}

void RefreshSync() {
    auto t = ReadAllTweaks();
    std::lock_guard<std::mutex> lk(g_tm);
    g_tweaks = t;
}

bool CreateRestorePointSync(std::string& msg) {
    // Windows normally allows one restore point per 24 h; allow one now.
    backup::SetDword("restorepoint", HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\SystemRestore",
                     L"SystemRestorePointCreationFrequency", 0);
    // Try first; only if System Restore is off on the Windows drive is it turned on (and the user told).
    std::string script =
        "$d = 'XXX-TOOLS - before changes'\n"
        "$k = 'HKLM:\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\SystemRestore'\n"
        "$on = (Get-ItemProperty -Path $k -Name RPSessionInterval -ErrorAction SilentlyContinue).RPSessionInterval -eq 1\n"
        "try { Checkpoint-Computer -Description $d -RestorePointType 'MODIFY_SETTINGS' -ErrorAction Stop; 'SP_RESULT_OK' }\n"
        "catch {\n"
        "  if ($on) { 'SP_RESULT_ERR ' + $_.Exception.Message }\n"
        "  else {\n"
        "    try { Enable-ComputerRestore -Drive \"$env:SystemDrive\\\" -ErrorAction Stop\n"
        "          Checkpoint-Computer -Description $d -RestorePointType 'MODIFY_SETTINGS' -ErrorAction Stop; 'SP_RESULT_OK_ENABLED' }\n"
        "    catch { 'SP_RESULT_ERR_ENABLED ' + $_.Exception.Message }\n"
        "  }\n"
        "}\n";
    RunResult r = RunPowerShell(script, 10 * 60 * 1000);
    // Put Windows' "one restore point per day" rule back straight away.
    backup::RestoreGroup("restorepoint", nullptr);
    bool enabled = r.output.find("SP_RESULT_OK_ENABLED") != std::string::npos;
    if (r.started && (enabled || r.output.find("SP_RESULT_OK") != std::string::npos)) {
        msg = enabled ? "Restore point created. (System Restore was off for your Windows drive, so it was turned on. "
                        "It uses a little disk space.)"
                      : "Restore point created.";
        Log("Created a System Restore point%s", enabled ? " (System Protection was turned on for the system drive)" : "");
        return true;
    }
    std::string why = Trim(r.output);
    bool turnedOn = why.find("SP_RESULT_ERR_ENABLED ") != std::string::npos;
    size_t e = why.find(turnedOn ? "SP_RESULT_ERR_ENABLED " : "SP_RESULT_ERR ");
    if (e != std::string::npos) why = why.substr(e + (turnedOn ? 22 : 14));
    msg = "Couldn't create a restore point (" + why + ")." +
          std::string(turnedOn ? " System Restore was turned on for your Windows drive, though." : "") +
          " XXX-TOOLS's own Undo still works for everything it changes.";
    Log("Restore point failed: %s", Trim(r.output).c_str());
    return false;
}

} // namespace

// ================================================================== public API
void RefreshTweaks() {
    bool expected = false;
    if (!g_refreshing.compare_exchange_strong(expected, true)) return;
    std::thread([] {
        RefreshSync();
        g_refreshing = false;
        RequestRedraw();
    }).detach();
}
bool TweaksRefreshing() { return g_refreshing.load(); }

std::vector<TweakInfo> GetTweaks() { std::lock_guard<std::mutex> lk(g_tm); return g_tweaks; }
TweakInfo GetTweak(TweakId id) {
    std::lock_guard<std::mutex> lk(g_tm);
    for (auto& t : g_tweaks) if (t.id == id) return t;
    TweakInfo none;
    none.id = id;
    none.supported = false;
    return none;
}
Job& TweakJob() { return g_tweakJob; }

void ApplyTweakAsync(TweakId id, bool on) {
    g_tweakJob.Start([id, on](Job& job) {
        std::string msg;
        job.SetStatus("Working...");
        bool ok = ApplyOne(id, on, msg);
        job.SetOk(ok);
        job.SetStatus(msg);
        Toast(ok ? Severity::Good : Severity::Warning, msg);
        RefreshSync();
    });
}

bool internal::ApplyTweakSync(int tweakId, bool on, std::string& msg) { return ApplyOne((TweakId)tweakId, on, msg); }

void OptimizeAsync(const std::vector<TweakId>& ids, bool restorePoint, bool refreshRates, bool gpuPrefs, bool cleanTemp,
                   bool wifiPower) {
    g_tweakJob.Start([=](Job& job) {
        int total = (int)ids.size() + (restorePoint ? 3 : 0) + (refreshRates ? 1 : 0) + (gpuPrefs ? 1 : 0) +
                    (cleanTemp ? 1 : 0) + (wifiPower ? 1 : 0);
        int done = 0;
        auto step = [&]() { job.SetProgress(total ? (float)(++done) / total : 1.f); };
        g_restartNeeded = false;
        Log("One-click Optimize started");
        if (restorePoint) {
            job.SetStatus("Creating a restore point (can take a minute)...");
            std::string msg;
            CreateRestorePointSync(msg);
            job.AddLine(msg);
            done += 2;
            step();
        }
        for (auto id : ids) {
            std::string msg;
            job.SetStatus("Applying tweaks...");
            ApplyOne(id, true, msg);
            job.AddLine(msg);
            step();
        }
        if (refreshRates) {
            job.SetStatus("Setting monitors to their full refresh rate...");
            for (auto& m : QueryMonitors()) {
                if (m.maxHz > m.hz) {
                    std::string msg;
                    bool ok = SetMonitorRefresh(m.gdiName, m.maxHz, &msg);
                    job.AddLine(msg);
                    // One monitor at a time: wait for "Keep it" / "Go back" (or the 15 s auto-undo).
                    if (ok) {
                        job.SetStatus("Waiting for you to confirm the new refresh rate...");
                        double until = NowSeconds() + 20.0;
                        while (RefreshPendingFor(m.gdiName) && NowSeconds() < until) Sleep(200);
                        job.SetStatus("Setting monitors to their full refresh rate...");
                    }
                }
            }
            step();
        }
        if (gpuPrefs) {
            std::string msg;
            SetAllGamesGpuHigh(&msg);
            job.AddLine(msg);
            step();
        }
        if (wifiPower) {
            std::vector<std::string> log;
            bool before = AdapterPowerFixApplied();
            internal::AdapterPowerFixSync(true, log);
            if (!before && AdapterPowerFixApplied()) g_restartNeeded = true;   // the adapter picks it up after a restart
            for (auto& l : log) job.AddLine(l);
            step();
        }
        if (cleanTemp) {
            job.SetStatus("Deleting temp files...");
            std::vector<std::string> log;
            uint64_t freed = internal::QuickCleanTemp(log);
            job.AddLine("Freed " + FormatBytes(freed) + " of temp files.");
            step();
        }
        RefreshSync();
        job.SetProgress(1.f);
        job.SetStatus(g_restartNeeded ? "All done! Restart your PC once to finish (GPU scheduling / network adapter)."
                                      : "All done! Everything is already working. No restart needed.");
        Toast(Severity::Good, "Optimize finished");
        Log("One-click Optimize finished");
    });
}

// ---- power
std::vector<PowerPlanInfo> ListPowerPlans() {
    std::vector<PowerPlanInfo> out;
    GUID active{};
    GetActiveScheme(active);
    for (ULONG i = 0;; i++) {
        GUID g;
        DWORD size = sizeof(g);
        if (PowerEnumerate(nullptr, nullptr, nullptr, ACCESS_SCHEME, i, (UCHAR*)&g, &size) != ERROR_SUCCESS) break;
        PowerPlanInfo p;
        p.guid = GuidToString(g);
        p.name = SchemeName(g);
        p.active = IsEqualGUID(g, active) != 0;
        out.push_back(p);
    }
    return out;
}

std::string ActivePowerSummary() {
    GUID g;
    if (!GetActiveScheme(g)) return "Unknown";
    std::string name = SchemeName(g);
    GUID ov;
    if (GetOverlay(ov)) {
        if (IsEqualGUID(ov, kOverlayBest)) name += " + Best performance mode";
        else if (!IsEqualGUID(ov, kOverlayNone) && IsEqualGUID(g, kBalanced)) name += " + power saving mode";
    }
    return name.empty() ? "Unknown" : name;
}

bool IsBestPerformancePower() {
    GUID g;
    if (!GetActiveScheme(g)) return false;
    if (IsHighPerfScheme(g)) return true;
    GUID ov;
    return GetOverlay(ov) && IsEqualGUID(ov, kOverlayBest);
}

static bool SetBestPerformancePowerImpl(std::string* msg) {
    GUID cur{};
    GetActiveScheme(cur);
    GUID ov = kOverlayNone;
    bool haveOverlay = GetOverlay(ov);
    backup::SetExtra("power:prev_scheme", GuidToString(cur));
    if (haveOverlay) backup::SetExtra("power:prev_overlay", GuidToString(ov));

    SysInfo si = GetSysInfo();
    bool aoac = si.modernStandby;
    if (!si.ready) {
        SYSTEM_POWER_CAPABILITIES caps{};
        if (GetPwrCapabilities(&caps)) aoac = ((const BYTE*)&caps)[20] != 0;   // AoAc (modern standby)
    }
    if (!aoac) {
        std::string ours;
        GUID g;
        bool have = backup::GetExtra("power:ours", ours) && StringToGuid(ours, g) && SchemeExists(g);
        if (!have && DuplicateScheme(kUltimate, g)) {
            std::wstring name = L"Ultimate Performance (XXX-TOOLS)";
            PowerWriteFriendlyName(nullptr, &g, nullptr, nullptr, (UCHAR*)name.c_str(), (DWORD)((name.size() + 1) * sizeof(wchar_t)));
            backup::SetExtra("power:ours", GuidToString(g), false);
            have = true;
        }
        if (have && ActivateScheme(g)) {
            if (msg) *msg = "Power plan set to Ultimate Performance.";
            Log("Power plan -> Ultimate Performance");
            return true;
        }
        if (SchemeExists(kHighPerf) && ActivateScheme(kHighPerf)) {
            if (msg) *msg = "Power plan set to High performance.";
            Log("Power plan -> High performance");
            return true;
        }
    }
    // Modern-standby PCs (most new laptops) only have Balanced: use its Best performance mode.
    if (!IsEqualGUID(cur, kBalanced) && SchemeExists(kBalanced)) ActivateScheme(kBalanced);
    auto setOv = SetOverlayFn();
    if (setOv && setOv(&kOverlayBest) == ERROR_SUCCESS) {
        if (msg) *msg = "Power mode set to Best performance.";
        Log("Power mode -> Best performance");
        return true;
    }
    if (msg) *msg = "Windows didn't allow changing the power plan.";
    return false;
}

static bool RestorePreviousPowerImpl(std::string* msg) {
    std::string s;
    GUID g;
    bool ok = false;
    if (!backup::GetExtra("power:prev_scheme", s) || !StringToGuid(s, g)) {
        // Nothing saved means nothing was changed (or it was already put back): leave the plan alone.
        if (msg) *msg = "Power plan unchanged.";
        return true;
    }
    ok = SchemeExists(g) ? ActivateScheme(g) : ActivateScheme(kBalanced);   // the old plan was deleted: Balanced
    if (ok) backup::ClearExtra("power:prev_scheme");                         // otherwise keep it for the next try
    if (backup::GetExtra("power:prev_overlay", s) && StringToGuid(s, g)) {
        auto setOv = SetOverlayFn();
        if (!setOv || setOv(&g) == ERROR_SUCCESS) backup::ClearExtra("power:prev_overlay");
        else ok = false;
    }
    if (msg) *msg = ok ? "Previous power plan restored." : "Couldn't restore the previous power plan.";
    Log("Power plan restored (%s)", ok ? "ok" : "failed");
    return ok;
}

static bool ActivatePowerPlanImpl(const std::string& guid, std::string* msg) {
    GUID g;
    if (!StringToGuid(guid, g)) return false;
    GUID cur{};
    GetActiveScheme(cur);
    backup::SetExtra("power:prev_scheme", GuidToString(cur));
    bool ok = ActivateScheme(g);
    if (msg) *msg = ok ? "Power plan changed to " + SchemeName(g) + "." : "Couldn't change the power plan.";
    Log("Power plan -> %s", SchemeName(g).c_str());
    return ok;
}

// ---- display
// RefreshTemporary changes the mode for now only (Windows' saved mode stays as it was, so a restart or a
// revert brings the old one back). It's saved for good (RefreshSaveOnly) only after the user clicks "Keep it".
enum RefreshMode { RefreshTemporary, RefreshSaveOnly, RefreshApplyAndSave };
static bool ApplyRefresh(const std::string& gdi, int hz, RefreshMode mode, std::string* msg) {
    std::wstring name = W(gdi);
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsExW(name.c_str(), ENUM_CURRENT_SETTINGS, &dm, 0)) {
        if (msg) *msg = "Couldn't read the monitor settings.";
        return false;
    }
    dm.dmDisplayFrequency = (DWORD)hz;
    dm.dmFields = DM_DISPLAYFREQUENCY | DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
    if (ChangeDisplaySettingsExW(name.c_str(), &dm, nullptr, CDS_TEST, nullptr) != DISP_CHANGE_SUCCESSFUL) {
        if (msg) *msg = Fmt("This monitor doesn't accept %d Hz at its current resolution.", hz);
        return false;
    }
    DWORD flags = mode == RefreshTemporary ? 0 : mode == RefreshSaveOnly ? (CDS_UPDATEREGISTRY | CDS_NORESET) : CDS_UPDATEREGISTRY;
    LONG r = ChangeDisplaySettingsExW(name.c_str(), &dm, nullptr, flags, nullptr);
    if (r != DISP_CHANGE_SUCCESSFUL && r != DISP_CHANGE_RESTART) {
        if (msg) *msg = "Windows refused the refresh rate change.";
        return false;
    }
    return true;
}

// Back to the mode Windows has saved for this monitor (what it was before the unconfirmed change).
static void RevertToSavedMode(const std::string& gdi, int oldHz) {
    LONG r = ChangeDisplaySettingsExW(W(gdi).c_str(), nullptr, nullptr, 0, nullptr);
    if (r != DISP_CHANGE_SUCCESSFUL && oldHz > 0) ApplyRefresh(gdi, oldHz, RefreshTemporary, nullptr);
}

bool SetMonitorRefresh(const std::string& gdiName, int hz, std::string* msg) {
    int oldHz = 0;
    std::string monName = gdiName;
    for (auto& m : QueryMonitors())
        if (m.gdiName == gdiName) { oldHz = m.hz; monName = m.friendlyName; }
    {
        std::lock_guard<std::mutex> lk(g_prMutex);
        for (auto& p : g_pendings)
            if (p.gdiName == gdiName) {
                if (msg) *msg = "Confirm or undo the last change to this monitor first.";
                return false;
            }
    }
    if (!ApplyRefresh(gdiName, hz, RefreshTemporary, msg)) return false;
    if (msg) *msg = Fmt("%s set to %d Hz.", monName.c_str(), hz);
    Log("Refresh rate of %s: %d Hz -> %d Hz (waiting for confirmation)", monName.c_str(), oldHz, hz);
    {
        std::lock_guard<std::mutex> lk(g_prMutex);
        PendingRefresh p;
        p.active = true;
        p.gdiName = gdiName;
        p.monitorName = monName;
        p.oldHz = oldHz;
        p.newHz = hz;
        p.deadline = NowSeconds() + 15.0;
        g_pendings.push_back(p);
    }
    // Safety net: if nobody confirms within 15 s (for example the screen went black), switch back.
    // (Display calls are made with the lock released: they notify every window, including ours.)
    std::thread([gdiName] {
        for (;;) {
            Sleep(250);
            int old = 0;
            {
                std::lock_guard<std::mutex> lk(g_prMutex);
                auto it = std::find_if(g_pendings.begin(), g_pendings.end(), [&](const PendingRefresh& p) { return p.gdiName == gdiName; });
                if (it == g_pendings.end()) return;
                if (NowSeconds() < it->deadline) continue;
                old = it->oldHz;
                g_pendings.erase(it);
            }
            RevertToSavedMode(gdiName, old);
            Log("Refresh rate change not confirmed: switched back to %d Hz", old);
            RequestRedraw();
            return;
        }
    }).detach();
    RequestRedraw();
    return true;
}

PendingRefresh GetPendingRefresh() {
    std::lock_guard<std::mutex> lk(g_prMutex);
    return g_pendings.empty() ? PendingRefresh() : g_pendings.front();
}

bool OptimizeNeedsRestart() { return g_restartNeeded.load(); }

bool RefreshPendingFor(const std::string& gdiName) {
    std::lock_guard<std::mutex> lk(g_prMutex);
    for (auto& p : g_pendings) if (p.gdiName == gdiName) return true;
    return false;
}

void ConfirmRefresh(bool keep) {
    PendingRefresh p;
    {
        std::lock_guard<std::mutex> lk(g_prMutex);
        if (g_pendings.empty()) return;
        p = g_pendings.front();
        g_pendings.erase(g_pendings.begin());
    }
    if (keep) {
        // Save it for good, and remember the old rate so "Undo all changes" can put it back.
        if (ApplyRefresh(p.gdiName, p.newHz, RefreshSaveOnly, nullptr) || ApplyRefresh(p.gdiName, p.newHz, RefreshApplyAndSave, nullptr)) {
            backup::SetExtra("hz:" + p.gdiName, Fmt("%d|%s", p.oldHz, p.monitorName.c_str()));
            Log("Refresh rate %d Hz kept for %s", p.newHz, p.monitorName.c_str());
        }
    } else {
        RevertToSavedMode(p.gdiName, p.oldHz);
        Log("Refresh rate switched back to %d Hz", p.oldHz);
    }
}

void RevertPendingRefresh() {
    std::vector<PendingRefresh> list;
    {
        std::lock_guard<std::mutex> lk(g_prMutex);
        list.swap(g_pendings);
    }
    for (auto& p : list) {
        RevertToSavedMode(p.gdiName, p.oldHz);
        Log("Unconfirmed refresh rate change on %s undone", p.monitorName.c_str());
    }
}

static void RestoreRefreshRates(std::vector<std::string>& log) {
    auto mons = QueryMonitors();
    for (auto& kv : backup::ExtrasWithPrefix("hz:")) {
        std::string gdi = kv.first.substr(3);
        size_t bar = kv.second.find('|');
        int oldHz = atoi(kv.second.substr(0, bar).c_str());
        std::string name = bar == std::string::npos ? std::string() : kv.second.substr(bar + 1);
        bool done = oldHz <= 0;   // nothing sensible saved: just forget it
        for (auto& m : mons) {
            if (m.gdiName != gdi || (!name.empty() && m.friendlyName != name)) continue;
            if (m.hz == oldHz) done = true;
            else if (ApplyRefresh(gdi, oldHz, RefreshApplyAndSave, nullptr)) {
                log.push_back(Fmt("%s set back to %d Hz.", m.friendlyName.c_str(), oldHz));
                done = true;
            }
        }
        if (done) backup::ClearExtra(kv.first);   // a monitor that isn't plugged in right now keeps its saved rate
    }
}

// ---- memory
bool ClearStandbyMemory(std::string* msg) {
    EnablePrivilege(L"SeProfileSingleProcessPrivilege");
    typedef LONG(NTAPI * NtSsiFn)(ULONG, PVOID, ULONG);
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    auto fn = nt ? (NtSsiFn)(void*)GetProcAddress(nt, "NtSetSystemInformation") : nullptr;
    if (!fn) { if (msg) *msg = "Not supported on this Windows."; return false; }
    int cmd = 4;   // MemoryPurgeStandbyList
    LONG st = fn(80 /*SystemMemoryListInformation*/, &cmd, sizeof(cmd));
    bool ok = st == 0;
    if (msg) *msg = ok ? "Standby memory cleared." : Fmt("Windows refused (0x%08lX).", (unsigned long)st);
    Log("Clear standby memory: %s", ok ? "ok" : "failed");
    return ok;
}

// ---- restore point
Job& RestorePointJob() { return g_restoreJob; }
void CreateRestorePointAsync() {
    g_restoreJob.Start([](Job& job) {
        job.SetStatus("Creating a restore point (can take a minute)...");
        std::string msg;
        bool ok = CreateRestorePointSync(msg);
        job.SetOk(ok);
        job.SetStatus(msg);
        Toast(ok ? Severity::Good : Severity::Warning, msg);
    });
}

// ---- undo everything
Job& UndoJob() { return g_undoJob; }
int BackupCount() { return backup::Count(); }

// Settings stored inside power plans (USB, Wi-Fi power saving) follow you to the plan XXX-TOOLS just switched to.
static void ReapplyPlanTweaks() {
    std::string m;
    if (!backup::ExtrasWithPrefix("usb:").empty()) SetUsbSuspend(true, m);
    if (!backup::ExtrasWithPrefix("wlanps:").empty()) internal::ApplyWirelessPowerAllPlans();
}
bool SetBestPerformancePower(std::string* msg) { bool ok = SetBestPerformancePowerImpl(msg); if (ok) ReapplyPlanTweaks(); return ok; }
bool RestorePreviousPower(std::string* msg) { bool ok = RestorePreviousPowerImpl(msg); ReapplyPlanTweaks(); return ok; }
bool ActivatePowerPlan(const std::string& guid, std::string* msg) { bool ok = ActivatePowerPlanImpl(guid, msg); if (ok) ReapplyPlanTweaks(); return ok; }

void UndoAllAsync() {
    g_undoJob.Start([](Job& job) {
        Log("Undo all changes started");
        bool restartAfter = backup::HasGroup("hags") || backup::HasGroup("netpower") || backup::HasGroup("timerglobal");
        std::vector<std::string> log;
        job.SetStatus("Turning off Game Boost changes...");
        StopBoostOnExit();
        job.SetStatus("Restoring power plan and Windows settings...");
        std::string msg;
        if (backup::GetExtra("power:prev_scheme", msg)) { RestorePreviousPower(&msg); log.push_back(msg); }
        if (!backup::ExtrasWithPrefix("usb:").empty()) { SetUsbSuspend(false, msg); log.push_back(msg); }
        if (!backup::ExtrasWithPrefix("vfx:").empty() || backup::HasGroup("visualfx")) { SetVisualFx(false); log.push_back("Animations restored."); }
        if (backup::GetExtra("svc:SysMain", msg)) { ApplyOne(TweakId::SysMain, false, msg); log.push_back(msg); }
        if (backup::GetExtra("svc:WSearch", msg)) { ApplyOne(TweakId::SearchIndex, false, msg); log.push_back(msg); }
        if (backup::GetExtra("mouse:accel", msg)) { ApplyOne(TweakId::MouseAccel, false, msg); log.push_back(msg); }
        RestoreRefreshRates(log);
        job.SetStatus("Setting the timer back to normal...");
        TimerResUndo(log);   // the "every app" registry switch is restored with the other registry values below
        job.SetStatus("Restoring network settings...");
        internal::RevertNetworkChanges(log);
        job.SetStatus("Restoring startup apps...");
        internal::RevertStartupChanges(log);
        job.SetStatus("Restoring game settings...");
        internal::RevertGameChanges(log);
        job.SetStatus("Restoring registry values...");
        for (auto& g : backup::Groups()) backup::RestoreGroup(g.c_str(), &log);
        // Remove the power plan XXX-TOOLS created (only if it isn't active).
        std::string ours;
        GUID og, active{};
        if (backup::GetExtra("power:ours", ours) && StringToGuid(ours, og)) {
            GetActiveScheme(active);
            if (!IsEqualGUID(og, active)) { PowerDeleteScheme(nullptr, &og); backup::ClearExtra("power:ours"); }
        }
        for (auto& l : log) job.AddLine(l);
        RefreshSync();
        job.SetStatus(restartAfter ? "Everything XXX-TOOLS changed has been put back. Restart your PC once to finish."
                                   : "Everything XXX-TOOLS changed has been put back.");
        Toast(Severity::Good, "All changes undone");
        Log("Undo all changes finished (%d items)", (int)log.size());
    });
}

} // namespace sp
