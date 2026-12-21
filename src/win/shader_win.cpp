// Shaders on Windows.
//
// The background shader process ("XXX-TOOLS.exe --shader-host") owns the effect:
//  * gamma ramps (SetDeviceGammaRamp) for brightness / contrast / gamma / shadows / highlights /
//    temperature / tint / RGB - done by the graphics card, free, and they work in exclusive fullscreen;
//  * the Magnification API full-screen color matrix for saturation / vibrance / hue - applied by the
//    desktop compositor, so windowed and borderless games get it.
// It keeps both applied (Windows or other apps sometimes reset them), registers the on/off and
// next-preset hotkeys, switches presets per game, and puts the normal colors back when it stops.
// The ramps it replaced are saved to a file first, so even after a crash the next start restores them.
//
// The app talks to it through shader.ini (guarded by a named mutex), a few window messages and
// WM_COPYDATA for live previews while a slider is dragged.
#include "winutil.h"
#include "internal.h"
#include "backup.h"
#include "../core/shader.h"
#include "../core/settings.h"
#include "../core/common.h"
#include "../core/input.h"
#include <map>
#include <set>
#include <deque>
#include <thread>
#include <atomic>
#include <mutex>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <algorithm>

namespace sp {

using namespace win;

namespace {

const wchar_t* const kHostClass = L"XXXToolsShaderHost";
const wchar_t* const kOsdClass = L"XXXToolsShaderOsd";
const wchar_t* const kHostMutex = L"Local\\XXXTOOLS.ShaderHost";
const wchar_t* const kIniMutex = L"Local\\XXXTOOLS.ShaderIni";
const wchar_t* const kHostTask = L"XXX-TOOLS Shaders";
const wchar_t* const kMainClass = L"XXXToolsMainWindow";

const UINT WM_HOST_RELOAD = WM_APP + 20;       // re-read shader.ini
const UINT WM_HOST_QUIT = WM_APP + 21;         // put the normal colors back and exit
const UINT WM_HOST_PAUSE_KEYS = WM_APP + 22;   // wParam 1: let go of the hotkeys (the app is capturing a key), 0: take them back
const UINT WM_HOST_APPLY = WM_APP + 23;        // posted to itself: apply the newest live preview
const ULONG_PTR kCopyPreview = 0x58585431;     // WM_COPYDATA "1;br=0.2,..." (1 = on, 0 = off)
const ULONG_PTR kCopyEndPreview = 0x58585432;  // WM_COPYDATA: back to the saved state
const int kHkToggle = 1, kHkNext = 2;

std::wstring DataPath(const wchar_t* name) { return W(AppDataDir()) + L"\\" + name; }
std::wstring HostTitle() { return L"XXX-TOOLS Shaders " + W(SP_APP_VERSION); }

std::wstring ExePath() {
    wchar_t b[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, b, MAX_PATH * 2);
    return b;
}

std::wstring ProcessImage(DWORD pid) {
    HANDLE ph = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!ph) return L"";
    wchar_t b[1024];
    DWORD n = 1024;
    std::wstring r = QueryFullProcessImageNameW(ph, 0, b, &n) ? std::wstring(b, n) : std::wstring();
    CloseHandle(ph);
    return r;
}

// shader.ini is written by both processes: each read-modify-write holds this lock.
class IniLock {
public:
    IniLock() {
        h_ = CreateMutexW(nullptr, FALSE, kIniMutex);
        if (h_) {
            DWORD w = WaitForSingleObject(h_, 3000);
            owned_ = w == WAIT_OBJECT_0 || w == WAIT_ABANDONED;
        }
    }
    ~IniLock() {
        if (!h_) return;
        if (owned_) ReleaseMutex(h_);
        CloseHandle(h_);
    }
    IniLock(const IniLock&) = delete;
    IniLock& operator=(const IniLock&) = delete;
private:
    HANDLE h_ = nullptr;
    bool owned_ = false;
};

ShaderState ReadState() {
    std::string t;
    if (!ReadFileBytes(DataPath(L"shader.ini"), t)) return ShaderState();
    return ShaderStateFromText(t);
}
bool WriteState(const ShaderState& s) { return WriteFileBytes(DataPath(L"shader.ini"), ShaderStateToText(s)); }

HWND FindHost() { return FindWindowW(kHostClass, nullptr); }

unsigned ParseHex(const std::string& in, unsigned fallback) {
    std::string s = Trim(in);
    if (!s.empty() && s[0] == '#') s = s.substr(1);
    if (s.size() != 6) return fallback;
    char* end = nullptr;
    unsigned long v = strtoul(s.c_str(), &end, 16);
    return end && *end == 0 ? (unsigned)v : fallback;
}

// ================================================================== the background process
struct MagColorEffect { float transform[5][5]; };
typedef BOOL(WINAPI* MagVoidFn)();
typedef BOOL(WINAPI* MagEffectFn)(MagColorEffect*);

struct Host {
    HINSTANCE inst = nullptr;
    HWND wnd = nullptr, osd = nullptr;
    ShaderState state;
    double started = 0;
    // live preview from the app (shown, not saved)
    bool previewActive = false, previewOn = false, applyPosted = false;
    ShaderParams previewParams;
    // Magnification API
    HMODULE mag = nullptr;
    MagVoidFn magInit = nullptr, magUninit = nullptr;
    MagEffectFn magSet = nullptr, magGet = nullptr;
    bool magOn = false;
    float matrix[5][5] = {};
    // gamma ramps per screen ("\\.\DISPLAY1")
    std::map<std::wstring, std::vector<WORD>> original;   // what was there before we changed it
    std::map<std::wstring, std::vector<WORD>> applied;    // what we set
    std::set<std::wstring> refused;                       // screens that don't take a ramp (HDR, some USB screens)
    bool wantRamp = false;
    uint16_t ramp[3][256] = {};
    bool softened = false;                                // Windows only accepted a softer ramp
    // games
    bool gameRunning[kShaderGames] = {};
    bool anyGame = false;
    std::vector<std::string> customGames;
    // status
    std::string showing, hotkeyProblem, lastStatus;
    std::vector<std::string> problems;
    std::deque<double> overrides;                         // when something else changed our colors
    bool keysPaused = false;
    unsigned accent = 0xE5383B;
    HFONT osdFont = nullptr;
    UINT osdFontDpi = 0;
    std::wstring osdText;
};
Host g_h;

void AddProblem(const std::string& p) {
    if (std::find(g_h.problems.begin(), g_h.problems.end(), p) == g_h.problems.end()) g_h.problems.push_back(p);
}

std::vector<WORD> IdentityRamp() {
    std::vector<WORD> v(768);
    for (int c = 0; c < 3; c++)
        for (int i = 0; i < 256; i++) v[c * 256 + i] = (WORD)(i * 257);
    return v;
}

bool RampsClose(const std::vector<WORD>& a, const std::vector<WORD>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (std::abs((int)a[i] - (int)b[i]) > 600) return false;
    return true;
}

// ---- saved originals (so a crash can't leave the screen changed for good)
void SaveRampBackup() {
    std::string out;
    for (auto& kv : g_h.original) {
        out += U(kv.first) + "=";
        for (WORD w : kv.second) out += Fmt("%04X", (unsigned)w);
        out += "\n";
    }
    if (out.empty()) DeleteFileW(DataPath(L"shader-gamma-backup.txt").c_str());
    else WriteFileBytes(DataPath(L"shader-gamma-backup.txt"), out);
}

void LoadRampBackup() {
    std::string t;
    if (!ReadFileBytes(DataPath(L"shader-gamma-backup.txt"), t)) return;
    for (auto& raw : Split(t, '\n')) {
        std::string line = Trim(raw);
        size_t eq = line.find('=');
        if (eq == std::string::npos || line.size() - eq - 1 != 768 * 4) continue;
        std::vector<WORD> v(768);
        bool ok = true;
        for (int i = 0; i < 768 && ok; i++) {
            char* end = nullptr;
            std::string h = line.substr(eq + 1 + i * 4, 4);
            v[i] = (WORD)strtoul(h.c_str(), &end, 16);
            ok = end && *end == 0;
        }
        if (ok) g_h.original[W(line.substr(0, eq))] = v;
    }
}

// ---- screens
BOOL CALLBACK EnumScreen(HMONITOR m, HDC, LPRECT, LPARAM lp) {
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(m, &mi)) {
        auto* v = (std::vector<std::wstring>*)lp;
        if (std::find(v->begin(), v->end(), mi.szDevice) == v->end()) v->push_back(mi.szDevice);
    }
    return TRUE;
}

