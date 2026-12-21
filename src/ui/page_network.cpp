// Network: connection details, ping test, Wi-Fi Gaming Mode, adapter tweaks.
#include "pages.h"
#include "widgets.h"
#include "ui.h"
#include "../core/settings.h"
#include "../core/network.h"
#include <algorithm>
#include <cmath>

namespace sp {
namespace ui {

static double g_lastNet = -100;
static int g_netTab = 0;   // 0 = Lower ping (Ping Booster), 1 = Connection

void SetNetworkTab(int tab) { g_netTab = tab; }

static void PingChart(const PingTestState& p, float height) {
    float w = ImGui::GetContentRegionAvail().x;
    ImVec2 o = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float leftPad = S(44);
    ImVec2 a(o.x + leftPad, o.y), b(o.x + w, o.y + height);
    dl->AddRectFilled(o, ImVec2(o.x + w, o.y + height), col::frame, S(8));
    float maxV = 50;
    for (const PingSeries* s : {&p.router, &p.internet})
        for (float v : s->samples) maxV = std::max(maxV, v);
    maxV = std::ceil(maxV / 25.f) * 25.f;
    ImGui::PushFont(F.small);
    for (int i = 0; i <= 4; i++) {
        float v = maxV * i / 4.f;
        float y = b.y - S(8) - (b.y - a.y - S(16)) * (v / maxV);
        dl->AddLine(ImVec2(a.x, y), ImVec2(b.x - S(8), y), col::grid);
        char buf[16];
        snprintf(buf, sizeof(buf), "%.0f ms", v);
        dl->AddText(ImVec2(o.x + S(6), y - S(8)), col::faint, buf);
    }
    ImGui::PopFont();
    int total = std::max(8, p.seconds * 4);
    auto drawSeries = [&](const PingSeries& s, ImU32 c) {
        std::vector<ImVec2> pts;
        float plotW = (b.x - S(8)) - a.x;
        for (size_t i = 0; i < s.samples.size(); i++) {
            float x = a.x + plotW * (float)i / (float)(total - 1);
            float v = s.samples[i];
            if (v < 0) {
                if (pts.size() > 1) dl->AddPolyline(pts.data(), (int)pts.size(), c, 0, S(1.8f));
                pts.clear();
                dl->AddLine(ImVec2(x, a.y + S(6)), ImVec2(x, b.y - S(6)), WithAlpha(col::bad, 0.6f), S(1.5f));
                continue;
            }
            float y = b.y - S(8) - (b.y - a.y - S(16)) * std::min(1.f, v / maxV);
            pts.push_back(ImVec2(x, y));
        }
        if (pts.size() > 1) dl->AddPolyline(pts.data(), (int)pts.size(), c, 0, S(1.8f));
    };
    drawSeries(p.internet, col::accent);
    drawSeries(p.router, col::good);
    ImGui::Dummy(ImVec2(w, height));
    Dot(col::good, S(4));
    ImGui::SameLine(0, S(6));
    TextColored(col::muted, "Your router");
    ImGui::SameLine(0, S(18));
    Dot(col::accent, S(4));
    ImGui::SameLine(0, S(6));
    TextColored(col::muted, "The internet");
    ImGui::SameLine(0, S(18));
    Dot(col::bad, S(4));
    ImGui::SameLine(0, S(6));
    TextColored(col::muted, "Lost packet");
}

static void StatsRow(const PingSeries& s) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextUnformatted(s.label.c_str());
    ImGui::PushFont(F.small);
    ImGui::SameLine();
    TextColored(col::faint, "%s", s.target.c_str());
    ImGui::PopFont();
    if (s.sent == 0) {
        ImGui::TableSetColumnIndex(1);
        TextColored(col::faint, "not tested");
        return;
    }
    bool allLost = s.lost == s.sent;
    auto cell = [&](int c, ImU32 color, const std::string& t) { ImGui::TableSetColumnIndex(c); TextColored(color, "%s", t.c_str()); };
    cell(1, col::text, allLost ? "-" : Fmt("%.0f ms", s.avg));
    cell(2, col::muted, allLost ? "-" : Fmt("%.0f / %.0f ms", s.min, s.max));
    cell(3, s.jitter > 10 ? col::warn : col::muted, allLost ? "-" : Fmt("%.1f ms", s.jitter));
    float loss = 100.f * s.lost / std::max(1, s.sent);
    cell(4, loss > 1 ? col::bad : col::muted, Fmt("%.0f%%", loss));
    cell(5, s.spikes > 1 ? col::warn : col::muted, std::to_string(s.spikes));
}

void PageNetwork() {
    Settings& cfg = Cfg();
    if (NowSeconds() - g_lastNet > 10) { RefreshNetInfo(); g_lastNet = NowSeconds(); }
    NetInfo ni = GetNetInfo();
    PageHeader("Network", "Lower your ping, see where lag comes from, and stop Wi-Fi from causing spikes.");
    static const char* kNetTabs[] = {"Lower ping", "Connection"};
    Segmented("nettab", &g_netTab, kNetTabs, 2, S(320));
    Gap(S(12));
    if (g_netTab == 0) {
        NetworkPingBoostTab();
        return;
    }

    // ---- connection
    BeginCard("##conn");
    CardTitle("Your connection", nullptr, IC_WIFI);
    if (!ni.ready) {
        Spinner(S(10), col::accent);
        ImGui::SameLine();
        TextMuted("Reading your network...");
    } else if (!ni.connected) {
        TextColored(col::warn, "You don't seem to be connected to a network.");
    } else {
        if (ImGui::BeginTable("##ci", 4, ImGuiTableFlags_SizingStretchSame)) {
            auto kv = [](const char* k, const std::string& v) {
                ImGui::TableNextColumn();
                SectionLabel(k);
                ImGui::TextUnformatted(v.empty() ? "-" : v.c_str());
            };
            kv("TYPE", ni.wifi ? "Wi-Fi" : "Ethernet (cable)");
            kv("ADAPTER", ni.description);
            kv("LINK SPEED", Fmt("%llu Mbps", (unsigned long long)ni.linkMbps));
            kv("ROUTER", ni.gateway);
            if (ni.wifi) {
                kv("NETWORK", ni.ssid);
                kv("SIGNAL", ni.signal >= 0 ? Fmt("%d%%%s", ni.signal, ni.rssi ? Fmt(" (%d dBm)", ni.rssi).c_str() : "") : "");
                kv("BAND", ni.band + (ni.channel ? Fmt(", channel %d", ni.channel) : ""));
                kv("WI-FI TYPE", ni.wifiGen);
            }
            ImGui::EndTable();
        }
        if (ni.wifi) {
            Gap(S(2));
            if (ni.signal >= 0 && ni.signal < 55) TextColored(col::warn, "Weak signal: move closer to the router or use a cable.");
            else if (ni.band == "2.4 GHz") TextColored(col::tip, "You're on 2.4 GHz. If your router has a 5 GHz network, it's usually faster.");
        }
    }
    EndCard();

    // ---- ping test
    PingTestState pt = GetPingTest();
    BeginCard("##ping");
    CardTitle("Ping test", "Pings your router and the internet at the same time. If even the router is slow or spiky, "
                           "the problem is inside your home (usually Wi-Fi).", IC_CLOCK);
    if (pt.running) {
        if (Button("Stop test", BTN_SECONDARY)) StopPingTest();
        ImGui::SameLine();
        Spinner(S(10), col::accent);
        ImGui::SameLine();
        TextMuted("Testing... %d of %d seconds", (int)(pt.progress * pt.seconds), pt.seconds);
    } else {
        if (Button("Quick test (15 s)")) StartPingTest(15);
        ImGui::SameLine();
        if (Button("Full test (60 s)", BTN_SECONDARY)) StartPingTest(60);
        Tooltip("Wi-Fi scan spikes happen about once a minute, so the full test catches them.");
    }
    if (pt.running || pt.done) {
        Gap(S(6));
        PingChart(pt, S(170));
        Gap(S(6));
        if (ImGui::BeginTable("##pstats", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Target", ImGuiTableColumnFlags_WidthStretch, 3.f);
            ImGui::TableSetupColumn("Average", ImGuiTableColumnFlags_WidthStretch, 1.f);
            ImGui::TableSetupColumn("Best / worst", ImGuiTableColumnFlags_WidthStretch, 1.6f);
            ImGui::TableSetupColumn("Jitter", ImGuiTableColumnFlags_WidthStretch, 1.f);
            ImGui::TableSetupColumn("Lost", ImGuiTableColumnFlags_WidthStretch, 0.8f);
            ImGui::TableSetupColumn("Spikes", ImGuiTableColumnFlags_WidthStretch, 0.8f);
            ImGui::PushFont(F.small);
            ImGui::TableHeadersRow();
            ImGui::PopFont();
            StatsRow(pt.router);
            StatsRow(pt.internet);
            ImGui::EndTable();
        }
        ImGui::PushFont(F.small);
        TextWrappedColored(col::faint, "Jitter = how much ping jumps around (low is good). Spikes = sudden jumps that feel like lag.");
        ImGui::PopFont();
    }
    if (pt.done && !pt.running) {
        Gap(S(6));
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->ChannelsSplit(2);
        dl->ChannelsSetCurrent(1);
        ImGui::SetCursorScreenPos(ImVec2(p0.x + S(14), p0.y + S(12)));
        ImGui::BeginGroup();
        StatusIcon(pt.verdictSev, S(24));
        ImGui::SameLine(0, S(10));
        ImGui::BeginGroup();
        ImGui::PushFont(F.bold);
        TextWrappedColored(col::text, pt.verdict, w - S(70));
        ImGui::PopFont();
        for (auto& t : pt.tips) TextWrappedColored(col::muted, "\xE2\x80\xA2 " + t, w - S(70));
        ImGui::EndGroup();
        ImGui::EndGroup();
        ImVec2 p1 = ImGui::GetItemRectMax();
        dl->ChannelsSetCurrent(0);
        dl->AddRectFilled(p0, ImVec2(p0.x + w, p1.y + S(12)), WithAlpha(SevColor(pt.verdictSev), 0.10f), S(10));
        dl->ChannelsMerge();
        ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y + S(14)));
        ImGui::Dummy(ImVec2(w, 0));
    }
    EndCard();

