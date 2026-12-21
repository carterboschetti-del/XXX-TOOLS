// My PC (specs + upgrade advice) and Settings pages.
#include "pages.h"
#include "widgets.h"
#include "ui.h"
#include "../core/settings.h"
#include "../core/tweaks.h"
#include "../core/network.h"
#include "../core/games.h"
#include "../core/input.h"
#include "../core/update.h"
#include <algorithm>
#include <cstring>

namespace sp {
namespace ui {

static void KV(const char* k, const std::string& v, ImU32 c = col::text) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    TextColored(col::muted, "%s", k);
    ImGui::TableSetColumnIndex(1);
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    ImGui::TextWrapped("%s", v.empty() ? "-" : v.c_str());
    ImGui::PopStyleColor();
}

static bool BeginKV(const char* id) {
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchProp)) return false;
    ImGui::TableSetupColumn("k", ImGuiTableColumnFlags_WidthFixed, S(150));
    ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
    return true;
}

static std::string SpecsText(const SysInfo& si) {
    std::string t = "XXX-TOOLS PC specs\n";
    t += "CPU: " + si.cpuName + Fmt(" (%d cores, %d threads)\n", si.cores, si.threads);
    for (auto& g : si.gpus) t += "GPU: " + g.name + (g.vramBytes ? " (" + FormatBytes(g.vramBytes) + ")" : "") + " driver " + g.driverVersion + "\n";
    t += "RAM: " + FormatBytes(si.ramTotal);
    for (auto& s : si.sticks) t += Fmt(" [%s %d MHz]", FormatBytes(s.bytes).c_str(), s.configuredMhz ? s.configuredMhz : s.speedMhz);
    t += "\n";
    for (auto& d : si.disks) t += "Disk " + d.letter + ": " + d.model + " " + (d.ssd == 1 ? "SSD" : d.ssd == 0 ? "HDD" : "") + ", " + FormatBytes(d.total) + "\n";
    for (auto& m : si.monitors) t += "Monitor: " + m.friendlyName + Fmt(" %dx%d @ %d Hz (max %d)\n", m.width, m.height, m.hz, m.maxHz);
    t += "OS: " + si.osName + " " + si.osVersion + "\n";
    t += "System: " + si.maker + " " + si.model + (si.laptop ? " (laptop)" : " (desktop)") + "\n";
    return t;
}

static void UpgradeAdvice(const SysInfo& si) {
    struct Advice { Severity s; std::string title, text; };
    std::vector<Advice> list;
    bool dgpu = false, basic = false;
    uint64_t bestVram = 0;
    for (auto& g : si.gpus) {
        if (g.basicDisplayDriver) basic = true;
        if (!g.integrated && !g.basicDisplayDriver) { dgpu = true; bestVram = std::max(bestVram, g.vramBytes); }
    }
    bool hdd = false;
    for (auto& d : si.disks) if (d.system && d.ssd == 0) hdd = true;
    double ram = si.ramTotal / 1073741824.0;
    if (basic) list.push_back({Severity::Critical, "Install your graphics driver (free)", "This is the biggest fix possible on your PC right now."});
    bool igpuMain = false, dgpuNoOutputs = false;
    for (auto& g : si.gpus) {
        if (g.integrated && g.drivesMainScreen) igpuMain = true;
        if (!g.integrated && !g.basicDisplayDriver && g.vramBytes >= (1ull << 30) && g.outputs == 0) dgpuNoOutputs = true;
    }
    if (!si.laptop && igpuMain && dgpuNoOutputs)
        list.push_back({Severity::Critical, "Plug your monitor into the graphics card (free)",
                        "Right now your graphics card isn't drawing your games. Move the monitor cable to the ports lower down on the back of the PC."});
    if (hdd) list.push_back({Severity::Warning, "An SSD", "Moving Windows and your games to an SSD removes most loading stutter."});
    if (ram < 7.5) list.push_back({Severity::Warning, "More RAM (16 GB)", "8 GB is the minimum for Fortnite and Valorant; 16 GB is comfortable."});
    else if (ram < 15.5) list.push_back({Severity::Tip, "16 GB of RAM", "Helps if you keep Discord and a browser open while playing."});
    if (si.sticks.size() == 1) list.push_back({Severity::Tip, "A second matching RAM stick", "Two sticks run in dual channel, which especially helps integrated graphics."});
    if (!dgpu && !basic) {
        if (si.laptop) list.push_back({Severity::Tip, "Lower settings and resolution", "Laptops can't add a graphics card. Low settings, 900p or 720p, and Fortnite's Performance mode get the most FPS."});
        else list.push_back({Severity::Warning, "A graphics card", "Your desktop uses integrated graphics. Even an entry-level graphics card gives a huge FPS jump in all three games."});
    } else if (dgpu && bestVram > 0 && bestVram < (4ull << 30)) {
        list.push_back({Severity::Tip, "A newer graphics card", "Cards with under 4 GB of video memory struggle in newer Fortnite seasons."});
    }
    if (list.empty()) list.push_back({Severity::Good, "Your PC is in good shape", "No obvious hardware bottleneck for Roblox, Valorant and Fortnite."});
    for (auto& a : list) {
        StatusIcon(a.s, S(22));
        ImGui::SameLine(0, S(10));
        ImGui::BeginGroup();
        TextBold("%s", a.title.c_str());
        TextWrappedColored(col::muted, a.text);
        ImGui::EndGroup();
        Gap(S(2));
    }
}

