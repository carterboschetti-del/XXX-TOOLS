// Timer Resolution (Tools > Timer Resolution).
//
// How it works:
// - NtSetTimerResolution asks Windows for a faster system timer. The request belongs to this process and
//   lasts while XXX-TOOLS runs (it keeps running in the tray), so a background thread holds it and keeps it
//   in line with the settings: on/off, "only while gaming" (follows Game Boost) and "pause on battery".
// - The thread checks every second that the request is still in effect (current resolution no slower than
//   what was asked for) and puts it back if something dropped it, e.g. timeEndPeriod from the auto clicker.
// - Since Windows 10 2004 a request only counts for apps that make one themselves (most games do, and they
//   then get the fastest value any app asked for). Windows 11 / Server 2022 can make requests count for
//   every app again with GlobalTimerResolutionRequests=1 (read when Windows starts). That registry value is
//   backed up like every other change, so Undo all changes puts it back.
// - Windows 11 ignores timer requests from apps whose window is hidden or minimized unless they opt out;
//   main_win.cpp opts out (PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION off) when XXX-TOOLS starts.
// - The test measures what really matters: how long Sleep(1) takes. Auto-tune tries 0.500 - 0.540 ms,
//   because the fastest value isn't always the most accurate one.
#include "winutil.h"
#include "backup.h"
#include "../core/timer.h"
#include "../core/settings.h"
#include "../core/games.h"
#include <thread>
#include <cmath>
#include <cstdlib>
#include <algorithm>