    // ---- Wi-Fi Gaming Mode
    BeginCard("##wgm");
    CardTitle("Wi-Fi Gaming Mode", "Windows scans for other Wi-Fi networks every minute or so, and each scan can freeze your "
                                   "connection for a moment. This pauses the scanning while you play.", IC_WIFI);
    bool on = WifiGamingModeOn();
    ImGui::PushFont(F.bold);
    TextColored(on ? col::good : col::muted, on ? "Wi-Fi Gaming Mode is ON" : "Wi-Fi Gaming Mode is off");
    ImGui::PopFont();
    if (!ni.wifi && ni.ready) TextMuted("You're on a cable, so you don't need this.");
    // Runs in the background: Strong mode also sets up its safety task, which can take a moment.
    static Job wifiJob;
    if (wifiJob.Running()) {
        Button("Working...", BTN_SECONDARY, ImVec2(0, 0), false);
    } else if (on) {
        if (Button("Turn off now", BTN_SECONDARY)) {
            wifiJob.Start([](Job&) {
                std::string msg;
                bool ok = SetWifiGamingMode(false, false, &msg);
                Toast(ok ? Severity::Good : Severity::Warning, msg);
            });
        }
    } else if (Button("Turn on now", BTN_PRIMARY, ImVec2(0, 0), ni.wifi || !ni.ready)) {
        bool strong = cfg.wifiStrongMode;
        wifiJob.Start([strong](Job&) {
            std::string msg;
            bool ok = SetWifiGamingMode(true, strong, &msg);
            Toast(ok ? Severity::Good : Severity::Warning, msg);
        });
    }
    Gap(S(4));
    bool changed = false;
    changed |= SettingRow("auto", "Turn on automatically while gaming", "Part of Auto Boost. Turns itself off when you stop playing.", &cfg.boostWifi);
    changed |= SettingRow("strong", "Strong mode", "Also pauses Wi-Fi auto-connect, which stops scans completely. While it's on, Windows won't reconnect "
                                                    "by itself if your Wi-Fi drops. If XXX-TOOLS ever closes unexpectedly, a safety task turns "
                                                    "auto-connect back on at your next start-up.",
                          &cfg.wifiStrongMode);
    if (changed) MarkSettingsDirty();
    EndCard();