std::vector<std::wstring> Screens() {
    std::vector<std::wstring> v;
    EnumDisplayMonitors(nullptr, nullptr, EnumScreen, (LPARAM)&v);
    return v;
}

HDC ScreenDC(const std::wstring& dev) {
    HDC dc = CreateDCW(dev.c_str(), nullptr, nullptr, nullptr);
    if (!dc) dc = CreateDCW(L"DISPLAY", dev.c_str(), nullptr, nullptr);
    return dc;
}

// Windows refuses ramps that change the picture "too much" until GdiIcmGammaRange is set and the PC
// restarts. Then use the strongest version it accepts.
bool TrySetRamp(HDC dc, std::vector<WORD>* used) {
    for (float k : {1.f, 0.75f, 0.5f, 0.3f}) {
        std::vector<WORD> v(768);
        for (int c = 0; c < 3; c++)
            for (int i = 0; i < 256; i++) {
                double id = i * 257.0;
                v[c * 256 + i] = (WORD)std::lround(id + k * ((double)g_h.ramp[c][i] - id));
            }
        if (SetDeviceGammaRamp(dc, v.data())) {
            *used = v;
            if (k < 1.f) g_h.softened = true;
            return true;
        }
    }
    return false;
}

void ApplyRamps(bool want) {
    bool originalsChanged = false;
    if (want) {
        g_h.softened = false;
        g_h.refused.clear();
        std::vector<WORD> target(768);
        for (int c = 0; c < 3; c++)
            for (int i = 0; i < 256; i++) target[c * 256 + i] = g_h.ramp[c][i];
        for (auto& dev : Screens()) {
            HDC dc = ScreenDC(dev);
            if (!dc) { g_h.refused.insert(dev); continue; }
            if (!g_h.original.count(dev)) {
                std::vector<WORD> cur(768);
                // A ramp that's already ours was left by an earlier run: the normal one is the original.
                if (!GetDeviceGammaRamp(dc, cur.data()) || RampsClose(cur, target)) cur = IdentityRamp();
                g_h.original[dev] = cur;
                originalsChanged = true;
            }
            std::vector<WORD> used;
            if (TrySetRamp(dc, &used)) g_h.applied[dev] = used;
            else { g_h.applied.erase(dev); g_h.refused.insert(dev); }
            DeleteDC(dc);
        }
        if (!g_h.refused.empty())
            AddProblem(Fmt("Brightness, contrast and color temperature didn't work on %d screen%s. That happens with HDR "
                           "turned on and on some USB or wireless screens.",
                           (int)g_h.refused.size(), g_h.refused.size() == 1 ? "" : "s"));
    } else {
        for (auto& kv : g_h.original) {
            HDC dc = ScreenDC(kv.first);
            if (!dc) continue;
            SetDeviceGammaRamp(dc, kv.second.data());
            DeleteDC(dc);
        }
        originalsChanged = !g_h.original.empty();
        g_h.original.clear();
        g_h.applied.clear();
        g_h.refused.clear();
        g_h.softened = false;
    }
    if (originalsChanged) SaveRampBackup();
}

