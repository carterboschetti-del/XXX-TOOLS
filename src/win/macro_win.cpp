// Macros: record keyboard/mouse, edit steps, play them back.
// Recording only happens between "Record" and "Stop", only on this PC, and the
// hooks are removed as soon as recording stops.
#include "winutil.h"
#include "../core/input.h"
#include "../core/settings.h"
#include <thread>
#include <set>
#include <algorithm>

#ifndef MAPVK_VK_TO_VSC_EX
#define MAPVK_VK_TO_VSC_EX 4
#endif

namespace sp {

using namespace win;

bool IsProtectedGameWindow(HWND fg);

namespace {

// ------------------------------------------------------------------ files
std::wstring MacroDir() {
    std::wstring d = JoinPath(W(AppDataDir()), L"macros");
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}

std::string SafeName(const std::string& in) {
    std::string out;
    for (unsigned char c : in) {
        if (c < 32 || strchr("\\/:*?\"<>|", c)) continue;
        out += (char)c;
    }
    out = Trim(out);
    while (!out.empty() && out.back() == '.') out.pop_back();
    if (out.size() > 60) out = out.substr(0, 60);
    return out.empty() ? std::string("Macro") : out;
}

std::wstring MacroPath(const std::string& name) { return JoinPath(MacroDir(), W(SafeName(name)) + L".spm"); }

// ------------------------------------------------------------------ recording
std::mutex g_recM;
std::vector<MacroStep> g_rec;
std::atomic<bool> g_recording{false};
DWORD g_recThread = 0;
HHOOK g_kbHook = nullptr, g_msHook = nullptr;
DWORD g_lastTime = 0;
bool g_firstEvent = true;
std::set<int> g_keysDown;
std::set<int> g_ignoreVks;
bool g_recMoves = false;
DWORD g_lastMove = 0;
bool g_haveFinished = false;
Macro g_finished;
std::string g_recTarget;   // macro that receives the recording (the selected one)

void AddStep(MacroStep s, DWORD time) {
    std::lock_guard<std::mutex> lk(g_recM);
    if (g_rec.size() >= 50000) return;
    s.delayMs = g_firstEvent ? 0 : (int)(time - g_lastTime);
    if (s.delayMs < 0) s.delayMs = 0;
    g_firstEvent = false;
    g_lastTime = time;
    g_rec.push_back(s);
}

bool OverOurWindow(POINT pt) {
    HWND h = WindowFromPoint(pt);
    return h && g_mainWnd && GetAncestor(h, GA_ROOT) == g_mainWnd;
}

LRESULT CALLBACK KbProc(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION) {
        auto* k = (KBDLLHOOKSTRUCT*)l;
        int vk = (int)k->vkCode;
        bool injected = (k->flags & LLKHF_INJECTED) != 0;
        bool ours = g_mainWnd && GetForegroundWindow() == g_mainWnd;
        if (!injected && !ours && !g_ignoreVks.count(vk)) {
            bool down = (w == WM_KEYDOWN || w == WM_SYSKEYDOWN);
            MacroStep s;
            s.key = vk;
            if (down) {
                if (!g_keysDown.count(vk)) {   // ignore auto-repeat
                    g_keysDown.insert(vk);
                    s.type = StepType::KeyDown;
                    AddStep(s, k->time);
                }
            } else if (g_keysDown.count(vk)) {
                g_keysDown.erase(vk);
                s.type = StepType::KeyUp;
                AddStep(s, k->time);
            }
            RequestRedraw();
        }
    }
    return CallNextHookEx(g_kbHook, code, w, l);
}

LRESULT CALLBACK MsProc(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION) {
        auto* m = (MSLLHOOKSTRUCT*)l;
        if (!(m->flags & LLMHF_INJECTED) && !OverOurWindow(m->pt)) {
            MacroStep s;
            s.x = m->pt.x;
            s.y = m->pt.y;
            bool add = true;
            switch (w) {
            case WM_LBUTTONDOWN: s.type = StepType::MouseDown; s.button = 0; break;
            case WM_LBUTTONUP: s.type = StepType::MouseUp; s.button = 0; break;
            case WM_RBUTTONDOWN: s.type = StepType::MouseDown; s.button = 1; break;
            case WM_RBUTTONUP: s.type = StepType::MouseUp; s.button = 1; break;
            case WM_MBUTTONDOWN: s.type = StepType::MouseDown; s.button = 2; break;
            case WM_MBUTTONUP: s.type = StepType::MouseUp; s.button = 2; break;
            case WM_MOUSEWHEEL: s.type = StepType::Scroll; s.amount = (short)HIWORD(m->mouseData); break;
            case WM_MOUSEMOVE:
                add = g_recMoves && (m->time - g_lastMove >= 16);
                if (add) { s.type = StepType::MoveTo; g_lastMove = m->time; }
                break;
            default: add = false;
            }
            if (add) { AddStep(s, m->time); RequestRedraw(); }
        }
    }
    return CallNextHookEx(g_msHook, code, w, l);
}

