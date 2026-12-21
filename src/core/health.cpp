// PC Health Check: looks for the usual causes of low FPS, stutter and a laggy
// mouse, and offers a one-click fix where one exists. Portable: it only reads
// the other modules' results.
#include "system.h"
#include "tweaks.h"
#include "games.h"
#include "network.h"
#include "cleaner.h"
#include <algorithm>
#include <thread>
#include <chrono>

namespace sp {
static const char* SevName(Severity s) {
    return s == Severity::Critical ? "problem" : s == Severity::Warning ? "fix" : s == Severity::Tip ? "tip" : "ok";
}


static Job g_healthJob;
static std::mutex g_healthMutex;
static HealthReport g_report;

bool HealthCheckRunning() { return g_healthJob.Running(); }
HealthReport GetHealthReport() { std::lock_guard<std::mutex> lk(g_healthMutex); return g_report; }

static void SleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

template <class F> static void WaitWhile(F busy, int maxMs) {
    for (int waited = 0; busy() && waited < maxMs; waited += 100) SleepMs(100);
}

static std::string DriverPageForVendor(uint32_t vendor) {
    switch (vendor) {
    case 0x10DE: return "https://www.nvidia.com/Download/index.aspx";
    case 0x1002: return "https://www.amd.com/en/support/download/drivers.html";
    case 0x8086: return "https://www.intel.com/content/www/us/en/support/detect.html";
    default: return "ms-settings:windowsupdate-optionalupdates";
    }
}

static bool KnownHarmlessHog(const std::string& exe) {
    static const char* names[] = {
        "chrome.exe", "msedge.exe", "firefox.exe", "opera.exe", "brave.exe", "discord.exe", "spotify.exe",
        "steam.exe", "steamwebhelper.exe", "epicgameslauncher.exe", "robloxplayerbeta.exe", "robloxstudiobeta.exe",
        "msmpeng.exe", "searchindexer.exe", "tiworker.exe", "trustedinstaller.exe", "mousocoreworker.exe",
        "compattelrunner.exe", "onedrive.exe", "teams.exe", "ms-teams.exe", "obs64.exe", "explorer.exe", "dwm.exe",
        "svchost.exe", "system", "memory compression", "smoothplay.exe", "xxx.exe", "xxx-tools.exe", "wmiprvse.exe", "audiodg.exe",
        "valorant-win64-shipping.exe", "fortniteclient-win64-shipping.exe", "riotclientservices.exe", "vgc.exe",
    };
    for (auto* n : names) if (exe == n) return true;
    return false;
}

static void Add(std::vector<HealthItem>& items, Severity s, const std::string& title, const std::string& detail,
                FixAction fix = FixAction::None, const std::string& fixLabel = "", int page = -1,
                const std::string& url = "") {
    HealthItem it;
    it.sev = s; it.title = title; it.detail = detail; it.fix = fix; it.fixLabel = fixLabel; it.page = page; it.url = url;
    items.push_back(it);
}

static void RunHealth(Job& job) {
    job.SetStatus("Reading your hardware...");
    if (!GetSysInfo().ready && !SysInfoScanning()) StartSysInfoScan();
    RefreshTweaks();
    RefreshNetInfo();
    RefreshGames();
    RefreshStartup();
    SleepMs(300);
    WaitWhile([] { return SysInfoScanning() || !GetSysInfo().ready; }, 25000);
    job.SetStatus("Checking Windows settings...");
    WaitWhile([] { return TweaksRefreshing(); }, 15000);
    WaitWhile([] { return !GetNetInfo().ready; }, 8000);
    WaitWhile([] { return GamesScanning(); }, 8000);
    WaitWhile([] { return StartupLoading(); }, 8000);
    // Give the live monitor a few seconds of samples so CPU readings are fair.
    for (int i = 0; i < 30 && GetLiveStats().cpuHist.size() < 4; i++) SleepMs(200);

    SysInfo si = GetSysInfo();
    LiveStats ls = GetLiveStats();
    std::vector<TweakInfo> tweaks = GetTweaks();
    NetInfo ni = GetNetInfo();
    std::vector<GameInfo> games = GetGames();
    std::vector<StartupItem> startup = GetStartupItems();
    auto tw = [&](TweakId id) {
        for (auto& t : tweaks) if (t.id == id) return t;
        TweakInfo none; none.id = id; none.supported = false; return none;
    };

    std::vector<HealthItem> items;

    // ---- Graphics drivers
    bool anyBasic = false, driverProblem = false;
    const GpuInfo* dgpu = nullptr;
    const GpuInfo* igpu = nullptr;
    for (auto& g : si.gpus) {
        if (g.basicDisplayDriver) anyBasic = true;
        if (!g.integrated && !g.basicDisplayDriver && g.vramBytes >= (1ull << 30)) { if (!dgpu) dgpu = &g; }
        if (g.integrated && !igpu) igpu = &g;
    }
    if (anyBasic) {
        Add(items, Severity::Critical, "Your graphics driver is missing",
            "Windows is using \"Microsoft Basic Display Adapter\", a fallback with no real 3D speed. "
            "This alone can cause 15 FPS and a laggy mouse. Install the driver for your graphics card "
            "(Windows Update > Optional updates often has it).",
            FixAction::OpenUrl, "Open Windows Update", -1, "ms-settings:windowsupdate-optionalupdates");
        driverProblem = true;
    }
    for (auto& g : si.gpus) {
        if (g.problemCode != 0 && !g.basicDisplayDriver) {
            Add(items, Severity::Critical, g.name + " has a driver problem",
                Fmt("Device Manager reports error code %d for this graphics card, so games may not be using it. "
                    "Reinstall the latest driver from the maker's website.", g.problemCode),
                FixAction::OpenUrl, "Get the driver", -1, DriverPageForVendor(g.vendorId));
            driverProblem = true;
        }
    }

    // ---- Monitor plugged into the motherboard (desktops only)
    if (!si.laptop && dgpu && igpu && igpu->drivesMainScreen && dgpu->outputs == 0) {
        Add(items, Severity::Critical, "Your monitor is plugged into the motherboard",
            "Your PC has a " + dgpu->name + ", but your main screen is connected to " + igpu->name +
            " (the motherboard's video port). Move the monitor cable to the ports on the graphics card. "
            "They are lower down on the back of the PC.");
    }

    // ---- Battery
    if (si.laptop && si.onBattery) {
        Add(items, Severity::Warning, "Your laptop is running on battery",
            "Laptops cut performance a lot on battery to save power. Plug in the charger while gaming.");
    }

    // ---- Refresh rate
    for (auto& m : si.monitors) {
        if (m.maxHz > m.hz && m.hz > 0) {
            std::string nm = m.friendlyName.empty() ? "Your monitor" : m.friendlyName;
            Add(items, Severity::Warning, Fmt("%s runs at %d Hz but supports %d Hz", nm.c_str(), m.hz, m.maxHz),
                "Windows often leaves monitors at 60 Hz. Setting the full refresh rate makes everything smoother.",
                FixAction::RefreshRate, Fmt("Set %d Hz", m.maxHz));
        }
    }

    // ---- Power
    TweakInfo power = tw(TweakId::PowerPlan);
    if (power.supported && !power.applied) {
        Add(items, Severity::Warning, "Power plan isn't set for performance",
            (power.status.empty() ? std::string("Current plan: unknown") : power.status) +
            ". Power-saving plans lower CPU and GPU speeds.",
            FixAction::PowerPlan, "Fix it");
    } else if (power.applied) {
        Add(items, Severity::Good, "Power plan is set for performance", power.status);
    }
    TweakInfo usb = tw(TweakId::UsbSuspend);
    if (usb.supported && !usb.applied) {
        Add(items, Severity::Tip, "USB power saving is on",
            "USB selective suspend can make some mice and keyboards stutter. Turning it off costs a tiny bit of power.",
            FixAction::UsbSuspend, "Turn off");
    }

    // ---- Windows gaming settings
    TweakInfo dvr = tw(TweakId::GameDvr);
    if (dvr.supported && !dvr.applied) {
        Add(items, Severity::Warning, "Background game recording is on",
            "Xbox Game Bar can record your gameplay in the background, which costs FPS on slower PCs.",
            FixAction::GameDvrOff, "Turn off");
    }
    TweakInfo gm = tw(TweakId::GameMode);
    if (gm.supported && !gm.applied) {
        Add(items, Severity::Tip, "Windows Game Mode is off",
            "Game Mode tells Windows to put your game first and pause some background work.",
            FixAction::GameModeOn, "Turn on");
    }
    TweakInfo hags = tw(TweakId::Hags);
    if (hags.supported && !hags.applied) {
        Add(items, Severity::Tip, "Hardware-accelerated GPU scheduling is off",
            "Your graphics card supports it. It can lower input delay a little. Needs a restart.",
            FixAction::Hags, "Turn on");
    }
    TweakInfo vfx = tw(TweakId::VisualFx);
    if (vfx.supported && !vfx.applied) {
        bool weak = !dgpu;
        Add(items, weak ? Severity::Warning : Severity::Tip, "Windows animations are on",
            "Animations and shadows use graphics power on weaker PCs and can make the desktop feel laggy.",
            FixAction::VisualFx, "Speed up");
    }

    // ---- Games on the right GPU
    if (MultiGpuSystem()) {
        int wrong = 0;
        for (auto& g : games) if (g.installed && !g.gpuHighPerf) wrong++;
        if (wrong > 0) {
            Add(items, Severity::Warning, "Games may run on the weaker graphics chip",
                "Your PC has two graphics chips. XXX-TOOLS can tell Windows to always use the faster one for your games.",
                FixAction::GpuPrefs, "Fix it");
        }
    }

    // ---- RAM
    double ramGb = si.ramTotal / 1073741824.0;
    if (si.ramTotal > 0 && ramGb < 7.5) {
        Add(items, Severity::Warning, Fmt("Only %.0f GB of RAM", ramGb),
            "Fortnite and Valorant want 8 GB or more. Close other apps while you play (Game Boost does this), "
            "or add more RAM.", FixAction::GoPage, "Game Boost", PAGE_BOOST);
    } else if (ramGb >= 15.5) {
        Add(items, Severity::Good, Fmt("%.0f GB of RAM", ramGb), "Plenty for these games.");
    }
    if (ls.valid && ls.ram > 85.f) {
        std::string who;
        for (size_t i = 0; i < ls.topMem.size() && i < 3; i++) {
            if (i) who += ", ";
            who += ls.topMem[i].exe + " (" + FormatBytes(ls.topMem[i].mem) + ")";
        }
        Add(items, Severity::Warning, Fmt("Memory is almost full (%.0f%%)", ls.ram),
            "Biggest users: " + who + ". Close what you don't need before playing.",
            FixAction::CloseHeavyApps, "Pick apps to close", PAGE_BOOST);
    }
    if (si.sticks.size() == 1 && !dgpu) {
        Add(items, Severity::Tip, "Only one RAM stick",
            "Integrated graphics use your RAM as video memory. Two matching sticks (dual channel) can raise FPS a lot.");
    }
    for (auto& s : si.sticks) {
        if (s.speedMhz > 0 && s.configuredMhz > 0 && s.configuredMhz + 150 < s.speedMhz) {
            Add(items, Severity::Tip, "RAM runs below its rated speed",
                Fmt("Your RAM is rated %d MHz but runs at %d MHz. Turning on XMP/EXPO in the BIOS can add FPS. "
                    "Check your motherboard manual before changing BIOS settings.", s.speedMhz, s.configuredMhz));
            break;
        }
    }

    // ---- Storage
    for (auto& d : si.disks) {
        if (!d.system) continue;
        if (d.ssd == 0) {
            Add(items, Severity::Warning, "Windows is on a hard drive (HDD)",
                "Hard drives are slow at loading game files, which causes stutter. An SSD is the most noticeable upgrade for stutter.");
        } else if (d.ssd == 1) {
            Add(items, Severity::Good, "Windows is on an SSD", d.model);
        }
        uint64_t need = std::max<uint64_t>(15ull << 30, d.total / 10);
        if (d.total > 0 && d.free < need) {
            Add(items, Severity::Warning, "Low disk space on " + d.letter,
                "Only " + FormatBytes(d.free) + " free. Windows and games slow down when the drive is nearly full.",
                FixAction::GoPage, "Open Cleaner", PAGE_CLEANER);
        }
    }
    if (si.pagefileDisabled) {
        Add(items, Severity::Warning, "Virtual memory (page file) is turned off",
            "Games can crash or stutter when RAM fills up. Turn it back on: Advanced > Virtual memory > "
            "\"Automatically manage paging file size\".",
            FixAction::OpenUrl, "Open settings", -1, "SystemPropertiesPerformance.exe");
    }

    // ---- CPU / disk busy while idle
    if (ls.valid && ls.cpuAvg30 > 55.f && !ls.topCpu.empty()) {
        const ProcUsage& top = ls.topCpu[0];
        bool unknown = !KnownHarmlessHog(ToLower(top.exe));
        std::string detail = Fmt("%s is using %.0f%% of your CPU. ", top.exe.c_str(), top.cpu);
        if (unknown) detail += "If you don't recognise it, scan for malware: hidden crypto miners are a common cause of lag.";
        else detail += "Close it before playing if you don't need it.";
        Add(items, ls.cpuAvg30 > 85.f ? Severity::Critical : Severity::Warning,
            Fmt("Your CPU is busy (%.0f%% on average)", ls.cpuAvg30), detail,
            unknown ? FixAction::DefenderScan : FixAction::CloseHeavyApps,
            unknown ? "Scan for malware" : "Pick apps to close", PAGE_BOOST);
    }
    if (ls.valid && ls.disk > 85.f) {
        std::string who;
        float best = 0;
        for (auto& p : ls.topDisk) if (p.diskMBs > best) { best = p.diskMBs; who = p.exe; }
        Add(items, Severity::Warning, Fmt("Your disk is very busy (%.0f%%)", ls.disk),
            who.empty() ? std::string("Something is reading or writing a lot. Updates and antivirus scans can do this.")
                        : who + " is reading/writing a lot. Updates and antivirus scans can also do this.");
    }
    if (ls.cpuMaxMhz > 0 && ls.cpuLimitMhz > 0 && ls.cpuLimitMhz < ls.cpuMaxMhz * 3 / 4 && !si.onBattery) {
        Add(items, Severity::Warning, "Your CPU speed is being limited",
            Fmt("Windows reports a limit of %s out of %s. Heat or a power limit is the usual cause: clean dust from "
                "the vents and keep laptops on a hard surface.", FormatMhz(ls.cpuLimitMhz).c_str(),
                FormatMhz(ls.cpuMaxMhz).c_str()));
    }

    // ---- Network
    if (ni.ready && ni.connected) {
        if (ni.wifi) {
            if (ni.signal >= 0 && ni.signal < 55) {
                Add(items, Severity::Warning, Fmt("Weak Wi-Fi signal (%d%%)", ni.signal),
                    "Weak signal means lag spikes and packet loss. Move closer to the router, or use an Ethernet cable.",
                    FixAction::GoPage, "Network", PAGE_NETWORK);
            }
            if (ni.band == "2.4 GHz") {
                Add(items, Severity::Tip, "You're on 2.4 GHz Wi-Fi",
                    "5 GHz is faster and less crowded. If your router has a 5 GHz network, connect to it.",
                    FixAction::GoPage, "Network", PAGE_NETWORK);
            }
            Add(items, Severity::Tip, "You're on Wi-Fi",
                "Wi-Fi scans for networks in the background, which causes ping spikes. Wi-Fi Gaming Mode stops that "
                "while you play. An Ethernet cable is still the best fix.",
                FixAction::GoPage, "Network", PAGE_NETWORK);
        } else {
            Add(items, Severity::Good, "Wired internet connection", "Ethernet is the best connection for gaming.");
        }
    }

    // ---- Startup apps
    int enabledStartup = 0, safeToDisable = 0;
    for (auto& s : startup) {
        if (!s.enabled) continue;
        enabledStartup++;
        if (s.advice == StartupAdvice::SafeToDisable) safeToDisable++;
    }
    if (safeToDisable > 0) {
        Add(items, Severity::Tip, Fmt("%d apps start with Windows", enabledStartup),
            Fmt("%d of them are usually safe to turn off. Fewer startup apps means more free RAM and CPU.", safeToDisable),
            FixAction::GoPage, "Startup Apps", PAGE_STARTUP);
    }

    // ---- Driver age + integrated-only expectations
    for (auto& g : si.gpus) {
        if (g.basicDisplayDriver || g.problemCode != 0) continue;
        if (g.driverAgeDays > 400) {
            Add(items, Severity::Tip, Fmt("%s driver is %d months old", g.name.c_str(), g.driverAgeDays / 30),
                "New drivers often fix stutter and add FPS in new game updates.",
                FixAction::OpenUrl, "Get the latest", -1, DriverPageForVendor(g.vendorId));
        } else if (!driverProblem && g.driverAgeDays >= 0 && !g.integrated) {
            Add(items, Severity::Good, "Graphics driver installed", g.name + " - driver " + g.driverVersion);
        }
    }
    if (!dgpu && !si.gpus.empty() && !anyBasic) {
        Add(items, Severity::Tip, "Your PC uses integrated graphics",
            "Integrated graphics share power with the CPU. For the best FPS use low settings, 1600x900 or lower, "
            "and Fortnite's Performance mode. 120 FPS is realistic in Roblox and Valorant, harder in Fortnite.");
    }

    std::stable_sort(items.begin(), items.end(),
                     [](const HealthItem& a, const HealthItem& b) { return (int)a.sev > (int)b.sev; });
    int crit = 0, warn = 0, tips = 0;
    for (auto& it : items) {
        if (it.sev == Severity::Critical) crit++;
        else if (it.sev == Severity::Warning) warn++;
        else if (it.sev == Severity::Tip) tips++;
    }
    int score = 100 - std::min(45, crit * 20) - std::min(40, warn * 6) - std::min(10, tips * 2);
    score = std::max(5, std::min(100, score));

    {
        std::lock_guard<std::mutex> lk(g_healthMutex);
        g_report.ready = true;
        g_report.items = items;
        g_report.score = score;
        g_report.when = UnixNow();
    }
    Log("Health check finished: score %d, %d items", score, (int)items.size());
    for (auto& it : items)   // what's left to fix, so the activity log can explain the score
        if (it.sev != Severity::Good) Log("  [%s] %s", SevName(it.sev), it.title.c_str());
    job.SetStatus("Done");
}

void StartHealthCheck() { g_healthJob.Start(RunHealth); }

} // namespace sp
