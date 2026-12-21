// XXX-TOOLS - traffic watcher (ETW). See pb_traffic.h.
#include "winutil.h"
#include <evntrace.h>
#include <evntcons.h>
#include "pb_traffic.h"
#include "../core/common.h"
#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace sp {
namespace pbtraffic {

namespace {

// Microsoft-Windows-Kernel-Network {7DD42A49-5329-4832-8DFD-43D979153A88}
const GUID kKernelNetwork = {0x7dd42a49, 0x5329, 0x4832, {0x8d, 0xfd, 0x43, 0xd9, 0x79, 0x15, 0x3a, 0x88}};
const wchar_t kSession[] = L"XXX-TOOLS Network Watch";

struct FlowKey {
    uint32_t pid;
    uint8_t udp, v6;
    uint16_t port;
    uint8_t addr[16];
    bool operator==(const FlowKey& o) const {
        return pid == o.pid && udp == o.udp && v6 == o.v6 && port == o.port && memcmp(addr, o.addr, 16) == 0;
    }
};
struct FlowKeyHash {
    size_t operator()(const FlowKey& k) const {
        uint64_t h = 1469598103934665603ull;
        auto mix = [&](const void* p, size_t n) {
            const uint8_t* b = (const uint8_t*)p;
            for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
        };
        mix(&k.pid, 4); mix(&k.udp, 1); mix(&k.v6, 1); mix(&k.port, 2); mix(k.addr, 16);
        return (size_t)h;
    }
};

// Everything here lives for the whole run (never destroyed), so a late event can't touch freed memory.
struct State {
    std::mutex m;                                       // the counters below
    std::unordered_map<uint32_t, PidUse> pids;
    std::unordered_map<FlowKey, Flow, FlowKeyHash> flows;
    std::unordered_set<uint32_t> local4;                // this PC's IPv4 addresses, as stored in packets
    std::mutex ctl;                                     // Start/Stop
    std::thread consumer;
    std::atomic<bool> running{false};
    std::atomic<bool> consuming{false};
    std::atomic<uint64_t> trace{(uint64_t)INVALID_PROCESSTRACE_HANDLE};
    TRACEHANDLE session = 0;
    // Layout check: Windows process IDs are multiples of 4 and a UDP datagram is at most 64 KB. If the
    // events don't look like that, the event layout isn't what XXX-TOOLS expects: stop reading them.
    std::atomic<uint32_t> udpSeen{0}, udpPlausible{0};
    std::atomic<bool> layoutBad{false};
};
State& St() {
    static State* s = new State;
    return *s;
}

std::vector<BYTE> MakeProps() {
    size_t sz = sizeof(EVENT_TRACE_PROPERTIES) + sizeof(kSession) + 16;
    std::vector<BYTE> buf(sz, 0);
    auto* p = (EVENT_TRACE_PROPERTIES*)buf.data();
    p->Wnode.BufferSize = (ULONG)sz;
    p->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    p->Wnode.ClientContext = 1;               // QueryPerformanceCounter timestamps
    p->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    p->BufferSize = 64;                       // KB
    p->MinimumBuffers = 4;
    p->MaximumBuffers = 32;
    p->FlushTimer = 1;                        // deliver at least once a second
    p->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    return buf;
}

void StopSessionByName() {
    std::vector<BYTE> props = MakeProps();
    ControlTraceW(0, kSession, (EVENT_TRACE_PROPERTIES*)props.data(), EVENT_TRACE_CONTROL_STOP);
}

inline uint16_t Swap16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }

void WINAPI OnEvent(PEVENT_RECORD r) {
    State& s = St();
    if (s.layoutBad.load(std::memory_order_relaxed)) return;
    if (!IsEqualGUID(r->EventHeader.ProviderId, kKernelNetwork)) return;
    bool udp, v6, send;
    switch (r->EventHeader.EventDescriptor.Id) {
    case 10: udp = false; v6 = false; send = true; break;    // TCP over IPv4: data sent
    case 11: udp = false; v6 = false; send = false; break;   // ... received
    case 26: udp = false; v6 = true; send = true; break;     // TCP over IPv6
    case 27: udp = false; v6 = true; send = false; break;
    case 42: udp = true; v6 = false; send = true; break;     // UDP over IPv4
    case 43: udp = true; v6 = false; send = false; break;
    case 58: udp = true; v6 = true; send = true; break;      // UDP over IPv6
    case 59: udp = true; v6 = true; send = false; break;
    default: return;
    }
    // Event data: PID (4), size (4), daddr (4 or 16), saddr (4 or 16), dport (2), sport (2), ...
    const uint8_t* d = (const uint8_t*)r->UserData;
    size_t need = v6 ? 44 : 20;
    if (!d || r->UserDataLength < need) return;
    uint32_t pid, size;
    memcpy(&pid, d, 4);
    memcpy(&size, d + 4, 4);
    size_t alen = v6 ? 16 : 4;
    const uint8_t* daddr = d + 8;
    const uint8_t* saddr = d + 8 + alen;
    uint16_t dport, sport;
    memcpy(&dport, d + 8 + 2 * alen, 2);
    memcpy(&sport, d + 10 + 2 * alen, 2);

    if (udp) {
        uint32_t seen = s.udpSeen.fetch_add(1, std::memory_order_relaxed) + 1;
        if ((pid % 4) == 0 && pid < 0x4000000 && size <= 65535) s.udpPlausible.fetch_add(1, std::memory_order_relaxed);
        if (seen == 400 && s.udpPlausible.load() < 360) {
            s.layoutBad = true;
            Log("Ping Booster: network events don't look as expected, so per-app traffic is turned off");
            return;
        }
    }
    if (size > (16u << 20)) return;

    // The remote side is "daddr" for sends and receives alike. If daddr is one of this PC's own
    // addresses and saddr isn't, Windows reported them the other way round.
    const uint8_t* remote = daddr;
    uint16_t rport = dport;
    {
        std::lock_guard<std::mutex> lk(s.m);
        if (!v6 && !s.local4.empty()) {
            uint32_t dv, sv;
            memcpy(&dv, daddr, 4);
            memcpy(&sv, saddr, 4);
            if (s.local4.count(dv) && !s.local4.count(sv)) { remote = saddr; rport = sport; }
        }
        PidUse& u = s.pids[pid];
        u.pid = pid;
        (send ? u.bytesOut : u.bytesIn) += size;

        FlowKey k{};
        k.pid = pid;
        k.udp = udp;
        k.v6 = v6;
        k.port = Swap16(rport);
        memcpy(k.addr, remote, alen);
        auto it = s.flows.find(k);
        if (it == s.flows.end()) {
            if (s.flows.size() >= 4096) return;   // bounded: a busy second can't grow this forever
            Flow f;
            f.pid = pid;
            f.udp = udp;
            f.v6 = v6;
            memcpy(f.addr, remote, alen);
            f.port = k.port;
            it = s.flows.emplace(k, f).first;
        }
        if (send) { it->second.bytesOut += size; it->second.pktsOut++; }
        else { it->second.bytesIn += size; it->second.pktsIn++; }
    }
}

void ConsumerThread() {
    State& s = St();
    EVENT_TRACE_LOGFILEW lf;
    memset(&lf, 0, sizeof(lf));
    lf.LoggerName = (LPWSTR)kSession;
    lf.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
    lf.EventRecordCallback = OnEvent;
    TRACEHANDLE th = OpenTraceW(&lf);
    if (th == INVALID_PROCESSTRACE_HANDLE) {
        Log("Ping Booster: couldn't read network events (error %lu)", GetLastError());
        s.consuming = false;
        s.running = false;
        return;
    }
    s.trace = (uint64_t)th;
    ProcessTrace(&th, 1, nullptr, nullptr);   // returns when the session stops
    uint64_t mine = s.trace.exchange((uint64_t)INVALID_PROCESSTRACE_HANDLE);
    if (mine != (uint64_t)INVALID_PROCESSTRACE_HANDLE) CloseTrace((TRACEHANDLE)mine);
    s.consuming = false;
    s.running = false;
}

} // namespace

