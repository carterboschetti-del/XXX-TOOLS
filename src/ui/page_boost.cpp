// Game Boost: Auto Boost switches, apps to close, per-game FPS caps and GPU choice.
#include "pages.h"
#include "widgets.h"
#include "ui.h"
#include "../core/settings.h"
#include "../core/games.h"
#include "../core/tweaks.h"
#include <algorithm>

namespace sp {
namespace ui {

static double g_lastAppRefresh = -100;
static double g_lastGameRefresh = -100;
static int g_capEdit[3] = {-1, -1, -1};

static void AutoBoostCard(Settings& cfg) {
    BoostStatus bs = GetBoostStatus();
    BeginCard("##autoboost");
    CardTitle("Auto Boost", "When a game starts, XXX-TOOLS switches your PC into gaming mode. When you stop playing, apps and Wi-Fi go back to "
                            "normal; the power plan stays on.", IC_BOOST);

    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    float h = S(58);
    ImU32 c = bs.active ? col::accentHi : cfg.autoBoost ? col::tip : col::faint;
    ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + w, p.y + h), WithAlpha(c, 0.10f), S(10));
    ImGui::SetCursorScreenPos(ImVec2(p.x + S(14), p.y + S(9)));
    ImGui::BeginGroup();
    Dot(c, S(5));
    ImGui::SameLine(0, S(10));
    ImGui::BeginGroup();
    ImGui::PushFont(F.bold);
    if (bs.active) ImGui::Text("Boosting %s", bs.game.c_str());
    else ImGui::TextUnformatted(cfg.autoBoost ? "Waiting for a game to start" : "Auto Boost is off");
    ImGui::PopFont();
    ImGui::PushFont(F.small);
    if (bs.active) TextColored(col::muted, "Since %s%s", ClockTime(bs.since).c_str(), bs.manual ? " (started by hand)" : "");
    else {
        std::string names = Join(WatchedGameNames(), ", ");
        TextColored(col::muted, "Watching for: %s", names.c_str());
    }
    ImGui::PopFont();
    ImGui::EndGroup();
    ImGui::EndGroup();
    ImGui::SetCursorScreenPos(ImVec2(p.x + w - S(150), p.y + (h - ImGui::GetFrameHeight() - S(4)) * 0.5f));
    if (bs.active) { if (Button("Stop boost", BTN_SECONDARY, ImVec2(S(136), 0))) StopBoostAsync(); }
    else if (Button("Boost now", BTN_PRIMARY, ImVec2(S(136), 0))) BoostNowAsync();
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + S(12)));

    if (bs.active && !bs.actions.empty()) {
        SectionLabel("WHAT BOOST DID");
        for (auto& a : bs.actions) {
            ImGui::PushFont(F.small);
            TextWrappedColored(col::muted, "\xE2\x80\xA2 " + a);
            ImGui::PopFont();
        }
        Gap(S(6));
    }

    bool changed = false;
    changed |= SettingRow("ab", "Boost automatically when a game starts", "Works while XXX-TOOLS is open or in the system tray.", &cfg.autoBoost);
    changed |= SettingRow("close", "Close the apps I picked", "Closes the apps you tick in the list below.", &cfg.boostCloseApps);
    changed |= SettingRow("force", "Force close apps that won't close",
                          "Some apps hide in the system tray instead of closing. This closes them anyway - unsaved work in them is lost.",
                          &cfg.boostForceClose);
    changed |= SettingRow("power", "Switch to the best performance power plan", "Stays on after you stop playing and after a restart. "
                                                                                     "Undo all changes puts your old plan back.", &cfg.boostPower);
    changed |= SettingRow("wifi", "Wi-Fi Gaming Mode while playing", "Stops background Wi-Fi scans that cause ping spikes. More on the Network page.", &cfg.boostWifi);
    changed |= SettingRow("standby", "Clear standby memory when a game starts",
                          "Can help with stutter when RAM is nearly full. Usually not needed with 16 GB or more.", &cfg.boostStandby);
    changed |= SettingRow("reopen", "Re-open closed apps when I stop playing", nullptr, &cfg.boostReopen);
    changed |= SettingRow("notify", "Show a notification when Boost turns on", "Windows hides it during full-screen games.", &cfg.boostNotify);
    if (changed) MarkSettingsDirty();
    EndCard();
}