// Turn "down, up" pairs into single "press"/"click" steps so the list is easy to read.
std::vector<MacroStep> Simplify(const std::vector<MacroStep>& in) {
    std::vector<MacroStep> out;
    for (size_t i = 0; i < in.size(); i++) {
        const MacroStep& a = in[i];
        if (i + 1 < in.size()) {
            const MacroStep& b = in[i + 1];
            if (a.type == StepType::KeyDown && b.type == StepType::KeyUp && a.key == b.key) {
                MacroStep s = a;
                s.type = StepType::KeyPress;
                s.holdMs = b.delayMs;
                out.push_back(s);
                i++;
                continue;
            }
            if (a.type == StepType::MouseDown && b.type == StepType::MouseUp && a.button == b.button &&
                std::abs(a.x - b.x) <= 3 && std::abs(a.y - b.y) <= 3) {
                MacroStep s = a;
                s.type = StepType::Click;
                s.holdMs = b.delayMs;
                out.push_back(s);
                i++;
                continue;
            }
        }
        out.push_back(a);
    }
    return out;
}

// ------------------------------------------------------------------ playback
std::mutex g_playM;
MacroStatus g_status;
std::atomic<bool> g_playing{false};
HANDLE g_playStop = nullptr;

void SendKey(int vk, bool up) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    UINT sc = MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_VSC_EX);
    if (sc) {
        in.ki.wScan = (WORD)(sc & 0xFF);
        in.ki.dwFlags = KEYEVENTF_SCANCODE;
        if ((sc & 0xFF00) == 0xE000 || (sc & 0xFF00) == 0xE100) in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    } else {
        in.ki.wVk = (WORD)vk;
    }
    if (up) in.ki.dwFlags |= KEYEVENTF_KEYUP;
    SendInput(1, &in, sizeof(INPUT));
}

void SendMouseButton(int button, bool up) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    if (button == 1) in.mi.dwFlags = up ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_RIGHTDOWN;
    else if (button == 2) in.mi.dwFlags = up ? MOUSEEVENTF_MIDDLEUP : MOUSEEVENTF_MIDDLEDOWN;
    else in.mi.dwFlags = up ? MOUSEEVENTF_LEFTUP : MOUSEEVENTF_LEFTDOWN;
    SendInput(1, &in, sizeof(INPUT));
}

thread_local bool g_waitedThisRound = false;   // did the current playback round pause at all?

bool WaitMs(double ms) {   // false if stopped
    DWORD w = ms <= 0 ? 0 : (DWORD)(ms + 0.5);
    if (w > 0) g_waitedThisRound = true;
    return WaitForSingleObject(g_playStop, w) != WAIT_OBJECT_0;
}

void SetPlayStatus(int loop, int loops, int step, int steps, bool paused, const std::string& reason) {
    {
        std::lock_guard<std::mutex> lk(g_playM);
        g_status.playing = g_playing;
        g_status.loop = loop;
        g_status.loops = loops;
        g_status.step = step;
        g_status.steps = steps;
        g_status.paused = paused;
        g_status.pauseReason = reason;
    }
    RequestRedraw();
}

