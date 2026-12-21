// XXX-TOOLS - hardware info, live usage monitor and the PC Health Check.
#pragma once
#include "common.h"

namespace sp {

// ------------------------------------------------------------------ specs
struct GpuInfo {
    std::string name;
    uint32_t vendorId = 0, deviceId = 0;
    uint64_t vramBytes = 0, sharedBytes = 0;
    bool integrated = false;
    bool basicDisplayDriver = false;   // "Microsoft Basic Display Adapter" = no real driver
    bool drivesMainScreen = false;     // the main monitor is plugged into this GPU
    int outputs = 0;                   // monitors connected to this GPU
    std::string driverVersion, driverDate;
    int driverAgeDays = -1;
    int problemCode = 0;               // Device Manager error code (0 = fine)
    int hagsSupported = -1;            // -1 unknown, 0 no, 1 yes
    int hagsEnabled = -1;
};

struct RamStick {
    uint64_t bytes = 0;
    int speedMhz = 0, configuredMhz = 0;
    std::string maker, part, slot;
};

struct DiskInfo {
    std::string letter, label, model, bus;
    uint64_t total = 0, free = 0;
    int ssd = -1;          // -1 unknown, 0 hard drive, 1 SSD
    bool system = false;   // Windows is installed here
};

struct MonitorInfo {
    std::string gdiName;        // \\.\DISPLAY1
    std::string friendlyName;   // "VG248"
    std::string gpuName;
    int width = 0, height = 0, hz = 0, maxHz = 0;
    bool primary = false;
};

struct SysInfo {
    bool ready = false;
    std::string cpuName;
    int cores = 0, threads = 0, baseMhz = 0, maxMhz = 0;
    uint64_t ramTotal = 0;
    std::vector<RamStick> sticks;
    std::vector<GpuInfo> gpus;
    std::vector<DiskInfo> disks;
    std::vector<MonitorInfo> monitors;
    std::string osName, osVersion;
    int osBuild = 0;
    bool win11 = false;
    std::string maker, model, board;
    bool laptop = false, hasBattery = false, onBattery = false;
    int batteryPct = -1;
    bool modernStandby = false;
    bool pagefileDisabled = false;
};

void StartSysInfoScan();     // runs in the background
bool SysInfoScanning();
SysInfo GetSysInfo();        // thread-safe copy (ready=false until the first scan ends)
std::vector<MonitorInfo> QueryMonitors();   // fresh, fast

// ------------------------------------------------------------------ live usage
struct ProcUsage {
    std::string exe;       // chrome.exe
    int count = 0;         // number of processes with this name
    float cpu = 0;         // percent of the whole CPU
    uint64_t mem = 0;      // private working set bytes
    float diskMBs = 0;     // MB/s read+write
};

struct LiveStats {
    bool valid = false;
    float cpu = 0, ram = 0, gpu = -1, disk = -1;   // percent (-1 = unavailable)
    uint64_t ramUsed = 0, ramTotal = 0;
    std::vector<float> cpuHist, ramHist, gpuHist, diskHist;   // last 60 seconds
    std::vector<ProcUsage> topCpu, topMem, topDisk;   // topDisk: most file/disk activity (MB/s)
    int cpuMhz = 0, cpuMaxMhz = 0, cpuLimitMhz = 0;
    float cpuAvg30 = 0;   // average CPU over the last 30 s
};

void StartLiveMonitor();
void SetLiveMonitorFast(bool visible);  // sample every second when someone is looking
LiveStats GetLiveStats();

// ------------------------------------------------------------------ health check
enum class FixAction {
    None, GoPage, OpenUrl,
    PowerPlan, GameDvrOff, GameModeOn, RefreshRate, GpuPrefs, UsbSuspend, VisualFx,
    Hags, DefenderScan, CloseHeavyApps
};

struct HealthItem {
    Severity sev = Severity::Tip;
    std::string title, detail;
    FixAction fix = FixAction::None;
    std::string fixLabel;
    int page = -1;          // for GoPage
    std::string url;        // for OpenUrl
};

struct HealthReport {
    bool ready = false;
    int score = 0;
    std::vector<HealthItem> items;   // sorted, worst first
    double when = 0;
};

void StartHealthCheck();
bool HealthCheckRunning();
HealthReport GetHealthReport();
Job& DefenderJob();          // Microsoft Defender quick scan
void StartDefenderScan();

} // namespace sp
