// Windows Tweaks: power, graphics, display refresh rate, look & feel, memory.
#include "pages.h"
#include "widgets.h"
#include "ui.h"
#include "../core/settings.h"
#include "../core/tweaks.h"
#include <algorithm>

namespace sp {
namespace ui {

static double g_lastRefresh = -100;
static std::vector<MonitorInfo> g_monitors;
static double g_lastMon = -100;
static std::vector<PowerPlanInfo> g_plans;
static double g_lastPlans = -100;

static void TweakRow(const TweakInfo& t, bool busy) {
    bool v = t.applied;
    const char* badge = nullptr;
    ImU32 bc = 0;
    if (!t.supported) { badge = "Not available"; bc = col::faint; }
    else if (t.id == TweakId::Hags && t.status.find("Restart") != std::string::npos) { badge = "Restart needed"; bc = col::warn; }
    else if (t.applied) { badge = "On"; bc = col::good; }
    std::string desc = t.desc;
    if (!t.status.empty()) desc += "\n" + t.status;
    if (SettingRow(Fmt("tw%d", (int)t.id).c_str(), t.name.c_str(), desc.c_str(), &v, t.supported && !busy, badge, bc)) {
        ApplyTweakAsync(t.id, v);
    }
}

void PageTweaks() {
    if (NowSeconds() - g_lastRefresh > 6 && !TweakJob().Running()) { RefreshTweaks(); g_lastRefresh = NowSeconds(); }
    if (NowSeconds() - g_lastMon > 3) { g_monitors = QueryMonitors(); g_lastMon = NowSeconds(); }
    std::vector<TweakInfo> tweaks = GetTweaks();
    auto get = [&](TweakId id) {
        for (auto& t : tweaks) if (t.id == id) return t;
        TweakInfo none;
        none.id = id;
        none.supported = false;
        none.name = "Loading...";
        return none;
    };
    Job& tj = TweakJob();
    bool busy = tj.Running();

    PageHeader("Windows Tweaks", "Settings that make Windows faster for games. Every change is saved so you can undo it later.");
    if (Button("Apply all recommended")) OpenOptimizeDialog();
    ImGui::SameLine();
    Job& rp = RestorePointJob();
    if (Button("Create a restore point", BTN_SECONDARY, ImVec2(0, 0), !rp.Running())) CreateRestorePointAsync();
    Tooltip("A Windows safety snapshot. If anything ever goes wrong you can roll back with System Restore.");
    if (rp.Running() || rp.Finished()) JobStatus(rp, false);
    if (busy || tj.Finished()) JobStatus(tj, false);
    Gap(S(6));
    if (tweaks.empty()) {
        Spinner(S(10), col::accent);
        ImGui::SameLine();
        TextMuted("Reading your settings...");
        return;
    }

    BeginCard("##power");
    CardTitle("Power", "Power-saving modes slow your CPU and graphics card down.", IC_BOLT);
    TweakRow(get(TweakId::PowerPlan), busy);
    TweakRow(get(TweakId::UsbSuspend), busy);
    if (NowSeconds() - g_lastPlans > 5) { g_plans = ListPowerPlans(); g_lastPlans = NowSeconds(); }
    if (!g_plans.empty()) {
        SectionLabel("OR PICK A PLAN YOURSELF");
        std::string current;
        for (auto& p : g_plans) if (p.active) current = p.name;
        ImGui::SetNextItemWidth(S(320));
        if (ImGui::BeginCombo("##plan", current.c_str())) {
            for (auto& p : g_plans) {
                if (ImGui::Selectable(p.name.c_str(), p.active)) {
                    std::string msg;
                    ActivatePowerPlan(p.guid, &msg);
                    Toast(Severity::Good, msg);
                    g_lastPlans = -100;
                    RefreshTweaks();
                }
            }
            ImGui::EndCombo();
        }
    }
    EndCard();

    BeginCard("##gfx");
    CardTitle("Graphics", nullptr, IC_GAME);
    TweakRow(get(TweakId::Hags), busy);
    TweakRow(get(TweakId::GameMode), busy);
    TweakRow(get(TweakId::GameDvr), busy);
    TweakRow(get(TweakId::WindowedOpt), busy);
    EndCard();

    BeginCard("##display");
    CardTitle("Display", "Windows often leaves monitors at 60 Hz even when they can do more. New monitors especially!", IC_PC);
    if (g_monitors.empty()) TextMuted("No monitors found.");
    for (size_t i = 0; i < g_monitors.size(); i++) {
        const MonitorInfo& m = g_monitors[i];
        ImGui::PushID((int)i);
        float avail = ImGui::GetContentRegionAvail().x;
        ImVec2 start = ImGui::GetCursorPos();
        ImGui::BeginGroup();
        TextBold("%s%s", m.friendlyName.c_str(), m.primary ? "  (main screen)" : "");
        TextColored(col::muted, "%d x %d at %d Hz   |   highest: %d Hz", m.width, m.height, m.hz, m.maxHz);
        ImGui::EndGroup();
        ImVec2 end = ImGui::GetCursorPos();
        ImGui::SetCursorPos(ImVec2(start.x + avail - S(170), start.y + S(4)));
        if (m.maxHz > m.hz) {
            if (SmallButton(Fmt("Set to %d Hz", m.maxHz).c_str(), BTN_PRIMARY)) {
                std::string msg;
                if (!SetMonitorRefresh(m.gdiName, m.maxHz, &msg)) Toast(Severity::Warning, msg);
                g_lastMon = -100;
            }
        } else {
            Pill("At its highest", col::good);
        }
        ImGui::SetCursorPos(end);
        Gap(S(4));
        ImGui::PopID();
    }
    ImGui::PushFont(F.small);
    TextWrappedColored(col::faint, "Not seeing your monitor's advertised rate (like 144 Hz)? Use a DisplayPort cable or the HDMI cable "
                                   "that came with the monitor, plug it into the graphics card, and update your graphics driver.");
    ImGui::PopFont();
    EndCard();

    BeginCard("##look");
    CardTitle("Look and feel", "These make Windows feel snappier on slower PCs.", IC_TWEAKS);
    TweakRow(get(TweakId::VisualFx), busy);
    TweakRow(get(TweakId::Transparency), busy);
    EndCard();

    BeginCard("##mem");
    CardTitle("Memory and disk", nullptr, IC_FOLDER);
    TextBold("Clear standby memory");
    TextMuted("Frees memory Windows is holding as cache. Can help a PC with little RAM that stutters. It doesn't add FPS on its own.");
    if (SmallButton("Clear now", BTN_SECONDARY)) {
        std::string msg;
        bool ok = ClearStandbyMemory(&msg);
        Toast(ok ? Severity::Good : Severity::Warning, msg);
    }
    Gap(S(8));
    TweakRow(get(TweakId::SysMain), busy);
    TweakRow(get(TweakId::SearchIndex), busy);
    EndCard();

    BeginCard("##mousenet");
    CardTitle("Mouse and network", nullptr, IC_MOUSE);
    TweakRow(get(TweakId::DeliveryOpt), busy);
    TweakRow(get(TweakId::MouseAccel), busy);
    EndCard();
}

} // namespace ui
} // namespace sp
