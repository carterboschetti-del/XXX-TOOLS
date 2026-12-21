// Auto clicker. Timing uses a high-resolution waitable timer, so intervals
// down to 1 ms (1,000 clicks per second) are accurate even when XXX-TOOLS is
// minimized. The safety lock pauses clicking while Valorant or Fortnite is the
// active window.
#include "winutil.h"
#include "../core/input.h"
#include "../core/settings.h"
#include <mmsystem.h>
#include <thread>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace sp {

using namespace win;

bool IsProtectedGameWindow(HWND fg);   // shared with macro_win.cpp

namespace {

std::mutex g_m;
ClickerStatus g_status;
std::atomic<bool> g_running{false};
std::atomic<int> g_startDelay{0};
HANDLE g_wake = nullptr;
HANDLE g_stop = nullptr;
std::atomic<bool> g_threadUp{false};

// ---- pick location
std::atomic<bool> g_picking{false};
HHOOK g_pickHook = nullptr;
DWORD g_pickThread = 0;
bool g_swallowLUp = false, g_swallowRUp = false;
POINT g_pickPt{};
bool g_pickOk = false;

void SendButton(int button, bool down) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    if (button == 1) in.mi.dwFlags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
    else if (button == 2) in.mi.dwFlags = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
    else in.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
    SendInput(1, &in, sizeof(INPUT));
}

void DoClick(const Settings& c) {
    if (c.clkPosMode == 1) SetCursorPos(c.clkX, c.clkY);
    int times = c.clkType == 1 ? 2 : 1;
    for (int i = 0; i < times; i++) {
        if (c.clkHoldMs > 0) {
            SendButton(c.clkButton, true);
            if (WaitForSingleObject(g_stop, (DWORD)c.clkHoldMs) == WAIT_OBJECT_0) { SendButton(c.clkButton, false); return; }
            SendButton(c.clkButton, false);
        } else {
            INPUT in[2] = {};
            in[0].type = in[1].type = INPUT_MOUSE;
            DWORD downF = c.clkButton == 1 ? MOUSEEVENTF_RIGHTDOWN : c.clkButton == 2 ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_LEFTDOWN;
            DWORD upF = c.clkButton == 1 ? MOUSEEVENTF_RIGHTUP : c.clkButton == 2 ? MOUSEEVENTF_MIDDLEUP : MOUSEEVENTF_LEFTUP;
            in[0].mi.dwFlags = downF;
            in[1].mi.dwFlags = upF;
            SendInput(2, in, sizeof(INPUT));
        }
    }
}

void SetStatus(bool running, bool paused, const std::string& reason, uint64_t clicks, float cps, int countdown) {
    {
        std::lock_guard<std::mutex> lk(g_m);
        g_status.running = running;
        g_status.paused = paused;
        g_status.pauseReason = reason;
        g_status.clicks = clicks;
        g_status.cps = cps;
        g_status.countdownMs = countdown;
    }
    RequestRedraw();
}

void ClickerThread() {
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    auto now = [&]() { LARGE_INTEGER c; QueryPerformanceCounter(&c); return (double)c.QuadPart / (double)freq.QuadPart; };
    for (;;) {
        WaitForSingleObject(g_wake, INFINITE);
        if (!g_running) continue;
        ResetEvent(g_stop);
        Settings c = CfgSnapshot();
        double interval = std::max(1, ClickerIntervalMs()) / 1000.0;
        uint64_t limit = c.clkRepeatMode == 1 ? (uint64_t)std::max(1, c.clkRepeatCount) : 0;

        int delay = g_startDelay.exchange(0);
        while (delay > 0 && g_running) {
            SetStatus(true, false, "", 0, 0, delay);
            if (WaitForSingleObject(g_stop, 50) == WAIT_OBJECT_0) break;
            delay -= 50;
        }
        if (!g_running) { SetStatus(false, false, "", 0, 0, 0); continue; }
        Log("Auto clicker started: every %d ms, %s button", ClickerIntervalMs(),
            c.clkButton == 0 ? "left" : c.clkButton == 1 ? "right" : "middle");

        timeBeginPeriod(1);
        HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!timer) timer = CreateWaitableTimerW(nullptr, TRUE, nullptr);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

        uint64_t clicks = 0, windowClicks = 0;
        double next = now(), windowStart = next, lastUi = next;
        float cps = 0;
        HWND lastFg = (HWND)-1;
        bool fgProtected = false;
        while (g_running) {
            if (c.safetyLock) {
                HWND fg = GetForegroundWindow();
                if (fg != lastFg) { lastFg = fg; fgProtected = IsProtectedGameWindow(fg); }
                if (fgProtected) {
                    SetStatus(true, true, "Paused: an anti-cheat game is the active window", clicks, 0, 0);
                    if (WaitForSingleObject(g_stop, 100) == WAIT_OBJECT_0) break;
                    next = now();
                    continue;
                }
            }
            DoClick(c);
            clicks++;
            windowClicks++;
            if (limit && clicks >= limit) break;
            double t = now();
            if (t - windowStart >= 0.5) {
                cps = (float)(windowClicks / (t - windowStart));
                windowStart = t;
                windowClicks = 0;
            }
            if (t - lastUi >= 0.1) { SetStatus(true, false, "", clicks, cps, 0); lastUi = t; }
            next += interval;
            if (next < t - 0.25) next = t;   // fell far behind (PC was busy): don't burst to catch up
            double wait = next - t;
            if (wait > 0) {
                if (timer) {
                    LARGE_INTEGER due;
                    due.QuadPart = -(LONGLONG)(wait * 1e7);
                    SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
                    HANDLE hs[2] = {timer, g_stop};
                    if (WaitForMultipleObjects(2, hs, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) break;
                } else if (WaitForSingleObject(g_stop, (DWORD)(wait * 1000)) == WAIT_OBJECT_0) {
                    break;
                }
            }
        }
        if (timer) CloseHandle(timer);
        timeEndPeriod(1);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
        g_running = false;
        SetStatus(false, false, "", clicks, 0, 0);
        Log("Auto clicker stopped after %llu clicks", (unsigned long long)clicks);
    }
}

