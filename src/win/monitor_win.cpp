// Live usage monitor: CPU, RAM, GPU, disk and the busiest apps.
// Per-process numbers come from one NtQuerySystemInformation call, so no
// process handles are opened (important with anti-cheat games running).
#include "winutil.h"
#include "../core/system.h"
#include <pdh.h>
#include <pdhmsg.h>
#include <thread>
#include <map>
#include <deque>
#include <algorithm>

namespace sp {

using namespace win;

namespace {

struct UnicodeStr { USHORT Length; USHORT MaximumLength; PWSTR Buffer; };
struct SysProcInfo {
    ULONG NextEntryOffset;
    ULONG NumberOfThreads;
    LARGE_INTEGER WorkingSetPrivateSize;
    ULONG HardFaultCount;
    ULONG NumberOfThreadsHighWatermark;
    ULONGLONG CycleTime;
    LARGE_INTEGER CreateTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER KernelTime;
    UnicodeStr ImageName;
    LONG BasePriority;
    HANDLE UniqueProcessId;
    HANDLE InheritedFromUniqueProcessId;
    ULONG HandleCount;
    ULONG SessionId;
    ULONG_PTR UniqueProcessKey;
    SIZE_T PeakVirtualSize;
    SIZE_T VirtualSize;
    ULONG PageFaultCount;
    SIZE_T PeakWorkingSetSize;
    SIZE_T WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage;
    SIZE_T QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage;
    SIZE_T QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage;
    SIZE_T PeakPagefileUsage;
    SIZE_T PrivatePageCount;
    LARGE_INTEGER ReadOperationCount;
    LARGE_INTEGER WriteOperationCount;
    LARGE_INTEGER OtherOperationCount;
    LARGE_INTEGER ReadTransferCount;
    LARGE_INTEGER WriteTransferCount;
    LARGE_INTEGER OtherTransferCount;
};
typedef LONG(NTAPI* NtQsiFn)(ULONG, PVOID, ULONG, PULONG);

struct ProcPrev { int64_t create = 0; int64_t cpu = 0; int64_t io = 0; };
struct ProcPowerInfo { ULONG Number, MaxMhz, CurrentMhz, MhzLimit, MaxIdleState, CurrentIdleState; };

std::mutex g_m;
LiveStats g_stats;
std::atomic<bool> g_fast{false};
std::atomic<bool> g_started{false};
std::deque<std::pair<double, float>> g_cpuTimed;

void PushHist(std::vector<float>& h, float v) {
    h.push_back(v);
    if (h.size() > 60) h.erase(h.begin());
}

void MonitorThread() {
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    auto ntqsi = nt ? (NtQsiFn)(void*)GetProcAddress(nt, "NtQuerySystemInformation") : nullptr;
    typedef LONG(WINAPI * CnpiFn)(int, PVOID, ULONG, PVOID, ULONG);
    HMODULE pp = LoadLibraryW(L"powrprof.dll");
    auto cnpi = pp ? (CnpiFn)(void*)GetProcAddress(pp, "CallNtPowerInformation") : nullptr;
    SYSTEM_INFO sysi;
    GetSystemInfo(&sysi);
    int ncpu = std::max<int>(1, (int)sysi.dwNumberOfProcessors);

    // PDH for GPU and disk (counter names added in English so it works in every language).
    PDH_HQUERY q = nullptr;
    PDH_HCOUNTER cGpu = nullptr, cDisk = nullptr;
    if (PdhOpenQueryW(nullptr, 0, &q) == ERROR_SUCCESS) {
        if (PdhAddEnglishCounterW(q, L"\\GPU Engine(*)\\Utilization Percentage", 0, &cGpu) != ERROR_SUCCESS) cGpu = nullptr;
        if (PdhAddEnglishCounterW(q, L"\\PhysicalDisk(*)\\% Idle Time", 0, &cDisk) != ERROR_SUCCESS) cDisk = nullptr;
        PdhCollectQueryData(q);
    }

    std::vector<BYTE> buf(1 << 20);
    std::map<uintptr_t, ProcPrev> prev;
    double prevTime = NowSeconds();
    FILETIME pIdle{}, pKernel{}, pUser{};
    GetSystemTimes(&pIdle, &pKernel, &pUser);
    int tick = 0;

    for (;;) {
        int waitMs = g_fast ? 1000 : 3000;
        Sleep((DWORD)waitMs);
        double now = NowSeconds();
        double elapsed = std::max(0.05, now - prevTime);
        prevTime = now;
        tick++;

        LiveStats s;
        {
            std::lock_guard<std::mutex> lk(g_m);
            s = g_stats;
        }
        s.valid = true;

        // CPU total
        FILETIME idle, kernel, user;
        if (GetSystemTimes(&idle, &kernel, &user)) {
            uint64_t di = FileTimeToU64(idle) - FileTimeToU64(pIdle);
            uint64_t dk = FileTimeToU64(kernel) - FileTimeToU64(pKernel);
            uint64_t du = FileTimeToU64(user) - FileTimeToU64(pUser);
            uint64_t total = dk + du;
            s.cpu = total ? (float)(100.0 * (double)(total - std::min(di, total)) / (double)total) : 0.f;
            pIdle = idle; pKernel = kernel; pUser = user;
        }

        // RAM
        MEMORYSTATUSEX ms{};
        ms.dwLength = sizeof(ms);
        if (GlobalMemoryStatusEx(&ms)) {
            s.ramTotal = ms.ullTotalPhys;
            s.ramUsed = ms.ullTotalPhys - ms.ullAvailPhys;
            s.ram = (float)ms.dwMemoryLoad;
        }

        // GPU + disk
        if (q && PdhCollectQueryData(q) == ERROR_SUCCESS) {
            auto readArray = [](PDH_HCOUNTER c, std::vector<std::pair<std::wstring, double>>& out) {
                DWORD size = 0, count = 0;
                if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE, &size, &count, nullptr) != (LONG)PDH_MORE_DATA) return;
                std::vector<BYTE> b(size);
                auto* items = (PDH_FMT_COUNTERVALUE_ITEM_W*)b.data();
                if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE, &size, &count, items) != ERROR_SUCCESS) return;
                for (DWORD i = 0; i < count; i++)
                    if (items[i].FmtValue.CStatus == ERROR_SUCCESS || items[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA)
                        out.push_back({items[i].szName ? items[i].szName : L"", items[i].FmtValue.doubleValue});
            };
            if (cGpu) {
                std::vector<std::pair<std::wstring, double>> v;
                readArray(cGpu, v);
                std::map<std::wstring, double> perAdapter;
                for (auto& e : v) {
                    if (e.first.find(L"engtype_3D") == std::wstring::npos) continue;
                    size_t l = e.first.find(L"luid_");
                    size_t p = e.first.find(L"_phys");
                    std::wstring key = (l != std::wstring::npos && p != std::wstring::npos) ? e.first.substr(l, p - l) : L"?";
                    perAdapter[key] += e.second;
                }
                double best = 0;
                for (auto& kv : perAdapter) best = std::max(best, kv.second);
                s.gpu = v.empty() ? -1.f : (float)std::min(100.0, best);
            }
            if (cDisk) {
                std::vector<std::pair<std::wstring, double>> v;
                readArray(cDisk, v);
                double busiest = -1;
                for (auto& e : v) {
                    if (e.first == L"_Total") continue;
                    double active = 100.0 - std::min(100.0, std::max(0.0, e.second));
                    busiest = std::max(busiest, active);
                }
                s.disk = (float)busiest;
            }
        }