    // ---- adapter
    BeginCard("##adapter");
    CardTitle("Network adapter", "Power-saving features on network adapters can add small delays and drops.", IC_TWEAKS);
    Job& nj = NetTweakJob();
    bool busy = nj.Running();
    auto actionRow = [&](const char* title, const char* desc, bool applied, void (*fn)(bool)) {
        ImGui::PushID(title);
        float avail = ImGui::GetContentRegionAvail().x;
        ImVec2 start = ImGui::GetCursorPos();
        ImGui::BeginGroup();
        TextBold("%s", title);
        if (applied) { ImGui::SameLine(); Pill("Done", col::good); }
        TextWrappedColored(col::muted, desc, avail - S(150));
        ImGui::EndGroup();
        ImVec2 end = ImGui::GetCursorPos();
        ImGui::SetCursorPos(ImVec2(start.x + avail - S(110), start.y + S(4)));
        if (applied) { if (SmallButton("Undo", BTN_SECONDARY, !busy)) fn(false); }
        else if (SmallButton("Apply", BTN_PRIMARY, !busy)) fn(true);
        ImGui::SetCursorPos(end);
        Gap(S(6));
        ImGui::PopID();
    };
    actionRow("Turn off adapter power saving", "Stops Windows turning the adapter down to save power. Applies after a restart.",
              AdapterPowerFixApplied(), ApplyAdapterPowerFixAsync);
    actionRow("Tune adapter for gaming", "Where your adapter supports it: lowest roaming aggressiveness, prefer 5 GHz, MIMO power "
                                         "save off, Energy-Efficient Ethernet off. Applies after a restart.",
              AdapterTuningApplied(), ApplyAdapterTuningAsync);
    if (busy || nj.Finished()) JobStatus(nj, true);
    EndCard();

    // ---- more
    BeginCard("##netmore");
    CardTitle("More ways to lower ping", nullptr, IC_INFO);
    TextBold("Stop uploading Windows updates to other PCs");
    TextMuted("Windows can share updates with strangers' PCs over the internet, which uses your upload speed. "
              "Turn off \"Allow downloads from other devices\".");
    if (SmallButton("Open that setting")) OpenUrl("ms-settings:delivery-optimization");
    Gap(S(8));
    TextBold("Pick the closest game server");
    TextMuted("Fortnite: Settings > Game > Matchmaking Region (it shows the ping of each). "
              "Valorant picks the lowest-ping server for you; your ping is shown in Settings > Video > Stats. "
              "Roblox: Lower ping tab > Find a better server.");
    Gap(S(8));
    TextBold("Why there's no \"connect to the closest tower\" button");
    TextMuted("Home internet doesn't let your PC choose towers or routes: your internet provider decides how your data travels. "
              "What you can control is the connection inside your home (cable vs Wi-Fi) and the game server region.");
    EndCard();
}

} // namespace ui
} // namespace sp