// ---- color matrix
bool LoadMag() {
    if (g_h.mag) return g_h.magInit && g_h.magUninit && g_h.magSet;
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    g_h.mag = LoadLibraryW((std::wstring(sys) + L"\\Magnification.dll").c_str());
    if (!g_h.mag) return false;
    g_h.magInit = (MagVoidFn)(void*)GetProcAddress(g_h.mag, "MagInitialize");
    g_h.magUninit = (MagVoidFn)(void*)GetProcAddress(g_h.mag, "MagUninitialize");
    g_h.magSet = (MagEffectFn)(void*)GetProcAddress(g_h.mag, "MagSetFullscreenColorEffect");
    g_h.magGet = (MagEffectFn)(void*)GetProcAddress(g_h.mag, "MagGetFullscreenColorEffect");
    return g_h.magInit && g_h.magUninit && g_h.magSet;
}

void ApplyMatrix(bool want, const float m[5][5]) {
    if (!want) {
        if (g_h.magOn) {
            MagColorEffect id{};
            for (int i = 0; i < 5; i++) id.transform[i][i] = 1.f;
            g_h.magSet(&id);
            g_h.magUninit();
            g_h.magOn = false;
        }
        return;
    }
    if (!LoadMag()) {
        AddProblem("Saturation, Vibrance and Hue need the Windows Magnification feature, which isn't on this PC.");
        return;
    }
    if (!g_h.magOn) {
        g_h.magOn = g_h.magInit() != FALSE;
        if (!g_h.magOn) {
            AddProblem("Windows didn't allow Saturation, Vibrance and Hue right now. If Windows Magnifier is open, close it.");
            return;
        }
    }
    MagColorEffect e;
    memcpy(e.transform, m, sizeof(e.transform));
    if (!g_h.magSet(&e)) {
        AddProblem("Windows refused the Saturation / Vibrance / Hue change.");
        return;
    }
    memcpy(g_h.matrix, m, sizeof(g_h.matrix));
}

