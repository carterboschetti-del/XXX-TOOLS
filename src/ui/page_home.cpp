// Home: PC Health score, live usage, health check results, one-click Optimize.
#include "pages.h"
#include "widgets.h"
#include "ui.h"
#include "../core/settings.h"
#include "../core/tweaks.h"
#include "../core/games.h"
#include "../core/network.h"
#include "../core/cleaner.h"
#include "../core/input.h"
#include "imgui_internal.h"
#include <algorithm>

namespace sp {
namespace ui {

const char* kGuideUrl = "https://claude.ai/artifact/DBiNf3TpygLkSRWjDS2DNH";

static bool g_showGood = false;
static bool g_recheckWhenIdle = false;
static bool g_optOpen = false;

void ApplyHealthFix(const HealthItem& it) {
    switch (it.fix) {
    case FixAction::GoPage:
    case FixAction::CloseHeavyApps: GoTo(it.page >= 0 ? it.page : PAGE_BOOST); return;
    case FixAction::OpenUrl: OpenUrl(it.url); return;
    case FixAction::PowerPlan: ApplyTweakAsync(TweakId::PowerPlan, true); break;
    case FixAction::GameDvrOff: ApplyTweakAsync(TweakId::GameDvr, true); break;
    case FixAction::GameModeOn: ApplyTweakAsync(TweakId::GameMode, true); break;
    case FixAction::UsbSuspend: ApplyTweakAsync(TweakId::UsbSuspend, true); break;
    case FixAction::VisualFx: ApplyTweakAsync(TweakId::VisualFx, true); break;
    case FixAction::Hags: ApplyTweakAsync(TweakId::Hags, true); break;
    case FixAction::RefreshRate: {
        for (auto& m : QueryMonitors()) {
            if (m.maxHz > m.hz) {
                std::string msg;
                if (!SetMonitorRefresh(m.gdiName, m.maxHz, &msg)) Toast(Severity::Warning, msg);
                break;
            }
        }
        break;
    }
    case FixAction::GpuPrefs: {
        std::string msg;
        SetAllGamesGpuHigh(&msg);
        Toast(Severity::Good, msg);
        break;
    }
    case FixAction::DefenderScan: StartDefenderScan(); return;
    default: return;
    }
    g_recheckWhenIdle = true;
}

// ------------------------------------------------------------------ Optimize dialog
struct OptChoice { bool restore = true, power = true, usb = true, gameMode = true, dvr = true, vfx = true, transp = true,
                   windowed = true, hags = true, refresh = true, gpu = true, temp = true, wifiPower = true, sysmain = false,
                   searchIndex = false, deliveryOpt = true, mouseAccel = false; };
static OptChoice g_opt;

void OpenOptimizeDialog() {
    g_opt = OptChoice();
    for (auto& t : GetTweaks()) {
        bool want = t.supported && !t.applied;
        switch (t.id) {
        case TweakId::PowerPlan: g_opt.power = want; break;
        case TweakId::UsbSuspend: g_opt.usb = want; break;
        case TweakId::GameMode: g_opt.gameMode = want; break;
        case TweakId::GameDvr: g_opt.dvr = want; break;
        case TweakId::VisualFx: g_opt.vfx = want; break;
        case TweakId::Transparency: g_opt.transp = want; break;
        case TweakId::WindowedOpt: g_opt.windowed = want; break;
        case TweakId::Hags: g_opt.hags = want; break;
        case TweakId::SysMain: g_opt.sysmain = want && t.recommended; break;
        case TweakId::SearchIndex: g_opt.searchIndex = want && t.recommended; break;
        case TweakId::DeliveryOpt: g_opt.deliveryOpt = want; break;
        case TweakId::MouseAccel: g_opt.mouseAccel = false; break;   // a preference: only if ticked
        default: break;
        }
    }
    bool needRefresh = false;
    for (auto& m : GetSysInfo().monitors) if (m.maxHz > m.hz) needRefresh = true;
    g_opt.refresh = needRefresh;
    g_opt.gpu = MultiGpuSystem();
    g_opt.wifiPower = GetNetInfo().wifi && !AdapterPowerFixApplied();
    TweakJob().ClearFinished();
    g_optOpen = true;
}

static void OptRow(const char* label, const char* desc, bool* v, bool enabled = true, bool alreadyDone = false) {
    ImGui::PushID(label);
    if (alreadyDone) { *v = false; enabled = false; desc = "Already done"; }
    if (!enabled) ImGui::BeginDisabled();
    ImGui::Checkbox("##c", v);
    if (!enabled) ImGui::EndDisabled();
    ImGui::SameLine(0, S(10));
    ImGui::BeginGroup();
    ImGui::PushFont(F.bold);
    ImGui::TextUnformatted(label);
    ImGui::PopFont();
    if (desc) {
        ImGui::PushFont(F.small);
        TextWrappedColored(col::muted, desc, S(470));
        ImGui::PopFont();
    }
    ImGui::EndGroup();
    ImGui::PopID();
}

static void DrawRefreshConfirm();

void DrawOptimizeDialog() {
    if (g_optOpen) { ImGui::OpenPopup("Optimize my PC"); g_optOpen = false; }
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(S(580), std::min(vp->WorkSize.y - S(60), S(680))));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(24), S(20)));
    if (ImGui::BeginPopupModal("Optimize my PC", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        Job& job = TweakJob();
        bool busy = job.Running();
        bool done = job.Finished() && !busy;
        ImGui::BeginChild("##optbody", ImVec2(0, -(ImGui::GetFrameHeight() + S(28))));
        if (!busy && !done) {
            TextMuted("Pick what to change. Everything here can be undone later from Settings > Undo all changes.");
            Gap(S(4));
            OptRow("Create a restore point first", "A Windows safety snapshot you can go back to. Takes a minute.", &g_opt.restore);
            OptRow("Best performance power plan", "Full CPU and graphics speed.", &g_opt.power, true, GetTweak(TweakId::PowerPlan).applied);
            OptRow("Turn off USB power saving", "Can fix mouse and keyboard stutter.", &g_opt.usb, true, GetTweak(TweakId::UsbSuspend).applied);
            OptRow("Turn on Game Mode", "Windows puts your game first.", &g_opt.gameMode, true, GetTweak(TweakId::GameMode).applied);
            OptRow("Turn off background recording", "Xbox Game Bar recording costs FPS.", &g_opt.dvr, true, GetTweak(TweakId::GameDvr).applied);
            OptRow("Turn off animations and shadows", "Snappier desktop on slower PCs.", &g_opt.vfx, true, GetTweak(TweakId::VisualFx).applied);
            OptRow("Turn off transparency", "Removes see-through effects.", &g_opt.transp, true, GetTweak(TweakId::Transparency).applied);
            TweakInfo w = GetTweak(TweakId::WindowedOpt);
            OptRow("Optimizations for windowed games", w.supported ? "Windows 11 only." : "Needs Windows 11 (not available here).", &g_opt.windowed, w.supported, w.applied);
            TweakInfo h = GetTweak(TweakId::Hags);
            OptRow("Hardware-accelerated GPU scheduling", h.supported ? "Needs a restart." : "Your graphics card doesn't support it.", &g_opt.hags, h.supported, h.applied);
            OptRow("Set monitors to their highest refresh rate", "You'll get 15 seconds to confirm each change.", &g_opt.refresh);
            OptRow("Run games on the fastest graphics card", MultiGpuSystem() ? "For PCs with two graphics chips." : "You have one graphics chip, so this isn't needed.", &g_opt.gpu, MultiGpuSystem());
            OptRow("Turn off network adapter power saving", "Fewer Wi-Fi lag spikes. Applies after a restart.", &g_opt.wifiPower, true, AdapterPowerFixApplied());
            OptRow("Delete temp files", "Your temp, Windows temp and crash reports.", &g_opt.temp);
            TweakInfo sm = GetTweak(TweakId::SysMain);
            OptRow("Turn off SysMain", sm.recommended ? "Recommended because Windows is on a hard drive." : "Only helps on hard drives; not needed on your SSD.", &g_opt.sysmain, sm.supported, sm.applied);
            TweakInfo si = GetTweak(TweakId::SearchIndex);
            OptRow("Turn off search indexing", si.recommended ? "Recommended because Windows is on a hard drive: stops constant disk reading." : "Only helps on hard drives; not needed on your SSD.", &g_opt.searchIndex, si.supported, si.applied);
            OptRow("Don't upload Windows updates to other PCs", "Frees your upload for games (fewer lag spikes).", &g_opt.deliveryOpt, true, GetTweak(TweakId::DeliveryOpt).applied);
            OptRow("Turn off mouse acceleration", "Optional: makes aim feel more consistent. It doesn't change FPS.", &g_opt.mouseAccel, true, GetTweak(TweakId::MouseAccel).applied);
        } else {
            if (busy) {
                TextBold("Optimizing your PC...");
                TextMuted("Please wait. Your screen may flicker if the refresh rate changes.");
            } else {
                TextBold("Finished!");
            }
            Gap(S(6));
            JobStatus(job, true);
        }
        ImGui::EndChild();
        Gap(S(4));
        if (!busy && !done) {
            if (Button("Optimize now", BTN_PRIMARY)) {
                std::vector<TweakId> ids;
                if (g_opt.power) ids.push_back(TweakId::PowerPlan);
                if (g_opt.usb) ids.push_back(TweakId::UsbSuspend);
                if (g_opt.gameMode) ids.push_back(TweakId::GameMode);
                if (g_opt.dvr) ids.push_back(TweakId::GameDvr);
                if (g_opt.vfx) ids.push_back(TweakId::VisualFx);
                if (g_opt.transp) ids.push_back(TweakId::Transparency);
                if (g_opt.windowed && GetTweak(TweakId::WindowedOpt).supported) ids.push_back(TweakId::WindowedOpt);
                if (g_opt.hags && GetTweak(TweakId::Hags).supported) ids.push_back(TweakId::Hags);
                if (g_opt.sysmain) ids.push_back(TweakId::SysMain);
                if (g_opt.searchIndex && GetTweak(TweakId::SearchIndex).supported) ids.push_back(TweakId::SearchIndex);
                if (g_opt.deliveryOpt) ids.push_back(TweakId::DeliveryOpt);
                if (g_opt.mouseAccel) ids.push_back(TweakId::MouseAccel);
                OptimizeAsync(ids, g_opt.restore, g_opt.refresh, g_opt.gpu && MultiGpuSystem(), g_opt.temp, g_opt.wifiPower);
            }
            ImGui::SameLine();
            if (Button("Cancel", BTN_SECONDARY)) ImGui::CloseCurrentPopup();
        } else if (done && OptimizeNeedsRestart()) {
            if (Button("Restart now", BTN_PRIMARY)) RestartPc();
            Tooltip("GPU scheduling and the network adapter change finish after one restart.");
            ImGui::SameLine();
            if (Button("Restart later", BTN_SECONDARY)) {
                ImGui::CloseCurrentPopup();
                StartHealthCheck();
            }
        } else if (done) {
            if (Button("Done", BTN_PRIMARY)) {   // nothing waits for a restart
                ImGui::CloseCurrentPopup();
                StartHealthCheck();
            }
        } else {
            Button("Working...", BTN_SECONDARY, ImVec2(0, 0), false);
        }
        DrawRefreshConfirm();   // stacked on top of this dialog, so Optimize stays open underneath
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

// ------------------------------------------------------------------ global modals
// Refresh-rate confirmation (reverts automatically after 15 s).
static void DrawRefreshConfirm() {
    PendingRefresh pr = GetPendingRefresh();
    if (pr.active && !ImGui::IsPopupOpen("Keep this refresh rate?")) ImGui::OpenPopup("Keep this refresh rate?");
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImVec2 center(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f);
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(S(440), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(24), S(20)));
    if (ImGui::BeginPopupModal("Keep this refresh rate?", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!pr.active) ImGui::CloseCurrentPopup();
        int left = std::max(0, (int)(pr.deadline - NowSeconds() + 0.99));
        TextBold("%s is now %d Hz", pr.monitorName.c_str(), pr.newHz);
        TextMuted("If the picture looks fine, keep it. Otherwise it switches back to %d Hz in %d seconds.", pr.oldHz, left);
        Gap(S(6));
        if (Button("Keep it", BTN_PRIMARY)) { ConfirmRefresh(true); ImGui::CloseCurrentPopup(); StartHealthCheck(); }
        ImGui::SameLine();
        if (Button("Go back", BTN_SECONDARY)) { ConfirmRefresh(false); ImGui::CloseCurrentPopup(); }
        g_animating = true;
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

void DrawGlobalModals() {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImVec2 center(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f);
    // While the Optimize dialog is open it shows the refresh question itself (on top of it).
    if (!ImGui::IsPopupOpen("Optimize my PC")) DrawRefreshConfirm();

    // First-run welcome.
    Settings& cfg = Cfg();
    if (!cfg.firstRunDone && !ImGui::IsPopupOpen("Welcome to XXX-TOOLS")) ImGui::OpenPopup("Welcome to XXX-TOOLS");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(S(560), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(28), S(24)));
    if (ImGui::BeginPopupModal("Welcome to XXX-TOOLS", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::PushFont(F.title);
        ImGui::TextUnformatted("Welcome to XXX-TOOLS");
        ImGui::PopFont();
        TextMuted("Three steps to smoother games:");
        Gap(S(4));
        const char* steps[][2] = {
            {"1.  Run the Health Check", "It finds what's slowing your PC down (it starts automatically)."},
            {"2.  Press Optimize my PC", "Applies the fixes. Everything can be undone later."},
            {"3.  Pick apps to close in Game Boost", "XXX-TOOLS closes them by itself when Roblox, Valorant or Fortnite starts."},
        };
        for (auto& s : steps) {
            TextBold("%s", s[0]);
            ImGui::PushFont(F.small);
            TextWrappedColored(col::muted, s[1], S(500));
            ImGui::PopFont();
            Gap(S(2));
        }
        Gap(S(4));
        ImGui::PushFont(F.small);
        TextWrappedColored(col::warn, "Heads-up: auto clickers and macros can get Valorant and Fortnite accounts banned. "
                                      "XXX-TOOLS's safety lock pauses them in those games.", S(500));
        ImGui::PopFont();
        Gap(S(8));
        if (Button("Let's go", BTN_PRIMARY)) {
            cfg.firstRunDone = true;
            MarkSettingsDirty();
            ImGui::CloseCurrentPopup();
            if (!HealthCheckRunning() && !GetHealthReport().ready) StartHealthCheck();
        }
        ImGui::SameLine();
        if (Button("Open the guide", BTN_SECONDARY)) OpenUrl(kGuideUrl);
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();

    // Finished macro recordings started from the hotkey.
    Macro m;
    if (TakeFinishedRecording(m)) {
        MacrosOnRecordingSaved(m.name);
        Toast(Severity::Good, Fmt("Saved recording to \"%s\" (%d steps)", m.name.c_str(), (int)m.steps.size()));
    }
}

// ------------------------------------------------------------------ page
static void HealthCard(const HealthReport& hr, const SysInfo& si) {
    float h = S(196);
    BeginCard("##health", HalfWidth());
    CardTitle("PC Health", nullptr, IC_SHIELD);
    if (HealthCheckRunning() && !hr.ready) {
        Gap(S(20));
        Spinner(S(14), col::accent);
        ImGui::SameLine(0, S(12));
        TextMuted("Checking your PC... (about 10 seconds)");
        Gap(h - S(90));
    } else if (!hr.ready) {
        TextMuted("Find out what's slowing your PC down.");
        Gap(S(10));
        if (Button("Run Health Check", BTN_PRIMARY)) StartHealthCheck();
        Gap(h - S(110));
    } else {
        ImGui::BeginGroup();
        ScoreRing(hr.score, S(62));
        ImGui::EndGroup();
        ImGui::SameLine(0, S(22));
        ImGui::BeginGroup();
        int crit = 0, warn = 0, tips = 0;
        for (auto& it : hr.items) {
            if (it.sev == Severity::Critical) crit++;
            else if (it.sev == Severity::Warning) warn++;
            else if (it.sev == Severity::Tip) tips++;
        }
        const char* verdict = hr.score >= 85 ? "Looking good!" : hr.score >= 60 ? "Some things to fix" : "Your PC needs attention";
        ImGui::PushFont(F.h2);
        ImGui::TextUnformatted(verdict);
        ImGui::PopFont();
        if (crit) TextColored(col::bad, "%d big problem%s", crit, crit == 1 ? "" : "s");
        if (warn) TextColored(col::warn, "%d thing%s to fix", warn, warn == 1 ? "" : "s");
        if (tips) TextColored(col::tip, "%d tip%s", tips, tips == 1 ? "" : "s");
        if (!crit && !warn && !tips) TextColored(col::good, "Nothing to fix");
        Gap(S(4));
        if (Button("Optimize my PC")) OpenOptimizeDialog();
        ImGui::SameLine();
        if (HealthCheckRunning()) { Spinner(S(9), col::accent); }
        else if (Button("Check again", BTN_SECONDARY)) StartHealthCheck();
        ImGui::EndGroup();
    }
    (void)si;
    EndCard(false);
}

static void PcCard(const SysInfo& si) {
    BeginCard("##pc", HalfWidth());
    CardTitle("Your PC", nullptr, IC_PC);
    if (!si.ready) {
        Spinner(S(10), col::accent);
        ImGui::SameLine();
        TextMuted("Reading your hardware...");
    } else {
        auto row = [](const char* k, const std::string& v) {
            ImGui::PushFont(F.small);
            TextColored(col::faint, "%s", k);
            ImGui::PopFont();
            ImGui::SameLine(S(96));
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
            ImGui::TextWrapped("%s", v.c_str());
            ImGui::PopTextWrapPos();
        };
        row("Processor", si.cpuName.empty() ? "Unknown" : si.cpuName);
        std::string gpus;
        for (auto& g : si.gpus) {
            if (!gpus.empty()) gpus += " + ";
            gpus += g.name;
        }
        row("Graphics", gpus.empty() ? "Unknown" : gpus);
        row("Memory", FormatBytes(si.ramTotal) + (si.sticks.empty() ? "" : Fmt(" (%d stick%s)", (int)si.sticks.size(), si.sticks.size() == 1 ? "" : "s")));
        std::string disk;
        for (auto& d : si.disks)
            if (d.system) disk = d.letter + " " + (d.ssd == 1 ? "SSD" : d.ssd == 0 ? "Hard drive (HDD)" : "drive") + ", " + FormatBytes(d.free) + " free";
        row("Windows on", disk.empty() ? "Unknown" : disk);
        row("System", si.osName + (si.laptop ? "  |  Laptop" : "  |  Desktop"));
        Gap(S(2));
        if (LinkText("See all specs")) GoTo(PAGE_SPECS);
    }
    EndCard();
}

static void LiveCard() {
    LiveStats ls = GetLiveStats();
    BeginCard("##live");
    CardTitle("Right now", "Live usage. If something is high while you aren't gaming, it's stealing FPS.", IC_CLOCK);
    if (!ls.valid) {
        Spinner(S(10), col::accent);
        ImGui::SameLine();
        TextMuted("Measuring...");
    } else if (ImGui::BeginTable("##meters", 4, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextRow();
        auto pick = [](float v) { return v >= 90 ? col::bad : v >= 70 ? col::warn : col::accent; };
        ImGui::TableSetColumnIndex(0);
        Meter("CPU", ls.cpu, Fmt("%.0f%%", ls.cpu), pick(ls.cpu), &ls.cpuHist);
        ImGui::TableSetColumnIndex(1);
        Meter("Memory", ls.ram, Fmt("%.0f%%  (%s)", ls.ram, FormatBytes(ls.ramUsed).c_str()), pick(ls.ram), &ls.ramHist);
        ImGui::TableSetColumnIndex(2);
        if (ls.gpu >= 0) Meter("Graphics", ls.gpu, Fmt("%.0f%%", ls.gpu), pick(ls.gpu), &ls.gpuHist);
        else Meter("Graphics", 0, "n/a", col::faint, nullptr);
        ImGui::TableSetColumnIndex(3);
        if (ls.disk >= 0) Meter("Disk", ls.disk, Fmt("%.0f%% busy", ls.disk), pick(ls.disk), &ls.diskHist);
        else Meter("Disk", 0, "n/a", col::faint, nullptr);
        ImGui::EndTable();
    }
    if (ls.valid) {
        Gap(S(6));
        if (ImGui::BeginTable("##top", 3, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            SectionLabel("USING THE MOST CPU");
            float x0 = ImGui::GetCursorPosX();
            for (size_t i = 0; i < ls.topCpu.size() && i < 4; i++) {
                ImGui::TextUnformatted(ls.topCpu[i].exe.c_str());
                ImGui::SameLine();
                ImGui::SetCursorPosX(x0 + S(170));
                TextColored(col::muted, "%.1f%%", ls.topCpu[i].cpu);
            }
            ImGui::TableSetColumnIndex(1);
            SectionLabel("USING THE MOST MEMORY");
            float x1 = ImGui::GetCursorPosX();
            for (size_t i = 0; i < ls.topMem.size() && i < 4; i++) {
                ImGui::TextUnformatted(ls.topMem[i].exe.c_str());
                ImGui::SameLine();
                ImGui::SetCursorPosX(x1 + S(170));
                TextColored(col::muted, "%s", FormatBytes(ls.topMem[i].mem).c_str());
            }
            ImGui::TableSetColumnIndex(2);
            SectionLabel("BUSIEST ON DISK");
            float x2 = ImGui::GetCursorPosX();
            if (ls.topDisk.empty()) TextColored(col::faint, "Nothing busy right now");
            for (size_t i = 0; i < ls.topDisk.size() && i < 4; i++) {
                ImGui::TextUnformatted(ls.topDisk[i].exe.c_str());
                ImGui::SameLine();
                ImGui::SetCursorPosX(x2 + S(170));
                TextColored(col::muted, "%.1f MB/s", ls.topDisk[i].diskMBs);
            }
            ImGui::EndTable();
        }
    }
    EndCard();
}

static void ResultsCard(const HealthReport& hr) {
    if (!hr.ready) return;
    BeginCard("##results");
    CardTitle("Health Check results", "Fix the red and yellow items first: they make the biggest difference.");
    Job& dj = DefenderJob();
    if (dj.Running() || dj.Finished()) { JobStatus(dj, false); Gap(S(6)); }
    Job& tj = TweakJob();
    if (tj.Running()) { JobStatus(tj, false); Gap(S(6)); }
    int good = 0;
    for (size_t i = 0; i < hr.items.size(); i++) {
        const HealthItem& it = hr.items[i];
        if (it.sev == Severity::Good) { good++; if (!g_showGood) continue; }
        ImGui::PushID((int)i);
        float avail = ImGui::GetContentRegionAvail().x;
        float btnW = it.fix != FixAction::None ? ImGui::CalcTextSize(it.fixLabel.c_str()).x + S(46) : 0.f;
        ImVec2 start = ImGui::GetCursorPos();
        StatusIcon(it.sev, S(26));
        ImGui::SameLine(0, S(12));
        ImGui::BeginGroup();
        ImGui::PushFont(F.bold);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + avail - btnW - S(60));
        ImGui::TextWrapped("%s", it.title.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        if (!it.detail.empty()) TextWrappedColored(col::muted, it.detail, avail - btnW - S(60));
        ImGui::EndGroup();
        ImVec2 end = ImGui::GetCursorPos();
        if (it.fix != FixAction::None) {
            ImGui::SetCursorPos(ImVec2(start.x + avail - btnW + S(10), start.y));
            bool primary = it.sev == Severity::Critical || it.sev == Severity::Warning;
            if (SmallButton(it.fixLabel.c_str(), primary ? BTN_PRIMARY : BTN_SECONDARY, !tj.Running())) ApplyHealthFix(it);
            ImGui::SetCursorPos(end);
        }
        Gap(S(2));
        if (i + 1 < hr.items.size()) {
            ImVec2 a = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddLine(ImVec2(a.x + S(38), a.y - S(6)), ImVec2(a.x + avail, a.y - S(6)), col::border);
        }
        ImGui::PopID();
    }
    if (good > 0) {
        if (LinkText(g_showGood ? "Hide the things that are fine" : Fmt("Show %d thing%s that are fine", good, good == 1 ? "" : "s").c_str()))
            g_showGood = !g_showGood;
    }
    std::string when = ClockTime(hr.when);
    ImGui::PushFont(F.small);
    TextColored(col::faint, "Checked at %s", when.c_str());
    ImGui::PopFont();
    EndCard();
}

void PageHome() {
    if (g_recheckWhenIdle && !TweakJob().Running() && !HealthCheckRunning()) {
        g_recheckWhenIdle = false;
        StartHealthCheck();
    }
    HealthReport hr = GetHealthReport();
    SysInfo si = GetSysInfo();
    PageHeader("Let's make your games smooth", "Run the Health Check to see what's slowing your PC down, then fix it with one click.");
    HealthCard(hr, si);
    ImGui::SameLine(0, S(14));
    PcCard(si);
    LiveCard();
    ResultsCard(hr);
}

} // namespace ui
} // namespace sp
