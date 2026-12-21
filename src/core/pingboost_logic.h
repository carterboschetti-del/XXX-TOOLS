// XXX-TOOLS - Ping Booster logic that doesn't need Windows: parsing (JSON, Roblox's log), ping
// statistics, working out where lag comes from, route analysis and the busy-home grade.
// Kept platform-neutral so it can be unit-tested anywhere.
#pragma once
#include "pingboost.h"
#include <map>

namespace sp {
namespace pbl {

// ---------------------------------------------------------------- tiny JSON reader
struct JVal {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<JVal> arr;
    std::vector<std::pair<std::string, JVal>> obj;
    const JVal* get(const std::string& key) const;          // member of an object, or nullptr
    std::string str(const std::string& key) const;          // string member, "" if missing
    double num(const std::string& key, double def) const;   // number member
};
bool ParseJson(const std::string& text, JVal& out);

// ---------------------------------------------------------------- IPv4 addresses
bool ParseIp4(const std::string& s, unsigned char out[4]);
bool IsPrivate4(const std::string& ip);   // home networks: 10/8, 172.16/12, 192.168/16, 169.254/16, 127/8
bool IsCgnat4(const std::string& ip);     // 100.64/10, used inside internet providers
bool IsPublic4(const std::string& ip);    // a normal internet address

// ---------------------------------------------------------------- Roblox's log
// Lines look like "2026-12-05T01:26:07.123Z,123.456,1a2b,6 [FLog::Output] ! Joining game '<job>' place <id> at <ip>".
struct RobloxLogEvent {
    enum Kind { None, Joining, Udmux, Joined, Disconnected, Left } kind = None;
    std::string jobId, placeId, ip, rccIp;
};
RobloxLogEvent ParseRobloxLogLine(const std::string& line);

struct RobloxSession {
    bool joining = false, inGame = false;
    std::string jobId, placeId, machineIp;
    std::string serverIp;   // the public address the game talks to ("" if only an internal one is known)
    int joins = 0;          // completed joins so far (a new value means a new server)
    void Feed(const RobloxLogEvent& e);
};

struct RobloxServerEntry { std::string id; int playing = 0, maxPlayers = 0; float ping = -1; };
// games.roblox.com/v1/games/<place>/servers/Public
bool ParseRobloxServers(const std::string& json, std::vector<RobloxServerEntry>& out, std::string* nextCursor);
// Joins a public server of a place. Roblox's documented deep link.
std::string RobloxJoinUrl(const std::string& placeId, const std::string& jobId);
bool IsRobloxJobId(const std::string& s);
bool IsDigits(const std::string& s);

// ---------------------------------------------------------------- IP locations (ipinfo.io)
struct IpLocation {
    bool ok = false;
    std::string city, region, country, org;
    bool hasLoc = false;
    double lat = 0, lon = 0;
    std::string Text() const;   // "Dallas, Texas, US"
};
IpLocation ParseIpInfo(const std::string& json);
double DistanceKm(double lat1, double lon1, double lat2, double lon2);
float IdealPingMs(double km);   // about the best ping that distance allows over fiber
std::string KmText(double km);  // "about 1,060 km"

// ---------------------------------------------------------------- ping statistics
// samples: ms, -1 = lost, -2 = no answer yet / not pinged (ignored)
void ComputeLine(const std::vector<float>& samples, PbLine& line, bool routerLine);
bool IsSpike(float v, float median, bool routerLine);
float Median(std::vector<float> v);

// ---------------------------------------------------------------- where lag comes from
// The three lines are sampled at the same moments. A lag spike (or a lost packet) on the game line
// is blamed on the home network when the router spiked at the same moment, on the internet
// provider when its first router spiked (and yours didn't), otherwise on the route to the server.
struct Blame { int home = 0, isp = 0, route = 0; int Total() const { return home + isp + route; } };
Blame AttributeSpikes(const std::vector<float>& router, const std::vector<float>& isp, const std::vector<float>& game,
                      float medRouter, float medIsp, float medGame);
void MonitorVerdict(PbMonitor& m, const Blame& b);

// One game session -> one lag report.
struct SessionAccum {
    double start = 0;
    std::string game;
    std::map<std::string, int> locations;   // where the servers were -> samples
    std::map<std::string, int> servers;
    double sum = 0, jitSum = 0;
    int ok = 0, lost = 0, jitN = 0;
    float best = -1, worst = 0, prev = -1;
    int spikes = 0;
    Blame blame;
    double downPeak = 0;
    std::string busyApp;
    float qr[3] = {-2, -2, -2}, qi[3] = {-2, -2, -2}, qg[3] = {-2, -2, -2};
    float mr = 0, mi = 0, mg = 0;
    int filled = 0;
    bool inEvent = false;
    void Add(float routerMs, float ispMs, float gameMs, float medRouter, float medIsp, float medGame,
             const std::string& location, const std::string& server);
    void NoteDownload(double mbps, const std::string& app);
    PbReport Finish(double end) const;
};
std::string ReportToLine(const PbReport& r);
bool ReportFromLine(const std::string& line, PbReport& r);

// ---------------------------------------------------------------- route check
void AnalyzeRoute(PbRoute& r, const std::string& gateway);
std::string RegistrableDomain(const std::string& host);   // "be-1.dllstx.comcast.net" -> "comcast.net"

// ---------------------------------------------------------------- busy-home test
std::string LoadGrade(float increaseMs);
void LoadVerdict(PbLoadTest& t);

// ---------------------------------------------------------------- server lists
// Fortnite's test addresses, one per subregion (Epic: "Fortnite latency and ping troubleshooting").
struct FnEndpoint { const char* region; const char* name; const char* host; };
const std::vector<FnEndpoint>& FortniteEndpoints();
void RankRegions(std::vector<PbRegionRow>& rows);   // lowest ping first, no answer last, marks the best

// Roblox servers you've been on (file: one per line)
void RbxRemember(std::vector<PbRbxServer>& list, const PbRbxServer& s);   // update by server id, keeps the newest 60
std::vector<PbRbxServer> RbxForPlace(const std::vector<PbRbxServer>& list, const std::string& placeId, double now);
std::string RbxToText(const std::vector<PbRbxServer>& list);
std::vector<PbRbxServer> RbxFromText(const std::string& text);

// ---------------------------------------------------------------- settings file
std::string SettingsToText(const PbSettings& s);
PbSettings SettingsFromText(const std::string& text);

} // namespace pbl
} // namespace sp