namespace sp {
using namespace win;

namespace {
typedef LONG(NTAPI* NtQueryTimerResolutionFn)(PULONG, PULONG, PULONG);
typedef LONG(NTAPI* NtSetTimerResolutionFn)(ULONG, BOOLEAN, PULONG);

const wchar_t* kKernelKey = L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\kernel";
const wchar_t* kGlobalName = L"GlobalTimerResolutionRequests";
const DWORD kGlobalBuild = 20348;   // Windows Server 2022; Windows 11 is 22000+
const DWORD kPerProcessBuild = 19041;   // Windows 10 2004

NtQueryTimerResolutionFn g_query = nullptr;
NtSetTimerResolutionFn g_set = nullptr;
std::once_flag g_ntOnce;

std::mutex g_m;   // guards the state below
bool g_holding = false;
ULONG g_requested = 0, g_granted = 0;
std::string g_state = "Off";
bool g_hasBattery = false, g_onBattery = false;
bool g_globalSet = false, g_globalActive = false;
TimerTestResults g_results;

std::mutex g_holdM;   // whoever changes the request holds this (the service thread or a test)
std::atomic<bool> g_testing{false}, g_quitting{false}, g_started{false};
HANDLE g_wake = nullptr;
Job g_job;

void LoadNt() {
    std::call_once(g_ntOnce, [] {
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        if (!nt) return;
        g_query = (NtQueryTimerResolutionFn)(void*)GetProcAddress(nt, "NtQueryTimerResolution");
        g_set = (NtSetTimerResolutionFn)(void*)GetProcAddress(nt, "NtSetTimerResolution");
    });
}

// All values in 100 ns units. "coarsest" is what Windows calls the minimum resolution (15.625 ms),
// "finest" the maximum (0.5 ms).
bool Query(ULONG& coarsest, ULONG& finest, ULONG& current) {
    LoadNt();
    coarsest = 156250;
    finest = 5000;
    current = 156250;
    if (!g_query) return false;
    ULONG a = 0, b = 0, c = 0;
    if (g_query(&a, &b, &c) != 0 || !a || !b || !c) return false;
    coarsest = a;
    finest = b;
    current = c;
    return true;
}

ULONG ClampRes(int want, ULONG finest, ULONG coarsest) {
    if (want <= 0) return finest;
    ULONG w = (ULONG)want;
    return std::max(finest, std::min(coarsest, w));
}

// Puts in (or changes) this process's request. Caller holds g_holdM.
bool SetRequest(ULONG want) {
    if (!g_set) return false;
    ULONG dummy = 0, actual = 0;
    bool had;
    {
        std::lock_guard<std::mutex> lk(g_m);
        had = g_holding;
    }
    if (had) g_set(0, FALSE, &dummy);   // one request per process: take the old one back first
    LONG st = g_set(want, TRUE, &actual);
    std::lock_guard<std::mutex> lk(g_m);
    g_holding = st == 0;
    g_requested = st == 0 ? want : 0;
    g_granted = st == 0 ? actual : 0;
    return st == 0;
}

// Takes this process's request back. Caller holds g_holdM.
void ClearRequest() {
    bool had;
    {
        std::lock_guard<std::mutex> lk(g_m);
        had = g_holding;
        g_holding = false;
        g_requested = g_granted = 0;
    }
    ULONG dummy = 0;
    if (had && g_set) g_set(0, FALSE, &dummy);
}

void ReadBattery(bool& has, bool& on) {
    has = on = false;
    SYSTEM_POWER_STATUS ps{};
    if (!GetSystemPowerStatus(&ps)) return;
    has = ps.BatteryFlag != 128 && ps.BatteryFlag != 255;   // 128 = no battery, 255 = unknown
    on = has && ps.ACLineStatus == 0;
}

bool ReadGlobal() {
    DWORD v = 0;
    return RegGetDword(HKEY_LOCAL_MACHINE, kKernelKey, kGlobalName, v) && v != 0;
}

// Windows reads GlobalTimerResolutionRequests when it starts, so remember which value this boot started
// with (XXX-TOOLS starts with Windows). Changing it afterwards needs a restart (Restart, not Shut down:
// with Fast Startup a shut-down PC doesn't reload it).
void NoteBootValue() {
    bool now = ReadGlobal();
    long long boot = BootTime();
    std::string stamp;
    {
        std::lock_guard<std::recursive_mutex> lk(CfgMutex());
        stamp = Cfg().timerBoot;
    }
    long long savedBoot = 0;
    int savedVal = -1;
    size_t c = stamp.find(':');
    if (c != std::string::npos) {
        savedBoot = atoll(stamp.substr(0, c).c_str());
        savedVal = atoi(stamp.substr(c + 1).c_str());
    }
    bool sameBoot = savedVal >= 0 && std::llabs(savedBoot - boot) < 120;
    bool active = sameBoot ? savedVal == 1 : now;
    if (!sameBoot) {
        std::lock_guard<std::recursive_mutex> lk(CfgMutex());
        Cfg().timerBoot = Fmt("%lld:%d", boot, now ? 1 : 0);
        MarkSettingsDirty();
    }
    std::lock_guard<std::mutex> lk(g_m);
    g_globalSet = now;
    g_globalActive = active;
}

// Makes the request match the settings. Runs on the service thread every second (and right away when
// the settings change).
void Reconcile() {
    if (g_testing || g_quitting) return;
    Settings c = CfgSnapshot();
    bool hasBat = false, onBat = false;
    ReadBattery(hasBat, onBat);
    bool gaming = GetBoostStatus().active;
    ULONG coarse, fine, cur;
    Query(coarse, fine, cur);

    std::string state;
    bool want = false;
    if (!g_set || !g_query) state = "Not supported on this Windows";
    else if (!c.timerOn) state = "Off";
    else if (c.timerBatteryPause && onBat) state = "Paused: on battery";
    else if (c.timerMode == 1 && !gaming) state = "Waiting for a game";
    else {
        want = true;
        state = c.timerMode == 1 ? "On while you game" : "On";
    }
    ULONG res = ClampRes(c.timerRes, fine, coarse);
    bool globalNow = ReadGlobal();

    static ULONG lastFailed = 0;
    static double lastHealLog = -1000;
    bool changed = false;
    {
        std::lock_guard<std::mutex> hl(g_holdM);
        if (g_testing || g_quitting) return;
        bool holding;
        ULONG requested, granted;
        {
            std::lock_guard<std::mutex> lk(g_m);
            holding = g_holding;
            requested = g_requested;
            granted = g_granted;
        }
        // Still in effect? The system timer runs at the fastest value any app asked for, so it can't be
        // slower than ours unless our request was dropped (timeEndPeriod in this process does that).
        bool dropped = holding && cur > std::max(requested, granted) + 50;
        if (want && (!holding || requested != res || dropped)) {
            if (res == lastFailed && !dropped && !holding) {
                state = "Windows refused the request";
            } else if (SetRequest(res)) {
                lastFailed = 0;
                ULONG g2;
                {
                    std::lock_guard<std::mutex> lk(g_m);
                    g2 = g_granted;
                }
                if (dropped) {
                    if (NowSeconds() - lastHealLog > 60) {
                        Log("Timer resolution: the request was dropped, set it again (%.4f ms)", TimerMs((int)res));
                        lastHealLog = NowSeconds();
                    }
                } else {
                    Log("Timer resolution: asked for %.4f ms, the timer now runs at %.4f ms", TimerMs((int)res), TimerMs((int)g2));
                }
                changed = true;
            } else {
                lastFailed = res;
                state = "Windows refused the request";
                Log("Timer resolution: Windows refused %.4f ms", TimerMs((int)res));
                changed = true;
            }
        } else if (!want && holding) {
            ClearRequest();
            Log("Timer resolution: back to the Windows default (%s)", state.c_str());
            changed = true;
        }
    }
    std::lock_guard<std::mutex> lk(g_m);
    if (g_state != state || g_onBattery != onBat || g_globalSet != globalNow) changed = true;
    g_state = state;
    g_hasBattery = hasBat;
    g_onBattery = onBat;
    g_globalSet = globalNow;
    if (changed) RequestRedraw();
}

// ---- Sleep(1) measurements (run on the test job's thread)
double Percent(int i, int n, float p0, float p1) { return p0 + (p1 - p0) * (n ? (double)i / n : 1.0); }

SleepStats Measure(Job& job, int samples, ULONG res, float p0, float p1) {
    SleepStats s;
    s.res = (int)res;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    HANDLE th = GetCurrentThread();
    int oldPri = GetThreadPriority(th);
    SetThreadPriority(th, THREAD_PRIORITY_TIME_CRITICAL);   // measure Windows' timer, not the scheduler
    for (int i = 0; i < 3; i++) Sleep(1);                   // settle on the new timer first
    std::vector<double> v;
    v.reserve(samples);
    for (int i = 0; i < samples && !job.Cancelled(); i++) {
        LARGE_INTEGER a, b;
        QueryPerformanceCounter(&a);
        Sleep(1);
        QueryPerformanceCounter(&b);
        v.push_back((double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart);
        if (i % 8 == 0) job.SetProgress((float)Percent(i, samples, p0, p1));
    }
    SetThreadPriority(th, oldPri);
    ULONG coarse, fine, cur;
    Query(coarse, fine, cur);
    s.granted = (int)cur;
    s.samples = (int)v.size();
    if (v.empty()) return s;
    double sum = 0, err = 0;
    s.minMs = v[0];
    s.maxMs = v[0];
    for (double x : v) {
        sum += x;
        err += std::fabs(x - 1.0);
        s.minMs = std::min(s.minMs, x);
        s.maxMs = std::max(s.maxMs, x);
    }
    s.avgMs = sum / v.size();
    s.errMs = err / v.size();
    double var = 0;
    for (double x : v) var += (x - s.avgMs) * (x - s.avgMs);
    s.jitterMs = std::sqrt(var / v.size());
    return s;
}

void PublishResults(const TimerTestResults& r) {
    {
        std::lock_guard<std::mutex> lk(g_m);
        g_results = r;
    }
    RequestRedraw();
}

} // namespace

// ================================================================== service
void StartTimerService() {
    if (g_started.exchange(true)) return;
    LoadNt();
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::thread([] {
        NoteBootValue();
        while (!g_quitting) {
            Reconcile();
            WaitForSingleObject(g_wake, 1000);
        }
    }).detach();
}

void TimerResApplyNow() {
    if (g_wake) SetEvent(g_wake);
}

void TimerResShutdown() {
    g_quitting = true;
    g_job.Cancel();
    std::lock_guard<std::mutex> hl(g_holdM);
    bool had;
    {
        std::lock_guard<std::mutex> lk(g_m);
        had = g_holding;
    }
    ClearRequest();
    if (had) Log("Timer resolution: given back to Windows (XXX-TOOLS closing)");
    TimerResApplyNow();
}

void TimerResUndo(std::vector<std::string>& log) {
    bool was;
    {
        std::lock_guard<std::recursive_mutex> lk(CfgMutex());
        was = Cfg().timerOn;
        Cfg().timerOn = false;
        MarkSettingsDirty();
    }
    {
        std::lock_guard<std::mutex> hl(g_holdM);
        ClearRequest();
    }
    if (was) log.push_back("Timer resolution turned off (back to the Windows default).");
    // GlobalTimerResolutionRequests is a backed-up registry value: the registry restore puts it back.
    TimerResApplyNow();
}

TimerResInfo GetTimerResInfo() {
    TimerResInfo i;
    ULONG coarse, fine, cur;
    i.supported = Query(coarse, fine, cur) && g_set;
    i.finest = (int)fine;
    i.coarsest = (int)coarse;
    i.current = (int)cur;
    i.build = (int)BuildNumber();
    i.perProcess = i.build >= (int)kPerProcessBuild;
    i.globalAvailable = i.build >= (int)kGlobalBuild;
    std::lock_guard<std::mutex> lk(g_m);
    i.holding = g_holding;
    i.requested = (int)g_requested;
    i.granted = (int)g_granted;
    i.state = g_testing ? std::string("Testing...") : g_state;
    i.hasBattery = g_hasBattery;
    i.onBattery = g_onBattery;
    i.globalSet = g_globalSet;
    i.globalActive = g_globalActive;
    return i;
}

bool SetGlobalTimerRequests(bool on, std::string* msg) {
    if (BuildNumber() < kGlobalBuild) {
        if (msg) *msg = "This switch only exists on Windows 11.";
        return false;
    }
    bool ok;
    if (on) {
        ok = backup::SetDword("timerglobal", HKEY_LOCAL_MACHINE, kKernelKey, kGlobalName, 1);
    } else {
        backup::RestoreValue(HKEY_LOCAL_MACHINE, kKernelKey, kGlobalName);   // put back what was there before
        if (ReadGlobal()) RegDelValue(HKEY_LOCAL_MACHINE, kKernelKey, kGlobalName);
        ok = !ReadGlobal();
    }
    bool now = ReadGlobal();
    bool active;
    {
        std::lock_guard<std::mutex> lk(g_m);
        g_globalSet = now;
        active = g_globalActive;
    }
    Log("Timer resolution: \"apply to every app\" %s (%s)", on ? "on" : "off", ok ? "ok" : "failed");
    if (msg) {
        if (!ok) *msg = IsElevated() ? "Windows didn't allow the change." : "XXX-TOOLS needs to run as administrator for this.";
        else if (now != active) *msg = "Done. Restart your PC to finish (Restart, not Shut down).";
        else *msg = now ? "Every app now uses the faster timer." : "Back to the normal Windows behaviour.";
    }
    RequestRedraw();
    return ok;
}

// ================================================================== test and auto-tune
Job& TimerJob() { return g_job; }

TimerTestResults GetTimerTestResults() {
    std::lock_guard<std::mutex> lk(g_m);
    return g_results;
}

void TimerTestAsync() {
    g_job.Start([](Job& job) {
        if (!g_set || !g_query) {
            job.SetOk(false);
            job.SetStatus("Timer resolution isn't supported on this Windows.");
            return;
        }
        g_testing = true;
        job.SetProgress(0);
        Settings c = CfgSnapshot();
        ULONG coarse, fine, cur;
        Query(coarse, fine, cur);
        ULONG res = ClampRes(c.timerRes, fine, coarse);
        TimerTestResults r;
        r.kind = 1;
        {
            std::lock_guard<std::mutex> hl(g_holdM);
            job.SetStatus("Measuring without a request (Windows default)...");
            ClearRequest();
            Sleep(40);
            r.rows.push_back(Measure(job, 64, 0, 0.f, 0.45f));   // ~1 s at 15.6 ms
            if (!job.Cancelled()) {
                job.SetStatus(Fmt("Measuring at %.3f ms...", TimerMs((int)res)));
                SetRequest(res);
                Sleep(40);
                r.rows.push_back(Measure(job, 250, res, 0.45f, 1.f));
            }
        }
        g_testing = false;
        TimerResApplyNow();   // back to what the settings say
        if (job.Cancelled() || r.rows.size() < 2) {
            job.SetStatus("Test stopped.");
            return;
        }
        r.when = UnixNow();
        PublishResults(r);
        const SleepStats& a = r.rows[0];
        const SleepStats& b = r.rows[1];
        job.SetProgress(1);
        job.SetOk(true);
        job.SetStatus(Fmt("At %.3f ms, a 1 ms wait took %.3f ms on average, instead of %.2f ms with no request.",
                          TimerMs(b.res), b.avgMs, a.avgMs));
        Log("Timer resolution test: default %.3f ms avg, %.4f ms -> %.3f ms avg (+/- %.3f)", a.avgMs, TimerMs(b.res), b.avgMs,
            b.jitterMs);
    });
}

void TimerAutoTuneAsync() {
    g_job.Start([](Job& job) {
        if (!g_set || !g_query) {
            job.SetOk(false);
            job.SetStatus("Timer resolution isn't supported on this Windows.");
            return;
        }
        g_testing = true;
        job.SetProgress(0);
        ULONG coarse, fine, cur;
        Query(coarse, fine, cur);
        std::vector<ULONG> cands;
        ULONG start = std::max<ULONG>(fine, 5000);
        for (ULONG r = start; r <= start + 400 && r <= coarse; r += 20) cands.push_back(r);   // 0.500 - 0.540 ms
        ULONG ref = std::max<ULONG>(start, 10000);                                           // 1.000 ms, what most games ask for
        TimerTestResults r;
        r.kind = 2;
        int n = (int)cands.size() + 1;
        {
            std::lock_guard<std::mutex> hl(g_holdM);
            for (int i = 0; i < (int)cands.size() && !job.Cancelled(); i++) {
                job.SetStatus(Fmt("Trying %.3f ms (%d of %d)...", TimerMs((int)cands[i]), i + 1, (int)cands.size()));
                SetRequest(cands[i]);
                Sleep(30);
                r.rows.push_back(Measure(job, 150, cands[i], (float)i / n, (float)(i + 1) / n));
            }
            if (!job.Cancelled()) {
                job.SetStatus("Comparing with 1.000 ms...");
                SetRequest(ref);
                Sleep(30);
                SleepStats s = Measure(job, 150, ref, (float)(n - 1) / n, 1.f);
                s.reference = true;
                r.rows.push_back(s);
            }
        }
        g_testing = false;
        if (job.Cancelled() || r.rows.size() < 2) {
            TimerResApplyNow();
            job.SetStatus("Auto-tune stopped.");
            return;
        }
        for (int i = 0; i < (int)r.rows.size(); i++) {
            if (r.rows[i].reference) continue;
            if (r.best < 0 || r.rows[i].errMs < r.rows[r.best].errMs) r.best = i;
        }
        if (r.best < 0) {
            TimerResApplyNow();
            job.SetOk(false);
            job.SetStatus(Fmt("Nothing to tune: this PC's fastest timer is %.3f ms.", TimerMs((int)fine)));
            return;
        }
        r.when = UnixNow();
        const SleepStats& b = r.rows[r.best];
        {
            std::lock_guard<std::recursive_mutex> lk(CfgMutex());
            Cfg().timerRes = b.res;
            Cfg().timerTuned = b.res;
            MarkSettingsDirty();
        }
        PublishResults(r);
        TimerResApplyNow();   // the request follows the settings again (now with the winner)
        job.SetProgress(1);
        job.SetOk(true);
        job.SetStatus(Fmt("Done. Switched to %.3f ms, the most accurate value on this PC.", TimerMs(b.res)));
        Toast(Severity::Good, Fmt("Auto-tune picked %.3f ms", TimerMs(b.res)));
        Log("Timer resolution auto-tune: best %.4f ms (error %.4f ms, jitter %.4f ms), 1.000 ms error %.4f ms", TimerMs(b.res),
            b.errMs, b.jitterMs, r.rows.back().errMs);
    });
}

} // namespace sp