std::string Flow::AddrText() const {
    if (!v6) return Fmt("%u.%u.%u.%u", addr[0], addr[1], addr[2], addr[3]);
    std::string o;
    for (int i = 0; i < 16; i += 2) o += Fmt(i ? ":%x" : "%x", (addr[i] << 8) | addr[i + 1]);
    return o;
}

bool Start(std::string* why) {
    State& s = St();
    std::lock_guard<std::mutex> lk(s.ctl);
    if (s.running) return true;
    if (s.layoutBad) { if (why) *why = "Windows' network events look different on this PC."; return false; }
    if (s.consumer.joinable()) s.consumer.join();   // a previous run that ended by itself
    std::vector<BYTE> props = MakeProps();
    TRACEHANDLE h = 0;
    ULONG st = StartTraceW(&h, kSession, (EVENT_TRACE_PROPERTIES*)props.data());
    if (st == ERROR_ALREADY_EXISTS) {
        // Left over from a run that didn't close normally: stop it and start fresh.
        StopSessionByName();
        props = MakeProps();
        st = StartTraceW(&h, kSession, (EVENT_TRACE_PROPERTIES*)props.data());
    }
    if (st != ERROR_SUCCESS) {
        if (why) *why = st == ERROR_ACCESS_DENIED ? "XXX-TOOLS needs to run as administrator for this."
                                                  : Fmt("Windows didn't start the network watcher (error %lu).", st);
        return false;
    }
    st = EnableTraceEx2(h, &kKernelNetwork, EVENT_CONTROL_CODE_ENABLE_PROVIDER, TRACE_LEVEL_INFORMATION,
                        0xFFFFFFFFFFFFFFFFull, 0, 0, nullptr);
    if (st != ERROR_SUCCESS) {
        props = MakeProps();
        ControlTraceW(h, nullptr, (EVENT_TRACE_PROPERTIES*)props.data(), EVENT_TRACE_CONTROL_STOP);
        if (why) *why = Fmt("Windows didn't allow reading network events (error %lu).", st);
        return false;
    }
    s.session = h;
    {
        std::lock_guard<std::mutex> lk2(s.m);
        s.pids.clear();
        s.flows.clear();
    }
    s.running = true;
    s.consuming = true;
    s.consumer = std::thread(ConsumerThread);
    Log("Ping Booster: network watcher started");
    return true;
}

