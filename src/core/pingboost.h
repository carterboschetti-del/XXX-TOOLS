// XXX-TOOLS - Ping Booster (Network page): a live view of your connection to the game server, a
// lag report after every game, a Roblox server finder, a route check, a "busy home" lag test and
// game traffic priority.
//
// What it can't do, on purpose: send your game traffic through someone else's servers. Paid
// "ping boosters" (game VPNs) do that; it only helps when your internet provider's route to the
// game server is bad, and the route check tells you whether yours is.
#pragma once
#include "common.h"

namespace sp {

// ---------------------------------------------------------------- games
struct PbGame {
    std::string id;                  // "roblox", "fortnite", "valorant", or an exe name added in Settings
    std::string name;                // "Roblox"
    std::vector<std::string> exes;   // lower-case exe names (a prefix for Fortnite's)
    bool builtIn = false;
};
std::vector<PbGame> PbGameList();    // Roblox, Fortnite, Valorant + games added on the Boost page

// ---------------------------------------------------------------- live monitor
enum PbLineId { PB_ROUTER = 0, PB_ISP = 1, PB_GAME = 2, PB_LINES = 3 };

struct PbLine {
    std::string label;          // "Your router"
    std::string target;         // "192.168.1.1"
    bool active = false;        // being pinged
    float last = -1;            // newest result in ms (-1 lost or none yet)
    float avg = 0, best = 0, worst = 0, jitter = 0, median = 0;
    int sent = 0, lost = 0, spikes = 0;   // over the last minute
};

struct PbServer {
    bool known = false;
    std::string ip;
    std::string location;       // "Dallas, Texas, US" ("" while it's being looked up)
    std::string source;         // "Roblox's log" / "the game's network traffic"
    bool viaLastHop = false;    // the server ignores pings, so the last router before it is pinged
    std::string pingIp;         // the address that is actually pinged
    std::string placeId, jobId; // Roblox
    double since = 0;           // UnixNow() when this server was found
};

struct PbAppUse { std::string name; double downMbps = 0, upMbps = 0; bool isGame = false; };

struct PbMonitor {
    bool running = false;
    std::string game, gameId;           // the game that's running ("" = none)
    PbServer server;
    PbLine line[PB_LINES];
    std::vector<float> hist[PB_LINES];  // 2 samples a second, oldest first: ms, -1 lost, -2 no answer yet / not pinged
    Severity sev = Severity::Good;
    std::string verdict;
    std::vector<std::string> tips;
    double downMbps = 0, upMbps = 0;    // this PC, right now
    std::vector<PbAppUse> apps;         // what's using the internet on this PC right now
    bool trafficAvailable = false;      // per-app traffic can be read on this PC
    std::string trafficNote;            // why not, when it can't
    bool wifi = false;
    std::string gateway;
};

void PbStartBackground();   // once at start-up: watches for games (lag reports)
void PbWantMonitor();       // the Network page is open: call every frame it's shown
PbMonitor PbGetMonitor();

// ---------------------------------------------------------------- lag reports (one per game session)
struct PbReport {
    double start = 0, end = 0;          // UnixNow()
    std::string game, location, server;
    float avg = 0, best = 0, worst = 0, jitter = 0, lossPct = 0;
    int spikes = 0, spikesHome = 0, spikesIsp = 0, spikesRoute = 0;
    double downMbpsPeak = 0;            // biggest download on this PC during the game
    std::string busyApp;                // what was downloading then
    std::string summary;                // one plain sentence
    Severity sev = Severity::Good;
};
std::vector<PbReport> PbReports();      // newest first
void PbClearReports();

// ---------------------------------------------------------------- settings (%APPDATA%\XXX-TOOLS\pingbooster.ini)
struct PbSettings {
    bool watchWhilePlaying = true;   // check the connection in the background while a game runs
    bool notifyLag = true;           // tray message after a game that had lag problems
    int finderTries = 5;             // Roblox servers to try
    int finderGoodMs = 50;           // stop when a server is at least this good
    std::string game;                // game picked on the page ("" = follow the game that's running)
};
PbSettings PbGetSettings();
void PbSetSettings(const PbSettings& s);

// ---------------------------------------------------------------- Roblox server finder
struct PbFinderTry {
    std::string location;
    float ping = -1;                 // -1 couldn't be measured
    bool start = false;              // the server you were on
    bool best = false;
    std::string note;
};
struct PbFinder {
    bool running = false, done = false;
    std::string status;
    int attempt = 0, maxAttempts = 0;
    std::vector<PbFinderTry> tries;
    Severity sev = Severity::Good;
    std::string result;
};
bool PbRobloxInGame(std::string* placeId = nullptr);   // Roblox's log shows a game the finder can work with
void PbStartFinder();
void PbStopFinder();
PbFinder PbGetFinder();

// Roblox servers you've been on, with your ping to each (Roblox's public list doesn't say where a server is,
// so only servers you've joined can be measured).
struct PbRbxServer {
    std::string placeId, jobId, ip, location;
    float ping = -1;
    double seen = 0;     // UnixNow() when last measured
};
std::vector<PbRbxServer> PbRobloxServers(const std::string& placeId);   // that game's, lowest ping first
bool PbJoinRobloxServer(const std::string& placeId, const std::string& jobId);

// ---------------------------------------------------------------- server list (Fortnite)
// Pings every server location the game publishes (Epic lists one test address per Fortnite subregion).
struct PbRegionRow {
    std::string region, name, host, ip;   // "North America", "Texas", "ping-tx.ds.on.epicgames.com"
    float ping = -1, jitter = 0;          // median ms (-1 no answer)
    int sent = 0, lost = 0;
    bool best = false;                    // lowest ping
};
struct PbRegionTest {
    bool running = false, done = false;
    float progress = 0;
    std::string gameId;
    std::vector<PbRegionRow> rows;        // lowest ping first once done
    std::string error;
};
bool PbHasServerList(const std::string& gameId);
void PbStartRegionTest(const std::string& gameId);
PbRegionTest PbGetRegionTest();

// ---------------------------------------------------------------- route check
enum PbZone { PB_ZONE_HOME = 0, PB_ZONE_ISP = 1, PB_ZONE_NET = 2, PB_ZONE_DEST = 3, PB_ZONES = 4 };
struct PbHop {
    int ttl = 0;
    std::string ip, name;            // name from reverse DNS ("" if none)
    int zone = PB_ZONE_NET;
    float best = -1, avg = -1, worst = -1;
    int sent = 0, lost = 0;
};
struct PbRoute {
    bool running = false, done = false;
    float progress = 0;
    std::string target, targetLabel; // "128.116.1.1", "Roblox server in Dallas"
    std::vector<PbHop> hops;
    bool reached = false;            // the destination answered
    float zoneMs[PB_ZONES] = {0, 0, 0, 0};   // ping added by each part of the route
    bool zoneSeen[PB_ZONES] = {false, false, false, false};
    float totalMs = -1;
    float idealMs = -1;              // about what the distance allows (-1 unknown)
    std::string distanceText;        // "about 1,060 km away"
    Severity sev = Severity::Good;
    std::string verdict;
    std::vector<std::string> tips;
    std::string error;
};
void PbStartRoute(const std::string& target);   // "" = the game server (or the internet when no game runs)
void PbStopRoute();
PbRoute PbGetRoute();

// ---------------------------------------------------------------- "busy home" lag test
struct PbLoadTest {
    int stage = 0;          // 0 not started, 1 measuring (quiet), 2 waiting for the user, 3 measuring (busy), 4 done
    float progress = 0;     // of the current stage
    PbLine quiet, busy;     // ping to the internet (or game server)
    PbLine quietRouter, busyRouter;
    double downMbps = 0, upMbps = 0;   // this PC during the busy part
    std::string grade;      // "A+" .. "F"
    float increase = 0;     // ms more when busy
    Severity sev = Severity::Good;
    std::string verdict;
    std::vector<std::string> tips;
};
void PbLoadTestStart();
void PbLoadTestContinue();
void PbLoadTestCancel();
PbLoadTest PbGetLoadTest();

// ---------------------------------------------------------------- game traffic priority (Windows QoS)
Job& PbTweakJob();
bool PbPriorityApplied();
void PbApplyPriorityAsync(bool on);

void PbShutdown();          // XXX-TOOLS is quitting

} // namespace sp