void PageSpecs() {
    SysInfo si = GetSysInfo();
    PageHeader("My PC", "Everything inside your computer, in plain words.");
    if (Button("Copy specs", BTN_SECONDARY, ImVec2(0, 0), si.ready)) { CopyToClipboard(SpecsText(si)); Toast(Severity::Good, "Specs copied: paste them anywhere"); }
    Tooltip("Handy when someone asks \"what are your specs?\"");
    ImGui::SameLine();
    if (Button("Scan again", BTN_SECONDARY, ImVec2(0, 0), !SysInfoScanning())) StartSysInfoScan();
    if (SysInfoScanning()) { ImGui::SameLine(); Spinner(S(10), col::accent); }
    Gap(S(4));
    if (!si.ready) {
        TextMuted("Reading your hardware...");
        if (!SysInfoScanning()) StartSysInfoScan();
        return;
    }

    BeginCard("##advice");
    CardTitle("What would help most", "Ranked for Roblox, Valorant and Fortnite.", IC_BOLT);
    UpgradeAdvice(si);
    EndCard();

    BeginCard("##cpu", HalfWidth());
    CardTitle("Processor (CPU)", "The brain: runs the game's logic and physics.", IC_PC);
    if (BeginKV("##cpukv")) {
        KV("Model", si.cpuName);
        KV("Cores / threads", Fmt("%d cores, %d threads", si.cores, si.threads));
        KV("Speed", FormatMhz(si.baseMhz) + (si.maxMhz > si.baseMhz ? " (up to " + FormatMhz(si.maxMhz) + " reported)" : ""));
        ImGui::EndTable();
    }
    EndCard(false);
    ImGui::SameLine(0, S(14));
    BeginCard("##ram", HalfWidth());
    CardTitle("Memory (RAM)", "Short-term memory for open apps and games.", IC_FOLDER);
    if (BeginKV("##ramkv")) {
        KV("Total", FormatBytes(si.ramTotal));
        for (auto& s : si.sticks) {
            std::string v = FormatBytes(s.bytes);
            if (s.configuredMhz || s.speedMhz) v += Fmt(", running at %d MHz", s.configuredMhz ? s.configuredMhz : s.speedMhz);
            if (s.speedMhz && s.configuredMhz && s.speedMhz > s.configuredMhz) v += Fmt(" (rated %d)", s.speedMhz);
            if (!s.maker.empty() && s.maker != "Unknown") v += ", " + s.maker;
            KV(s.slot.empty() ? "Stick" : s.slot.c_str(), v);
        }
        if (si.sticks.empty()) KV("Sticks", "Couldn't read");
        else KV("Channel", si.sticks.size() >= 2 ? "Dual channel (good)" : "Single stick (single channel)",
                si.sticks.size() >= 2 ? col::good : col::warn);
        ImGui::EndTable();
    }
    EndCard();

    BeginCard("##gpu");
    CardTitle("Graphics (GPU)", "Draws every frame. The most important part for FPS.", IC_GAME);
    for (size_t i = 0; i < si.gpus.size(); i++) {
        const GpuInfo& g = si.gpus[i];
        ImGui::PushID((int)i);
        TextBold("%s", g.name.c_str());
        ImGui::SameLine();
        Pill(g.basicDisplayDriver ? "No driver" : g.integrated ? "Integrated (built into CPU)" : "Dedicated graphics card",
             g.basicDisplayDriver ? col::bad : g.integrated ? col::muted : col::good);
        if (g.drivesMainScreen) { ImGui::SameLine(); Pill("Main screen plugged in here", col::accent); }
        if (BeginKV("##gkv")) {
            if (g.vramBytes) KV("Video memory", FormatBytes(g.vramBytes));
            KV("Driver", g.driverVersion.empty() ? "-" : g.driverVersion + (g.driverDate.empty() ? "" : "  (" + g.driverDate + ")"),
               g.driverAgeDays > 400 ? col::warn : col::text);
            KV("GPU scheduling", g.hagsSupported == 1 ? (g.hagsEnabled == 1 ? "Supported, on" : "Supported, off")
                                 : g.hagsSupported == 0 ? "Not supported" : "Unknown");
            if (g.problemCode) KV("Problem", Fmt("Device Manager error code %d", g.problemCode), col::bad);
            ImGui::EndTable();
        }
        Gap(S(4));
        ImGui::PopID();
    }
    EndCard();

    BeginCard("##disks", HalfWidth());
    CardTitle("Storage", "Where Windows and games are saved.", IC_FOLDER);
    if (BeginKV("##dkv")) {
        for (auto& d : si.disks) {
            std::string type = d.ssd == 1 ? (d.bus == "NVMe" ? "NVMe SSD (fastest)" : "SSD") : d.ssd == 0 ? "Hard drive (slow)" : "Drive";
            KV((d.letter + (d.system ? " (Windows)" : "")).c_str(),
               type + ", " + FormatBytes(d.total) + ", " + FormatBytes(d.free) + " free" + (d.model.empty() ? "" : "\n" + d.model),
               d.ssd == 0 && d.system ? col::warn : col::text);
        }
        ImGui::EndTable();
    }
    EndCard(false);
    ImGui::SameLine(0, S(14));
    BeginCard("##sys", HalfWidth());
    CardTitle("System", nullptr, IC_SETTINGS);
    if (BeginKV("##skv")) {
        KV("Windows", si.osName);
        KV("Version", si.osVersion);
        KV("Computer", Trim(si.maker + " " + si.model));
        KV("Motherboard", si.board);
        KV("Type", si.laptop ? "Laptop" : "Desktop");
        if (si.hasBattery) KV("Battery", Fmt("%d%%, %s", si.batteryPct, si.onBattery ? "on battery" : "plugged in"),
                              si.onBattery ? col::warn : col::text);
        ImGui::EndTable();
    }
    EndCard();

    BeginCard("##mons");
    CardTitle("Displays", nullptr, IC_PC);
    if (BeginKV("##mkv")) {
        for (auto& m : si.monitors)
            KV(m.friendlyName.c_str(), Fmt("%d x %d at %d Hz (can do %d Hz)%s", m.width, m.height, m.hz, m.maxHz, m.primary ? ", main screen" : ""),
               m.maxHz > m.hz ? col::warn : col::text);
        ImGui::EndTable();
    }
    EndCard();
}