// ---- status for the app (shader-status.txt) + a nudge so its page refreshes
void NotifyApp() {
    if (HWND app = FindWindowW(kMainClass, nullptr)) PostMessageW(app, WM_APP_SHADER, 0, 0);
}

void WriteStatus() {
    std::string s = "showing=" + g_h.showing + "\n";
    for (auto& p : g_h.problems) s += "problem=" + p + "\n";
    if (!g_h.hotkeyProblem.empty()) s += "problem=" + g_h.hotkeyProblem + "\n";
    double now = NowSeconds();
    while (!g_h.overrides.empty() && now - g_h.overrides.front() > 120) g_h.overrides.pop_front();
    if (g_h.overrides.size() >= 6)
        s += "problem=Another app keeps changing your screen colors (for example Night light, f.lux or a graphics-driver "
             "color setting). Turn it off while you use Shaders.\n";
    if (g_h.softened) s += "restart=1\n";
    if (s == g_h.lastStatus) return;
    g_h.lastStatus = s;
    WriteFileBytes(DataPath(L"shader-status.txt"), s);
    NotifyApp();
}

// ---- what to show
void ApplyNow() {
    g_h.problems.clear();
    ShaderParams eff;
    std::string label;
    bool on;
    if (g_h.previewActive) {
        on = g_h.previewOn;
        eff = g_h.previewParams;
        label = g_h.state.preset.empty() ? std::string("Your settings") : g_h.state.preset;
    } else {
        on = EffectiveShader(g_h.state, g_h.gameRunning, g_h.anyGame, &eff, &label);
    }
    float m[5][5];
    BuildColorMatrix(eff, m);
    BuildGammaRamp(eff, g_h.ramp);
    g_h.wantRamp = on && !RampIsIdentity(g_h.ramp);
    ApplyMatrix(on && !MatrixIsIdentity(m), m);
    ApplyRamps(g_h.wantRamp);
    g_h.showing = on ? label : "";
    WriteStatus();
}

// Something (a game going fullscreen, sleep, Night light, a driver) can reset the colors: put them back.
void Verify() {
    if (g_h.magOn && g_h.magGet) {
        MagColorEffect cur{};
        bool differs = false;
        if (g_h.magGet(&cur))
            for (int i = 0; i < 5 && !differs; i++)
                for (int j = 0; j < 5; j++)
                    if (std::fabs(cur.transform[i][j] - g_h.matrix[i][j]) > 1e-3f) { differs = true; break; }
        if (differs) {
            MagColorEffect e;
            memcpy(e.transform, g_h.matrix, sizeof(e.transform));
            g_h.magSet(&e);
            g_h.overrides.push_back(NowSeconds());
        }
    }
    if (!g_h.wantRamp) return;
    bool newScreen = false;
    for (auto& dev : Screens()) {
        auto it = g_h.applied.find(dev);
        if (it == g_h.applied.end()) {
            if (!g_h.refused.count(dev)) newScreen = true;   // plugged in since: set it up
            continue;
        }
        HDC dc = ScreenDC(dev);
        if (!dc) continue;
        std::vector<WORD> cur(768);
        if (GetDeviceGammaRamp(dc, cur.data()) && !RampsClose(cur, it->second)) {
            SetDeviceGammaRamp(dc, it->second.data());
            g_h.overrides.push_back(NowSeconds());
        }
        DeleteDC(dc);
    }
    if (newScreen) ApplyRamps(true);
}

// ---- games
void PollGames(bool force) {
    const ShaderState& s = g_h.state;
    bool need = s.enabled;
    bool perGame = false;
    for (auto& gp : s.gamePreset) if (!gp.empty()) perGame = true;
    need = need && (s.onlyInGames || perGame);
    bool run[kShaderGames] = {};
    bool any = false;
    if (need) {
        for (auto& p : ListProcesses()) {
            for (int i = 0; i < kShaderGames; i++)
                if (p.exe.rfind(ShaderGameExe(i), 0) == 0) run[i] = true;
            for (auto& cg : g_h.customGames)
                if (!cg.empty() && p.exe == W(cg)) any = true;
        }
        for (bool r : run) any = any || r;
    }
    bool changed = any != g_h.anyGame;
    for (int i = 0; i < kShaderGames; i++) changed = changed || run[i] != g_h.gameRunning[i];
    memcpy(g_h.gameRunning, run, sizeof(run));
    g_h.anyGame = any;
    if (changed || force) ApplyNow();
}