        // Processes
        if (ntqsi) {
            ULONG need = 0;
            LONG st;
            while ((st = ntqsi(5 /*SystemProcessInformation*/, buf.data(), (ULONG)buf.size(), &need)) == (LONG)0xC0000004L)
                buf.resize(std::max<size_t>(need + (64 << 10), buf.size() * 2));
            if (st == 0) {
                std::map<std::string, ProcUsage> groups;
                std::map<uintptr_t, ProcPrev> next;
                const double denom = elapsed * 1e7 * ncpu;
                for (ULONG off = 0;;) {
                    auto* p = (SysProcInfo*)(buf.data() + off);
                    uintptr_t pid = (uintptr_t)p->UniqueProcessId;
                    if (pid != 0) {
                        std::string name = p->ImageName.Buffer
                                               ? ToLower(U(std::wstring(p->ImageName.Buffer, p->ImageName.Length / 2)))
                                               : std::string("system");
                        ProcPrev cur{p->CreateTime.QuadPart, p->UserTime.QuadPart + p->KernelTime.QuadPart,
                                     p->ReadTransferCount.QuadPart + p->WriteTransferCount.QuadPart};
                        float cpu = 0, io = 0;
                        auto it = prev.find(pid);
                        if (it != prev.end() && it->second.create == cur.create) {
                            cpu = (float)(100.0 * (double)(cur.cpu - it->second.cpu) / denom);
                            io = (float)((double)(cur.io - it->second.io) / elapsed / (1024.0 * 1024.0));
                        }
                        next[pid] = cur;
                        auto& g = groups[name];
                        g.exe = name;
                        g.count++;
                        g.cpu += std::max(0.f, cpu);
                        g.diskMBs += std::max(0.f, io);
                        g.mem += (uint64_t)p->WorkingSetPrivateSize.QuadPart;
                    }
                    if (!p->NextEntryOffset) break;
                    off += p->NextEntryOffset;
                }
                prev.swap(next);
                std::vector<ProcUsage> all;
                for (auto& kv : groups) all.push_back(kv.second);
                std::sort(all.begin(), all.end(), [](const ProcUsage& a, const ProcUsage& b) { return a.cpu > b.cpu; });
                s.topCpu.assign(all.begin(), all.begin() + std::min<size_t>(6, all.size()));
                std::sort(all.begin(), all.end(), [](const ProcUsage& a, const ProcUsage& b) { return a.diskMBs > b.diskMBs; });
                s.topDisk.clear();
                for (auto& pu : all) {
                    if (pu.diskMBs < 0.05f || pu.exe == "system" || pu.exe == "memory compression") continue;
                    s.topDisk.push_back(pu);
                    if (s.topDisk.size() >= 6) break;
                }
                std::sort(all.begin(), all.end(), [](const ProcUsage& a, const ProcUsage& b) { return a.mem > b.mem; });
                s.topMem.clear();
                for (auto& pu : all) {
                    if (pu.exe == "memory compression" || pu.exe == "system") continue;
                    s.topMem.push_back(pu);
                    if (s.topMem.size() >= 6) break;
                }
            }
        }