void Stop() {
    State& s = St();
    std::lock_guard<std::mutex> lk(s.ctl);
    if (!s.consumer.joinable() && !s.running) return;
    std::vector<BYTE> props = MakeProps();
    if (s.session) ControlTraceW(s.session, nullptr, (EVENT_TRACE_PROPERTIES*)props.data(), EVENT_TRACE_CONTROL_STOP);
    else StopSessionByName();
    s.session = 0;
    for (int i = 0; i < 40 && s.consuming; i++) Sleep(50);
    if (s.consuming) {
        // ProcessTrace is still busy: closing the trace makes it return.
        uint64_t t = s.trace.exchange((uint64_t)INVALID_PROCESSTRACE_HANDLE);
        if (t != (uint64_t)INVALID_PROCESSTRACE_HANDLE) CloseTrace((TRACEHANDLE)t);
    }
    if (s.consumer.joinable()) s.consumer.join();
    s.running = false;
    std::lock_guard<std::mutex> lk2(s.m);
    s.pids.clear();
    s.flows.clear();
}

bool Running() { return St().running.load() && !St().layoutBad.load(); }

void Collect(std::vector<PidUse>& perPid, std::vector<Flow>& flows) {
    State& s = St();
    perPid.clear();
    flows.clear();
    std::unordered_map<uint32_t, PidUse> p;
    std::unordered_map<FlowKey, Flow, FlowKeyHash> f;
    {
        std::lock_guard<std::mutex> lk(s.m);
        p.swap(s.pids);
        f.swap(s.flows);
    }
    if (s.layoutBad) return;
    perPid.reserve(p.size());
    for (auto& kv : p) perPid.push_back(kv.second);
    flows.reserve(f.size());
    for (auto& kv : f) flows.push_back(kv.second);
}

void SetLocalAddresses(const std::vector<std::string>& v4) {
    std::unordered_set<uint32_t> set;
    for (auto& a : v4) {
        unsigned b0, b1, b2, b3;
        if (sscanf(a.c_str(), "%u.%u.%u.%u", &b0, &b1, &b2, &b3) != 4 || b0 > 255 || b1 > 255 || b2 > 255 || b3 > 255) continue;
        uint8_t bytes[4] = {(uint8_t)b0, (uint8_t)b1, (uint8_t)b2, (uint8_t)b3};
        uint32_t v;
        memcpy(&v, bytes, 4);
        set.insert(v);
    }
    std::lock_guard<std::mutex> lk(St().m);
    St().local4.swap(set);
}

} // namespace pbtraffic
} // namespace sp