void PlayThread(Macro m, int repeatMode, int count, float speed, bool safety) {
    std::set<int> heldKeys, heldButtons;
    int loops = repeatMode == 1 ? 0 : std::max(1, count);
    double lastUi = 0;
    Log("Macro \"%s\" playing (%d steps)", m.name.c_str(), (int)m.steps.size());
    bool stopped = false;
    for (int loop = 0; !stopped && (repeatMode == 1 || loop < loops); loop++) {
        g_waitedThisRound = false;
        for (size_t i = 0; i < m.steps.size() && !stopped; i++) {
            const MacroStep& s = m.steps[i];
            if (!WaitMs(s.delayMs / speed)) { stopped = true; break; }
            while (safety && IsProtectedGameWindow(GetForegroundWindow())) {
                SetPlayStatus(loop + 1, loops, (int)i + 1, (int)m.steps.size(), true,
                              "Paused: an anti-cheat game is the active window");
                if (!WaitMs(150)) { stopped = true; break; }
            }
            if (stopped) break;
            switch (s.type) {
            case StepType::KeyDown: SendKey(s.key, false); heldKeys.insert(s.key); break;
            case StepType::KeyUp: SendKey(s.key, true); heldKeys.erase(s.key); break;
            case StepType::KeyPress:
                SendKey(s.key, false);
                heldKeys.insert(s.key);
                if (!WaitMs(std::max(1, s.holdMs) / speed)) stopped = true;
                SendKey(s.key, true);
                heldKeys.erase(s.key);
                break;
            case StepType::MouseDown:
                if (s.x >= 0 && s.y >= 0) SetCursorPos(s.x, s.y);
                SendMouseButton(s.button, false);
                heldButtons.insert(s.button);
                break;
            case StepType::MouseUp:
                if (s.x >= 0 && s.y >= 0) SetCursorPos(s.x, s.y);
                SendMouseButton(s.button, true);
                heldButtons.erase(s.button);
                break;
            case StepType::Click:
                if (s.x >= 0 && s.y >= 0) SetCursorPos(s.x, s.y);
                SendMouseButton(s.button, false);
                heldButtons.insert(s.button);
                if (!WaitMs(std::max(1, s.holdMs) / speed)) stopped = true;
                SendMouseButton(s.button, true);
                heldButtons.erase(s.button);
                break;
            case StepType::MoveTo:
                if (s.x >= 0 && s.y >= 0) SetCursorPos(s.x, s.y);
                break;
            case StepType::Scroll: {
                INPUT in{};
                in.type = INPUT_MOUSE;
                in.mi.dwFlags = MOUSEEVENTF_WHEEL;
                in.mi.mouseData = (DWORD)s.amount;
                SendInput(1, &in, sizeof(INPUT));
                break;
            }
            default: break;
            }
            double t = NowSeconds();
            if (t - lastUi > 0.1) { SetPlayStatus(loop + 1, loops, (int)i + 1, (int)m.steps.size(), false, ""); lastUi = t; }
        }
        if (m.steps.empty()) break;
        // A macro with no waits at all would otherwise spin flat out and hog the CPU.
        if (!stopped && !g_waitedThisRound && !WaitMs(1)) stopped = true;
    }
    // Never leave a key or button stuck down.
    for (int k : heldKeys) SendKey(k, true);
    for (int b : heldButtons) SendMouseButton(b, true);
    g_playing = false;
    SetPlayStatus(0, 0, 0, 0, false, "");
    Log("Macro \"%s\" stopped", m.name.c_str());
}

} // namespace

// ================================================================== files API
std::vector<std::string> ListMacros() {
    std::vector<std::string> out;
    for (auto& f : ListFiles(MacroDir(), L"*.spm")) out.push_back(U(f.substr(0, f.size() - 4)));
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) { return ToLower(a) < ToLower(b); });
    return out;
}

bool SaveMacro(const Macro& m) {
    std::string text = "SMOOTHPLAY-MACRO 1\nname=" + SafeName(m.name) + "\n";
    for (auto& s : m.steps)
        text += Fmt("step %d %d %d %d %d %d %d %d\n", (int)s.type, s.key, s.button, s.x, s.y, s.delayMs, s.holdMs, s.amount);
    return WriteFileBytes(MacroPath(m.name), text);
}

bool LoadMacro(const std::string& name, Macro& out) {
    std::string text;
    if (!ReadFileBytes(MacroPath(name), text)) return false;
    out = Macro();
    out.name = SafeName(name);
    for (auto& line : Split(text, '\n')) {
        std::string l = Trim(line);
        if (l.rfind("step ", 0) != 0) continue;
        MacroStep s;
        int t = 0;
        if (sscanf(l.c_str(), "step %d %d %d %d %d %d %d %d", &t, &s.key, &s.button, &s.x, &s.y, &s.delayMs, &s.holdMs, &s.amount) >= 7) {
            if (t < 0 || t >= (int)StepType::COUNT) continue;
            s.type = (StepType)t;
            s.delayMs = std::max(0, std::min(s.delayMs, 3600000));
            s.holdMs = std::max(0, std::min(s.holdMs, 60000));
            out.steps.push_back(s);
        }
    }
    return true;
}

