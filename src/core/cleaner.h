// XXX-TOOLS - temp-file cleaner and startup-app manager.
#pragma once
#include "common.h"

namespace sp {

// ------------------------------------------------------------------ cleaner
struct CleanCategory {
    std::string id, name, desc;
    bool checked = true;
    bool caution = false;       // shown with a warning (permanent or causes a slow first launch)
    bool available = true;      // folder exists / feature present
    bool scanned = false;
    uint64_t bytes = 0, files = 0;
    std::string note;           // e.g. "Chrome is open, so its cache is skipped..."
};

struct CleanState {
    bool scanning = false, cleaning = false;
    bool scannedOnce = false, cleanedOnce = false;
    float progress = 0;
    std::string current;
    uint64_t freed = 0, deletedFiles = 0, skippedFiles = 0, skippedBytes = 0;
    std::vector<std::string> log;
};

std::vector<CleanCategory> GetCleanCategories();
void SetCleanChecked(const std::string& id, bool on);
void StartCleanScan();
void StartClean();
CleanState GetCleanState();
Job& DeepCleanJob();          // DISM component cleanup
void StartDeepClean();
void OpenDiskCleanup();
void StartStartupClean();     // quiet temp clean 90 s after XXX-TOOLS starts (if turned on)

// ------------------------------------------------------------------ startup apps
enum class StartupAdvice { YourChoice = 0, SafeToDisable = 1, Keep = 2 };

struct StartupItem {
    std::string id;             // unique key used to toggle it
    std::string name, publisher, command, location;
    bool enabled = true;
    bool canToggle = true;
    StartupAdvice advice = StartupAdvice::YourChoice;
    std::string adviceText;
};

void RefreshStartup();        // async
bool StartupLoading();
std::vector<StartupItem> GetStartupItems();
bool SetStartupEnabled(const std::string& id, bool enabled, std::string* msg);

} // namespace sp