// ---- on-screen notice for the hotkeys
UINT DpiFor(HMONITOR mon) {
    typedef HRESULT(WINAPI * GetDpiForMonitorFn)(HMONITOR, int, UINT*, UINT*);
    static GetDpiForMonitorFn fn = [] {
        HMODULE m = LoadLibraryW(L"shcore.dll");
        return m ? (GetDpiForMonitorFn)(void*)GetProcAddress(m, "GetDpiForMonitor") : nullptr;
    }();
    UINT x = 96, y = 96;
    if (fn && SUCCEEDED(fn(mon, 0 /*MDT_EFFECTIVE_DPI*/, &x, &y))) return x;
    return 96;
}

LRESULT CALLBACK OsdProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r;
        GetClientRect(h, &r);
        HBRUSH bg = CreateSolidBrush(RGB(16, 16, 18));
        FillRect(dc, &r, bg);
        DeleteObject(bg);
        int unit = MulDiv(1, (int)g_h.osdFontDpi, 96);
        RECT bar = {0, 0, std::max(3, 5 * unit), r.bottom};
        unsigned a = g_h.accent;
        HBRUSH ab = CreateSolidBrush(RGB((a >> 16) & 255, (a >> 8) & 255, a & 255));
        FillRect(dc, &bar, ab);
        DeleteObject(ab);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(242, 242, 242));
        HGDIOBJ old = SelectObject(dc, g_h.osdFont);
        RECT tr = r;
        tr.left += MulDiv(20, (int)g_h.osdFontDpi, 96);
        DrawTextW(dc, g_h.osdText.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        SelectObject(dc, old);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_TIMER:
        KillTimer(h, 1);
        ShowWindow(h, SW_HIDE);
        return 0;
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    default: break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void ShowOsd(const std::wstring& text) {
    HWND fg = GetForegroundWindow();
    HMONITOR mon = fg ? MonitorFromWindow(fg, MONITOR_DEFAULTTOPRIMARY) : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return;
    UINT dpi = DpiFor(mon);
    if (!g_h.osdFont || g_h.osdFontDpi != dpi) {
        if (g_h.osdFont) DeleteObject(g_h.osdFont);
        g_h.osdFont = CreateFontW(-MulDiv(15, (int)dpi, 72), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                  CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        g_h.osdFontDpi = dpi;
    }
    if (!g_h.osd) {
        g_h.osd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kOsdClass, L"",
                                  WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, g_h.inst, nullptr);
        if (!g_h.osd) return;
        SetLayeredWindowAttributes(g_h.osd, 0, 235, LWA_ALPHA);
    }
    g_h.osdText = text;
    HDC sdc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(sdc, g_h.osdFont);
    SIZE sz{};
    GetTextExtentPoint32W(sdc, text.c_str(), (int)text.size(), &sz);
    SelectObject(sdc, old);
    ReleaseDC(nullptr, sdc);
    int w = sz.cx + MulDiv(40, (int)dpi, 96), hgt = sz.cy + MulDiv(22, (int)dpi, 96);
    int x = mi.rcMonitor.left + ((mi.rcMonitor.right - mi.rcMonitor.left) - w) / 2;
    int y = mi.rcMonitor.top + MulDiv(48, (int)dpi, 96);
    SetWindowPos(g_h.osd, HWND_TOPMOST, x, y, w, hgt, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    int rad = MulDiv(16, (int)dpi, 96);
    SetWindowRgn(g_h.osd, CreateRoundRectRgn(0, 0, w + 1, hgt + 1, rad, rad), TRUE);
    InvalidateRect(g_h.osd, nullptr, TRUE);
    UpdateWindow(g_h.osd);
    SetTimer(g_h.osd, 1, 1600, nullptr);
}

// ---- hotkeys
void RegisterKeys() {
    UnregisterHotKey(g_h.wnd, kHkToggle);
    UnregisterHotKey(g_h.wnd, kHkNext);
    g_h.hotkeyProblem.clear();
    if (g_h.keysPaused || !g_h.state.used) return;
    struct { int id, vk, mods; } keys[] = {{kHkToggle, g_h.state.hkToggleVk, g_h.state.hkToggleMods},
                                           {kHkNext, g_h.state.hkNextVk, g_h.state.hkNextMods}};
    for (auto& k : keys) {
        if (!k.vk) continue;
        if (!RegisterHotKey(g_h.wnd, k.id, (UINT)(k.mods & 7) | MOD_NOREPEAT, (UINT)k.vk)) {
            if (!g_h.hotkeyProblem.empty()) g_h.hotkeyProblem += " ";
            g_h.hotkeyProblem += "The Shaders hotkey " + HotkeyLabel(k.vk, k.mods) +
                                 " is already used by another app or another XXX-TOOLS hotkey - pick a different one.";
        }
    }
}

void ToggleFromHotkey() {
    {
        IniLock lk;
        ShaderState s = ReadState();
        s.enabled = !s.enabled;
        s.used = true;
        WriteState(s);
        g_h.state = s;
    }
    g_h.previewActive = false;
    PollGames(false);
    ApplyNow();
    NotifyApp();
    if (!g_h.state.enabled) ShowOsd(L"Shader OFF");
    else if (g_h.showing.empty()) ShowOsd(L"Shader ON - waiting for a game");
    else ShowOsd(L"Shader ON: " + W(g_h.showing));
}

void NextPresetFromHotkey() {
    {
        IniLock lk;
        ShaderState s = ReadState();
        std::vector<std::string> names = AllShaderPresetNames(s);
        if (names.empty()) return;
        size_t next = 0;
        for (size_t i = 0; i < names.size(); i++)
            if (IEquals(names[i], s.preset)) { next = (i + 1) % names.size(); break; }
        const ShaderPreset* p = FindShaderPreset(s, names[next]);
        if (!p) return;
        s.preset = p->name;
        s.params = p->p;
        s.enabled = true;
        s.used = true;
        WriteState(s);
        g_h.state = s;
    }
    g_h.previewActive = false;
    PollGames(false);
    ApplyNow();
    NotifyApp();
    ShowOsd(L"Shader: " + W(g_h.showing.empty() ? g_h.state.preset : g_h.showing));
}

void Reload() {
    {
        IniLock lk;
        g_h.state = ReadState();
    }
    LoadSettings();   // games added in Settings and the theme's accent color (read only: this process never saves them)
    {
        std::lock_guard<std::recursive_mutex> lk(CfgMutex());
        g_h.customGames = Cfg().customGames;
        g_h.accent = ParseHex(Cfg().themeAccent, 0xE5383B);
    }
    g_h.previewActive = false;
    if (!g_h.state.used) { PostQuitMessage(0); return; }
    RegisterKeys();
    PollGames(true);
}

void Tick() {
    // "Keep working when XXX-TOOLS is closed" is off: stop once the app is gone.
    if (!g_h.state.keepRunning && NowSeconds() - g_h.started > 15 && !FindWindowW(kMainClass, nullptr)) {
        PostQuitMessage(0);
        return;
    }
    PollGames(false);
    Verify();
    WriteStatus();
}

LRESULT CALLBACK HostProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_COPYDATA: {
        auto* cd = (const COPYDATASTRUCT*)lp;
        if (!cd || cd->cbData > 4096 || (cd->cbData && !cd->lpData)) return FALSE;
        if (cd->dwData == kCopyPreview) {
            std::string s((const char*)cd->lpData, cd->cbData);
            g_h.previewOn = !s.empty() && s[0] == '1';
            size_t semi = s.find(';');
            g_h.previewParams = ParseParams(semi == std::string::npos ? std::string() : s.substr(semi + 1));
            g_h.previewActive = true;
        } else if (cd->dwData == kCopyEndPreview) {
            g_h.previewActive = false;
        } else return FALSE;
        if (!g_h.applyPosted) { g_h.applyPosted = true; PostMessageW(h, WM_HOST_APPLY, 0, 0); }   // the app doesn't wait for the screen
        return TRUE;
    }
    case WM_HOST_APPLY:
        g_h.applyPosted = false;
        ApplyNow();
        return 0;
    case WM_HOST_RELOAD:
        Reload();
        return 0;
    case WM_HOST_QUIT:
        PostQuitMessage(0);
        return 0;
    case WM_HOST_PAUSE_KEYS:
        g_h.keysPaused = wp != 0;
        RegisterKeys();
        return 0;
    case WM_HOTKEY:
        if (wp == kHkToggle) ToggleFromHotkey();
        else if (wp == kHkNext) NextPresetFromHotkey();
        return 0;
    case WM_DISPLAYCHANGE:
        SetTimer(h, 2, 1500, nullptr);   // screens changed: set everything up again shortly
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) SetTimer(h, 2, 3000, nullptr);
        return TRUE;
    case WM_TIMER:
        if (wp == 1) Tick();
        else if (wp == 2) {
            KillTimer(h, 2);
            g_h.applied.clear();
            ApplyNow();
        }
        return 0;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_CLOSE:
        PostQuitMessage(0);
        return 0;
    default: break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// ================================================================== the app's side
std::atomic<bool> g_changedOutside{false};
std::atomic<bool> g_infoDirty{true};
std::mutex g_syncMutex;

void SendCopy(ULONG_PTR kind, const std::string& data) {
    HWND h = FindHost();
    if (!h) return;
    COPYDATASTRUCT cd{};
    cd.dwData = kind;
    cd.cbData = (DWORD)data.size();
    cd.lpData = (void*)data.data();
    DWORD_PTR res = 0;
    SendMessageTimeoutW(h, WM_COPYDATA, (WPARAM)g_mainWnd, (LPARAM)&cd, SMTO_ABORTIFHUNG | SMTO_NORMAL, 250, &res);
}

bool StartHost() {
    std::wstring exe = ExePath();
    std::wstring cmd = L"\"" + exe + L"\" --shader-host";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    // Outside the app's job (if any), so the helper keeps running when the app is closed.
    BOOL ok = CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, FALSE, CREATE_BREAKAWAY_FROM_JOB, nullptr, nullptr, &si, &pi);
    if (!ok) {
        std::wstring cmd2 = cmd;
        ok = CreateProcessW(exe.c_str(), &cmd2[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi);
    }
    if (ok) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    Log("Shaders: %s the background helper", ok ? "started" : "couldn't start");
    return ok != FALSE;
}

bool HostIsCurrent(HWND h) {
    wchar_t title[128] = {};
    GetWindowTextW(h, title, 128);
    if (HostTitle() != title) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    std::wstring img = ProcessImage(pid);
    return !img.empty() && _wcsicmp(img.c_str(), ExePath().c_str()) == 0;
}

// Windows limits how far a gamma ramp may move from normal unless this is set (read when Windows starts).
void EnableFullGammaRange() {
    const std::wstring key = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ICM";
    DWORD v = 0;
    if (RegGetDword(HKEY_LOCAL_MACHINE, key, L"GdiIcmGammaRange", v) && v == 256) return;
    if (backup::SetDword("shader", HKEY_LOCAL_MACHINE, key, L"GdiIcmGammaRange", 256))
        Log("Shaders: allowed the full brightness / gamma range (GdiIcmGammaRange = 256, works after the next restart)");
}

// The "start after a restart" task: runs the helper when you sign in, as administrator like the app.
void EnsureHostTask(bool want) {
    static std::mutex m;
    std::lock_guard<std::mutex> lk(m);
    static int done = -1;
    if (done == (want ? 1 : 0)) return;
    std::wstring exe = ExePath();
    RunResult q = RunHidden(L"schtasks.exe /query /tn \"" + std::wstring(kHostTask) + L"\" /xml", 15000);
    bool exists = q.started && !q.timedOut && q.exitCode == 0;
    std::string xml = ToLower(q.output);
    bool ours = exists && xml.find(ToLower(U(exe))) != std::string::npos && xml.find("--shader-host") != std::string::npos;
    if (want && !ours) {
        std::string script =
            "$ErrorActionPreference='Stop'\n"
            "try {\n"
            "$a = New-ScheduledTaskAction -Execute " + PsQuoteU(U(exe)) + " -Argument '--shader-host'\n"
            "$t = New-ScheduledTaskTrigger -AtLogOn -User \"$env:USERDOMAIN\\$env:USERNAME\"\n"
            "$t.Delay = 'PT10S'\n"
            "$p = New-ScheduledTaskPrincipal -UserId \"$env:USERDOMAIN\\$env:USERNAME\" -LogonType Interactive -RunLevel Highest\n"
            "$s = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit ([TimeSpan]::Zero)\n"
            "Register-ScheduledTask -TaskName 'XXX-TOOLS Shaders' -Action $a -Trigger $t -Principal $p -Settings $s -Force | Out-Null\n"
            "'OK' } catch { 'ERR ' + $_.Exception.Message }\n";
        RunResult r = RunPowerShell(script, 60000);
        bool ok = r.started && r.output.find("OK") != std::string::npos;
        Log("Shaders: start-after-restart task %s", ok ? "set up" : ("NOT set up: " + Trim(r.output)).c_str());
        if (ok) done = 1;
    } else if (!want && exists) {
        RunResult r = RunHidden(L"schtasks.exe /delete /tn \"" + std::wstring(kHostTask) + L"\" /f", 15000);
        Log("Shaders: start-after-restart task removed (%s)", r.exitCode == 0 ? "ok" : "failed");
        if (r.exitCode == 0) done = 0;
    } else {
        done = want ? 1 : 0;
    }
}

} // namespace