        // CPU clocks
        if (cnpi && (tick % 2 == 0)) {
            std::vector<ProcPowerInfo> ppi((size_t)ncpu);
            if (cnpi(11, nullptr, 0, ppi.data(), (ULONG)(ppi.size() * sizeof(ProcPowerInfo))) == 0) {
                uint64_t cur = 0;
                ULONG lim = ppi[0].MhzLimit, mx = ppi[0].MaxMhz;
                for (auto& x : ppi) { cur += x.CurrentMhz; lim = std::min(lim, x.MhzLimit); mx = std::max(mx, x.MaxMhz); }
                s.cpuMhz = (int)(cur / ppi.size());
                s.cpuMaxMhz = (int)mx;
                s.cpuLimitMhz = (int)lim;
            }
        }

        PushHist(s.cpuHist, s.cpu);
        PushHist(s.ramHist, s.ram);
        PushHist(s.gpuHist, std::max(0.f, s.gpu));
        PushHist(s.diskHist, std::max(0.f, s.disk));
        g_cpuTimed.push_back({now, s.cpu});
        while (!g_cpuTimed.empty() && now - g_cpuTimed.front().first > 30.0) g_cpuTimed.pop_front();
        double sum = 0;
        for (auto& e : g_cpuTimed) sum += e.second;
        s.cpuAvg30 = g_cpuTimed.empty() ? s.cpu : (float)(sum / g_cpuTimed.size());

        {
            std::lock_guard<std::mutex> lk(g_m);
            g_stats = s;
        }
        if (g_fast) RequestRedraw();
    }
}

} // namespace

void StartLiveMonitor() {
    bool expected = false;
    if (!g_started.compare_exchange_strong(expected, true)) return;
    std::thread(MonitorThread).detach();
}

void SetLiveMonitorFast(bool visible) { g_fast = visible; }

LiveStats GetLiveStats() {
    std::lock_guard<std::mutex> lk(g_m);
    return g_stats;
}

} // namespace sp
