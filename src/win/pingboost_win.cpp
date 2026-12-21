// XXX-TOOLS - Ping Booster engine (Windows). See core/pingboost.h.
#include <winsock2.h>
#include <ws2tcpip.h>
#include "winutil.h"
#include "backup.h"
#include "internal.h"
#include "pb_traffic.h"
#include "../core/pingboost.h"
#include "../core/pingboost_logic.h"
#include "../core/network.h"
#include "../core/settings.h"
#include <iphlpapi.h>
#include <icmpapi.h>
#include <netioapi.h>
#include <winhttp.h>
#include <shellapi.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <thread>

#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif

namespace sp {

using namespace win;

namespace {

const char* const kAnchor = "1.1.1.1";   // answers pings quickly from almost anywhere
const char kPayload[32] = "XXX-TOOLS network check";
const char* const kQosGroup = "netqos";
const char* const kQosMark = "netqos:on";

// ================================================================ small helpers
std::string Ip4Text(IPAddr a) {
    const BYTE* b = (const BYTE*)&a;
    return Fmt("%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}

bool ToIpAddr(const std::string& s, IPAddr& out) {
    unsigned char b[4];
    if (!pbl::ParseIp4(s, b)) return false;
    memcpy(&out, b, 4);
    return true;
}

void EnsureWinsock() {
    static std::once_flag once;
    std::call_once(once, [] {
        WSADATA w;
        WSAStartup(MAKEWORD(2, 2), &w);
    });
}

std::vector<std::string> LocalIpv4List() {
    std::vector<std::string> out;
    ULONG size = 32 * 1024;
    std::vector<BYTE> buf(size);
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG r = GetAdaptersAddresses(AF_INET, flags, nullptr, (PIP_ADAPTER_ADDRESSES)buf.data(), &size);
    if (r == ERROR_BUFFER_OVERFLOW) {
        buf.resize(size);
        r = GetAdaptersAddresses(AF_INET, flags, nullptr, (PIP_ADAPTER_ADDRESSES)buf.data(), &size);
    }
    if (r != NO_ERROR) return out;
    for (auto* a = (PIP_ADAPTER_ADDRESSES)buf.data(); a; a = a->Next)
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next)
            if (u->Address.lpSockaddr && u->Address.lpSockaddr->sa_family == AF_INET)
                out.push_back(Ip4Text(((sockaddr_in*)u->Address.lpSockaddr)->sin_addr.S_un.S_addr));
    return out;
}

// ---------------------------------------------------------------- HTTPS GET (WinHTTP)
bool HttpsGet(const std::wstring& host, const std::wstring& path, std::string& body, DWORD* statusOut = nullptr) {
    body.clear();
    if (statusOut) *statusOut = 0;
    std::wstring agent = L"XXX-TOOLS/" + W(SP_APP_VERSION);
    HINTERNET s = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return false;
    WinHttpSetTimeouts(s, 5000, 5000, 8000, 8000);
    bool ok = false;
    if (HINTERNET c = WinHttpConnect(s, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0)) {
        if (HINTERNET r = WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                             WINHTTP_FLAG_SECURE)) {
            if (WinHttpSendRequest(r, L"Accept: application/json\r\n", (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(r, nullptr)) {
                DWORD status = 0, len = sizeof(status);
                WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status,
                                    &len, WINHTTP_NO_HEADER_INDEX);
                if (statusOut) *statusOut = status;
                ok = true;
                DWORD avail = 0;
                while (WinHttpQueryDataAvailable(r, &avail) && avail > 0) {
                    if (body.size() + avail > 4u * 1024 * 1024) { ok = false; break; }
                    size_t old = body.size();
                    body.resize(old + avail);
                    DWORD got = 0;
                    if (!WinHttpReadData(r, &body[old], avail, &got)) { ok = false; break; }
                    body.resize(old + got);
                    if (got == 0) break;
                }
                ok = ok && status == 200;
            }
            WinHttpCloseHandle(r);
        }
        WinHttpCloseHandle(c);
    }
    WinHttpCloseHandle(s);
    return ok;
}

// ---------------------------------------------------------------- pings
struct Echo {
    bool answered = false;   // something answered (the target, or a router on the way)
    bool reached = false;    // the target itself answered
    float ms = -1;
    std::string from;
};

Echo PingOnce(HANDLE icmp, IPAddr dst, DWORD timeoutMs) {
    Echo e;
    std::vector<BYTE> reply(sizeof(ICMP_ECHO_REPLY) + sizeof(kPayload) + 128);
    DWORD n = IcmpSendEcho(icmp, dst, (LPVOID)kPayload, sizeof(kPayload), nullptr, reply.data(), (DWORD)reply.size(), timeoutMs);
    if (n > 0) {
        auto* rep = (PICMP_ECHO_REPLY)reply.data();
        if (rep->Status == IP_SUCCESS) {
            e.answered = e.reached = true;
            e.ms = (float)rep->RoundTripTime;
            e.from = Ip4Text(rep->Address);
        }
    }
    return e;
}

// One round of a route check: probes every hop from 1 to maxTtl at the same time.
std::vector<Echo> ProbeRound(IPAddr dst, int maxTtl, DWORD timeoutMs) {
    struct Req {
        HANDLE icmp = INVALID_HANDLE_VALUE;
        HANDLE ev = nullptr;
        std::vector<BYTE> buf;
        IP_OPTION_INFORMATION opt{};
        bool sent = false;
    };
    std::vector<Echo> out(std::max(0, maxTtl));
    if (maxTtl <= 0) return out;
    // On the heap: if Windows never finished a request, its buffer must stay valid, so it's leaked instead.
    auto* reqs = new std::vector<Req>(maxTtl);
    std::vector<HANDLE> waits;
    for (int t = 1; t <= maxTtl; t++) {
        Req& q = (*reqs)[t - 1];
        q.icmp = IcmpCreateFile();
        q.ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (q.icmp == INVALID_HANDLE_VALUE || !q.ev) continue;
        q.buf.assign(sizeof(ICMP_ECHO_REPLY) + sizeof(kPayload) + 128, 0);
        q.opt.Ttl = (UCHAR)t;
        SetLastError(0);
        DWORD r = IcmpSendEcho2(q.icmp, q.ev, nullptr, nullptr, dst, (LPVOID)kPayload, sizeof(kPayload), &q.opt, q.buf.data(),
                                (DWORD)q.buf.size(), timeoutMs);
        DWORD err = GetLastError();
        // Asynchronous calls report "pending" (as the result or as the last error) and signal the event when done.
        if (r == ERROR_IO_PENDING || (r == 0 && err == ERROR_IO_PENDING)) {
            q.sent = true;
            waits.push_back(q.ev);
        } else if (r != 0) {
            q.sent = true;   // finished straight away
            SetEvent(q.ev);
        }
    }
    if (!waits.empty()) WaitForMultipleObjects((DWORD)waits.size(), waits.data(), TRUE, timeoutMs + 2000);
    bool stuck = false;
    for (int t = 1; t <= maxTtl; t++) {
        Req& q = (*reqs)[t - 1];
        if (!q.sent) continue;
        if (WaitForSingleObject(q.ev, 0) != WAIT_OBJECT_0) { stuck = true; continue; }
        if (IcmpParseReplies(q.buf.data(), (DWORD)q.buf.size()) == 0) continue;
        auto* rep = (PICMP_ECHO_REPLY)q.buf.data();
        if (rep->Status == IP_SUCCESS || rep->Status == IP_TTL_EXPIRED_TRANSIT || rep->Status == IP_TTL_EXPIRED_REASSEM) {
            Echo& e = out[t - 1];
            e.answered = true;
            e.reached = rep->Status == IP_SUCCESS;
            e.ms = (float)rep->RoundTripTime;
            e.from = Ip4Text(rep->Address);
        }
    }
    if (stuck) return out;   // leave the requests (and their buffers) alone
    for (auto& q : *reqs) {
        if (q.icmp != INVALID_HANDLE_VALUE) IcmpCloseHandle(q.icmp);
        if (q.ev) CloseHandle(q.ev);
    }
    delete reqs;
    return out;
}

// The last router that answers on the way to an address that ignores pings ("" if none).
std::string LastHopBefore(IPAddr dst, int* ttlOut = nullptr) {
    std::vector<Echo> r = ProbeRound(dst, 30, 1500);
    for (int t = (int)r.size(); t >= 1; t--) {
        if (r[t - 1].answered && !r[t - 1].reached && pbl::IsPublic4(r[t - 1].from)) {
            if (ttlOut) *ttlOut = t;
            return r[t - 1].from;
        }
    }
    return "";
}

// Median ping to an address (several pings). Uses the last router before it when it ignores pings.
float MeasurePing(const std::string& ip, int count, bool* viaLastHop, std::atomic<bool>* stop) {
    if (viaLastHop) *viaLastHop = false;
    IPAddr dst;
    if (!ToIpAddr(ip, dst)) return -1;
    HANDLE icmp = IcmpCreateFile();
    if (icmp == INVALID_HANDLE_VALUE) return -1;
    auto run = [&](IPAddr a) {
        std::vector<float> v;
        for (int i = 0; i < count && !(stop && *stop); i++) {
            double t0 = NowSeconds();
            Echo e = PingOnce(icmp, a, 1000);
            if (e.reached) v.push_back(e.ms);
            double spent = NowSeconds() - t0;
            if (spent < 0.25) Sleep((DWORD)((0.25 - spent) * 1000));
        }
        return v;
    };
    std::vector<float> v = run(dst);
    if (v.empty() && !(stop && *stop)) {
        std::string hop = LastHopBefore(dst);
        IPAddr h;
        if (!hop.empty() && ToIpAddr(hop, h)) {
            v = run(h);
            if (viaLastHop) *viaLastHop = !v.empty();
        }
    }
    IcmpCloseHandle(icmp);
    return v.empty() ? -1.f : pbl::Median(v);
}

// ---------------------------------------------------------------- reverse DNS (names of routers)
struct NameBox {
    std::mutex m;
    std::map<std::string, std::string> names;
};

void LookupNamesAsync(const std::shared_ptr<NameBox>& box, const std::vector<std::string>& ips) {
    EnsureWinsock();
    for (auto& ip : ips) {
        std::thread([box, ip] {
            sockaddr_in sa{};
            sa.sin_family = AF_INET;
            if (inet_pton(AF_INET, ip.c_str(), &sa.sin_addr) != 1) return;
            char host[NI_MAXHOST] = {};
            if (getnameinfo((sockaddr*)&sa, sizeof(sa), host, sizeof(host), nullptr, 0, NI_NAMEREQD) == 0) {
                std::lock_guard<std::mutex> lk(box->m);
                box->names[ip] = host;
            }
        }).detach();
    }
}

// ---------------------------------------------------------------- where an address is (ipinfo.io)
struct LocBox {
    std::mutex m;
    std::map<std::string, pbl::IpLocation> done;   // "" = this PC
    std::set<std::string> pending;
};
LocBox& Locs() {
    static LocBox* b = new LocBox;
    return *b;
}

void LookupLocationAsync(const std::string& ip) {
    if (!ip.empty() && !pbl::IsPublic4(ip)) return;
    LocBox& b = Locs();
    {
        std::lock_guard<std::mutex> lk(b.m);
        if (b.done.count(ip) || b.pending.count(ip)) return;
        b.pending.insert(ip);
    }
    std::thread([ip] {
        std::string body;
        pbl::IpLocation loc;
        std::wstring path = ip.empty() ? L"/json" : L"/" + W(ip) + L"/json";
        if (HttpsGet(L"ipinfo.io", path, body)) loc = pbl::ParseIpInfo(body);
        LocBox& box = Locs();
        {
            std::lock_guard<std::mutex> lk(box.m);
            box.pending.erase(ip);
            box.done[ip] = loc;
        }
        RequestRedraw();
    }).detach();
}

bool GetLocation(const std::string& ip, pbl::IpLocation& out) {
    LocBox& b = Locs();
    std::lock_guard<std::mutex> lk(b.m);
    auto it = b.done.find(ip);
    if (it == b.done.end()) return false;
    out = it->second;
    return true;
}

bool WaitLocation(const std::string& ip, pbl::IpLocation& out, double seconds) {
    LookupLocationAsync(ip);
    double end = NowSeconds() + seconds;
    while (NowSeconds() < end) {
        if (GetLocation(ip, out)) return out.ok;
        Sleep(100);
    }
    return false;
}

// ---------------------------------------------------------------- settings and reports files
struct Store {
    std::mutex m;
    bool settingsLoaded = false, reportsLoaded = false;
    PbSettings settings;
    std::vector<PbReport> reports;   // newest first
    bool rbxLoaded = false;
    std::vector<PbRbxServer> rbx;     // Roblox servers you've been on
    double rbxSavedAt = 0;
};
Store& Sto() {
    static Store* s = new Store;
    return *s;
}
std::wstring PbFile(const wchar_t* name) { return W(AppDataDir()) + L"\\" + name; }

void LoadSettingsLocked(Store& s) {
    if (s.settingsLoaded) return;
    std::string t;
    if (ReadFileBytes(PbFile(L"pingbooster.ini"), t)) s.settings = pbl::SettingsFromText(t);
    s.settingsLoaded = true;
}

void LoadReportsLocked(Store& s) {
    if (s.reportsLoaded) return;
    std::string t;
    if (ReadFileBytes(PbFile(L"lag-reports.txt"), t)) {
        for (auto& line : Split(t, '\n')) {
            PbReport r;
            if (pbl::ReportFromLine(Trim(line), r)) s.reports.push_back(r);
        }
        std::sort(s.reports.begin(), s.reports.end(), [](const PbReport& a, const PbReport& b) { return a.end > b.end; });
        if (s.reports.size() > 30) s.reports.resize(30);
    }
    s.reportsLoaded = true;
}

void SaveReportsLocked(Store& s) {
    std::string t;
    for (auto& r : s.reports) t += pbl::ReportToLine(r) + "\n";
    WriteFileBytes(PbFile(L"lag-reports.txt"), t);
}

void LoadRbxLocked(Store& s) {
    if (s.rbxLoaded) return;
    std::string t;
    if (ReadFileBytes(PbFile(L"roblox-servers.txt"), t)) s.rbx = pbl::RbxFromText(t);
    s.rbxLoaded = true;
}

// Remembers your ping to a Roblox server. Saved at most every 20 seconds (and right away when asked).
void RememberRbx(const PbRbxServer& srv, bool saveNow) {
    Store& s = Sto();
    std::lock_guard<std::mutex> lk(s.m);
    LoadRbxLocked(s);
    pbl::RbxRemember(s.rbx, srv);
    double now = NowSeconds();
    if (saveNow || now - s.rbxSavedAt > 20) {
        s.rbxSavedAt = now;
        WriteFileBytes(PbFile(L"roblox-servers.txt"), pbl::RbxToText(s.rbx));
    }
}

void AddReport(const PbReport& r) {
    Store& s = Sto();
    std::lock_guard<std::mutex> lk(s.m);
    LoadReportsLocked(s);
    s.reports.insert(s.reports.begin(), r);
    if (s.reports.size() > 30) s.reports.resize(30);
    SaveReportsLocked(s);
}

// ---------------------------------------------------------------- games
bool ExeMatches(const PbGame& g, const std::wstring& exeLower) {
    for (auto& e : g.exes) {
        std::wstring we = W(e);
        if (g.id == "fortnite" ? exeLower.rfind(we, 0) == 0 : exeLower == we) return true;
    }
    return false;
}

std::string FriendlyAppName(DWORD pid, const std::wstring& exe) {
    static std::map<std::wstring, std::string>* cache = new std::map<std::wstring, std::string>;
    if (pid == 4 || exe == L"system") return "Windows";
    if (exe == L"svchost.exe") return "Windows services (updates, sync)";
    auto it = cache->find(exe);
    if (it != cache->end()) return it->second;
    std::string name;
    std::wstring path = ProcessPath(pid);
    if (!path.empty()) name = U(VersionField(path, L"FileDescription"));
    name = Trim(name);
    if (name.empty() || name.size() > 40) {
        name = U(exe);
        if (name.size() > 4 && IEquals(name.substr(name.size() - 4), ".exe")) name = name.substr(0, name.size() - 4);
    }
    (*cache)[exe] = name;
    return name;
}

// ================================================================ shared state (lives for the whole run)
struct RbxSnap {
    bool logFound = false, inGame = false;
    std::string placeId, jobId, serverIp;
    int joins = 0;
};

struct Shared {
    std::mutex m;
    PbMonitor mon;
    RbxSnap rbx;
    PbFinder finder;
    PbRoute route;
    PbLoadTest load;
    PbRegionTest region;
    std::atomic<double> uiUntil{0};
    std::atomic<bool> shutdown{false};
    std::atomic<bool> bgStarted{false}, bgDone{false};
    std::thread bg;
    std::atomic<bool> finderOn{false}, finderStop{false};
    std::atomic<bool> routeOn{false}, routeStop{false};
    std::atomic<bool> loadOn{false}, loadStop{false};
    std::atomic<bool> regionOn{false};
    std::mutex loadM;
    std::condition_variable loadCv;
    bool loadContinue = false;
    Job tweakJob;
};
Shared& G() {
    static Shared* s = new Shared;
    return *s;
}

// ================================================================ live monitor
// One thread per line pings its target twice a second; the monitor collects the results every half second.
struct Pinger {
    std::mutex m;
    std::string target;
    std::vector<float> results;
    std::atomic<bool> stop{false};
    std::thread th;

    void Start() {
        stop = false;
        th = std::thread([this] { Run(); });
    }
    void Stop() {
        stop = true;
        if (th.joinable()) th.join();
        std::lock_guard<std::mutex> lk(m);
        results.clear();
        target.clear();
    }
    void SetTarget(const std::string& t) {
        std::lock_guard<std::mutex> lk(m);
        if (t != target) { target = t; results.clear(); }
    }
    std::vector<float> Take() {
        std::lock_guard<std::mutex> lk(m);
        std::vector<float> r;
        r.swap(results);
        return r;
    }
    void Run() {
        HANDLE icmp = IcmpCreateFile();
        if (icmp == INVALID_HANDLE_VALUE) return;
        while (!stop) {
            std::string t;
            {
                std::lock_guard<std::mutex> lk(m);
                t = target;
            }
            IPAddr ip;
            if (t.empty() || !ToIpAddr(t, ip)) { Sleep(100); continue; }
            double t0 = NowSeconds();
            Echo e = PingOnce(icmp, ip, 1000);
            {
                std::lock_guard<std::mutex> lk(m);
                if (target == t) results.push_back(e.reached ? e.ms : -1.f);
            }
            double spent = NowSeconds() - t0;
            if (spent < 0.5) Sleep((DWORD)((0.5 - spent) * 1000));
        }
        IcmpCloseHandle(icmp);
    }
};

// Reads Roblox's own log to see which server you joined (the same way Bloxstrap does).
struct RobloxTail {
    std::wstring file;
    uint64_t offset = 0;
    std::string partial;
    pbl::RobloxSession s;
    double scanAt = -100;
    int baseJoins = 0;   // joins seen in earlier log files: every Roblox start writes a new log

    int Joins() const { return baseJoins + s.joins; }
    void Reset() {
        file.clear();
        offset = 0;
        partial.clear();
        baseJoins += s.joins;
        s = pbl::RobloxSession();
    }
    static std::wstring NewestLog() {
        std::wstring best;
        FILETIME bestT{};
        std::wstring dirs[2] = {JoinPath(LocalAppData(), L"Roblox\\logs"),
                                JoinPath(LocalAppData(), L"Packages\\ROBLOXCORPORATION.ROBLOX_55nskbnsbbtv6\\LocalState\\logs")};
        for (auto& d : dirs) {
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileExW(LongPath(JoinPath(d, L"*.log")).c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
            if (h == INVALID_HANDLE_VALUE) continue;
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                if (LowerW(fd.cFileName).find(L"player") == std::wstring::npos) continue;
                if (best.empty() || CompareFileTime(&fd.ftLastWriteTime, &bestT) > 0) {
                    best = JoinPath(d, fd.cFileName);
                    bestT = fd.ftLastWriteTime;
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        return best;
    }
    void Poll(double now) {
        if (file.empty() || now - scanAt > 3) {
            scanAt = now;
            std::wstring newest = NewestLog();
            if (!newest.empty() && !IEqualsW(newest, file)) {
                Reset();
                file = newest;
            }
        }
        if (file.empty()) return;
        HANDLE h = CreateFileW(LongPath(file).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return;
        LARGE_INTEGER size{};
        GetFileSizeEx(h, &size);
        uint64_t sz = (uint64_t)size.QuadPart;
        if (sz < offset) {   // the file was replaced
            offset = 0;
            partial.clear();
            baseJoins += s.joins;
            s = pbl::RobloxSession();
        }
        if (offset == 0 && sz > (32ull << 20)) offset = sz - (32ull << 20);   // a huge log: its end is enough
        uint64_t want = std::min<uint64_t>(sz - offset, 8ull << 20);
        if (want > 0) {
            LARGE_INTEGER pos;
            pos.QuadPart = (LONGLONG)offset;
            SetFilePointerEx(h, pos, nullptr, FILE_BEGIN);
            std::string buf((size_t)want, '\0');
            DWORD got = 0;
            if (ReadFile(h, &buf[0], (DWORD)want, &got, nullptr)) {
                buf.resize(got);
                offset += got;
                partial += buf;
                size_t start = 0, nl;
                while ((nl = partial.find('\n', start)) != std::string::npos) {
                    s.Feed(pbl::ParseRobloxLogLine(partial.substr(start, nl - start)));
                    start = nl + 1;
                }
                partial.erase(0, start);
                if (partial.size() > (1u << 20)) partial.clear();
            }
        }
        CloseHandle(h);
    }
};

// Small result boxes for work done on helper threads (they may outlive a monitor run).
struct HopBox {
    std::mutex m;
    bool busy = false, done = false;
    std::string result;
};

struct Engine {
    bool on = false;
    Pinger ping[PB_LINES];
    std::vector<float> hist[PB_LINES];
    // network basics
    std::string gateway;
    bool wifi = false;
    double netAt = -100;
    std::vector<std::string> localIps;
    // the internet provider's first router
    std::string isp, ispForGateway;
    double ispAt = -1000;
    std::shared_ptr<HopBox> ispBox;
    // the game server
    PbServer server;
    std::string pingIp;
    int serverTries = 0, serverAnswers = 0;
    std::shared_ptr<HopBox> lastHopBox;
    std::string lastHopFor;
    RobloxTail rbx;
    double rbxNotedAt = -100;
    // traffic
    bool trafficOn = false;
    std::string trafficWhy;
    double trafficRetryAt = 0, collectAt = 0;
    std::map<std::string, double> epScore;
    std::string epBest, epCandidate;
    int epCandidateTicks = 0;
    std::map<DWORD, std::wstring> pidExe;
    double pidAt = -100;
    std::vector<PbAppUse> apps;
    // bandwidth of the active adapter
    NET_IFINDEX ifIndex = 0;
    ULONG64 inOct = 0, outOct = 0;
    double bwAt = 0, ifAt = -100;
    double down = 0, up = 0;

    void Start() {
        on = true;
        for (auto& h : hist) h.clear();
        for (auto& p : ping) p.Start();
        server = PbServer();
        pingIp.clear();
        epScore.clear();
        epBest.clear();
        epCandidate.clear();
        apps.clear();
        down = up = 0;
        bwAt = 0;
        netAt = -100;
        trafficRetryAt = 0;
        RefreshNetInfo();
        Log("Ping Booster: live monitor started");
    }

    void Stop() {
        if (!on) return;
        on = false;
        for (auto& p : ping) p.Stop();
        if (trafficOn) pbtraffic::Stop();
        trafficOn = false;
        rbx.Reset();
        std::lock_guard<std::mutex> lk(G().m);
        G().mon = PbMonitor();
        G().rbx = RbxSnap();
    }

    void UpdateNetwork(double now) {
        NetInfo ni = GetNetInfo();   // a cheap copy; refreshed in the background
        if (ni.ready) {
            gateway = ni.connected ? ni.gateway : std::string();
            wifi = ni.wifi;
        }
        if (now - netAt < 15) return;
        netAt = now;
        RefreshNetInfo();   // async: the result shows up in GetNetInfo() a moment later
        localIps = LocalIpv4List();
        pbtraffic::SetLocalAddresses(localIps);
        if (now - ifAt > 30) {
            ifAt = now;
            IPAddr a;
            DWORD idx = 0;
            if (ToIpAddr(kAnchor, a) && GetBestInterface(a, &idx) == NO_ERROR && idx != ifIndex) {
                ifIndex = idx;
                bwAt = 0;
            }
        }
    }

    // The first router past your home network (the internet provider's), found like tracert does.
    void UpdateIspHop(double now) {
        if (ispBox) {
            bool done;
            std::string found;
            {
                std::lock_guard<std::mutex> lk(ispBox->m);
                done = ispBox->done;
                found = ispBox->result;
            }
            if (done) {   // dropped only after its lock is released
                isp = found;
                ispBox.reset();
            }
        }
        if (ispBox || gateway.empty()) return;
        if (ispForGateway == gateway && now - ispAt < (isp.empty() ? 120 : 600)) return;
        ispAt = now;
        ispForGateway = gateway;
        auto box = std::make_shared<HopBox>();
        box->busy = true;
        ispBox = box;
        std::string gw = gateway;
        std::thread([box, gw] {
            IPAddr a;
            std::string found;
            if (ToIpAddr(kAnchor, a)) {
                std::vector<Echo> r = ProbeRound(a, 8, 1000);
                for (size_t t = 2; t <= r.size(); t++) {
                    const Echo& e = r[t - 1];
                    if (!e.answered || e.from == gw || e.reached) continue;
                    if (pbl::IsPublic4(e.from) || pbl::IsCgnat4(e.from)) { found = e.from; break; }
                }
            }
            std::lock_guard<std::mutex> lk(box->m);
            box->result = found;
            box->done = true;
            box->busy = false;
        }).detach();
    }

    void SetServer(const std::string& ip, const std::string& source, const std::string& placeId, const std::string& jobId) {
        if (ip == server.ip && server.known) {
            server.placeId = placeId;
            server.jobId = jobId;
            return;
        }
        if (ip.empty() && !server.known) return;   // still no server: keep the internet line's history
        server = PbServer();
        hist[PB_GAME].clear();
        serverTries = serverAnswers = 0;
        lastHopBox.reset();
        if (ip.empty()) {
            pingIp.clear();
            return;
        }
        server.known = true;
        server.ip = ip;
        server.source = source;
        server.placeId = placeId;
        server.jobId = jobId;
        server.since = UnixNow();
        server.pingIp = ip;
        pingIp = ip;
        LookupLocationAsync(ip);
        Log("Ping Booster: game server %s (from %s)", ip.c_str(), source.c_str());
    }

    // Servers that ignore pings: ping the last router before them instead (a few ms short of the real ping).
    void UpdateLastHop() {
        if (!server.known || server.viaLastHop) return;
        if (lastHopBox) {
            std::lock_guard<std::mutex> lk(lastHopBox->m);
            if (!lastHopBox->done) return;
            if (lastHopFor == server.ip && !lastHopBox->result.empty()) {
                server.viaLastHop = true;
                server.pingIp = pingIp = lastHopBox->result;
                hist[PB_GAME].clear();
                Log("Ping Booster: %s ignores pings, pinging the router before it (%s)", server.ip.c_str(), pingIp.c_str());
            }
            return;   // tried once for this server
        }
        if (serverTries < 6 || serverAnswers > 0) return;
        auto box = std::make_shared<HopBox>();
        lastHopBox = box;
        lastHopFor = server.ip;
        std::string ip = server.ip;
        std::thread([box, ip] {
            IPAddr a;
            std::string hop;
            if (ToIpAddr(ip, a)) hop = LastHopBefore(a);
            std::lock_guard<std::mutex> lk(box->m);
            box->result = hop;
            box->done = true;
        }).detach();
    }

    void UpdateBandwidth(double now) {
        if (!ifIndex) return;
        MIB_IF_ROW2 row;
        memset(&row, 0, sizeof(row));
        row.InterfaceIndex = ifIndex;
        if (GetIfEntry2(&row) != NO_ERROR) return;
        if (bwAt > 0 && now - bwAt > 0.2 && row.InOctets >= inOct && row.OutOctets >= outOct) {
            double dt = now - bwAt;
            down = (double)(row.InOctets - inOct) * 8.0 / dt / 1e6;
            up = (double)(row.OutOctets - outOct) * 8.0 / dt / 1e6;
        }
        inOct = row.InOctets;
        outOct = row.OutOctets;
        bwAt = now;
    }

    // Per-app traffic, and the address the game talks to most (its server).
    void UpdateTraffic(double now, const std::set<DWORD>& gamePids, const std::string& gameName, bool lookForServer) {
        if (!trafficOn && now >= trafficRetryAt) {
            std::string why;
            trafficOn = pbtraffic::Start(&why);
            trafficWhy = trafficOn ? "" : why;
            if (!trafficOn) trafficRetryAt = now + 60;
            collectAt = now;
        }
        if (trafficOn && !pbtraffic::Running()) {
            trafficOn = false;
            trafficWhy = "Windows stopped sending network events.";
            trafficRetryAt = now + 60;
        }
        if (!trafficOn) { apps.clear(); return; }
        if (now - collectAt < 0.95) return;   // once a second: steadier numbers
        if (now - pidAt > 2) {
            pidAt = now;
            pidExe.clear();
            for (auto& p : ListProcesses()) pidExe[p.pid] = p.exe;
        }
        std::vector<pbtraffic::PidUse> perPid;
        std::vector<pbtraffic::Flow> flows;
        pbtraffic::Collect(perPid, flows);
        double dt = std::max(0.25, now - collectAt);
        collectAt = now;
        std::map<std::string, PbAppUse> byName;
        for (auto& u : perPid) {
            auto it = pidExe.find(u.pid);
            bool isGame = gamePids.count(u.pid) > 0;
            std::string name = isGame ? gameName : it != pidExe.end() ? FriendlyAppName(u.pid, it->second) : (u.pid == 4 ? "Windows" : "");
            if (name.empty()) continue;
            PbAppUse& a = byName[name];
            a.name = name;
            a.isGame = a.isGame || isGame;
            a.downMbps += (double)u.bytesIn * 8.0 / dt / 1e6;
            a.upMbps += (double)u.bytesOut * 8.0 / dt / 1e6;
        }
        apps.clear();
        for (auto& kv : byName)
            if (kv.second.downMbps + kv.second.upMbps >= 0.05) apps.push_back(kv.second);
        std::sort(apps.begin(), apps.end(), [](const PbAppUse& a, const PbAppUse& b) { return a.downMbps + a.upMbps > b.downMbps + b.upMbps; });
        if (apps.size() > 5) apps.resize(5);

        if (!lookForServer) return;
        for (auto& kv : epScore) kv.second *= 0.6;
        for (auto& f : flows) {
            if (f.v6 || !gamePids.count(f.pid)) continue;
            std::string ip = f.AddrText();
            if (!pbl::IsPublic4(ip)) continue;
            uint16_t p = f.port;
            if (p == 53 || p == 123 || p == 80 || p == 443 || (p >= 3478 && p <= 3481)) continue;   // DNS, time, web, voice relays
            double score = (double)(f.bytesIn + f.bytesOut) + 300.0 * (f.pktsIn + f.pktsOut);   // games send many small packets
            if (!f.udp) score *= 0.3;
            epScore[ip] += score;
        }
        std::string best;
        double bestScore = 0;
        for (auto it = epScore.begin(); it != epScore.end();) {
            if (it->second < 50) { it = epScore.erase(it); continue; }
            if (it->second > bestScore) { bestScore = it->second; best = it->first; }
            ++it;
        }
        // About 10+ packets a second for 3 seconds in a row before it counts as the server.
        if (bestScore < 4000) best.clear();
        if (best == epBest) { epCandidate.clear(); return; }
        if (best != epCandidate) { epCandidate = best; epCandidateTicks = 0; }
        if (++epCandidateTicks >= 3) {
            epBest = best;
            epCandidate.clear();
        }
    }

    void Tick(double now, const std::string& gameId, const std::string& gameName, const std::set<DWORD>& gamePids,
              pbl::SessionAccum* session) {
        UpdateNetwork(now);
        UpdateIspHop(now);
        bool roblox = gameId == "roblox";
        // ---- which server is the game on?
        std::string srvIp, source, place, job;
        RbxSnap snap;
        if (roblox) {
            rbx.Poll(now);
            snap.logFound = !rbx.file.empty();
            snap.inGame = rbx.s.inGame;
            snap.placeId = rbx.s.placeId;
            snap.jobId = rbx.s.jobId;
            snap.serverIp = rbx.s.serverIp;
            snap.joins = rbx.Joins();
            if (rbx.s.inGame && !rbx.s.serverIp.empty()) {
                srvIp = rbx.s.serverIp;
                source = "Roblox's log";
                place = rbx.s.placeId;
                job = rbx.s.jobId;
            }
        } else if (!rbx.file.empty()) {
            rbx.Reset();
        }
        UpdateBandwidth(now);
        UpdateTraffic(now, gamePids, gameName, !gameId.empty() && srvIp.empty());
        if (gameId.empty()) epBest.clear();
        if (srvIp.empty() && !epBest.empty()) {
            srvIp = epBest;
            source = "the game's network traffic";
        }
        if (gameId.empty()) srvIp.clear();
        SetServer(srvIp, source, place, job);
        UpdateLastHop();
        // ---- point the pingers at their targets
        std::string targets[PB_LINES] = {gateway, isp, server.known ? pingIp : std::string(kAnchor)};
        if (targets[PB_ISP] == targets[PB_ROUTER]) targets[PB_ISP].clear();
        for (int i = 0; i < PB_LINES; i++) ping[i].SetTarget(targets[i]);
        // ---- collect this half second's results
        float latest[PB_LINES];
        for (int i = 0; i < PB_LINES; i++) {
            std::vector<float> r = ping[i].Take();
            float v = -2;
            if (targets[i].empty()) v = -2;
            else if (!r.empty()) {
                bool lost = false;
                float worst = 0;
                for (float x : r) { if (x < 0) lost = true; else worst = std::max(worst, x); }
                v = lost ? -1.f : worst;
            }
            latest[i] = v;
            hist[i].push_back(v);
            if (hist[i].size() > 120) hist[i].erase(hist[i].begin());
        }
        if (server.known && latest[PB_GAME] > -1.5f) {
            serverTries++;
            if (latest[PB_GAME] >= 0) serverAnswers++;
        }
        // ---- publish
        PbMonitor m;
        m.running = true;
        m.game = gameName;
        m.gameId = gameId;
        m.server = server;
        if (server.known) {
            pbl::IpLocation loc;
            if (GetLocation(server.ip, loc) && loc.ok) m.server.location = loc.Text();
        }
        const char* labels[PB_LINES] = {"Your router", "Your internet provider", server.known ? "Game server" : "The internet"};
        for (int i = 0; i < PB_LINES; i++) {
            m.hist[i] = hist[i];
            m.line[i].label = labels[i];
            m.line[i].target = targets[i];
            m.line[i].active = !targets[i].empty();
            pbl::ComputeLine(hist[i], m.line[i], i == PB_ROUTER);
        }
        if (server.known && server.viaLastHop) m.line[PB_GAME].label = "Game server (last stop before it)";
        m.downMbps = down;
        m.upMbps = up;
        m.apps = apps;
        m.trafficAvailable = trafficOn;
        m.trafficNote = trafficWhy;
        m.wifi = wifi;
        m.gateway = gateway;
        pbl::Blame blame = pbl::AttributeSpikes(hist[PB_ROUTER], hist[PB_ISP], hist[PB_GAME], m.line[PB_ROUTER].median,
                                                m.line[PB_ISP].median, m.line[PB_GAME].median);
        pbl::MonitorVerdict(m, blame);
        if (roblox && server.known && !server.jobId.empty() && now - rbxNotedAt > 10) {
            const PbLine& gl = m.line[PB_GAME];
            if (gl.sent >= 20 && gl.lost < gl.sent) {
                rbxNotedAt = now;
                PbRbxServer r;
                r.placeId = server.placeId;
                r.jobId = server.jobId;
                r.ip = server.ip;
                r.location = m.server.location;
                r.ping = gl.median;
                r.seen = UnixNow();
                RememberRbx(r, false);
            }
        }
        if (session && !gameId.empty()) {
            session->Add(latest[PB_ROUTER], latest[PB_ISP], server.known ? latest[PB_GAME] : -2.f, m.line[PB_ROUTER].median,
                         m.line[PB_ISP].median, m.line[PB_GAME].median, m.server.location, server.ip);
            for (auto& a : apps)
                if (!a.isGame) { session->NoteDownload(a.downMbps, a.name); break; }
        }
        {
            std::lock_guard<std::mutex> lk(G().m);
            G().mon = std::move(m);
            G().rbx = snap;
        }
    }
};

void FinishSession(pbl::SessionAccum& s, bool notify) {
    double end = UnixNow();
    if (s.game.empty() || end - s.start < 60 || s.ok < 20) return;   // too short, or nothing could be measured
    PbReport r = s.Finish(end);
    AddReport(r);
    Log("Lag report (%s): %s", r.game.c_str(), r.summary.c_str());
    PbSettings st = PbGetSettings();
    if (notify && st.notifyLag && r.sev >= Severity::Warning)
        ShowTrayNotification("Lag report: " + r.game, r.summary + " Open XXX-TOOLS > Network for details.");
}

void BackgroundThread() {
    Shared& g = G();
    Engine eng;
    pbl::SessionAccum session;
    bool sessionOn = false;
    std::string gameId, gameName;
    std::set<DWORD> gamePids;
    double procAt = -100, lastWanted = -100, gameSeenAt = -100;
    while (!g.shutdown) {
        double now = NowSeconds();
        if (now - procAt >= 2.0) {
            procAt = now;
            std::vector<PbGame> games = PbGameList();
            std::vector<ProcEntry> procs = ListProcesses();
            std::string preferred = PbGetSettings().game;
            std::string foundId, foundName;
            std::set<DWORD> pids;
            for (int pass = 0; pass < 2 && foundId.empty(); pass++) {
                for (auto& gm : games) {
                    if (pass == 0 && gm.id != preferred) continue;
                    for (auto& p : procs)
                        if (ExeMatches(gm, p.exe)) pids.insert(p.pid);
                    if (!pids.empty()) { foundId = gm.id; foundName = gm.name; break; }
                }
            }
            if (!foundId.empty()) gameSeenAt = now;
            // A game that just closed: give it a few seconds (Roblox restarts its process when you switch servers).
            if (foundId.empty() && !gameId.empty() && now - gameSeenAt < 8) { foundId = gameId; foundName = gameName; }
            if (foundId != gameId) {
                if (sessionOn) { FinishSession(session, true); sessionOn = false; }
                gameId = foundId;
                gameName = foundName;
            }
            gamePids = pids;
        }
        PbSettings st = PbGetSettings();
        bool want = now < g.uiUntil.load() || g.finderOn || (!gameId.empty() && st.watchWhilePlaying);
        if (want) lastWanted = now;
        if (want && !eng.on) eng.Start();
        if (!want && eng.on && now - lastWanted > 5) eng.Stop();
        if (eng.on && !gameId.empty() && !sessionOn && st.watchWhilePlaying) {
            session = pbl::SessionAccum();
            session.start = UnixNow();
            session.game = gameName;
            sessionOn = true;
        }
        if (sessionOn && (gameId.empty() || !eng.on)) { FinishSession(session, true); sessionOn = false; }
        if (eng.on) eng.Tick(now, gameId, gameName, gamePids, sessionOn ? &session : nullptr);
        if (now < g.uiUntil.load()) RequestRedraw();
        double spent = NowSeconds() - now;
        if (spent < 0.5) Sleep((DWORD)((0.5 - spent) * 1000));
    }
    if (sessionOn) FinishSession(session, false);
    eng.Stop();
    g.bgDone = true;
}

// ================================================================ Roblox server finder
void SetFinder(const std::function<void(PbFinder&)>& fn) {
    {
        std::lock_guard<std::mutex> lk(G().m);
        fn(G().finder);
    }
    RequestRedraw();
}

RbxSnap RobloxSnap() {
    std::lock_guard<std::mutex> lk(G().m);
    return G().rbx;
}

bool LaunchRoblox(const std::string& place, const std::string& job) {
    std::string url = pbl::RobloxJoinUrl(place, job);
    if (url.empty()) return false;
    // As the signed-in user, not as administrator (XXX-TOOLS itself runs as administrator).
    if (ShellExecuteAsUser(W(url), L"", L"", SW_SHOWNORMAL)) return true;
    return (INT_PTR)ShellExecuteW(nullptr, L"open", W(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL) > 32;
}

// Waits for Roblox's log to show a finished join after `joinsBefore`.
bool WaitForJoin(int joinsBefore, double seconds, RbxSnap& out) {
    double end = NowSeconds() + seconds;
    while (NowSeconds() < end && !G().finderStop && !G().shutdown) {
        RbxSnap s = RobloxSnap();
        if (s.joins > joinsBefore && s.inGame && !s.serverIp.empty()) { out = s; return true; }
        Sleep(250);
    }
    return false;
}

std::string LocationText(const std::string& ip) {
    pbl::IpLocation loc;
    if (WaitLocation(ip, loc, 4)) return loc.Text();
    return ip;
}

void FinderThread() {
    Shared& g = G();
    PbSettings st = PbGetSettings();
    int maxTries = std::min(10, std::max(1, st.finderTries));
    int goodMs = st.finderGoodMs;
    SetFinder([&](PbFinder& f) {
        f = PbFinder();
        f.running = true;
        f.maxAttempts = maxTries;
        f.status = "Checking the server you're on...";
    });
    auto finish = [&](Severity sev, const std::string& result) {
        SetFinder([&](PbFinder& f) {
            f.running = false;
            f.done = true;
            f.sev = sev;
            f.result = result;
            f.status.clear();
        });
        Log("Roblox server finder: %s", result.c_str());
        g.finderOn = false;
    };
    // The live monitor reads Roblox's log; give it a moment to catch up.
    RbxSnap cur;
    for (int i = 0; i < 20 && !g.finderStop; i++) {
        cur = RobloxSnap();
        if (cur.inGame && !cur.serverIp.empty()) break;
        Sleep(250);
    }
    if (!cur.inGame || cur.serverIp.empty() || !pbl::IsDigits(cur.placeId)) {
        finish(Severity::Warning, "Join the Roblox game you want first, then press Find a better server.");
        return;
    }
    std::string place = cur.placeId;
    std::vector<std::string> tryJobs;   // the server of each line in f.tries
    struct Cand { std::string job, ip, loc; float ping = -1; };
    Cand start{cur.jobId, cur.serverIp, "", -1};
    start.loc = LocationText(start.ip);
    bool via = false;
    start.ping = MeasurePing(start.ip, 8, &via, &g.finderStop);
    SetFinder([&](PbFinder& f) {
        PbFinderTry t;
        t.location = start.loc;
        t.ping = start.ping;
        t.start = true;
        t.note = "the server you were on";
        f.tries.push_back(t);
    });
    tryJobs.push_back(start.job);
    if (start.ping >= 0) RememberRbx({place, start.job, start.ip, start.loc, start.ping, UnixNow()}, true);
    if (g.finderStop) { finish(Severity::Tip, "Stopped."); return; }
    if (start.ping >= 0 && start.ping <= goodMs) {
        finish(Severity::Good, Fmt("Your server is already great (%.0f ms, %s). No need to switch.", start.ping, start.loc.c_str()));
        return;
    }
    // ---- public servers of this place (no sign-in needed)
    SetFinder([&](PbFinder& f) { f.status = "Getting the list of servers..."; });
    std::vector<pbl::RobloxServerEntry> list;
    std::string cursor;
    for (int page = 0; page < 2; page++) {
        std::string body;
        DWORD status = 0;
        std::wstring path = L"/v1/games/" + W(place) + L"/servers/Public?sortOrder=Asc&excludeFullGames=true&limit=100";
        if (!cursor.empty()) {
            std::string enc;
            for (unsigned char c : cursor) enc += isalnum(c) || c == '-' || c == '_' || c == '.' ? std::string(1, (char)c) : Fmt("%%%02X", c);
            path += L"&cursor=" + W(enc);
        }
        if (!HttpsGet(L"games.roblox.com", path, body, &status)) {
            if (page == 0) {
                finish(Severity::Warning, status == 429 ? "Roblox is busy (too many requests). Try again in a minute."
                                                        : "Couldn't get this game's server list from Roblox. Try again in a minute.");
                return;
            }
            break;
        }
        cursor.clear();
        pbl::ParseRobloxServers(body, list, &cursor);
        if (cursor.empty()) break;
    }
    std::vector<pbl::RobloxServerEntry> cands;
    for (auto& s : list)
        if (s.id != start.job && s.maxPlayers > 0 && s.playing < s.maxPlayers) cands.push_back(s);
    if (cands.empty()) {
        finish(Severity::Tip, "This game has no other public servers with room right now (it may use private or reserved "
                              "servers for this part).");
        return;
    }
    std::shuffle(cands.begin(), cands.end(), std::mt19937(std::random_device{}()));
    Cand best = start;
    int tried = 0, failedInARow = 0;
    for (size_t i = 0; i < cands.size() && tried < maxTries && !g.finderStop && !g.shutdown; i++) {
        tried++;
        SetFinder([&](PbFinder& f) {
            f.attempt = tried;
            f.status = Fmt("Joining server %d of %d...", tried, maxTries);
        });
        int before = RobloxSnap().joins;
        if (!LaunchRoblox(place, cands[i].id)) { finish(Severity::Warning, "Couldn't start Roblox."); return; }
        RbxSnap now;
        if (!WaitForJoin(before, 75, now)) {
            if (g.finderStop) break;
            SetFinder([&](PbFinder& f) {
                PbFinderTry t;
                t.note = "didn't join in time";
                f.tries.push_back(t);
            });
            tryJobs.push_back("");
            if (++failedInARow >= 2) {
                finish(Severity::Warning, "Roblox didn't join the new servers. Check that Roblox is open and signed in, then try again.");
                return;
            }
            continue;
        }
        failedInARow = 0;
        Cand c{now.jobId, now.serverIp, "", -1};
        SetFinder([&](PbFinder& f) { f.status = Fmt("Measuring server %d of %d...", tried, maxTries); });
        c.loc = LocationText(c.ip);
        c.ping = MeasurePing(c.ip, 8, &via, &g.finderStop);
        bool better = c.ping >= 0 && (best.ping < 0 || c.ping < best.ping);
        if (better) best = c;
        SetFinder([&](PbFinder& f) {
            PbFinderTry t;
            t.location = c.loc;
            t.ping = c.ping;
            if (now.jobId != cands[i].id) t.note = "Roblox put you in a different server";
            f.tries.push_back(t);
        });
        tryJobs.push_back(c.job);
        if (c.ping >= 0) RememberRbx({place, c.job, c.ip, c.loc, c.ping, UnixNow()}, true);
        if (c.ping >= 0 && c.ping <= goodMs) break;
    }
    bool stopped = g.finderStop;
    RbxSnap last = RobloxSnap();
    std::string landed;   // "" = on the best server; otherwise why not
    if (!stopped && best.job != last.jobId && !best.job.empty()) {
        SetFinder([&](PbFinder& f) { f.status = "Going back to the best server..."; });
        int before = last.joins;
        LaunchRoblox(place, best.job);
        RbxSnap now;
        if (!WaitForJoin(before, 75, now)) landed = "Roblox didn't get back to it in time.";
        else if (now.jobId != best.job) landed = "It filled up meanwhile, so Roblox put you in another server.";
    }
    SetFinder([&](PbFinder& f) {
        for (size_t k = 0; k < f.tries.size() && k < tryJobs.size(); k++)
            f.tries[k].best = best.ping >= 0 && !best.job.empty() && tryJobs[k] == best.job;
    });
    if (stopped) { finish(Severity::Tip, "Stopped. You're on the last server it joined."); return; }
    if (best.ping < 0) { finish(Severity::Warning, "Couldn't measure the servers' ping."); return; }
    if (!landed.empty()) {
        finish(Severity::Tip, Fmt("The best one was in %s (%.0f ms). ", best.loc.c_str(), best.ping) + landed);
        return;
    }
    if (best.job == start.job)
        finish(Severity::Tip, Fmt("Your first server was the best one (%.0f ms). The others were farther away.", best.ping));
    else
        finish(Severity::Good, start.ping >= 0
                                   ? Fmt("Moved you to a server in %s: %.0f ms (was %.0f ms).", best.loc.c_str(), best.ping, start.ping)
                                   : Fmt("Moved you to a server in %s: %.0f ms.", best.loc.c_str(), best.ping));
}

// ================================================================ route check
void SetRoute(const std::function<void(PbRoute&)>& fn) {
    {
        std::lock_guard<std::mutex> lk(G().m);
        fn(G().route);
    }
    RequestRedraw();
}

void RouteThread(std::string target, std::string label, bool gameServer) {
    Shared& g = G();
    EnsureWinsock();
    auto fail = [&](const std::string& why) {
        SetRoute([&](PbRoute& r) {
            r.running = false;
            r.done = true;
            r.error = why;
        });
        g.routeOn = false;
    };
    IPAddr dst;
    std::string ip = Trim(target);
    if (!ToIpAddr(ip, dst)) {
        addrinfo hints{}, *res = nullptr;
        hints.ai_family = AF_INET;
        if (getaddrinfo(ip.c_str(), nullptr, &hints, &res) != 0 || !res) { fail("Couldn't find that address."); return; }
        dst = ((sockaddr_in*)res->ai_addr)->sin_addr.S_un.S_addr;
        freeaddrinfo(res);
        if (label.empty()) label = ip;
        ip = Ip4Text(dst);
    }
    SetRoute([&](PbRoute& r) { r.target = ip; r.targetLabel = label.empty() ? ip : label; });
    // Round 1: how many stops there are, and whether the target answers at all.
    std::vector<Echo> first = ProbeRound(dst, 30, 1500);
    int destTtl = 0, lastAns = 0;
    for (int t = 1; t <= (int)first.size(); t++) {
        if (first[t - 1].reached && !destTtl) destTtl = t;
        if (first[t - 1].answered) lastAns = t;
    }
    if (lastAns == 0) { fail("Nothing on the way answered. Check your connection and try again."); return; }
    int maxTtl = destTtl ? destTtl : std::min(30, lastAns + 1);
    std::vector<PbHop> hops(maxTtl);
    std::vector<std::map<std::string, int>> seen(maxTtl);
    std::vector<double> sums(maxTtl, 0);
    std::vector<int> oks(maxTtl, 0);
    auto record = [&](const std::vector<Echo>& res) {
        for (int t = 1; t <= maxTtl && t <= (int)res.size(); t++) {
            PbHop& h = hops[t - 1];
            const Echo& e = res[t - 1];
            h.ttl = t;
            h.sent++;
            if (!e.answered) { h.lost++; continue; }
            seen[t - 1][e.from]++;
            oks[t - 1]++;
            sums[t - 1] += e.ms;
            h.best = h.best < 0 ? e.ms : std::min(h.best, e.ms);
            h.worst = std::max(h.worst, e.ms);
            h.avg = (float)(sums[t - 1] / oks[t - 1]);
            int n = -1;
            for (auto& kv : seen[t - 1])
                if (kv.second > n) { n = kv.second; h.ip = kv.first; }
        }
    };
    record(first);
    auto names = std::make_shared<NameBox>();
    std::set<std::string> asked;
    auto askNames = [&] {
        std::vector<std::string> ips;
        for (auto& h : hops)
            if (!h.ip.empty() && !asked.count(h.ip) && !pbl::IsPrivate4(h.ip)) { asked.insert(h.ip); ips.push_back(h.ip); }
        LookupNamesAsync(names, ips);
    };
    askNames();
    if (gameServer) {
        LookupLocationAsync(ip);
        LookupLocationAsync("");   // this PC's rough location, for the distance
    }
    const int rounds = 10;
    for (int round = 2; round <= rounds && !g.routeStop && !g.shutdown; round++) {
        double t0 = NowSeconds();
        record(ProbeRound(dst, maxTtl, 1500));
        if (round == 3) askNames();
        SetRoute([&](PbRoute& r) {
            r.hops = hops;
            r.reached = destTtl > 0;
            r.progress = (float)round / rounds;
        });
        double spent = NowSeconds() - t0;
        if (spent < 0.8) Sleep((DWORD)((0.8 - spent) * 1000));
    }
    if (g.routeStop) {
        SetRoute([&](PbRoute& r) { r.running = false; r.done = false; r.progress = 0; });
        g.routeOn = false;
        return;
    }
    Sleep(300);   // last name answers
    {
        std::lock_guard<std::mutex> lk(names->m);
        for (auto& h : hops) {
            auto it = names->names.find(h.ip);
            if (it != names->names.end()) h.name = it->second;
        }
    }
    PbRoute result;
    result.target = ip;
    result.targetLabel = label.empty() ? ip : label;
    result.hops = hops;
    result.reached = destTtl > 0;
    pbl::IpLocation me, there;
    if (gameServer && WaitLocation("", me, 4) && WaitLocation(ip, there, 4) && me.hasLoc && there.hasLoc) {
        double km = pbl::DistanceKm(me.lat, me.lon, there.lat, there.lon);
        result.idealMs = pbl::IdealPingMs(km);
        result.distanceText = pbl::KmText(km) + " away (" + there.Text() + ")";
    }
    pbl::AnalyzeRoute(result, GetNetInfo().gateway);
    result.running = false;
    result.done = true;
    result.progress = 1;
    SetRoute([&](PbRoute& r) { r = result; });
    Log("Route check to %s: %d stops, %.0f ms. %s", ip.c_str(), (int)hops.size(), result.totalMs, result.verdict.c_str());
    g.routeOn = false;
}

// ================================================================ busy-home test
void SetLoad(const std::function<void(PbLoadTest&)>& fn) {
    {
        std::lock_guard<std::mutex> lk(G().m);
        fn(G().load);
    }
    RequestRedraw();
}

// Pings the router and the target every 250 ms for `seconds`; also reads this PC's traffic.
bool MeasureStage(const std::string& router, const std::string& target, double seconds, int stage, std::vector<float>& rOut,
                  std::vector<float>& tOut, double* down, double* up) {
    Shared& g = G();
    std::atomic<bool> stop{false};
    std::mutex m;
    auto worker = [&](std::string ip, std::vector<float>* out) {
        IPAddr a;
        if (!ToIpAddr(ip, a)) return;
        HANDLE icmp = IcmpCreateFile();
        if (icmp == INVALID_HANDLE_VALUE) return;
        while (!stop) {
            double t0 = NowSeconds();
            Echo e = PingOnce(icmp, a, 1000);
            {
                std::lock_guard<std::mutex> lk(m);
                out->push_back(e.reached ? e.ms : -1.f);
            }
            double spent = NowSeconds() - t0;
            if (spent < 0.25) Sleep((DWORD)((0.25 - spent) * 1000));
        }
        IcmpCloseHandle(icmp);
    };
    std::thread a(worker, router, &rOut), b(worker, target, &tOut);
    // this PC's traffic over the stage
    IPAddr anchor;
    DWORD idx = 0;
    MIB_IF_ROW2 row0;
    memset(&row0, 0, sizeof(row0));
    bool haveRow = ToIpAddr(kAnchor, anchor) && GetBestInterface(anchor, &idx) == NO_ERROR;
    if (haveRow) { row0.InterfaceIndex = idx; haveRow = GetIfEntry2(&row0) == NO_ERROR; }
    double start = NowSeconds();
    while (!g.loadStop && !g.shutdown) {
        double el = NowSeconds() - start;
        if (el >= seconds) break;
        SetLoad([&](PbLoadTest& t) { t.stage = stage; t.progress = (float)(el / seconds); });
        Sleep(200);
    }
    stop = true;
    a.join();
    b.join();
    if (haveRow && down && up) {
        MIB_IF_ROW2 row1;
        memset(&row1, 0, sizeof(row1));
        row1.InterfaceIndex = idx;
        double dt = std::max(0.5, NowSeconds() - start);
        if (GetIfEntry2(&row1) == NO_ERROR && row1.InOctets >= row0.InOctets && row1.OutOctets >= row0.OutOctets) {
            *down = (double)(row1.InOctets - row0.InOctets) * 8 / dt / 1e6;
            *up = (double)(row1.OutOctets - row0.OutOctets) * 8 / dt / 1e6;
        }
    }
    return !g.loadStop && !g.shutdown;
}

void LoadThread() {
    Shared& g = G();
    PbMonitor mon = PbGetMonitor();
    std::string target = mon.server.known && !mon.server.pingIp.empty() ? mon.server.pingIp : std::string(kAnchor);
    std::string router = !mon.gateway.empty() ? mon.gateway : GetNetInfo().gateway;
    std::vector<float> qr, qt, br, bt;
    auto end = [&](bool cancelled) {
        if (cancelled) SetLoad([&](PbLoadTest& t) { t = PbLoadTest(); });
        g.loadOn = false;
    };
    {
        std::lock_guard<std::mutex> lk(g.loadM);
        g.loadContinue = false;   // before the Continue button can appear, so a quick click is never lost
    }
    if (!MeasureStage(router, target, 10, 1, qr, qt, nullptr, nullptr)) { end(true); return; }
    {
        PbLine quiet, quietR;
        pbl::ComputeLine(qt, quiet, false);
        pbl::ComputeLine(qr, quietR, true);
        quiet.label = target == kAnchor ? "The internet" : "Game server";
        SetLoad([&](PbLoadTest& t) { t.stage = 2; t.progress = 0; t.quiet = quiet; t.quietRouter = quietR; });
    }
    // Wait (up to 10 minutes) for the user to start a download or a video and press Continue.
    {
        std::unique_lock<std::mutex> lk(g.loadM);
        g.loadCv.wait_for(lk, std::chrono::minutes(10), [&] { return g.loadContinue || g.loadStop || g.shutdown; });
        if (!g.loadContinue) { lk.unlock(); end(true); return; }
    }
    double down = 0, up = 0;
    if (!MeasureStage(router, target, 20, 3, br, bt, &down, &up)) { end(true); return; }
    PbLoadTest res;
    {
        std::lock_guard<std::mutex> lk(g.m);
        res = g.load;
    }
    pbl::ComputeLine(bt, res.busy, false);
    pbl::ComputeLine(br, res.busyRouter, true);
    res.downMbps = down;
    res.upMbps = up;
    pbl::LoadVerdict(res);
    res.stage = 4;
    res.progress = 1;
    SetLoad([&](PbLoadTest& t) { t = res; });
    Log("Busy-home test: +%.0f ms when busy (grade %s)", res.increase, res.grade.c_str());
    end(false);
}

// ================================================================ game traffic priority (Windows QoS policies)
bool SafeExe(const std::string& s) {
    if (s.empty() || s.size() > 100) return false;
    for (char c : s)
        if (!(isalnum((unsigned char)c) || c == ' ' || c == '.' || c == '_' || c == '-')) return false;
    return true;
}

void PrioritySync(bool on, std::vector<std::string>& log) {
    const std::wstring qosKey = L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\QoS";
    // The rules live in the local computer's lasting store ("localhost"), so they survive restarts until undone.
    std::string remove =
        "Get-NetQosPolicy -PolicyStore localhost -ErrorAction SilentlyContinue | Where-Object { $_.Name -like 'XXX-TOOLS *' } | "
        "ForEach-Object { Remove-NetQosPolicy -Name $_.Name -PolicyStore localhost -Confirm:$false -ErrorAction SilentlyContinue }\n";
    if (!on) {
        RunResult rr = RunPowerShell(remove + "Write-Output 'REMOVED'", 60000);
        log.push_back(rr.output.find("REMOVED") != std::string::npos ? "Game traffic priority removed."
                                                                     : "Couldn't remove the game priority rules.");
        std::vector<std::string> l2;
        backup::RestoreGroup(kQosGroup, &l2);
        backup::ClearExtra(kQosMark);
        return;
    }
    std::vector<std::pair<std::string, std::string>> games = {
        {"Roblox", "RobloxPlayerBeta.exe"}, {"Fortnite", "FortniteClient-Win64-Shipping.exe"}, {"Valorant", "VALORANT-Win64-Shipping.exe"}};
    for (auto& c : CfgSnapshot().customGames) {
        std::string exe = Trim(c);
        if (!SafeExe(exe)) continue;
        if (exe.size() < 4 || !IEquals(exe.substr(exe.size() - 4), ".exe")) exe += ".exe";
        std::string name = exe.substr(0, exe.size() - 4);
        games.push_back({name, exe});
    }
    std::string script = "$made = 0\n" + remove;
    for (auto& g : games) {
        script += "try { New-NetQosPolicy -Name " + PsQuoteU("XXX-TOOLS " + g.first) + " -AppPathNameMatchCondition " + PsQuoteU(g.second) +
                  " -DSCPAction 46 -NetworkProfile All -IPProtocolMatchCondition Both -PolicyStore localhost -ErrorAction Stop | Out-Null; $made++ } "
                  "catch { Write-Output ('ERR ' + $_.Exception.Message) }\n";
    }
    script += "Write-Output ('MADE ' + $made)\n";
    RunResult rr = RunPowerShell(script, 90000);
    int made = 0;
    size_t p = rr.output.find("MADE ");
    if (p != std::string::npos) made = atoi(rr.output.c_str() + p + 5);
    if (made <= 0) {
        log.push_back("Windows didn't accept the priority rules." + (rr.output.empty() ? std::string() : " " + Trim(rr.output).substr(0, 200)));
        return;
    }
    // Without this, Windows only marks traffic on company (domain) networks. Microsoft KB 2733528.
    backup::SetString(kQosGroup, HKEY_LOCAL_MACHINE, qosKey, L"Do not use NLA", L"1");
    backup::SetExtra(kQosMark, "1", false);
    log.push_back(Fmt("Game traffic priority on for %d game%s. Restart your PC to finish.", made, made == 1 ? "" : "s"));
}

} // namespace

// ================================================================ public
std::vector<PbGame> PbGameList() {
    std::vector<PbGame> v;
    v.push_back({"roblox", "Roblox", {"robloxplayerbeta.exe"}, true});
    v.push_back({"fortnite", "Fortnite", {"fortniteclient-win64-shipping"}, true});
    v.push_back({"valorant", "Valorant", {"valorant-win64-shipping.exe"}, true});
    for (auto& c : CfgSnapshot().customGames) {
        std::string exe = ToLower(Trim(c));
        if (exe.empty()) continue;
        if (exe.size() < 4 || exe.compare(exe.size() - 4, 4, ".exe") != 0) exe += ".exe";
        std::string name = Trim(c);
        if (name.size() > 4 && IEquals(name.substr(name.size() - 4), ".exe")) name = name.substr(0, name.size() - 4);
        bool dup = false;
        for (auto& g : v) dup = dup || g.id == exe;
        if (!dup) v.push_back({exe, name, {exe}, false});
    }
    return v;
}

void PbStartBackground() {
    Shared& g = G();
    bool expected = false;
    if (!g.bgStarted.compare_exchange_strong(expected, true)) return;
    g.bg = std::thread(BackgroundThread);
}

void PbWantMonitor() {
    G().uiUntil = NowSeconds() + 1.5;
    PbStartBackground();
}

PbMonitor PbGetMonitor() {
    std::lock_guard<std::mutex> lk(G().m);
    return G().mon;
}

std::vector<PbReport> PbReports() {
    Store& s = Sto();
    std::lock_guard<std::mutex> lk(s.m);
    LoadReportsLocked(s);
    return s.reports;
}

void PbClearReports() {
    Store& s = Sto();
    std::lock_guard<std::mutex> lk(s.m);
    s.reports.clear();
    s.reportsLoaded = true;
    SaveReportsLocked(s);
}

PbSettings PbGetSettings() {
    Store& s = Sto();
    std::lock_guard<std::mutex> lk(s.m);
    LoadSettingsLocked(s);
    return s.settings;
}

void PbSetSettings(const PbSettings& v) {
    Store& s = Sto();
    std::lock_guard<std::mutex> lk(s.m);
    s.settings = v;
    s.settingsLoaded = true;
    WriteFileBytes(PbFile(L"pingbooster.ini"), pbl::SettingsToText(v));
}

bool PbRobloxInGame(std::string* placeId) {
    RbxSnap s = RobloxSnap();
    if (placeId) *placeId = s.placeId;
    return s.inGame && !s.serverIp.empty();
}

void PbStartFinder() {
    Shared& g = G();
    bool expected = false;
    if (!g.finderOn.compare_exchange_strong(expected, true)) return;
    g.finderStop = false;
    PbStartBackground();
    std::thread(FinderThread).detach();
}

void PbStopFinder() { G().finderStop = true; }

std::vector<PbRbxServer> PbRobloxServers(const std::string& placeId) {
    Store& s = Sto();
    std::lock_guard<std::mutex> lk(s.m);
    LoadRbxLocked(s);
    return pbl::RbxForPlace(s.rbx, placeId, UnixNow());
}

bool PbJoinRobloxServer(const std::string& placeId, const std::string& jobId) {
    Log("Joining Roblox server %s of place %s", jobId.c_str(), placeId.c_str());
    return LaunchRoblox(placeId, jobId);
}

bool PbHasServerList(const std::string& gameId) { return gameId == "fortnite"; }

void PbStartRegionTest(const std::string& gameId) {
    Shared& g = G();
    if (!PbHasServerList(gameId)) return;
    bool expected = false;
    if (!g.regionOn.compare_exchange_strong(expected, true)) return;
    {
        std::lock_guard<std::mutex> lk(g.m);
        g.region = PbRegionTest();
        g.region.running = true;
        g.region.gameId = gameId;
    }
    std::thread([gameId] {
        Shared& gs = G();
        EnsureWinsock();
        const auto& eps = pbl::FortniteEndpoints();
        std::vector<PbRegionRow> rows(eps.size());
        std::atomic<int> finished{0};
        std::vector<std::thread> workers;
        // Every location at once: 10 pings each, a quarter second apart (about 3 seconds in all).
        for (size_t i = 0; i < eps.size(); i++) {
            rows[i].region = eps[i].region;
            rows[i].name = eps[i].name;
            rows[i].host = eps[i].host;
            workers.emplace_back([&rows, &finished, i] {
                PbRegionRow& r = rows[i];
                addrinfo hints{}, *res = nullptr;
                hints.ai_family = AF_INET;
                IPAddr dst = 0;
                if (getaddrinfo(r.host.c_str(), nullptr, &hints, &res) == 0 && res) {
                    dst = ((sockaddr_in*)res->ai_addr)->sin_addr.S_un.S_addr;
                    freeaddrinfo(res);
                    r.ip = Ip4Text(dst);
                    HANDLE icmp = IcmpCreateFile();
                    if (icmp != INVALID_HANDLE_VALUE) {
                        std::vector<float> ok;
                        float prev = -1;
                        double jit = 0;
                        for (int k = 0; k < 10 && !G().shutdown; k++) {
                            double t0 = NowSeconds();
                            Echo e = PingOnce(icmp, dst, 1000);
                            r.sent++;
                            if (e.reached) {
                                if (prev >= 0) jit += std::fabs(e.ms - prev);
                                prev = e.ms;
                                ok.push_back(e.ms);
                            } else r.lost++;
                            double spent = NowSeconds() - t0;
                            if (spent < 0.25) Sleep((DWORD)((0.25 - spent) * 1000));
                        }
                        IcmpCloseHandle(icmp);
                        if (!ok.empty()) r.ping = pbl::Median(ok);
                        if (ok.size() > 1) r.jitter = (float)(jit / (ok.size() - 1));
                    }
                }
                int n = ++finished;
                std::lock_guard<std::mutex> lk(G().m);
                G().region.progress = (float)n / (float)rows.size();
                RequestRedraw();
            });
        }
        for (auto& w : workers) w.join();
        pbl::RankRegions(rows);
        int answered = 0;
        for (auto& r : rows) answered += r.ping >= 0;
        {
            std::lock_guard<std::mutex> lk(gs.m);
            gs.region.rows = rows;
            gs.region.running = false;
            gs.region.done = true;
            gs.region.progress = 1;
            if (answered == 0) gs.region.error = "None of the servers answered. Check your connection, or your network may block ping checks.";
        }
        if (answered) Log("Fortnite server list: best %s (%s) %.0f ms", rows[0].name.c_str(), rows[0].region.c_str(), rows[0].ping);
        RequestRedraw();
        gs.regionOn = false;
    }).detach();
}

PbRegionTest PbGetRegionTest() {
    std::lock_guard<std::mutex> lk(G().m);
    return G().region;
}

PbFinder PbGetFinder() {
    std::lock_guard<std::mutex> lk(G().m);
    return G().finder;
}

void PbStartRoute(const std::string& target) {
    Shared& g = G();
    bool expected = false;
    if (!g.routeOn.compare_exchange_strong(expected, true)) return;
    g.routeStop = false;
    std::string t = Trim(target), label;
    bool gameServer = false;
    if (t.empty()) {
        PbMonitor m = PbGetMonitor();
        if (m.server.known) {
            gameServer = true;
            t = m.server.ip;
            label = (m.game.empty() ? std::string("Game") : m.game) + " server" + (m.server.location.empty() ? "" : " in " + m.server.location);
        } else {
            t = kAnchor;
            label = "the internet (1.1.1.1)";
        }
    }
    {
        std::lock_guard<std::mutex> lk(g.m);
        g.route = PbRoute();
        g.route.running = true;
        g.route.target = t;
        g.route.targetLabel = label.empty() ? t : label;
    }
    std::thread(RouteThread, t, label, gameServer).detach();
}

void PbStopRoute() { G().routeStop = true; }

PbRoute PbGetRoute() {
    std::lock_guard<std::mutex> lk(G().m);
    return G().route;
}

void PbLoadTestStart() {
    Shared& g = G();
    bool expected = false;
    if (!g.loadOn.compare_exchange_strong(expected, true)) return;
    g.loadStop = false;
    {
        std::lock_guard<std::mutex> lk(g.m);
        g.load = PbLoadTest();
        g.load.stage = 1;
    }
    std::thread(LoadThread).detach();
}

void PbLoadTestContinue() {
    Shared& g = G();
    {
        std::lock_guard<std::mutex> lk(g.loadM);
        g.loadContinue = true;
    }
    g.loadCv.notify_all();
}

void PbLoadTestCancel() {
    Shared& g = G();
    g.loadStop = true;
    g.loadCv.notify_all();
    if (!g.loadOn) {
        std::lock_guard<std::mutex> lk(g.m);
        g.load = PbLoadTest();
    }
}

PbLoadTest PbGetLoadTest() {
    std::lock_guard<std::mutex> lk(G().m);
    return G().load;
}

Job& PbTweakJob() { return G().tweakJob; }

bool PbPriorityApplied() {
    std::string v;
    return backup::GetExtra(kQosMark, v) || backup::HasGroup(kQosGroup);
}

void PbApplyPriorityAsync(bool on) {
    G().tweakJob.Start([on](Job& job) {
        job.SetStatus(on ? "Adding the priority rules..." : "Removing the priority rules...");
        std::vector<std::string> log;
        PrioritySync(on, log);
        for (auto& l : log) {
            job.AddLine(l);
            Log("%s", l.c_str());
        }
        bool ok = on ? PbPriorityApplied() : !PbPriorityApplied();
        job.SetOk(ok);
        job.SetStatus(log.empty() ? "Done." : log.back());
        Toast(ok ? Severity::Good : Severity::Warning, log.empty() ? "Done." : log.back());
    });
}

void internal::RevertPingBooster(std::vector<std::string>& log) {
    if (!PbPriorityApplied()) return;
    PrioritySync(false, log);
}

void PbShutdown() {
    Shared& g = G();
    g.shutdown = true;
    g.finderStop = true;
    g.routeStop = true;
    g.loadStop = true;
    g.loadCv.notify_all();
    if (g.bg.joinable()) {
        // Give it a moment to stop the pingers, the network watcher and save the lag report.
        for (int i = 0; i < 60 && !g.bgDone; i++) Sleep(50);
        if (g.bgDone) g.bg.join();
        else {
            g.bg.detach();
            pbtraffic::Stop();
        }
    }
}

} // namespace sp