// ================================================================== public
int RunShaderHost() {
    HANDLE mtx = CreateMutexW(nullptr, TRUE, kHostMutex);
    if (!mtx) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {   // one helper is enough
        CloseHandle(mtx);
        return 0;
    }
    g_h.inst = GetModuleHandleW(nullptr);
    g_h.started = NowSeconds();
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = HostProc;
    wc.hInstance = g_h.inst;
    wc.lpszClassName = kHostClass;
    RegisterClassExW(&wc);
    WNDCLASSEXW oc{};
    oc.cbSize = sizeof(oc);
    oc.lpfnWndProc = OsdProc;
    oc.hInstance = g_h.inst;
    oc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    oc.lpszClassName = kOsdClass;
    RegisterClassExW(&oc);
    // A hidden top-level window (not message-only), so it hears about screen and power changes.
    g_h.wnd = CreateWindowExW(WS_EX_TOOLWINDOW, kHostClass, HostTitle().c_str(), WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, g_h.inst, nullptr);
    if (!g_h.wnd) {
        ReleaseMutex(mtx);
        CloseHandle(mtx);
        return 1;
    }
    Log("Shaders: background helper %s started", SP_APP_VERSION);
    LoadRampBackup();
    Reload();
    SetTimer(g_h.wnd, 1, 2000, nullptr);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    // Put the normal colors back.
    float identity[5][5] = {};
    for (int i = 0; i < 5; i++) identity[i][i] = 1.f;
    ApplyMatrix(false, identity);
    ApplyRamps(false);
    UnregisterHotKey(g_h.wnd, kHkToggle);
    UnregisterHotKey(g_h.wnd, kHkNext);
    DeleteFileW(DataPath(L"shader-status.txt").c_str());
    if (g_h.osd) DestroyWindow(g_h.osd);
    DestroyWindow(g_h.wnd);
    g_h.wnd = nullptr;
    NotifyApp();
    Log("Shaders: background helper stopped");
    ReleaseMutex(mtx);
    CloseHandle(mtx);
    return 0;
}