bool DeleteMacro(const std::string& name) { return DeleteFileW(MacroPath(name).c_str()) != 0; }

bool RenameMacro(const std::string& from, const std::string& to) {
    if (SafeName(from) == SafeName(to)) return true;
    if (FileExistsW(MacroPath(to))) return false;
    return MoveFileW(MacroPath(from).c_str(), MacroPath(to).c_str()) != 0;
}

std::string UniqueMacroName(const std::string& base) {
    std::string b = SafeName(base);
    if (!FileExistsW(MacroPath(b))) return b;
    for (int i = 2; i < 1000; i++) {
        std::string n = b + " " + std::to_string(i);
        if (!FileExistsW(MacroPath(n))) return n;
    }
    return b + " " + std::to_string(GetTickCount() % 100000);
}

// ================================================================== record / play API
void MacroStartRecording(bool recordMoves) {
    if (g_recording || g_playing) return;
    {
        std::lock_guard<std::mutex> lk(g_recM);
        g_rec.clear();
        g_firstEvent = true;
        g_keysDown.clear();
    }
    Settings c = CfgSnapshot();
    g_ignoreVks = {c.hkMacroRecVk, c.hkMacroPlayVk, c.hkClickerVk};
    g_recTarget = c.macSelected;
    g_recMoves = recordMoves;
    g_recording = true;
    std::thread([] {
        g_recThread = GetCurrentThreadId();
        MSG msg;
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
        g_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, KbProc, GetModuleHandleW(nullptr), 0);
        g_msHook = SetWindowsHookExW(WH_MOUSE_LL, MsProc, GetModuleHandleW(nullptr), 0);
        Log("Macro recording started");
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {}
        if (g_kbHook) UnhookWindowsHookEx(g_kbHook);
        if (g_msHook) UnhookWindowsHookEx(g_msHook);
        g_kbHook = g_msHook = nullptr;
        g_recording = false;
        Log("Macro recording stopped");
        RequestRedraw();
    }).detach();
    RequestRedraw();
}

bool MacroStopRecording(Macro& out) {
    if (!g_recording) return false;
    if (g_recThread) PostThreadMessageW(g_recThread, WM_QUIT, 0, 0);
    for (int i = 0; i < 50 && g_recording; i++) Sleep(10);
    std::lock_guard<std::mutex> lk(g_recM);
    out.steps = Simplify(g_rec);
    return true;
}

void MacroPlay(const Macro& m, int repeatMode, int count, float speed) {
    if (g_playing || g_recording || m.steps.empty()) return;
    if (!g_playStop) g_playStop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ResetEvent(g_playStop);
    g_playing = true;
    {
        std::lock_guard<std::mutex> lk(g_playM);
        g_status.playingName = m.name;
    }
    bool safety = CfgSnapshot().safetyLock;
    float sp = std::max(0.25f, std::min(4.f, speed));
    std::thread(PlayThread, m, repeatMode, count, sp, safety).detach();
    RequestRedraw();
}

void MacroStop() {
    if (g_playStop) SetEvent(g_playStop);
}

MacroStatus GetMacroStatus() {
    MacroStatus s;
    {
        std::lock_guard<std::mutex> lk(g_playM);
        s = g_status;
    }
    s.playing = g_playing;
    s.recording = g_recording;
    std::lock_guard<std::mutex> lk(g_recM);
    s.recordedSteps = (int)g_rec.size();
    return s;
}

void MacroHotkeyPlay() {
    if (g_playing) { MacroStop(); return; }
    Settings c = CfgSnapshot();
    Macro m;
    if (c.macSelected.empty() || !LoadMacro(c.macSelected, m) || m.steps.empty()) {
        Toast(Severity::Warning, "Pick a macro with steps on the Macros page first.");
        return;
    }
    MacroPlay(m, c.macRepeatMode, c.macRepeatCount, c.macSpeed);
}

