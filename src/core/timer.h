// XXX-TOOLS - Timer Resolution (Tools > Timer Resolution).
// Asks Windows for a faster system timer (down to 0.5 ms instead of 15.625 ms) so games, frame limiters
// and anything else that waits on a timer wakes up on time. Also measures how accurate Sleep(1) really is,
// finds the most accurate value for this PC (auto-tune) and, on Windows 11, can make the request count for
// every app again (GlobalTimerResolutionRequests).
#pragma once
#include "common.h"

namespace sp {

struct TimerResInfo {
    bool supported = false;          // ntdll has NtQueryTimerResolution / NtSetTimerResolution
    int finest = 5000;               // best resolution this PC allows, in 100 ns units (5000 = 0.5 ms)
    int coarsest = 156250;           // Windows default (156250 = 15.625 ms)
    int current = 156250;            // what the system timer runs at right now (all apps' requests)
    bool holding = false;            // XXX-TOOLS has a request in right now
    int requested = 0;               // what XXX-TOOLS asked for
    int granted = 0;                 // what Windows answered when it did
    std::string state;               // "On", "Off", "Paused: on battery", "Waiting for a game", "Testing..."
    bool hasBattery = false, onBattery = false;
    int build = 0;
    bool perProcess = false;         // Windows 10 2004+ (build 19041): a request only counts for apps that ask
    bool globalAvailable = false;    // Windows 11 / Server 2022: the "every app" switch exists
    bool globalSet = false;          // the switch is on in the registry
    bool globalActive = false;       // ...and was on when Windows started, so it's working now
};

void StartTimerService();            // background thread that keeps the request in line with the settings
void TimerResApplyNow();             // the settings changed: apply them right away
void TimerResShutdown();             // XXX-TOOLS is quitting: give the timer back to Windows
void TimerResUndo(std::vector<std::string>& log);   // Undo all changes: turn the feature off
TimerResInfo GetTimerResInfo();
bool SetGlobalTimerRequests(bool on, std::string* msg);

inline double TimerMs(int units100ns) { return units100ns / 10000.0; }

// ---- Sleep(1) precision test and auto-tune
struct SleepStats {
    int res = 0;                     // resolution XXX-TOOLS asked for (100 ns units, 0 = no request)
    int granted = 0;                 // what the timer actually ran at during the test
    int samples = 0;
    double avgMs = 0, minMs = 0, maxMs = 0;
    double jitterMs = 0;             // standard deviation
    double errMs = 0;                // average distance from the 1.000 ms that was asked for (lower is better)
    bool reference = false;          // shown for comparison only, not a candidate
};

struct TimerTestResults {
    int kind = 0;                    // 0 nothing yet, 1 before/after test, 2 auto-tune
    std::vector<SleepStats> rows;
    int best = -1;                   // auto-tune: index of the winner
    double when = 0;
};

Job& TimerJob();
void TimerTestAsync();               // Windows default vs. the chosen value
void TimerAutoTuneAsync();           // tries 0.500 - 0.540 ms and picks the most accurate one
TimerTestResults GetTimerTestResults();

} // namespace sp