ShaderState LoadShaderState() {
    IniLock lk;
    return ReadState();
}

bool SaveShaderState(const ShaderState& s) {
    bool ok;
    {
        IniLock lk;
        ok = WriteState(s);
    }
    if (HWND h = FindHost()) PostMessageW(h, WM_HOST_RELOAD, 0, 0);
    g_infoDirty = true;
    return ok;
}

void ShaderLivePreview(const ShaderParams& p, bool on) { SendCopy(kCopyPreview, std::string(on ? "1" : "0") + ";" + SerializeParams(p)); }
void ShaderEndLivePreview() { SendCopy(kCopyEndPreview, "end"); }

void ShaderSync() {
    std::lock_guard<std::mutex> lk(g_syncMutex);
    ShaderState s = LoadShaderState();
    HWND h = FindHost();
    if (s.used) {
        EnableFullGammaRange();
        if (h && !HostIsCurrent(h)) {   // an older version's helper: replace it
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            HANDLE ph = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
            PostMessageW(h, WM_HOST_QUIT, 0, 0);
            if (ph) {
                WaitForSingleObject(ph, 4000);
                CloseHandle(ph);
            }
            h = nullptr;
        }
        if (!h) StartHost();
        bool wantTask = s.startWithWindows && s.keepRunning;
        std::thread([wantTask] { EnsureHostTask(wantTask); }).detach();
    } else if (h) {
        PostMessageW(h, WM_HOST_QUIT, 0, 0);
    }
    g_infoDirty = true;
}