// ================================================================== Settings
static char g_gameBuf[64] = {0};
static bool g_confirmUndo = false;

void PageSettings() {
    Settings& cfg = Cfg();
    bool changed = false;
    PageHeader("Settings", nullptr);

    BeginCard("##general");
    CardTitle("General", nullptr, IC_SETTINGS);
    changed |= SettingRow("tray", "Keep running in the tray when I close the window",
                          "Needed for Auto Boost and the hotkeys. Right-click the tray icon to quit.", &cfg.trayOnClose);
    static Job swJob;
    bool sw = cfg.startWithWindows;
    if (SettingRow("startup", "Start XXX-TOOLS with Windows", "Starts quietly in the tray 30 seconds after you sign in, so Auto Boost is always ready.",
                   &sw, !swJob.Running())) {
        cfg.startWithWindows = sw;
        changed = true;
        swJob.Start([sw](Job& job) {
            std::string msg;
            bool ok = SetStartWithWindows(sw, &msg);
            if (!ok) {
                std::lock_guard<std::recursive_mutex> lk(CfgMutex());
                Cfg().startWithWindows = !sw;
                MarkSettingsDirty();
            }
            job.SetOk(ok);
            Toast(ok ? Severity::Good : Severity::Warning, msg);
        });
    }
    EndCard();

    // ---- updates
    {
        UpdateInfo u = GetUpdateInfo();
        BeginCard("##updates");
        CardTitle("Updates", "New versions arrive by themselves: no more downloading.", IC_REFRESH);
        ImGui::AlignTextToFramePadding();
        TextMuted("This version:");
        ImGui::SameLine();
        TextBold("XXX-TOOLS %s", SP_APP_VERSION);
        if (!u.justUpdatedFrom.empty() && !u.lastTryFailed) {
            ImGui::SameLine();
            TextColored(col::good, "  updated from %s", u.justUpdatedFrom.c_str());
        }
        Gap(S(4));
        if (u.ready) {
            StatusIcon(Severity::Good, S(18));
            ImGui::SameLine(0, S(8));
            TextBold("XXX-TOOLS %s is ready to install.", u.version.c_str());
            if (!u.notes.empty()) {
                Gap(S(2));
                TextWrappedColored(col::muted, u.notes);
            }
            if (u.lastTryFailed) {
                Gap(S(2));
                TextWrappedColored(col::warn, "Installing it didn't work last time (antivirus, or the file was in use). "
                                              "It won't try by itself again, but you can try with the button below.");
            }
            Gap(S(6));
            std::string msg;
            if (Button("Update now")) {
                if (!InstallUpdateNow(&msg)) Toast(Severity::Warning, msg);
            }
            ImGui::SameLine();
            TextMuted("XXX-TOOLS closes and opens again in a few seconds.");
        } else if (!u.problem.empty()) {
            TextWrappedColored(col::warn, u.problem);
        } else if (u.download >= 0) {
            TextBold("Downloading XXX-TOOLS %s...", u.downloading.c_str());
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, col::accent);
            ImGui::ProgressBar(u.download, ImVec2(S(320), S(8)), "");
            ImGui::PopStyleColor();
            g_animating = true;
        } else if (u.checking) {
            Spinner(S(7), col::accentHi);
            ImGui::SameLine(0, S(8));
            TextMuted("Checking GitHub for a new version...");
            g_animating = true;
        } else if (!u.online.empty()) {
            TextWrappedColored(u.onlineOk ? col::good : col::warn, u.online);
        } else {
            TextColored(col::good, "You're up to date.");
        }
        // when GitHub was last asked + check now
        if (u.onlineSetUp) {
            Gap(S(2));
            ImGui::AlignTextToFramePadding();
            if (u.lastCheck > 0) {
                double ago = UnixNow() - u.lastCheck;
                std::string when = ago < 60 ? std::string("just now")
                                 : ago < 3600 ? Fmt("%d min ago", (int)(ago / 60))
                                              : Fmt("%d h ago", (int)(ago / 3600));
                TextMuted("Checked %s. XXX-TOOLS looks for new versions every 3 hours.", when.c_str());
            } else {
                TextMuted("XXX-TOOLS looks for new versions shortly after it starts, then every 3 hours.");
            }
            ImGui::SameLine(0, S(10));
            if (SmallButton("Check now", BTN_SECONDARY, !u.checking && u.download < 0)) CheckForUpdatesNow();
            Tooltip(("New versions come from " + u.page).c_str());
        }
        Gap(S(6));
        if (SettingRow("autoupdate", "Update by itself",
                       "Downloads new versions from the XXX-TOOLS GitHub page and installs them the next time XXX-TOOLS starts, "
                       "or straight away while it's in the tray and you're not gaming. Every download is checked first: "
                       "XXX-TOOLS only installs versions signed with its own key.",
                       &cfg.autoUpdate))
            changed = true;
        if (SmallButton("Open the updates folder")) OpenUpdatesFolder();
        if (!u.whatsNew.empty() && !u.ready) {
            Gap(S(8));
            TextBold("What's new in %s", SP_APP_VERSION);
            TextWrappedColored(col::muted, u.whatsNew);
        }
        EndCard();
    }

    BeginCard("##hotkeys");
    CardTitle("Hotkeys", "Work from anywhere, even inside games.", IC_KEYBOARD);
    struct HK { int slot; const char* name; int* vk; int* mods; } hks[] = {
        {HK_CLICKER, "Auto clicker start / stop", &cfg.hkClickerVk, &cfg.hkClickerMods},
        {HK_MACRO_PLAY, "Macro play / stop", &cfg.hkMacroPlayVk, &cfg.hkMacroPlayMods},
        {HK_MACRO_REC, "Macro record / stop", &cfg.hkMacroRecVk, &cfg.hkMacroRecMods},
    };
    for (auto& h : hks) {
        ImGui::PushID(h.slot);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(h.name);
        ImGui::SameLine(S(260));
        bool capturing = KeyCaptureSlot() == h.slot;
        TextBold("%s", capturing ? "Press a key..." : HotkeyLabel(*h.vk, *h.mods).c_str());
        ImGui::SameLine(S(430));
        if (capturing) { if (SmallButton("Cancel")) CancelKeyCapture(); g_animating = true; }
        else if (SmallButton("Change")) BeginKeyCapture(h.slot);
        ImGui::PopID();
    }
    std::string prob = HotkeyProblem();
    if (!prob.empty()) TextColored(col::warn, "%s", prob.c_str());
    EndCard();

    BeginCard("##games");
    CardTitle("Extra games for Auto Boost", "Roblox, Valorant and Fortnite are built in. Add any other game by its .exe name "
                                            "(find it in Task Manager > Details while the game runs).", IC_GAME);
    int removeAt = -1;
    for (size_t i = 0; i < cfg.customGames.size(); i++) {
        ImGui::PushID((int)i);
        ImGui::TextUnformatted(cfg.customGames[i].c_str());
        ImGui::SameLine();
        if (SmallButton("Remove", BTN_DANGER)) removeAt = (int)i;
        ImGui::PopID();
    }
    if (removeAt >= 0) { cfg.customGames.erase(cfg.customGames.begin() + removeAt); changed = true; }
    ImGui::SetNextItemWidth(S(260));
    bool enter = ImGui::InputTextWithHint("##game", "example: minecraft.exe", g_gameBuf, sizeof(g_gameBuf), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (SmallButton("Add", BTN_PRIMARY) || enter) {
        std::string g = ToLower(Trim(g_gameBuf));
        if (!g.empty()) {
            if (g.size() < 4 || g.substr(g.size() - 4) != ".exe") g += ".exe";
            if (std::find(cfg.customGames.begin(), cfg.customGames.end(), g) == cfg.customGames.end()) cfg.customGames.push_back(g);
            g_gameBuf[0] = 0;
            changed = true;
        }
    }
    EndCard();

    BeginCard("##undo");
    CardTitle("Undo", "XXX-TOOLS saved the original value of everything it changed.", IC_UNDO);
    int n = BackupCount();
    TextMuted("%d saved original setting%s.", n, n == 1 ? "" : "s");
    Job& uj = UndoJob();
    if (Button("Undo all changes", BTN_DANGER, ImVec2(0, 0), !uj.Running() && n > 0)) g_confirmUndo = true;
    if (uj.Running() || uj.Finished()) JobStatus(uj, true);
    EndCard();

    BeginCard("##log");
    CardTitle("Activity log", "Everything XXX-TOOLS did, newest at the bottom.", IC_CLOCK);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, col::frame);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(10), S(8)));
    ImGui::BeginChild("##logview", ImVec2(0, S(200)), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PushFont(F.small);
    for (auto& l : LogLines(300)) TextWrappedColored(col::muted, l);
    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4) ImGui::SetScrollHereY(1.f);
    ImGui::PopFont();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (SmallButton("Open XXX-TOOLS's folder")) OpenPath(AppDataDir());
    EndCard();

    BeginCard("##about");
    CardTitle("About", nullptr, IC_INFO);
    TextMuted("XXX-TOOLS %s  |  %s", SP_APP_VERSION, IsElevated() ? "running as administrator" : "NOT running as administrator (some fixes won't work)");
    if (SmallButton("Open the guide")) OpenUrl(kGuideUrl);
    ImGui::SameLine();
    if (SmallButton("Quit XXX-TOOLS", BTN_DANGER)) QuitApp();
    EndCard();

    if (g_confirmUndo) { ImGui::OpenPopup("Undo all changes?"); g_confirmUndo = false; }
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(S(470), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(24), S(20)));
    if (ImGui::BeginPopupModal("Undo all changes?", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
        TextWrappedColored(col::text, "Puts back your power plan, Windows settings, network settings, startup apps and game "
                                      "settings exactly as they were before XXX-TOOLS changed them.", S(420));
        TextWrappedColored(col::muted, "Deleted temp files can't come back (they were junk anyway).", S(420));
        Gap(S(6));
        if (Button("Undo everything", BTN_DANGER)) { UndoAllAsync(); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (Button("Cancel", BTN_SECONDARY)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if (changed) MarkSettingsDirty();
}

} // namespace ui
} // namespace sp