void MacroHotkeyRecord() {
    if (!g_recording) {
        MacroStartRecording(CfgSnapshot().macRecordMoves);
        Toast(Severity::Tip, "Recording... press the record hotkey again to stop.");
        return;
    }
    Macro rec;
    if (MacroStopRecording(rec)) {
        // Recording replaces the steps of the selected macro (same as the Record button);
        // with nothing selected it becomes a new macro.
        Macro m;
        if (g_recTarget.empty() || !LoadMacro(g_recTarget, m)) {
            m = Macro();
            m.name = UniqueMacroName("Recording");
        }
        m.steps = rec.steps;
        SaveMacro(m);
        {
            std::lock_guard<std::recursive_mutex> lk(CfgMutex());
            Cfg().macSelected = m.name;
            MarkSettingsDirty();
        }
        std::lock_guard<std::mutex> lk(g_recM);
        g_finished = m;
        g_haveFinished = true;
    }
}

bool TakeFinishedRecording(Macro& out) {
    std::lock_guard<std::mutex> lk(g_recM);
    if (!g_haveFinished) return false;
    out = g_finished;
    g_haveFinished = false;
    return true;
}

// ================================================================== key names
std::string KeyName(int vk) {
    if (vk >= 'A' && vk <= 'Z') return std::string(1, (char)vk);
    if (vk >= '0' && vk <= '9') return std::string(1, (char)vk);
    if (vk >= VK_F1 && vk <= VK_F24) return Fmt("F%d", vk - VK_F1 + 1);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return Fmt("Num %d", vk - VK_NUMPAD0);
    switch (vk) {
    case 0: return "(none)";
    case VK_LBUTTON: return "Left click";
    case VK_RBUTTON: return "Right click";
    case VK_MBUTTON: return "Middle click";
    case VK_XBUTTON1: return "Mouse back";
    case VK_XBUTTON2: return "Mouse forward";
    case VK_SPACE: return "Space";
    case VK_RETURN: return "Enter";
    case VK_TAB: return "Tab";
    case VK_ESCAPE: return "Esc";
    case VK_BACK: return "Backspace";
    case VK_SHIFT: case VK_LSHIFT: return "Shift";
    case VK_RSHIFT: return "Right Shift";
    case VK_CONTROL: case VK_LCONTROL: return "Ctrl";
    case VK_RCONTROL: return "Right Ctrl";
    case VK_MENU: case VK_LMENU: return "Alt";
    case VK_RMENU: return "Right Alt";
    case VK_LWIN: case VK_RWIN: return "Windows";
    case VK_CAPITAL: return "Caps Lock";
    case VK_LEFT: return "Left arrow";
    case VK_RIGHT: return "Right arrow";
    case VK_UP: return "Up arrow";
    case VK_DOWN: return "Down arrow";
    case VK_INSERT: return "Insert";
    case VK_DELETE: return "Delete";
    case VK_HOME: return "Home";
    case VK_END: return "End";
    case VK_PRIOR: return "Page Up";
    case VK_NEXT: return "Page Down";
    case VK_OEM_3: return "`";
    case VK_OEM_MINUS: return "-";
    case VK_OEM_PLUS: return "=";
    case VK_OEM_4: return "[";
    case VK_OEM_6: return "]";
    case VK_OEM_1: return ";";
    case VK_OEM_7: return "'";
    case VK_OEM_COMMA: return ",";
    case VK_OEM_PERIOD: return ".";
    case VK_OEM_2: return "/";
    case VK_OEM_5: return "\\";
    }
    wchar_t buf[64] = {};
    UINT sc = MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_VSC);
    if (sc && GetKeyNameTextW((LONG)(sc << 16), buf, 64) > 0) return U(buf);
    return Fmt("Key %d", vk);
}

std::vector<int> CommonKeys() {
    std::vector<int> k;
    for (int c = 'A'; c <= 'Z'; c++) k.push_back(c);
    for (int c = '0'; c <= '9'; c++) k.push_back(c);
    int extra[] = {VK_SPACE, VK_RETURN, VK_SHIFT, VK_CONTROL, VK_MENU, VK_TAB, VK_ESCAPE, VK_BACK,
                   VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_F1, VK_F2, VK_F3, VK_F4, VK_F5, VK_F6, VK_F7, VK_F8,
                   VK_F9, VK_F10, VK_F11, VK_F12, VK_OEM_3, VK_OEM_MINUS, VK_OEM_PLUS};
    for (int e : extra) k.push_back(e);
    return k;
}

} // namespace sp