bool ShaderStateChangedOutside() { return g_changedOutside.exchange(false); }

ShaderHostInfo GetShaderHostInfo() {
    static ShaderHostInfo cache;
    static double last = -100;
    double now = NowSeconds();
    if (!g_infoDirty.exchange(false) && now - last < 1.0) return cache;
    last = now;
    ShaderHostInfo info;
    info.running = FindHost() != nullptr;
    std::string t;
    if (info.running && ReadFileBytes(DataPath(L"shader-status.txt"), t)) {
        for (auto& raw : Split(t, '\n')) {
            std::string line = Trim(raw);
            if (line.rfind("showing=", 0) == 0) info.showing = line.substr(8);
            else if (line.rfind("problem=", 0) == 0) info.problems.push_back(line.substr(8));
            else if (line == "restart=1") info.restartForStrongChanges = true;
        }
    }
    cache = info;
    return info;
}

void ShaderPauseHotkeys(bool pause) {
    if (HWND h = FindHost()) PostMessageW(h, WM_HOST_PAUSE_KEYS, pause ? 1 : 0, 0);
}

void internal::NoteShaderChangedOutside() {
    g_changedOutside = true;
    g_infoDirty = true;
}

void internal::ShaderAppClosing() {
    ShaderState s = LoadShaderState();
    if (!s.keepRunning)
        if (HWND h = FindHost()) PostMessageW(h, WM_HOST_QUIT, 0, 0);
}

} // namespace sp
