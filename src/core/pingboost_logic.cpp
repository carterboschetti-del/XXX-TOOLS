// XXX-TOOLS - Ping Booster logic (platform-neutral). See pingboost_logic.h.
#include "pingboost_logic.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace sp {
namespace pbl {

// ================================================================ JSON
const JVal* JVal::get(const std::string& key) const {
    if (type != Obj) return nullptr;
    for (auto& kv : obj)
        if (kv.first == key) return &kv.second;
    return nullptr;
}
std::string JVal::str(const std::string& key) const {
    const JVal* v = get(key);
    return v && v->type == Str ? v->s : std::string();
}
double JVal::num(const std::string& key, double def) const {
    const JVal* v = get(key);
    return v && v->type == Num ? v->n : def;
}

namespace {

struct JParser {
    const char* p;
    const char* end;
    int depth = 0;

    void Ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++; }
    bool Lit(const char* s) {
        size_t n = strlen(s);
        if ((size_t)(end - p) < n || memcmp(p, s, n) != 0) return false;
        p += n;
        return true;
    }
    static void PutUtf8(std::string& o, unsigned cp) {
        if (cp < 0x80) o += (char)cp;
        else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
        else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
    }
    bool Hex4(unsigned& v) {
        if (end - p < 4) return false;
        v = 0;
        for (int i = 0; i < 4; i++) {
            char c = *p++;
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool Str(std::string& o) {
        if (p >= end || *p != '"') return false;
        p++;
        while (p < end) {
            char c = *p++;
            if (c == '"') return true;
            if (c != '\\') { o += c; continue; }
            if (p >= end) return false;
            char e = *p++;
            switch (e) {
            case '"': o += '"'; break;
            case '\\': o += '\\'; break;
            case '/': o += '/'; break;
            case 'b': o += '\b'; break;
            case 'f': o += '\f'; break;
            case 'n': o += '\n'; break;
            case 'r': o += '\r'; break;
            case 't': o += '\t'; break;
            case 'u': {
                unsigned cp = 0;
                if (!Hex4(cp)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    unsigned lo = 0;
                    if (end - p >= 2 && p[0] == '\\' && p[1] == 'u') {
                        p += 2;
                        if (!Hex4(lo)) return false;
                        if (lo >= 0xDC00 && lo <= 0xDFFF) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        else { PutUtf8(o, 0xFFFD); cp = lo; }
                    } else cp = 0xFFFD;
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) cp = 0xFFFD;
                PutUtf8(o, cp);
                break;
            }
            default: return false;
            }
        }
        return false;
    }
    bool Val(JVal& v) {
        if (++depth > 64) return false;
        Ws();
        bool ok = false;
        if (p < end) {
            char c = *p;
            if (c == '{') {
                p++;
                v.type = JVal::Obj;
                Ws();
                if (p < end && *p == '}') { p++; ok = true; }
                else {
                    while (true) {
                        Ws();
                        std::string key;
                        if (!Str(key)) break;
                        Ws();
                        if (p >= end || *p != ':') break;
                        p++;
                        JVal child;
                        if (!Val(child)) break;
                        v.obj.emplace_back(std::move(key), std::move(child));
                        Ws();
                        if (p < end && *p == ',') { p++; continue; }
                        if (p < end && *p == '}') { p++; ok = true; }
                        break;
                    }
                }
            } else if (c == '[') {
                p++;
                v.type = JVal::Arr;
                Ws();
                if (p < end && *p == ']') { p++; ok = true; }
                else {
                    while (true) {
                        JVal child;
                        if (!Val(child)) break;
                        v.arr.push_back(std::move(child));
                        Ws();
                        if (p < end && *p == ',') { p++; continue; }
                        if (p < end && *p == ']') { p++; ok = true; }
                        break;
                    }
                }
            } else if (c == '"') {
                v.type = JVal::Str;
                ok = Str(v.s);
            } else if (c == 't') {
                v.type = JVal::Bool; v.b = true; ok = Lit("true");
            } else if (c == 'f') {
                v.type = JVal::Bool; v.b = false; ok = Lit("false");
            } else if (c == 'n') {
                v.type = JVal::Null; ok = Lit("null");
            } else if (c == '-' || (c >= '0' && c <= '9')) {
                // strtod needs a terminated buffer: copy the number's characters first.
                const char* s = p;
                while (p < end && (isdigit((unsigned char)*p) || *p == '-' || *p == '+' || *p == '.' || *p == 'e' || *p == 'E')) p++;
                std::string num(s, p);
                char* stop = nullptr;
                v.type = JVal::Num;
                v.n = strtod(num.c_str(), &stop);
                ok = stop && *stop == 0 && !num.empty();
            }
        }
        depth--;
        return ok;
    }
};

std::string Clean(const std::string& s) {   // one line, no tabs (for the reports file)
    std::string o = s;
    for (char& c : o)
        if (c == '\t' || c == '\r' || c == '\n') c = ' ';
    return o;
}

bool IsBad(float v, float med, bool routerLine) {   // lost, or a spike
    if (v < -1.5f) return false;          // no data
    if (v < 0) return true;               // lost
    return IsSpike(v, med, routerLine);
}

// Does a router/provider sample explain a bad game sample? It must be lost too, or spike at least half as much.
bool Explains(float other, float medOther, bool routerLine, float game, float medGame) {
    if (!IsBad(other, medOther, routerLine)) return false;
    if (other < 0 || game < 0) return true;
    return (other - medOther) >= 0.5f * (game - medGame);
}

} // namespace

bool ParseJson(const std::string& text, JVal& out) {
    JParser jp{text.data(), text.data() + text.size()};
    out = JVal();
    if (!jp.Val(out)) return false;
    jp.Ws();
    return jp.p == jp.end;
}

// ================================================================ IPv4
bool ParseIp4(const std::string& s, unsigned char out[4]) {
    unsigned a, b, c, d;
    char tail = 0;
    if (sscanf(s.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4) return false;
    if (a > 255 || b > 255 || c > 255 || d > 255) return false;
    out[0] = (unsigned char)a; out[1] = (unsigned char)b; out[2] = (unsigned char)c; out[3] = (unsigned char)d;
    return true;
}

bool IsPrivate4(const std::string& ip) {
    unsigned char b[4];
    if (!ParseIp4(ip, b)) return false;
    return b[0] == 10 || b[0] == 127 || (b[0] == 172 && (b[1] & 0xF0) == 16) || (b[0] == 192 && b[1] == 168) ||
           (b[0] == 169 && b[1] == 254);
}

bool IsCgnat4(const std::string& ip) {
    unsigned char b[4];
    if (!ParseIp4(ip, b)) return false;
    return b[0] == 100 && (b[1] & 0xC0) == 64;
}

bool IsPublic4(const std::string& ip) {
    unsigned char b[4];
    if (!ParseIp4(ip, b)) return false;
    if (IsPrivate4(ip) || IsCgnat4(ip)) return false;
    if (b[0] == 0 || b[0] >= 224) return false;   // "this network", multicast, reserved
    return true;
}

// ================================================================ Roblox
bool IsRobloxJobId(const std::string& s) {
    if (s.size() != 36) return false;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        bool dashPos = i == 8 || i == 13 || i == 18 || i == 23;
        if (dashPos ? c != '-' : !isxdigit((unsigned char)c)) return false;
    }
    return true;
}

bool IsDigits(const std::string& s) {
    if (s.empty() || s.size() > 20) return false;
    for (char c : s)
        if (!isdigit((unsigned char)c)) return false;
    return true;
}

namespace {
std::string ReadIpAt(const std::string& line, size_t pos) {
    size_t e = pos;
    while (e < line.size() && (isdigit((unsigned char)line[e]) || line[e] == '.')) e++;
    std::string ip = line.substr(pos, e - pos);
    unsigned char b[4];
    return ParseIp4(ip, b) ? ip : std::string();
}
}

RobloxLogEvent ParseRobloxLogLine(const std::string& line) {
    RobloxLogEvent e;
    size_t p = line.find("! Joining game '");
    if (p != std::string::npos) {
        size_t a = p + 16;
        size_t q = line.find('\'', a);
        if (q == std::string::npos) return e;
        std::string job = line.substr(a, q - a);
        if (!IsRobloxJobId(job)) return e;
        size_t pl = line.find(" place ", q);
        if (pl == std::string::npos) return e;
        size_t ds = pl + 7, de = ds;
        while (de < line.size() && isdigit((unsigned char)line[de])) de++;
        if (de == ds) return e;
        e.placeId = line.substr(ds, de - ds);
        size_t at = line.find(" at ", de);
        if (at != std::string::npos) e.ip = ReadIpAt(line, at + 4);
        e.jobId = ToLower(job);
        e.kind = RobloxLogEvent::Joining;
        return e;
    }
    p = line.find("UDMUX Address = ");
    if (p != std::string::npos) {
        e.ip = ReadIpAt(line, p + 16);
        size_t r = line.find("RCC Server Address = ", p);
        if (r != std::string::npos) e.rccIp = ReadIpAt(line, r + 21);
        if (!e.ip.empty()) e.kind = RobloxLogEvent::Udmux;
        return e;
    }
    if (line.find("[FLog::Network] Replicator created") != std::string::npos) { e.kind = RobloxLogEvent::Joined; return e; }
    if (line.find("[FLog::Network] Time to disconnect replication data") != std::string::npos) { e.kind = RobloxLogEvent::Disconnected; return e; }
    if (line.find("[FLog::SingleSurfaceApp] leaveUGCGameInternal") != std::string::npos) { e.kind = RobloxLogEvent::Left; return e; }
    return e;
}

void RobloxSession::Feed(const RobloxLogEvent& e) {
    switch (e.kind) {
    case RobloxLogEvent::Joining:
        joining = true;
        inGame = false;
        jobId = e.jobId;
        placeId = e.placeId;
        machineIp = e.ip;
        serverIp = IsPublic4(e.ip) ? e.ip : std::string();
        break;
    case RobloxLogEvent::Udmux:
        // The public "UDMUX" address the client really talks to (the RCC one is inside Roblox's network).
        if ((joining || inGame) && (e.rccIp.empty() || machineIp.empty() || e.rccIp == machineIp) && IsPublic4(e.ip))
            serverIp = e.ip;
        break;
    case RobloxLogEvent::Joined:
        if (joining) {
            joining = false;
            inGame = true;
            joins++;
        }
        break;
    case RobloxLogEvent::Disconnected:
    case RobloxLogEvent::Left:
        joining = false;
        inGame = false;
        serverIp.clear();
        break;
    case RobloxLogEvent::None: break;
    }
}

bool ParseRobloxServers(const std::string& json, std::vector<RobloxServerEntry>& out, std::string* nextCursor) {
    JVal root;
    if (!ParseJson(json, root) || root.type != JVal::Obj) return false;
    if (nextCursor) *nextCursor = root.str("nextPageCursor");
    const JVal* data = root.get("data");
    if (!data || data->type != JVal::Arr) return false;
    for (auto& s : data->arr) {
        if (s.type != JVal::Obj) continue;
        RobloxServerEntry e;
        e.id = ToLower(s.str("id"));
        if (!IsRobloxJobId(e.id)) continue;
        e.playing = (int)s.num("playing", 0);
        e.maxPlayers = (int)s.num("maxPlayers", 0);
        e.ping = (float)s.num("ping", -1);
        out.push_back(e);
    }
    return true;
}

std::string RobloxJoinUrl(const std::string& placeId, const std::string& jobId) {
    if (!IsDigits(placeId)) return "";
    std::string u = "roblox://experiences/start?placeId=" + placeId;
    if (IsRobloxJobId(jobId)) u += "&gameInstanceId=" + jobId;
    return u;
}

// ================================================================ locations
std::string IpLocation::Text() const {
    std::string t = city;
    if (!region.empty() && region != city) t += (t.empty() ? "" : ", ") + region;
    if (!country.empty()) t += (t.empty() ? "" : ", ") + country;
    return t;
}

IpLocation ParseIpInfo(const std::string& json) {
    IpLocation l;
    JVal root;
    if (!ParseJson(json, root) || root.type != JVal::Obj) return l;
    if (const JVal* b = root.get("bogon")) if (b->type == JVal::Bool && b->b) return l;
    l.city = root.str("city");
    l.region = root.str("region");
    l.country = root.str("country");
    l.org = root.str("org");
    std::string loc = root.str("loc");
    double la = 0, lo = 0;
    if (sscanf(loc.c_str(), "%lf,%lf", &la, &lo) == 2 && std::fabs(la) <= 90 && std::fabs(lo) <= 180 && (la != 0 || lo != 0)) {
        l.hasLoc = true;
        l.lat = la;
        l.lon = lo;
    }
    l.ok = !l.city.empty() || !l.region.empty() || !l.country.empty();
    return l;
}

double DistanceKm(double lat1, double lon1, double lat2, double lon2) {
    const double r = 6371.0, k = 3.14159265358979323846 / 180.0;
    double dlat = (lat2 - lat1) * k, dlon = (lon2 - lon1) * k;
    double a = std::sin(dlat / 2) * std::sin(dlat / 2) + std::cos(lat1 * k) * std::cos(lat2 * k) * std::sin(dlon / 2) * std::sin(dlon / 2);
    return 2 * r * std::atan2(std::sqrt(a), std::sqrt(1 - a));
}

// Light in fiber covers about 200 km per ms, cables run roughly 1.4x the straight line, there and back,
// plus a few ms for the last mile.
float IdealPingMs(double km) { return (float)(5.0 + km * 1.4 * 2.0 / 200.0); }

std::string KmText(double km) {
    if (km < 50) return "under 50 km";
    long r = (long)(km / 10.0 + 0.5) * 10;
    std::string digits = std::to_string(r), out;
    int n = 0;
    for (int i = (int)digits.size() - 1; i >= 0; i--) {
        out.insert(out.begin(), digits[i]);
        if (++n % 3 == 0 && i > 0) out.insert(out.begin(), ',');
    }
    return "about " + out + " km";
}

// ================================================================ ping statistics
float Median(std::vector<float> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    size_t n = v.size();
    return n % 2 ? v[n / 2] : 0.5f * (v[n / 2 - 1] + v[n / 2]);
}

bool IsSpike(float v, float median, bool routerLine) {
    if (v < 0) return false;
    float margin = routerLine ? std::max(15.f, median) : std::max(25.f, median * 0.5f);
    return v > median + margin;
}

void ComputeLine(const std::vector<float>& samples, PbLine& line, bool routerLine) {
    std::vector<float> ok;
    int sent = 0, lost = 0;
    double jit = 0;
    int pairs = 0;
    float prev = -1, last = -1;
    for (float v : samples) {
        if (v < -1.5f) continue;
        sent++;
        last = v;
        if (v < 0) { lost++; prev = -1; continue; }
        ok.push_back(v);
        if (prev >= 0) { jit += std::fabs(v - prev); pairs++; }
        prev = v;
    }
    line.sent = sent;
    line.lost = lost;
    line.last = last;
    if (ok.empty()) {
        line.avg = line.best = line.worst = line.jitter = line.median = 0;
        line.spikes = 0;
        return;
    }
    double sum = 0;
    line.best = line.worst = ok[0];
    for (float v : ok) { sum += v; line.best = std::min(line.best, v); line.worst = std::max(line.worst, v); }
    line.avg = (float)(sum / ok.size());
    line.jitter = pairs ? (float)(jit / pairs) : 0;
    line.median = Median(ok);
    line.spikes = 0;
    for (float v : ok)
        if (IsSpike(v, line.median, routerLine)) line.spikes++;
}

// ================================================================ where lag comes from
Blame AttributeSpikes(const std::vector<float>& router, const std::vector<float>& isp, const std::vector<float>& game,
                      float medRouter, float medIsp, float medGame) {
    Blame b;
    bool inEvent = false;
    for (size_t i = 0; i < game.size(); i++) {
        float g = game[i];
        if (g < -1.5f) continue;   // no data: keep the current state
        if (!IsBad(g, medGame, false)) { inEvent = false; continue; }
        if (inEvent) continue;     // one lag spike can span several samples
        inEvent = true;
        bool home = false, prov = false;
        for (int d = -1; d <= 1; d++) {
            long j = (long)i + d;
            if (j < 0) continue;
            if ((size_t)j < router.size() && Explains(router[j], medRouter, true, g, medGame)) home = true;
            if ((size_t)j < isp.size() && Explains(isp[j], medIsp, false, g, medGame)) prov = true;
        }
        if (home) b.home++;
        else if (prov) b.isp++;
        else b.route++;
    }
    return b;
}

void MonitorVerdict(PbMonitor& m, const Blame& b) {
    m.tips.clear();
    const PbLine& g = m.line[PB_GAME];
    const PbLine& r = m.line[PB_ROUTER];
    bool server = m.server.known;
    std::string where = server ? "the game server" : "the internet";
    if (!g.active && !r.active) {
        m.sev = Severity::Tip;
        m.verdict = "Getting ready...";
        return;
    }
    if (g.sent < 6) {
        m.sev = Severity::Good;
        m.verdict = "Measuring...";
        return;
    }
    if (g.lost == g.sent) {
        bool gameTalking = false;
        for (auto& a : m.apps)
            if (a.isGame && a.downMbps + a.upMbps > 0.005) gameTalking = true;
        if (r.active && r.sent > 3 && r.lost == r.sent) {
            m.sev = Severity::Critical;
            m.verdict = "Your router isn't answering. Check your Wi-Fi or cable.";
        } else if (gameTalking || m.downMbps + m.upMbps > 0.05) {
            // Data is flowing, so the connection works: something on the way just ignores ping checks.
            m.sev = Severity::Tip;
            m.verdict = server ? "The game server's network ignores ping checks, so its ping can't be measured from here."
                               : "Your network ignores ping checks past your router, so XXX-TOOLS can't measure further than that.";
            m.tips.push_back("Your game still works. Its own ping display (in its settings or stats) shows the real number.");
        } else {
            m.sev = Severity::Critical;
            m.verdict = server ? "No answer from the game server's network right now." : "The internet isn't answering. Check that you're connected.";
        }
        return;
    }
    float loss = 100.f * g.lost / std::max(1, g.sent);
    std::string busy;
    for (auto& a : m.apps)
        if (!a.isGame && a.downMbps + a.upMbps >= 5) { busy = a.name; break; }
    bool pcBusy = m.downMbps >= 10 || m.upMbps >= 3;

    if (b.Total() >= 2 || loss >= 2.f) {
        int top = std::max(b.home, std::max(b.isp, b.route));
        m.sev = Severity::Warning;
        if (b.Total() == 0) {
            m.verdict = Fmt("%.0f%% of packets to %s are getting lost.", loss, where.c_str());
            m.tips.push_back("Lost packets feel like rubber-banding. Run Route check below to see where they get lost.");
        } else if (top == b.home) {
            m.verdict = m.wifi ? "Lag spikes are coming from your Wi-Fi (between this PC and your router)."
                               : "Lag spikes are coming from your home network (between this PC and your router).";
            if (m.wifi) {
                m.tips.push_back("Turn on Wi-Fi Gaming Mode (Connection tab). It stops the background scans that cause spikes.");
                m.tips.push_back("Move closer to the router, or connect to its 5 GHz network.");
                m.tips.push_back("An Ethernet cable fixes Wi-Fi lag for good.");
            } else {
                m.tips.push_back("Try another Ethernet cable or router port, and restart the router.");
            }
        } else if (top == b.isp) {
            m.verdict = "Lag spikes are coming from your internet connection (between your router and your internet provider).";
            if (pcBusy)
                m.tips.push_back(Fmt("This PC is using %.0f Mbps right now%s. Pause big downloads while you play.",
                                     m.downMbps + m.upMbps, busy.empty() ? "" : (" (" + busy + ")").c_str()));
            else
                m.tips.push_back("Someone else at home may be downloading or streaming. The busy-home test below shows how much that hurts.");
            m.tips.push_back("Restart your modem and router. If it keeps happening, tell your internet provider.");
        } else {
            m.verdict = "Lag spikes are happening past your internet provider, on the way to " + where + ".";
            m.tips.push_back("Try another server: for Roblox, use Find a better server below.");
            m.tips.push_back("Route check below shows where on the way it happens.");
        }
        return;
    }
    if (pcBusy && busy.size()) m.tips.push_back(Fmt("%s is using the internet a lot right now. Big downloads can cause lag spikes.", busy.c_str()));
    if (server && g.avg > 150) {
        m.sev = Severity::Warning;
        m.verdict = Fmt("Steady, but far: %.0f ms to the game server.", g.avg);
        m.tips.push_back("The server is far away. Pick a closer region in the game, or find a closer Roblox server below.");
    } else if (server && g.avg > 80) {
        m.sev = Severity::Tip;
        m.verdict = Fmt("Steady connection, %.0f ms to the game server.", g.avg);
        m.tips.push_back("That's playable. A closer server would feel snappier.");
    } else {
        m.sev = Severity::Good;
        m.verdict = server ? Fmt("Your connection to the game looks healthy: %.0f ms and steady.", g.avg)
                           : Fmt("Your connection looks healthy: %.0f ms to the internet and steady.", g.avg);
    }
}

void SessionAccum::Add(float routerMs, float ispMs, float gameMs, float medRouter, float medIsp, float medGame,
                       const std::string& location, const std::string& server) {
    if (gameMs > -1.5f) {
        if (gameMs < 0) lost++;
        else {
            ok++;
            sum += gameMs;
            if (best < 0 || gameMs < best) best = gameMs;
            worst = std::max(worst, gameMs);
            if (prev >= 0) { jitSum += std::fabs(gameMs - prev); jitN++; }
        }
        prev = gameMs;
        if (!location.empty()) locations[location]++;
        if (!server.empty()) servers[server]++;
    }
    qr[0] = qr[1]; qr[1] = qr[2]; qr[2] = routerMs;
    qi[0] = qi[1]; qi[1] = qi[2]; qi[2] = ispMs;
    qg[0] = qg[1]; qg[1] = qg[2]; qg[2] = gameMs;
    mr = medRouter; mi = medIsp; mg = medGame;
    if (++filled < 2) return;
    // Look at the middle sample, now that both of its neighbours are known.
    float g = qg[1];
    if (g < -1.5f) return;
    if (!IsBad(g, mg, false)) { inEvent = false; return; }
    if (inEvent) return;
    inEvent = true;
    spikes++;
    bool home = false, prov = false;
    for (int j = 0; j < 3; j++) {
        if (Explains(qr[j], mr, true, g, mg)) home = true;
        if (Explains(qi[j], mi, false, g, mg)) prov = true;
    }
    if (home) blame.home++;
    else if (prov) blame.isp++;
    else blame.route++;
}

void SessionAccum::NoteDownload(double mbps, const std::string& app) {
    if (mbps > downPeak) {
        downPeak = mbps;
        busyApp = app;
    }
}

PbReport SessionAccum::Finish(double end) const {
    PbReport r;
    r.start = start;
    r.end = end;
    r.game = game;
    auto most = [](const std::map<std::string, int>& m) {
        std::string k;
        int n = -1;
        for (auto& kv : m)
            if (kv.second > n) { n = kv.second; k = kv.first; }
        return k;
    };
    r.location = most(locations);
    r.server = most(servers);
    int sent = ok + lost;
    r.avg = ok ? (float)(sum / ok) : 0;
    r.best = best < 0 ? 0 : best;
    r.worst = worst;
    r.jitter = jitN ? (float)(jitSum / jitN) : 0;
    r.lossPct = sent ? 100.f * lost / sent : 0;
    r.spikes = spikes;
    r.spikesHome = blame.home;
    r.spikesIsp = blame.isp;
    r.spikesRoute = blame.route;
    r.downMbpsPeak = downPeak;
    r.busyApp = busyApp;
    if (ok == 0) {
        r.sev = Severity::Tip;
        r.summary = "Nothing measured: the game didn't connect, or its server ignores pings.";
        return r;
    }
    std::string s = Fmt("%.0f ms average", r.avg);
    if (spikes == 0 && r.lossPct < 1) {
        s += ", smooth: no lag spikes.";
        r.sev = Severity::Good;
    } else {
        s += Fmt(", %d lag spike%s", spikes, spikes == 1 ? "" : "s");
        std::vector<std::string> parts;
        auto add = [&](int n, const char* what) {
            if (n > 0) parts.push_back(n == spikes ? std::string(what) : Fmt("%d %s", n, what));
        };
        add(blame.home, "from your home network");
        add(blame.isp, "from your internet connection");
        add(blame.route, "on the way to the server");
        if (parts.size() == 1 && blame.Total() == spikes) s += " " + parts[0];
        else if (!parts.empty()) s += " (" + Join(parts, ", ") + ")";
        if (r.lossPct >= 1) s += Fmt(", %.0f%% of packets lost", r.lossPct);
        s += ".";
        r.sev = (spikes >= 5 || r.lossPct >= 3) ? Severity::Warning : Severity::Tip;
    }
    if (downPeak >= 10 && !busyApp.empty())
        s += Fmt(" %s was downloading (up to %.0f Mbps) during the game.", busyApp.c_str(), downPeak);
    r.summary = s;
    return r;
}

std::string ReportToLine(const PbReport& r) {
    return Fmt("r1\t%.0f\t%.0f\t%s\t%s\t%s\t%.1f\t%.1f\t%.1f\t%.1f\t%.2f\t%d\t%d\t%d\t%d\t%.1f\t%s\t%d\t%s", r.start, r.end,
               Clean(r.game).c_str(), Clean(r.location).c_str(), Clean(r.server).c_str(), r.avg, r.best, r.worst, r.jitter,
               r.lossPct, r.spikes, r.spikesHome, r.spikesIsp, r.spikesRoute, r.downMbpsPeak, Clean(r.busyApp).c_str(),
               (int)r.sev, Clean(r.summary).c_str());
}

bool ReportFromLine(const std::string& line, PbReport& r) {
    std::vector<std::string> f = Split(line, '\t');
    if (f.size() != 19 || f[0] != "r1") return false;
    auto d = [](const std::string& s) { return atof(s.c_str()); };
    r.start = d(f[1]);
    r.end = d(f[2]);
    r.game = f[3];
    r.location = f[4];
    r.server = f[5];
    r.avg = (float)d(f[6]);
    r.best = (float)d(f[7]);
    r.worst = (float)d(f[8]);
    r.jitter = (float)d(f[9]);
    r.lossPct = (float)d(f[10]);
    r.spikes = atoi(f[11].c_str());
    r.spikesHome = atoi(f[12].c_str());
    r.spikesIsp = atoi(f[13].c_str());
    r.spikesRoute = atoi(f[14].c_str());
    r.downMbpsPeak = d(f[15]);
    r.busyApp = f[16];
    int sev = atoi(f[17].c_str());
    r.sev = (Severity)std::min(3, std::max(0, sev));
    r.summary = f[18];
    return r.end >= r.start && !r.game.empty();
}

// ================================================================ route check
std::string RegistrableDomain(const std::string& host) {
    std::string h = ToLower(Trim(host));
    while (!h.empty() && h.back() == '.') h.pop_back();
    std::vector<std::string> l = Split(h, '.');
    l.erase(std::remove(l.begin(), l.end(), std::string()), l.end());
    if (l.size() < 2) return "";
    for (char c : l.back())
        if (!isalpha((unsigned char)c)) return "";   // an IP address, not a name
    static const char* second[] = {"co", "com", "net", "org", "ac", "gov", "edu", "ne", "or"};
    bool cc = l.back().size() == 2 && l.size() >= 3 &&
              std::find(std::begin(second), std::end(second), l[l.size() - 2]) != std::end(second);
    size_t keep = cc ? 3 : 2;
    std::string out;
    for (size_t i = l.size() - keep; i < l.size(); i++) out += (out.empty() ? "" : ".") + l[i];
    return out;
}

void AnalyzeRoute(PbRoute& r, const std::string& gateway) {
    (void)gateway;
    size_t n = r.hops.size();
    for (int z = 0; z < PB_ZONES; z++) { r.zoneMs[z] = 0; r.zoneSeen[z] = false; }
    r.totalMs = -1;
    r.tips.clear();
    if (n == 0) {
        r.sev = Severity::Warning;
        r.verdict = "Nothing on the way answered. Your connection may be down, or something blocks these checks.";
        return;
    }
    // ---- zones
    float routerMs = r.hops[0].avg;
    int zone = PB_ZONE_HOME;
    std::string ispDomain;
    int ispHops = 0;
    for (size_t k = 0; k < n; k++) {
        PbHop& h = r.hops[k];
        if (r.reached && k + 1 == n) { h.zone = PB_ZONE_DEST; break; }
        if (h.ip.empty()) { h.zone = zone; continue; }   // no answer: same part as the hop before
        if (zone == PB_ZONE_HOME) {
            // Your router, and home addresses that answer about as fast as it does (a second router or the modem).
            bool homeAddr = IsPrivate4(h.ip) && (k == 0 || routerMs < 0 || h.avg < 0 || h.avg <= routerMs + 4.f);
            if (homeAddr) { h.zone = PB_ZONE_HOME; continue; }
            zone = PB_ZONE_ISP;
            ispDomain = RegistrableDomain(h.name);
            ispHops = 1;
            h.zone = PB_ZONE_ISP;
            continue;
        }
        if (zone == PB_ZONE_ISP) {
            std::string d = RegistrableDomain(h.name);
            bool same;
            if (IsCgnat4(h.ip) || IsPrivate4(h.ip)) same = true;
            else if (!ispDomain.empty() && !d.empty()) same = d == ispDomain;
            else same = ispHops < 3;   // no names: the first few public hops are usually the provider's
            if (ispDomain.empty() && !d.empty() && same) ispDomain = d;
            if (same) { h.zone = PB_ZONE_ISP; ispHops++; continue; }
            zone = PB_ZONE_NET;
        }
        h.zone = PB_ZONE_NET;
    }
    // ---- the ping each part adds. A router can be slow to answer checks addressed to itself while it
    // forwards traffic at full speed, so a hop counts with the lowest ping seen at it or after it.
    std::vector<float> eff(n, -1);
    float later = -1;
    for (long k = (long)n - 1; k >= 0; k--) {
        float a = r.hops[k].avg;
        if (a >= 0) later = later < 0 ? a : std::min(later, a);
        eff[k] = r.hops[k].avg >= 0 ? later : -1;
    }
    float endMs[PB_ZONES] = {-1, -1, -1, -1};
    for (size_t k = 0; k < n; k++)
        if (eff[k] >= 0) endMs[r.hops[k].zone] = eff[k];
    float prevEnd = 0;
    for (int z = 0; z < PB_ZONES; z++) {
        if (endMs[z] < 0) continue;
        r.zoneSeen[z] = true;
        r.zoneMs[z] = std::max(0.f, endMs[z] - prevEnd);
        prevEnd = std::max(prevEnd, endMs[z]);
    }
    r.totalMs = prevEnd;
    // ---- lasting packet loss: starts at a hop and every hop after it loses packets too
    int lossFrom = -1;
    const PbHop& last = r.hops[n - 1];
    float lastLoss = last.sent ? 100.f * last.lost / last.sent : 0;
    if (r.reached && lastLoss >= 3.f) {
        lossFrom = (int)n - 1;
        for (long k = (long)n - 2; k >= 0; k--) {
            const PbHop& h = r.hops[k];
            if (h.ip.empty() || h.sent == 0) continue;
            if (100.f * h.lost / h.sent >= 3.f) lossFrom = (int)k;
            else break;
        }
    }
    // ---- verdict
    const char* zoneName[] = {"your home network", "your internet provider", "the internet past your provider", "the server itself"};
    float home = r.zoneSeen[PB_ZONE_HOME] ? r.zoneMs[PB_ZONE_HOME] : 0;
    float isp = r.zoneSeen[PB_ZONE_ISP] ? r.zoneMs[PB_ZONE_ISP] : 0;
    if (lossFrom >= 0) {
        r.sev = Severity::Warning;
        int z = r.hops[lossFrom].zone;
        r.verdict = Fmt("%.0f%% of packets get lost, starting at stop %d (%s).", lastLoss, r.hops[lossFrom].ttl, zoneName[z]);
        if (z == PB_ZONE_HOME) r.tips.push_back("Fix Wi-Fi first: Wi-Fi Gaming Mode, 5 GHz, or a cable.");
        else if (z == PB_ZONE_ISP) r.tips.push_back("Restart your modem. If it keeps happening, tell your internet provider and show them this check.");
        else r.tips.push_back("It's outside your home and your provider. Try another server or region.");
    } else if (home > 15) {
        r.sev = Severity::Warning;
        r.verdict = Fmt("Your home network adds %.0f ms before your data even leaves the house.", home);
        r.tips.push_back("That's usually Wi-Fi. Wi-Fi Gaming Mode, 5 GHz or an Ethernet cable bring it down to 1-5 ms.");
    } else if (isp > 30) {
        r.sev = Severity::Warning;
        r.verdict = Fmt("Your internet provider's network adds %.0f ms. That's more than usual (5-25 ms).", isp);
        r.tips.push_back("Run it again at another time. If it's only slow in the evening, your provider's network is busy then.");
        r.tips.push_back("Restart your modem. If it stays high, tell your provider and show them this check.");
    } else if (r.idealMs > 0 && r.totalMs > r.idealMs * 1.6f + 15) {
        r.sev = Severity::Tip;
        r.verdict = Fmt("This route takes about %.0f ms, but the distance allows about %.0f ms. Your data takes the long way around.",
                        r.totalMs, r.idealMs);
        r.tips.push_back("This is the one case where a game VPN or paid \"ping booster\" can really help: it sends your traffic "
                         "another way. Run Route check with it on and with it off to see if it helps you.");
        r.tips.push_back("A closer server or region also fixes it.");
    } else {
        r.sev = Severity::Good;
        r.verdict = r.idealMs > 0 ? "This route looks normal for the distance. Nothing to fix on the way."
                                  : "Nothing looks wrong on this route.";
        if (r.totalMs > 100) r.tips.push_back("The server is just far away. A closer server or region is the real fix.");
    }
    r.tips.push_back("One stop with high ping that the stops after it don't have is normal: routers answer these checks last.");
}

// ================================================================ busy-home test
std::string LoadGrade(float inc) {
    if (inc < 5) return "A+";
    if (inc < 30) return "A";
    if (inc < 60) return "B";
    if (inc < 200) return "C";
    if (inc < 400) return "D";
    return "F";
}

void LoadVerdict(PbLoadTest& t) {
    t.tips.clear();
    if (t.quiet.sent == 0 || t.busy.sent == 0 || t.quiet.lost == t.quiet.sent) {
        t.sev = Severity::Warning;
        t.grade = "?";
        t.verdict = "The test couldn't measure your ping. Check your connection and try again.";
        return;
    }
    float busyLoss = 100.f * t.busy.lost / std::max(1, t.busy.sent);
    float busyMed = t.busy.lost == t.busy.sent ? 1000.f : t.busy.median;
    t.increase = std::max(0.f, busyMed - t.quiet.median);
    if (busyLoss >= 5) t.increase = std::max(t.increase, 200.f);   // heavy loss under load is as bad as a big delay
    t.grade = LoadGrade(t.increase);
    if (t.grade == "A+" || t.grade == "A") {
        t.sev = Severity::Good;
        t.verdict = Fmt("When the internet is busy, your ping only goes up by about %.0f ms (grade %s). Downloads at home "
                        "won't make your games lag much.", t.increase, t.grade.c_str());
    } else if (t.grade == "B") {
        t.sev = Severity::Tip;
        t.verdict = Fmt("When the internet is busy, your ping goes up by about %.0f ms (grade B). You may feel small "
                        "spikes when someone downloads or streams.", t.increase);
    } else {
        t.sev = t.grade == "C" ? Severity::Warning : Severity::Critical;
        t.verdict = Fmt("When the internet is busy, your ping goes up by %.0f ms (grade %s). That's why games lag when "
                        "someone at home downloads or streams. It's called bufferbloat: the router lets downloads crowd "
                        "out game traffic.", t.increase, t.grade.c_str());
    }
    if (t.grade != "A+" && t.grade != "A") {
        t.tips.push_back("Turn on your router's QoS, \"Smart Queue\", SQM or gaming priority feature (often under Advanced). "
                         "If it asks for speeds, use about 90% of your real ones.");
        t.tips.push_back("Ask people at home to pause big downloads and 4K streams while you play.");
        t.tips.push_back("On this PC, the live view above shows which app is downloading.");
    }
    if (t.busyRouter.sent > 3 && t.quietRouter.sent > 3 && t.busyRouter.lost < t.busyRouter.sent &&
        t.busyRouter.median - t.quietRouter.median > 20)
        t.tips.push_back("Even your router answered slower when busy, so the Wi-Fi itself is crowded. 5 GHz or a cable helps.");
    if (t.increase < 5 && t.downMbps < 1 && t.upMbps < 1)
        t.tips.push_back("Did the busy part really run? Make sure the download or video kept going for the whole test.");
}

// ================================================================ server lists
const std::vector<FnEndpoint>& FortniteEndpoints() {
    static const std::vector<FnEndpoint> v = {
        {"North America", "Oregon", "ping-or.ds.on.epicgames.com"},
        {"North America", "Northern California", "ping-ncal.ds.on.epicgames.com"},
        {"North America", "Iowa", "ping-ia.ds.on.epicgames.com"},
        {"North America", "Texas", "ping-tx.ds.on.epicgames.com"},
        {"North America", "Mexico", "ping-mx.ds.on.epicgames.com"},
        {"North America", "Ohio", "ping-oh.ds.on.epicgames.com"},
        {"North America", "Virginia", "ping-va.ds.on.epicgames.com"},
        {"Europe", "United Kingdom", "ping-gb.ds.on.epicgames.com"},
        {"Europe", "France", "ping-fr.ds.on.epicgames.com"},
        {"Europe", "Germany", "ping-de.ds.on.epicgames.com"},
        {"Brazil", "Sao Paulo", "ping-sao.ds.on.epicgames.com"},
        {"Asia", "Tokyo", "ping-tok.ds.on.epicgames.com"},
        {"Oceania", "Sydney", "ping-syd.ds.on.epicgames.com"},
        {"Middle East", "Bahrain", "ping-bah.ds.on.epicgames.com"},
        {"Middle East", "Mumbai", "ping-mum.ds.on.epicgames.com"},
        {"Middle East", "Israel", "ping-il.ds.on.epicgames.com"},
    };
    return v;
}

void RankRegions(std::vector<PbRegionRow>& rows) {
    std::stable_sort(rows.begin(), rows.end(), [](const PbRegionRow& a, const PbRegionRow& b) {
        if ((a.ping < 0) != (b.ping < 0)) return b.ping < 0;   // answered first
        return a.ping < b.ping;
    });
    for (auto& r : rows) r.best = false;
    if (!rows.empty() && rows[0].ping >= 0) rows[0].best = true;
}

void RbxRemember(std::vector<PbRbxServer>& list, const PbRbxServer& s) {
    if (!IsDigits(s.placeId) || !IsRobloxJobId(s.jobId) || s.ping < 0) return;
    list.erase(std::remove_if(list.begin(), list.end(), [&](const PbRbxServer& x) { return x.jobId == s.jobId; }), list.end());
    list.insert(list.begin(), s);
    std::sort(list.begin(), list.end(), [](const PbRbxServer& a, const PbRbxServer& b) { return a.seen > b.seen; });
    if (list.size() > 60) list.resize(60);
}

std::vector<PbRbxServer> RbxForPlace(const std::vector<PbRbxServer>& list, const std::string& placeId, double now) {
    std::vector<PbRbxServer> out;
    for (auto& s : list)
        if (s.placeId == placeId && now - s.seen < 7 * 86400) out.push_back(s);   // servers close after a while
    std::sort(out.begin(), out.end(), [](const PbRbxServer& a, const PbRbxServer& b) { return a.ping < b.ping; });
    return out;
}

std::string RbxToText(const std::vector<PbRbxServer>& list) {
    std::string t;
    for (auto& s : list)
        t += Fmt("s1\t%s\t%s\t%s\t%s\t%.1f\t%.0f\n", s.placeId.c_str(), s.jobId.c_str(), Clean(s.ip).c_str(), Clean(s.location).c_str(),
                 s.ping, s.seen);
    return t;
}

std::vector<PbRbxServer> RbxFromText(const std::string& text) {
    std::vector<PbRbxServer> out;
    for (auto& raw : Split(text, '\n')) {
        std::vector<std::string> f = Split(Trim(raw), '\t');
        if (f.size() != 7 || f[0] != "s1") continue;
        PbRbxServer s;
        s.placeId = f[1];
        s.jobId = f[2];
        s.ip = f[3];
        s.location = f[4];
        s.ping = (float)atof(f[5].c_str());
        s.seen = atof(f[6].c_str());
        if (IsDigits(s.placeId) && IsRobloxJobId(s.jobId) && s.ping >= 0) out.push_back(s);
    }
    return out;
}

// ================================================================ settings file
std::string SettingsToText(const PbSettings& s) {
    return Fmt("watchWhilePlaying=%d\nnotifyLag=%d\nfinderTries=%d\nfinderGoodMs=%d\ngame=%s\n", s.watchWhilePlaying ? 1 : 0,
               s.notifyLag ? 1 : 0, s.finderTries, s.finderGoodMs, Clean(s.game).c_str());
}

PbSettings SettingsFromText(const std::string& text) {
    PbSettings s;
    for (auto& raw : Split(text, '\n')) {
        std::string line = Trim(raw);
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = Trim(line.substr(0, eq)), v = Trim(line.substr(eq + 1));
        if (k == "watchWhilePlaying") s.watchWhilePlaying = v != "0";
        else if (k == "notifyLag") s.notifyLag = v != "0";
        else if (k == "finderTries") s.finderTries = std::min(10, std::max(1, atoi(v.c_str())));
        else if (k == "finderGoodMs") s.finderGoodMs = std::min(300, std::max(10, atoi(v.c_str())));
        else if (k == "game") s.game = v;
    }
    return s;
}

} // namespace pbl
} // namespace sp
