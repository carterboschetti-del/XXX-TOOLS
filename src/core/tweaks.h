// XXX-TOOLS - Windows performance tweaks. Every change is backed up first so
// "Undo all changes" can put things back exactly as they were.
#pragma once
#include "common.h"

namespace sp {

enum class TweakId {
    PowerPlan,      // best-performance power plan / power mode
    UsbSuspend,     // USB selective suspend OFF (fixes mouse stutter on some PCs)
    GameMode,       // Windows Game Mode ON
    GameDvr,        // Xbox Game Bar background recording OFF
    Hags,           // hardware-accelerated GPU scheduling ON
    WindowedOpt,    // "Optimizations for windowed games" ON (Windows 11)
    VisualFx,       // animations/shadows OFF, font smoothing kept
    Transparency,   // transparency effects OFF
    SysMain,        // SysMain service OFF (only helps on hard drives)
    SearchIndex,    // Windows Search indexing OFF (only helps on hard drives)
    DeliveryOpt,    // don't upload Windows updates to other PCs (DownloadMode 0, the Settings toggle)
    MouseAccel,     // "Enhance pointer precision" OFF (optional, a preference)
    COUNT
};

struct TweakInfo {
    TweakId id;
    std::string name, desc;
    bool applied = false;      // the "fast" setting is currently in effect
    bool supported = true;
    bool recommended = true;   // part of the one-click Optimize
    bool needsRestart = false;
    std::string status;        // e.g. "Ultimate Performance", "Not supported by your GPU"
};

void RefreshTweaks();                       // async re-read of every tweak's state
bool TweaksRefreshing();
std::vector<TweakInfo> GetTweaks();         // last known state
TweakInfo GetTweak(TweakId id);
Job& TweakJob();                            // shared job for apply/revert
void ApplyTweakAsync(TweakId id, bool on);  // on=true applies the fast setting, false reverts
// Applies the given tweaks (and optional restore point) one after another.
void OptimizeAsync(const std::vector<TweakId>& ids, bool restorePoint, bool refreshRates,
                   bool gpuPrefs, bool cleanTemp, bool wifiPower);

// ---- power plans (also used by Game Boost)
struct PowerPlanInfo { std::string guid, name; bool active = false; };
std::vector<PowerPlanInfo> ListPowerPlans();
std::string ActivePowerSummary();           // "Ultimate Performance" / "Balanced (Best performance mode)"
bool IsBestPerformancePower();
bool SetBestPerformancePower(std::string* msg);
bool RestorePreviousPower(std::string* msg);
bool ActivatePowerPlan(const std::string& guid, std::string* msg);

// ---- display
// Changes the refresh rate and starts a 15-second "Keep these settings?" timer;
// if the user doesn't confirm, the old rate comes back automatically.
bool SetMonitorRefresh(const std::string& gdiName, int hz, std::string* msg);
struct PendingRefresh {
    bool active = false;
    std::string gdiName, monitorName;
    int oldHz = 0, newHz = 0;
    double deadline = 0;   // NowSeconds()
};
PendingRefresh GetPendingRefresh();          // the first monitor waiting for an answer
void ConfirmRefresh(bool keep);               // answers for that monitor
bool RefreshPendingFor(const std::string& gdiName);
void RevertPendingRefresh();                  // on exit: undo anything not confirmed
bool OptimizeNeedsRestart();                  // the last Optimize changed something that only applies after a restart

// ---- memory
bool ClearStandbyMemory(std::string* msg);

// ---- restore point
Job& RestorePointJob();
void CreateRestorePointAsync();

// ---- undo
Job& UndoJob();
void UndoAllAsync();
int BackupCount();       // number of saved original values

} // namespace sp
