// XXX-TOOLS - game detection, per-game settings and the Auto Boost engine.
#pragma once
#include "common.h"

namespace sp {

enum class GameKind { Roblox = 0, Valorant = 1, Fortnite = 2 };

struct GameInfo {
    GameKind kind;
    std::string name;
    bool installed = false;
    bool running = false;
    std::vector<std::string> exePaths;   // every game exe found (Roblox keeps several versions)
    std::string configPath;              // file XXX-TOOLS edits for the FPS cap
    int fpsCap = -2;                     // current cap from the config file (-2 unknown, 0 unlimited)
    bool configReadOnly = false;         // Fortnite: a read-only settings file blocks Performance Mode
    bool gpuHighPerf = false;            // Windows "High performance" GPU preference is set
    std::string note;
};

void RefreshGames();                     // async rescan
bool GamesScanning();
std::vector<GameInfo> GetGames();
bool MultiGpuSystem();                   // GPU preference only matters with 2+ GPUs
bool SetGameFpsCap(GameKind kind, int fps, std::string* msg);
bool SetGameGpuHigh(GameKind kind, bool on, std::string* msg);
bool FixFortniteReadOnly(std::string* msg);
bool SetAllGamesGpuHigh(std::string* msg);

// ------------------------------------------------------------------ apps to close
struct AppEntry {
    std::string exe;         // lower-case, e.g. "chrome.exe"
    std::string friendly;    // "Google Chrome"
    std::string path;
    int count = 0;
    uint64_t mem = 0;
    bool running = false;
    bool selected = false;   // in the user's close list
    bool heavy = false;      // uses a lot of memory
    bool suggested = false;  // usually safe to close while gaming
    bool hasWindow = false;
};

void RefreshApps();                       // async
std::vector<AppEntry> GetApps();
void SetAppSelected(const std::string& exe, bool sel);
void SelectSuggestedApps();
Job& CloseAppsJob();
void CloseSelectedAppsAsync();

// ------------------------------------------------------------------ Auto Boost
struct BoostStatus {
    bool active = false;
    bool manual = false;          // started with the Boost now button
    std::string game;             // "Roblox"
    double since = 0;             // UnixNow() when boost started
    std::vector<std::string> actions;   // what Boost did
};

void StartGameWatcher();          // background thread that notices games starting/stopping
void StopBoostOnExit();           // undo temporary boost changes (Undo all, quitting)
void ShutdownBoost();
bool BoostOwnsPower();            // the current power plan was set by Auto Boost (and will be undone when it ends)
void BoostKeepPower();            // keep it for good instead (the user turned the power tweak on)             // XXX-TOOLS is quitting: undo boost changes and start no new boost
BoostStatus GetBoostStatus();
void BoostNowAsync();
void StopBoostAsync();
std::vector<std::string> WatchedGameNames();   // for the status text

} // namespace sp