void EnsureThread() {
    bool expected = false;
    if (!g_threadUp.compare_exchange_strong(expected, true)) return;
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread(ClickerThread).detach();
}

LRESULT CALLBACK PickProc(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION) {
        auto* ms = (MSLLHOOKSTRUCT*)l;
        if (!(ms->flags & LLMHF_INJECTED)) {
            if (w == WM_LBUTTONDOWN) { g_pickPt = ms->pt; g_pickOk = true; g_swallowLUp = true; return 1; }
            if (w == WM_LBUTTONUP && g_swallowLUp) { g_swallowLUp = false; PostThreadMessageW(g_pickThread, WM_QUIT, 0, 0); return 1; }
            if (w == WM_RBUTTONDOWN) { g_pickOk = false; g_swallowRUp = true; return 1; }
            if (w == WM_RBUTTONUP && g_swallowRUp) { g_swallowRUp = false; PostThreadMessageW(g_pickThread, WM_QUIT, 0, 0); return 1; }
        }
    }
    return CallNextHookEx(g_pickHook, code, w, l);
}

} // namespace

bool IsProtectedGameWindow(HWND fg) {
    if (!fg) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    for (auto& p : ListProcesses()) {
        if (p.pid != pid) continue;
        const std::wstring& e = p.exe;
        if (e.rfind(L"valorant", 0) == 0 || e.rfind(L"fortniteclient", 0) == 0 || e.rfind(L"fortnitelauncher", 0) == 0)
            return true;
    }
    wchar_t title[256] = {};
    GetWindowTextW(fg, title, 256);
    std::wstring t = LowerW(title);
    return t.find(L"valorant") != std::wstring::npos || t.rfind(L"fortnite", 0) == 0;
}

int ClickerIntervalMs() {
    std::lock_guard<std::recursive_mutex> lk(CfgMutex());
    const Settings& c = Cfg();
    long long ms = (long long)c.clkHours * 3600000LL + (long long)c.clkMins * 60000LL + (long long)c.clkSecs * 1000LL + c.clkMs;
    if (ms < 1) ms = 1;
    if (ms > 24LL * 3600000LL) ms = 24LL * 3600000LL;
    return (int)ms;
}

void ClickerStart(int delayMs) {
    EnsureThread();
    if (g_running) return;
    g_startDelay = delayMs;
    g_running = true;
    {
        std::lock_guard<std::mutex> lk(g_m);
        g_status.clicks = 0;
        g_status.cps = 0;
        g_status.running = true;
    }
    SetEvent(g_wake);
}

void ClickerStop() {
    EnsureThread();
    g_running = false;
    SetEvent(g_stop);
}

void ClickerToggle() {
    if (g_running) ClickerStop();
    else ClickerStart(0);
}

ClickerStatus GetClickerStatus() {
    std::lock_guard<std::mutex> lk(g_m);
    ClickerStatus s = g_status;
    s.picking = g_picking;
    return s;
}

void StartPickLocation() {
    bool expected = false;
    if (!g_picking.compare_exchange_strong(expected, true)) return;
    RequestRedraw();
    std::thread([] {
        g_pickThread = GetCurrentThreadId();
        g_pickOk = false;
        MSG msg;
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);   // create the message queue
        g_pickHook = SetWindowsHookExW(WH_MOUSE_LL, PickProc, GetModuleHandleW(nullptr), 0);
        UINT_PTR timer = SetTimer(nullptr, 0, 20000, nullptr);   // give up after 20 s
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_TIMER) break;
        }
        KillTimer(nullptr, timer);
        if (g_pickHook) UnhookWindowsHookEx(g_pickHook);
        g_pickHook = nullptr;
        if (g_pickOk) {
            std::lock_guard<std::recursive_mutex> lk(CfgMutex());
            Cfg().clkX = g_pickPt.x;
            Cfg().clkY = g_pickPt.y;
            Cfg().clkPosMode = 1;
            MarkSettingsDirty();
            Log("Auto clicker spot picked: %ld, %ld", g_pickPt.x, g_pickPt.y);
        }
        g_picking = false;
        if (g_mainWnd) {
            ShowWindow(g_mainWnd, SW_RESTORE);
            SetForegroundWindow(g_mainWnd);
        }
        RequestRedraw();
    }).detach();
}

} // namespace sp