static void AppsCard(Settings& cfg) {
    if (NowSeconds() - g_lastAppRefresh > 8) { RefreshApps(); g_lastAppRefresh = NowSeconds(); }
    std::vector<AppEntry> apps = GetApps();
    BeginCard("##apps");
    CardTitle("Apps to close while gaming", "Tick the apps you don't need while you play. Windows itself, your antivirus, "
                                            "mouse/keyboard software and game anti-cheat are never shown here.", IC_CLOSE);
    if (SmallButton("Refresh")) { RefreshApps(); g_lastAppRefresh = NowSeconds(); }
    ImGui::SameLine();
    if (SmallButton("Tick suggested apps")) SelectSuggestedApps();
    Tooltip("Ticks browsers, music apps, launchers and other apps that are usually safe to close while gaming.");
    ImGui::SameLine();
    Job& cj = CloseAppsJob();
    if (SmallButton("Close ticked apps now", BTN_PRIMARY, !cj.Running() && !cfg.closeList.empty())) CloseSelectedAppsAsync();
    if (cj.Running() || cj.Finished()) { Gap(S(2)); JobStatus(cj, true); }
    Gap(S(4));
    if (apps.empty()) {
        TextMuted("Looking at running apps...");
    } else if (ImGui::BeginTable("##applist", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Close", ImGuiTableColumnFlags_WidthFixed, S(56));
        ImGui::TableSetupColumn("App", ImGuiTableColumnFlags_WidthStretch, 3.f);
        ImGui::TableSetupColumn("Memory", ImGuiTableColumnFlags_WidthFixed, S(90));
        ImGui::TableSetupColumn("Notes", ImGuiTableColumnFlags_WidthStretch, 2.f);
        ImGui::PushFont(F.small);
        ImGui::TableHeadersRow();
        ImGui::PopFont();
        for (size_t i = 0; i < apps.size(); i++) {
            AppEntry& a = apps[i];
            ImGui::PushID((int)i);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            bool sel = a.selected;
            if (ImGui::Checkbox("##sel", &sel)) SetAppSelected(a.exe, sel);
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(a.friendly.c_str());
            ImGui::SameLine();
            ImGui::PushFont(F.small);
            TextColored(col::faint, "%s%s", a.exe.c_str(), a.count > 1 ? Fmt("  x%d", a.count).c_str() : "");
            ImGui::PopFont();
            ImGui::TableSetColumnIndex(2);
            if (a.running) TextColored(a.heavy ? col::warn : col::muted, "%s", FormatBytes(a.mem).c_str());
            else TextColored(col::faint, "-");
            ImGui::TableSetColumnIndex(3);
            if (!a.running) Pill("Not running", col::faint);
            else {
                if (a.suggested) { Pill("Usually safe to close", col::good); ImGui::SameLine(0, S(6)); }
                if (a.heavy) Pill("Uses a lot of memory", col::warn);
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    EndCard();
}

static void CapControl(int idx, GameInfo& g, int& cfgCap, bool allowUnlimited, const std::vector<int>& presets) {
    ImGui::PushID(idx);
    if (g_capEdit[idx] < 0) g_capEdit[idx] = cfgCap;
    int& v = g_capEdit[idx];
    for (int pr : presets) {
        bool selected = v == pr;
        std::string label = pr == 0 ? std::string("Unlimited") : std::to_string(pr);
        if (SmallButton(label.c_str(), selected ? BTN_PRIMARY : BTN_SECONDARY)) v = pr;
        ImGui::SameLine(0, S(6));
    }
    StepperInt("##custom", &v, allowUnlimited ? 0 : 30, allowUnlimited ? 360 : 240, 1, S(120));
    Tooltip(allowUnlimited ? "Type any number. 0 means unlimited." : "Type any number from 30 to 240 (Roblox's own limit).");
    ImGui::SameLine();
    bool can = !g.running;
    if (SmallButton("Apply", BTN_PRIMARY, can)) {
        std::string msg;
        bool ok = SetGameFpsCap(g.kind, v, &msg);
        if (ok) { cfgCap = v; MarkSettingsDirty(); }
        Toast(ok ? Severity::Good : Severity::Warning, msg);
    }
    if (!can) { ImGui::SameLine(); TextColored(col::warn, "Close %s first", g.name.c_str()); }
    ImGui::PopID();
}

static void GamesCard(Settings& cfg) {
    if (NowSeconds() - g_lastGameRefresh > 10) { RefreshGames(); g_lastGameRefresh = NowSeconds(); }
    std::vector<GameInfo> games = GetGames();
    bool multi = MultiGpuSystem();
    BeginCard("##games");
    CardTitle("Your games", "Set an FPS cap and make sure each game uses your fastest graphics card.", IC_GAME);
    TextMuted("Tip: cap FPS a little below what your PC can hold steady (or at your monitor's refresh rate). A steady 75 feels smoother than FPS jumping between 60 and 140.");
    Gap(S(4));
    if (games.empty()) TextMuted("Looking for your games...");
    for (size_t i = 0; i < games.size(); i++) {
        GameInfo& g = games[i];
        ImGui::PushID((int)i);
        ImGui::Separator();
        Gap(S(4));
        ImGui::PushFont(F.h2);
        ImGui::TextUnformatted(g.name.c_str());
        ImGui::PopFont();
        ImGui::SameLine(0, S(10));
        if (!g.installed) Pill("Not found", col::faint);
        else if (g.running) Pill("Running now", col::accentHi);
        else Pill("Installed", col::accent);
        if (g.installed && g.fpsCap >= 0) {
            ImGui::SameLine(0, S(8));
            Pill(g.fpsCap == 0 ? "Current cap: unlimited" : Fmt("Current cap: %d FPS", g.fpsCap).c_str(), col::muted);
        }
        if (!g.installed) {
            TextMuted("XXX-TOOLS couldn't find %s on this PC. If it's installed somewhere unusual, open the game once and click Refresh.", g.name.c_str());
            ImGui::PopID();
            continue;
        }
        if (g.kind == GameKind::Roblox) {
            SectionLabel("FPS CAP (Roblox's own Maximum Frame Rate setting)");
            CapControl(0, g, cfg.robloxCap, false, {60, 75, 120, 144, 165, 240});
        } else if (g.kind == GameKind::Fortnite) {
            SectionLabel("FPS CAP");
            CapControl(2, g, cfg.fortniteCap, true, {60, 75, 120, 144, 165, 240, 0});
            if (g.configReadOnly) {
                TextColored(col::warn, "Fortnite's settings file is read-only, which stops Performance Mode from saving.");
                ImGui::SameLine();
                if (SmallButton("Fix it", BTN_PRIMARY)) {
                    std::string msg;
                    bool ok = FixFortniteReadOnly(&msg);
                    Toast(ok ? Severity::Good : Severity::Warning, msg);
                }
            }
            ImGui::PushFont(F.small);
            TextWrappedColored(col::tip, "Biggest FPS boost on a slow PC: in Fortnite open Settings > Video > Rendering Mode > "
                                         "\"Performance - Lower Graphical Fidelity\", then restart Fortnite.");
            ImGui::PopFont();
        } else if (g.kind == GameKind::Valorant) {
            SectionLabel("FPS CAP");
            TextWrappedColored(col::muted, "Valorant stores this in your Riot account, so set it in the game: Settings > Video > "
                                           "General > \"Limit FPS Always\" = On, then \"Max FPS Always\" = your number.");
        }
        if (!g.note.empty() && g.kind != GameKind::Valorant) {
            ImGui::PushFont(F.small);
            TextWrappedColored(col::faint, g.note);
            ImGui::PopFont();
        }
        if (multi && !g.exePaths.empty()) {
            bool v = g.gpuHighPerf;
            if (SettingRow("gpu", "Use my fastest graphics card", "Tells Windows to run this game on your dedicated GPU. Takes effect next launch.", &v)) {
                std::string msg;
                SetGameGpuHigh(g.kind, v, &msg);
                Toast(Severity::Good, msg);
            }
        }
        Gap(S(4));
        ImGui::PopID();
    }
    Gap(S(4));
    if (SmallButton("Refresh games")) { RefreshGames(); g_lastGameRefresh = NowSeconds(); }
    EndCard();
}

static void TipsCard() {
    BeginCard("##tips");
    CardTitle("Best in-game settings for low-end PCs", "These matter more than any Windows tweak.", IC_INFO);
    if (ImGui::CollapsingHeader("Roblox")) {
        TextMuted("Settings (Esc > Settings): Graphics Mode = Manual, then lower the Graphics Quality bars to 1-3. "
                  "Set Maximum Frame Rate to your monitor's refresh rate. Close other browser tabs and apps.");
    }
    if (ImGui::CollapsingHeader("Fortnite")) {
        TextMuted("Rendering Mode = Performance (huge boost on older PCs). Quality Presets = Low, View Distance = Medium, "
                  "3D Resolution 75-100%%. Turn off Motion Blur and Ray Tracing. NVIDIA cards: Reflex = On + Boost.");
    }
    if (ImGui::CollapsingHeader("Valorant")) {
        TextMuted("Video > Graphics Quality: Material, Texture and Detail = Low, UI Quality = Low, Vignette/Bloom/Distortion/"
                  "Cast Shadows = Off, Anti-Aliasing = None or MSAA 2x, Anisotropic Filtering = 1x. NVIDIA cards: Reflex = On + Boost.");
    }
    EndCard();
}

void PageBoost() {
    Settings& cfg = Cfg();
    PageHeader("Game Boost", "Close background apps and switch your PC into gaming mode automatically when Roblox, Valorant or Fortnite starts.");
    AutoBoostCard(cfg);
    AppsCard(cfg);
    GamesCard(cfg);
    TipsCard();
}

} // namespace ui
} // namespace sp
