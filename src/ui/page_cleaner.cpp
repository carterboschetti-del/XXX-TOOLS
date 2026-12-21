// Cleaner and Startup Apps pages.
#include "pages.h"
#include "widgets.h"
#include "ui.h"
#include "../core/settings.h"
#include "../core/cleaner.h"
#include <algorithm>

namespace sp {
namespace ui {

static bool g_confirmClean = false;
static bool g_autoScanned = false;

void PageCleaner() {
    if (!g_autoScanned) { g_autoScanned = true; StartCleanScan(); }
    std::vector<CleanCategory> cats = GetCleanCategories();
    CleanState st = GetCleanState();
    SysInfo si = GetSysInfo();
    bool busy = st.scanning || st.cleaning;

    uint64_t selectedBytes = 0, totalBytes = 0;
    bool permanent = false, caution = false;
    for (auto& c : cats) {
        if (!c.available) continue;
        totalBytes += c.bytes;
        if (c.checked) {
            selectedBytes += c.bytes;
            if (c.id == "recycle") permanent = true;
            if (c.caution) caution = true;
        }
    }
    PageHeader("Cleaner", "Delete temp files, caches and leftovers to free up space. Files that an open app is using can't be "
                          "deleted, so they're skipped. After a clean, the page measures again, so the numbers show what's really left.");

    // ---- drives
    if (si.ready && !si.disks.empty()) {
        BeginCard("##drives");
        CardTitle("Your drives", nullptr, IC_FOLDER);
        for (auto& d : si.disks) {
            float used = d.total ? 1.f - (float)d.free / (float)d.total : 0;
            TextBold("%s %s", d.letter.c_str(), d.label.empty() ? "" : ("(" + d.label + ")").c_str());
            ImGui::SameLine();
            TextColored(col::muted, "%s free of %s%s", FormatBytes(d.free).c_str(), FormatBytes(d.total).c_str(),
                        d.ssd == 1 ? "  |  SSD" : d.ssd == 0 ? "  |  Hard drive" : "");
            Progress(used, ImGui::GetContentRegionAvail().x, S(8), used > 0.9f ? col::bad : used > 0.8f ? col::warn : col::accent);
            Gap(S(4));
        }
        EndCard();
    }

    // ---- categories
    BeginCard("##clean");
    CardTitle("What to clean", nullptr, IC_CLEAN);
    if (st.scanning) {
        Spinner(S(10), col::accent);
        ImGui::SameLine();
        TextMuted("Measuring %s...", st.current.c_str());
    } else if (st.scannedOnce) {
        ImGui::PushFont(F.h2);
        if (selectedBytes >= (1ull << 20)) TextColored(col::good, "%s can be freed", FormatBytes(selectedBytes).c_str());
        else TextColored(col::good, "All clean: nothing left to delete in what you ticked");
        ImGui::PopFont();
    }
    Gap(S(4));
    for (size_t i = 0; i < cats.size(); i++) {
        CleanCategory& c = cats[i];
        ImGui::PushID((int)i);
        float avail = ImGui::GetContentRegionAvail().x;
        ImVec2 start = ImGui::GetCursorPos();
        bool v = c.checked;
        if (!c.available || busy) ImGui::BeginDisabled();
        if (ImGui::Checkbox("##c", &v)) SetCleanChecked(c.id, v);
        if (!c.available || busy) ImGui::EndDisabled();
        ImGui::SameLine(0, S(10));
        ImGui::BeginGroup();
        ImGui::PushFont(F.bold);
        ImGui::TextUnformatted(c.name.c_str());
        ImGui::PopFont();
        if (c.caution) { ImGui::SameLine(); Pill(c.id == "recycle" ? "Permanent" : "Read first", col::warn); }
        if (!c.available) { ImGui::SameLine(); Pill("Nothing here", col::faint); }
        TextWrappedColored(col::muted, c.desc, avail - S(170));
        if (!c.note.empty() && c.checked) TextWrappedColored(col::warn, c.note, avail - S(170));
        ImGui::EndGroup();
        ImVec2 end = ImGui::GetCursorPos();
        if (c.scanned && c.available) {
            std::string sz = FormatBytes(c.bytes);
            ImGui::PushFont(F.bold);
            float tw = ImGui::CalcTextSize(sz.c_str()).x;
            ImGui::SetCursorPos(ImVec2(start.x + avail - tw, start.y));
            TextColored(c.bytes > (500ull << 20) ? col::warn : col::text, "%s", sz.c_str());
            ImGui::PopFont();
            ImGui::SetCursorPos(end);
        }
        Gap(S(4));
        ImGui::PopID();
    }
    Gap(S(4));
    // ---- options
    Settings& cfg = Cfg();
    if (busy) ImGui::BeginDisabled();
    if (ImGui::Checkbox("Also delete temp files from the last 24 hours", &cfg.cleanRecent)) { MarkSettingsDirty(); StartCleanScan(); }
    ImGui::PushFont(F.small);
    TextWrappedColored(col::faint, "Off at first, because an installer or update that's still running may need them. Turn it on "
                                   "to delete every temp file that isn't in use.", ImGui::GetContentRegionAvail().x);
    ImGui::PopFont();
    if (ImGui::Checkbox("Clean temp files automatically when XXX-TOOLS starts with Windows", &cfg.cleanAtStartup)) MarkSettingsDirty();
    ImGui::PushFont(F.small);
    TextWrappedColored(col::faint, "Right after a restart almost nothing is in use, so this is when the most gets deleted. "
                                   "It runs quietly 90 seconds after XXX-TOOLS starts.", ImGui::GetContentRegionAvail().x);
    ImGui::PopFont();
    if (busy) ImGui::EndDisabled();
    Gap(S(8));
    bool somethingToClean = !st.scannedOnce || selectedBytes > 0;
    if (Button("Scan", BTN_SECONDARY, ImVec2(0, 0), !busy)) StartCleanScan();
    ImGui::SameLine();
    if (Button(selectedBytes ? Fmt("Clean %s", FormatBytes(selectedBytes).c_str()).c_str() : "Clean selected", BTN_PRIMARY,
               ImVec2(0, 0), !busy && somethingToClean)) {
        if (permanent || caution) g_confirmClean = true;
        else StartClean();
    }
    if (st.cleaning) {
        Gap(S(4));
        Spinner(S(10), col::accent);
        ImGui::SameLine();
        TextMuted("Cleaning %s...", st.current.c_str());
        Progress(st.progress, ImGui::GetContentRegionAvail().x, S(6), col::accent);
    } else if (st.cleanedOnce) {
        Gap(S(4));
        StatusIcon(Severity::Good, S(22));
        ImGui::SameLine(0, S(8));
        TextBold("Freed %s (%llu files deleted)", FormatBytes(st.freed).c_str(), (unsigned long long)st.deletedFiles);
        if (st.skippedFiles) {
            std::string why = cfg.cleanRecent ? "an open app is using them" : "an open app is using them or they're from the last 24 hours";
            TextWrappedColored(col::muted, Fmt("%llu files%s were kept because %s. Windows doesn't allow deleting files that are in use. "
                                               "Restart your PC (or close your apps), then clean again to get most of them.",
                                               (unsigned long long)st.skippedFiles,
                                               st.skippedBytes ? (" (" + FormatBytes(st.skippedBytes) + ")").c_str() : "", why.c_str()),
                               ImGui::GetContentRegionAvail().x);
        }
        for (auto& l : st.log) {
            ImGui::PushFont(F.small);
            TextWrappedColored(col::muted, "\xE2\x80\xA2 " + l);
            ImGui::PopFont();
        }
    }
    (void)totalBytes;
    EndCard();

    if (g_confirmClean) { ImGui::OpenPopup("Clean these files?"); g_confirmClean = false; }
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(S(460), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(24), S(20)));
    if (ImGui::BeginPopupModal("Clean these files?", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize)) {
        if (permanent) TextWrappedColored(col::warn, "The Recycle Bin will be emptied. Files in it can't be brought back afterwards.", S(410));
        if (caution) TextWrappedColored(col::muted, "Shader caches are rebuilt by your games, so the next launch of each game may stutter for a bit.", S(410));
        Gap(S(6));
        if (Button("Yes, clean them", BTN_DANGER)) { StartClean(); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (Button("Cancel", BTN_SECONDARY)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();

    // ---- more space
    BeginCard("##more");
    CardTitle("Free up even more space", nullptr, IC_FOLDER);
    TextBold("Windows Disk Cleanup");
    TextMuted("Removes old Windows versions (Windows.old, often 10+ GB after a big update) and update leftovers. "
              "Click \"Clean up system files\" in the window that opens.");
    if (SmallButton("Open Disk Cleanup")) OpenDiskCleanup();
    Gap(S(8));
    TextBold("Deep clean Windows components");
    TextMuted("Asks Windows to remove superseded system files (DISM). Safe, but takes 5-15 minutes.");
    Job& dj = DeepCleanJob();
    if (SmallButton("Start deep clean", BTN_SECONDARY, !dj.Running())) StartDeepClean();
    if (dj.Running() || dj.Finished()) JobStatus(dj, false);
    Gap(S(8));
    TextBold("Storage Sense");
    TextMuted("Windows can clean temp files automatically every week.");
    if (SmallButton("Open Storage settings")) OpenUrl("ms-settings:storagesense");
    EndCard();
}

// ================================================================== Startup Apps
static bool g_startupLoaded = false;

void PageStartup() {
    if (!g_startupLoaded) { g_startupLoaded = true; RefreshStartup(); }
    std::vector<StartupItem> items = GetStartupItems();
    int enabled = 0, suggested = 0;
    for (auto& it : items) {
        if (it.enabled) enabled++;
        if (it.enabled && it.advice == StartupAdvice::SafeToDisable && it.canToggle) suggested++;
    }
    PageHeader("Startup Apps", "Choose which apps open by themselves when Windows starts. Fewer startup apps = faster boot "
                               "and more free memory for games. Turning an app off doesn't uninstall it.");
    BeginCard("##sum");
    ImGui::PushFont(F.h2);
    ImGui::Text("%d of %d apps start with Windows", enabled, (int)items.size());
    ImGui::PopFont();
    if (Button(Fmt("Turn off %d suggested", suggested).c_str(), BTN_PRIMARY, ImVec2(0, 0), suggested > 0)) {
        int n = 0;
        for (auto& it : items)
            if (it.enabled && it.advice == StartupAdvice::SafeToDisable && it.canToggle) {
                std::string msg;
                if (SetStartupEnabled(it.id, false, &msg)) n++;
            }
        Toast(Severity::Good, Fmt("Turned off %d startup app%s", n, n == 1 ? "" : "s"));
    }
    ImGui::SameLine();
    if (Button("Refresh", BTN_SECONDARY)) RefreshStartup();
    ImGui::SameLine();
    if (Button("Open Task Manager", BTN_GHOST)) OpenPath("taskmgr.exe");
    EndCard();

    BeginCard("##list");
    if (StartupLoading() && items.empty()) {
        Spinner(S(10), col::accent);
        ImGui::SameLine();
        TextMuted("Finding startup apps...");
    }
    if (!StartupLoading() && items.empty()) TextMuted("No startup apps found.");
    for (size_t i = 0; i < items.size(); i++) {
        StartupItem& it = items[i];
        ImGui::PushID((int)i);
        float avail = ImGui::GetContentRegionAvail().x;
        ImVec2 start = ImGui::GetCursorPos();
        bool v = it.enabled;
        if (Toggle("##on", &v, it.canToggle)) {
            std::string msg;
            bool ok = SetStartupEnabled(it.id, v, &msg);
            Toast(ok ? Severity::Good : Severity::Warning, it.name + ": " + msg);
        }
        ImGui::SameLine(0, S(14));
        ImGui::BeginGroup();
        ImGui::PushFont(F.bold);
        if (!it.enabled) ImGui::PushStyleColor(ImGuiCol_Text, col::muted);
        ImGui::TextUnformatted(it.name.c_str());
        if (!it.enabled) ImGui::PopStyleColor();
        ImGui::PopFont();
        ImGui::PushFont(F.small);
        std::string sub = it.publisher.empty() ? it.location : it.publisher + "  |  " + it.location;
        TextWrappedColored(col::faint, sub, avail - S(300));
        if (!it.adviceText.empty()) TextWrappedColored(col::muted, it.adviceText, avail - S(300));
        if (!it.canToggle) TextWrappedColored(col::faint, "Controlled by your organization or the app itself.", avail - S(300));
        ImGui::PopFont();
        ImGui::EndGroup();
        ImVec2 end = ImGui::GetCursorPos();
        const char* label = it.advice == StartupAdvice::SafeToDisable ? "Safe to turn off"
                            : it.advice == StartupAdvice::Keep ? "Keep on" : "Your choice";
        ImU32 c = it.advice == StartupAdvice::SafeToDisable ? col::good : it.advice == StartupAdvice::Keep ? col::tip : col::faint;
        ImGui::PushFont(F.small);
        float pw = ImGui::CalcTextSize(label).x + S(16);
        ImGui::PopFont();
        ImGui::SetCursorPos(ImVec2(start.x + avail - pw, start.y + S(2)));
        Pill(label, c);
        ImGui::SetCursorPos(end);
        Gap(S(4));
        if (i + 1 < items.size()) {
            ImVec2 a = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddLine(ImVec2(a.x, a.y - S(5)), ImVec2(a.x + avail, a.y - S(5)), col::border);
        }
        ImGui::PopID();
    }
    EndCard();
}

} // namespace ui
} // namespace sp
