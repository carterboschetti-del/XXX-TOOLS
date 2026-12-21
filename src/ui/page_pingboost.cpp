// Network > Lower ping: Ping Booster. A live view of the connection to the game server, lag reports,
// a Roblox server finder, a route check, the busy-home test and game traffic priority.
#include "pages.h"
#include "widgets.h"
#include "ui.h"
#include "../core/pingboost.h"
#include "../core/network.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace sp {
namespace ui {

namespace {

bool g_pickLoaded = false;
std::string g_pick;               // game picked on this page
char g_routeInput[128] = "";
bool g_showAllHops = false;

ImU32 LineColor(int line) {
    switch (line) {
    case PB_ROUTER: return col::good;
    case PB_ISP: return col::tip;
    default: return col::accent;
    }
}

ImU32 PingColor(float ms) {
    if (ms < 0) return col::bad;
    if (ms <= 60) return col::good;
    if (ms <= 120) return col::warn;
    return col::bad;
}

std::string MbpsText(double v) {
    if (v < 0.05) return "0";
    return v < 10 ? Fmt("%.1f", v) : Fmt("%.0f", v);
}

std::string Ago(double unixT) {
    double s = UnixNow() - unixT;
    if (s < 3600) return Fmt("%.0f min ago", std::max(1.0, s / 60));
    if (s < 86400) return Fmt("%.0f h ago", s / 3600);
    if (s < 2 * 86400) return "yesterday";
    return Fmt("%.0f days ago", std::floor(s / 86400));
}

// A tinted box with a status icon, a bold verdict and tips (same look as the ping test's result).
void VerdictBox(Severity sev, const std::string& verdict, const std::vector<std::string>& tips) {
    if (verdict.empty()) return;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(1);
    ImGui::SetCursorScreenPos(ImVec2(p0.x + S(14), p0.y + S(12)));
    ImGui::BeginGroup();
    StatusIcon(sev, S(24));
    ImGui::SameLine(0, S(10));
    ImGui::BeginGroup();
    ImGui::PushFont(F.bold);
    TextWrappedColored(col::text, verdict, w - S(70));
    ImGui::PopFont();
    for (auto& t : tips) TextWrappedColored(col::muted, "\xE2\x80\xA2 " + t, w - S(70));
    ImGui::EndGroup();
    ImGui::EndGroup();
    ImVec2 p1 = ImGui::GetItemRectMax();
    dl->ChannelsSetCurrent(0);
    dl->AddRectFilled(p0, ImVec2(p0.x + w, p1.y + S(12)), WithAlpha(SevColor(sev), 0.10f), S(10));
    dl->ChannelsMerge();
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y + S(14)));
    ImGui::Dummy(ImVec2(w, 0));
}

// ---------------------------------------------------------------- live chart (last minute)
void LiveChart(const PbMonitor& m, float height) {
    float w = ImGui::GetContentRegionAvail().x;
    ImVec2 o = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float leftPad = S(44);
    ImVec2 a(o.x + leftPad, o.y), b(o.x + w, o.y + height);
    dl->AddRectFilled(o, ImVec2(o.x + w, o.y + height), col::frame, S(8));
    float top = 40;
    for (int i = 0; i < PB_LINES; i++)
        for (float v : m.hist[i]) top = std::max(top, v);
    top = std::min(1000.f, top);
    // four grid steps of a round size: 10, 15, 20, 25, 50, 75, 100, 150, 250
    static const float steps[] = {10, 15, 20, 25, 50, 75, 100, 150, 250};
    float step = 250;
    for (float s : steps)
        if (s * 4 >= top) { step = s; break; }
    float maxV = step * 4;
    ImGui::PushFont(F.small);
    for (int i = 0; i <= 4; i++) {
        float v = maxV * i / 4.f;
        float y = b.y - S(8) - (b.y - a.y - S(16)) * (v / maxV);
        dl->AddLine(ImVec2(a.x, y), ImVec2(b.x - S(8), y), col::grid);
        dl->AddText(ImVec2(o.x + S(6), y - S(8)), col::faint, Fmt("%.0f ms", v).c_str());
    }
    ImGui::PopFont();
    const int total = 120;   // a minute, two samples a second
    float plotW = (b.x - S(8)) - a.x;
    auto series = [&](const std::vector<float>& s, ImU32 c, bool showLoss) {
        std::vector<ImVec2> pts;
        size_t n = s.size();
        for (size_t i = 0; i < n; i++) {
            float x = a.x + plotW * (float)(total - n + i) / (float)(total - 1);
            float v = s[i];
            if (v < 0) {
                if (pts.size() > 1) dl->AddPolyline(pts.data(), (int)pts.size(), c, 0, S(1.8f));
                pts.clear();
                if (v > -1.5f && showLoss) dl->AddLine(ImVec2(x, a.y + S(6)), ImVec2(x, b.y - S(6)), WithAlpha(col::bad, 0.6f), S(1.5f));
                continue;
            }
            float y = b.y - S(8) - (b.y - a.y - S(16)) * std::min(1.f, v / maxV);
            pts.push_back(ImVec2(x, y));
        }
        if (pts.size() > 1) dl->AddPolyline(pts.data(), (int)pts.size(), c, 0, S(1.8f));
        else if (pts.size() == 1) dl->AddCircleFilled(pts[0], S(2), c);
    };
    series(m.hist[PB_ISP], WithAlpha(LineColor(PB_ISP), 0.7f), false);
    series(m.hist[PB_ROUTER], LineColor(PB_ROUTER), false);
    series(m.hist[PB_GAME], LineColor(PB_GAME), true);
    ImGui::Dummy(ImVec2(w, height));
    for (int i : {PB_ROUTER, PB_ISP, PB_GAME}) {
        if (!m.line[i].active) continue;
        Dot(LineColor(i), S(4));
        ImGui::SameLine(0, S(6));
        TextColored(col::muted, "%s", m.line[i].label.c_str());
        ImGui::SameLine(0, S(18));
    }
    Dot(col::bad, S(4));
    ImGui::SameLine(0, S(6));
    TextColored(col::muted, "Lost packet");
}

void LineRow(const PbLine& s) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextUnformatted(s.label.c_str());
    ImGui::PushFont(F.small);
    ImGui::SameLine();
    TextColored(col::faint, "%s", s.target.c_str());
    ImGui::PopFont();
    if (!s.active || s.sent == 0) {
        ImGui::TableSetColumnIndex(1);
        TextColored(col::faint, s.active ? "waiting..." : s.label == "Your internet provider" ? "doesn't answer pings" : "-");
        return;
    }
    bool allLost = s.lost == s.sent;
    auto cell = [&](int c, ImU32 color, const std::string& t) {
        ImGui::TableSetColumnIndex(c);
        TextColored(color, "%s", t.c_str());
    };
    cell(1, s.last < 0 ? col::bad : col::text, s.last < 0 ? "lost" : Fmt("%.0f ms", s.last));
    cell(2, col::muted, allLost ? "-" : Fmt("%.0f ms", s.avg));
    cell(3, s.jitter > 10 ? col::warn : col::muted, allLost ? "-" : Fmt("%.1f ms", s.jitter));
    float loss = 100.f * s.lost / std::max(1, s.sent);
    cell(4, loss > 1 ? col::bad : col::muted, Fmt("%.0f%%", loss));
    cell(5, s.spikes > 1 ? col::warn : col::muted, std::to_string(s.spikes));
}

// ---------------------------------------------------------------- the game picker
std::string GamePicker(const PbMonitor& m) {
    if (!g_pickLoaded) {
        g_pick = PbGetSettings().game;
        g_pickLoaded = true;
    }
    std::vector<PbGame> games = PbGameList();
    if (games.size() > 6) games.resize(6);
    std::string sel = !g_pick.empty() ? g_pick : !m.gameId.empty() ? m.gameId : std::string("roblox");
    int idx = 0;
    std::vector<const char*> labels;
    for (size_t i = 0; i < games.size(); i++) {
        labels.push_back(games[i].name.c_str());
        if (games[i].id == sel) idx = (int)i;
    }
    SectionLabel("YOUR GAME");
    if (Segmented("pbgame", &idx, labels.data(), (int)labels.size())) {
        g_pick = games[idx].id;
        PbSettings st = PbGetSettings();
        st.game = g_pick;
        PbSetSettings(st);
    }
    Gap(S(10));
    return games[idx].id;
}

// ---------------------------------------------------------------- live connection
void LiveCard(const PbMonitor& m) {
    BeginCard("##pblive");
    CardTitle("Live connection to your game",
              "Pings your router, your internet provider and the game server at the same time, twice a second, so you can see "
              "where lag comes from.", IC_GAME);
    // ---- status banner
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    float h = S(62);
    bool playing = !m.game.empty();
    ImU32 c = playing ? col::accentHi : col::faint;
    ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + w, p.y + h), WithAlpha(c, 0.10f), S(10));
    ImGui::SetCursorScreenPos(ImVec2(p.x + S(14), p.y + S(10)));
    ImGui::BeginGroup();
    Dot(playing ? col::good : col::faint, S(5));
    ImGui::SameLine(0, S(10));
    ImGui::BeginGroup();
    ImGui::PushFont(F.bold);
    if (playing) ImGui::Text("Playing %s", m.game.c_str());
    else ImGui::TextUnformatted("No game running");
    ImGui::PopFont();
    ImGui::PushFont(F.small);
    if (playing && m.server.known) {
        std::string where = m.server.location.empty() ? "a server" : "a server in " + m.server.location;
        TextColored(col::muted, "On %s (%s), found in %s", where.c_str(), m.server.ip.c_str(), m.server.source.c_str());
    } else if (playing) {
        TextColored(col::muted, m.gameId == "roblox" ? "Waiting for you to join a game..." : "Waiting for a match to start...");
    } else {
        TextColored(col::muted, "Start a game and this fills in by itself. Until then it shows your router and the internet.");
    }
    ImGui::PopFont();
    ImGui::EndGroup();
    ImGui::EndGroup();
    // the ping that matters, big
    const PbLine& g = m.line[PB_GAME];
    if (m.running && g.sent > 0) {
        float shown = g.last >= 0 ? g.last : g.avg;
        std::string big = g.last < 0 && g.lost == g.sent ? std::string("--") : Fmt("%.0f", shown);
        const char* to = m.server.known ? "server" : "internet";
        ImGui::PushFont(F.small);
        float capW = std::max(ImGui::CalcTextSize("ms").x, ImGui::CalcTextSize(to).x);
        ImGui::PopFont();
        ImGui::PushFont(F.big);
        ImVec2 ts = ImGui::CalcTextSize(big.c_str());
        ImGui::PopFont();
        float x = p.x + w - S(18) - capW - S(5) - ts.x;
        ImGui::GetWindowDrawList()->AddText(F.big, F.big->FontSize, ImVec2(x, p.y + (h - ts.y) * 0.5f), PingColor(shown), big.c_str());
        ImGui::PushFont(F.small);
        ImGui::GetWindowDrawList()->AddText(ImVec2(x + ts.x + S(5), p.y + h * 0.5f - S(9)), col::muted, "ms");
        ImGui::GetWindowDrawList()->AddText(ImVec2(x + ts.x + S(5), p.y + h * 0.5f + S(5)), col::faint, to);
        ImGui::PopFont();
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + S(12)));
    if (!m.running) {
        Spinner(S(10), col::accent);
        ImGui::SameLine();
        TextMuted("Starting...");
        EndCard();
        return;
    }
    LiveChart(m, S(170));
    Gap(S(6));
    if (ImGui::BeginTable("##pblines", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("What", ImGuiTableColumnFlags_WidthStretch, 3.2f);
        ImGui::TableSetupColumn("Now", ImGuiTableColumnFlags_WidthStretch, 0.9f);
        ImGui::TableSetupColumn("Average", ImGuiTableColumnFlags_WidthStretch, 1.f);
        ImGui::TableSetupColumn("Jitter", ImGuiTableColumnFlags_WidthStretch, 1.f);
        ImGui::TableSetupColumn("Lost", ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn("Spikes", ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::PushFont(F.small);
        ImGui::TableHeadersRow();
        ImGui::PopFont();
        for (int i : {PB_ROUTER, PB_ISP, PB_GAME}) LineRow(m.line[i]);
        ImGui::EndTable();
    }
    ImGui::PushFont(F.small);
    if (m.server.known && m.server.viaLastHop)
        TextWrappedColored(col::faint, "This game server ignores pings, so XXX-TOOLS pings the last router before it. "
                                       "Your real ping is a few ms higher.");
    TextWrappedColored(col::faint, "Over the last minute. Jitter = how much ping jumps around. Spikes = sudden jumps that feel like lag.");
    ImGui::PopFont();
    Gap(S(6));
    VerdictBox(m.sev, m.verdict, m.tips);

    // ---- what's using the internet on this PC
    Gap(S(2));
    SectionLabel("USING THE INTERNET ON THIS PC");
    ImGui::Text("Download %s Mbps", MbpsText(m.downMbps).c_str());
    ImGui::SameLine(0, S(18));
    ImGui::Text("Upload %s Mbps", MbpsText(m.upMbps).c_str());
    if (m.trafficAvailable) {
        ImGui::PushFont(F.small);
        if (m.apps.empty()) TextColored(col::faint, "Nothing is using much right now.");
        for (auto& a : m.apps) {
            TextColored(a.isGame ? col::accent : col::text, "%s", a.name.c_str());
            ImGui::SameLine(S(260));
            TextColored(col::muted, "down %s, up %s Mbps", MbpsText(a.downMbps).c_str(), MbpsText(a.upMbps).c_str());
        }
        ImGui::PopFont();
    } else if (!m.trafficNote.empty()) {
        ImGui::PushFont(F.small);
        TextWrappedColored(col::faint, "Which app uses it can't be shown: " + m.trafficNote);
        ImGui::PopFont();
    }
    Gap(S(8));
    PbSettings st = PbGetSettings();
    bool changed = false;
    changed |= SettingRow("pbwatch", "Watch my connection while I play",
                          "Runs quietly in the background while a game is open (XXX-TOOLS can be in the tray) and makes a lag "
                          "report after each game.", &st.watchWhilePlaying);
    changed |= SettingRow("pbnotify", "Tell me when a game had lag problems", "A notification after the game, not during it.", &st.notifyLag,
                          st.watchWhilePlaying);
    if (changed) PbSetSettings(st);
    EndCard();
}

// ---------------------------------------------------------------- lag reports
void ReportsCard() {
    std::vector<PbReport> reps = PbReports();
    BeginCard("##pbreports");
    CardTitle("Lag reports", "One after each game: your average ping, lag spikes, and where they came from.", IC_CLOCK);
    if (reps.empty()) {
        TextMuted("No games yet. Play with \"Watch my connection while I play\" on, and your reports show up here.");
        EndCard();
        return;
    }
    int shown = 0;
    for (auto& r : reps) {
        if (++shown > 6) break;
        ImGui::PushID(shown);
        StatusIcon(r.sev, S(18));
        ImGui::SameLine(0, S(10));
        ImGui::BeginGroup();
        std::string head = r.game;
        if (!r.location.empty()) head += "  \xC2\xB7  " + r.location;
        TextBold("%s", head.c_str());
        ImGui::SameLine(0, S(10));
        ImGui::PushFont(F.small);
        TextColored(col::faint, "%s, %.0f min", Ago(r.end).c_str(), std::max(1.0, (r.end - r.start) / 60));
        TextWrappedColored(col::muted, r.summary);
        ImGui::PopFont();
        ImGui::EndGroup();
        Gap(S(8));
        ImGui::PopID();
    }
    if (SmallButton("Clear reports", BTN_GHOST)) PbClearReports();
    EndCard();
}

// ---------------------------------------------------------------- find a better server
void FinderCard(const std::string& gameId, const PbMonitor& m) {
    BeginCard("##pbfinder");
    CardTitle("Find a better server", nullptr, IC_TARGET);
    std::vector<PbReport> reps = PbReports();
    std::string gameName = "this game";
    for (auto& g : PbGameList())
        if (g.id == gameId) gameName = g.name;
    auto recent = [&](const char* title) {
        int n = 0;
        for (auto& r : reps) {
            if (r.game != gameName) continue;
            if (n == 0) { Gap(S(6)); SectionLabel(title); }
            if (++n > 4) break;
            ImGui::PushFont(F.small);
            TextColored(col::text, "%s", r.location.empty() ? "Unknown place" : r.location.c_str());
            ImGui::SameLine(S(300));
            TextColored(PingColor(r.avg), "%.0f ms", r.avg);
            ImGui::SameLine(S(380));
            TextColored(col::faint, "%s", Ago(r.end).c_str());
            ImGui::PopFont();
        }
    };

    if (gameId == "roblox") {
        TextWrappedColored(col::muted, "Roblox picks your server, and sometimes it's far away. This tries other public servers of the game "
                                       "you're in, measures your ping to each one, and puts you in the best one.");
        Gap(S(4));
        ImGui::PushFont(F.small);
        TextWrappedColored(col::warn, "Each try moves you to a new server (about 20 seconds each). Don't use it in the middle of "
                                      "something you'd lose.");
        ImGui::PopFont();
        Gap(S(6));
        PbFinder f = PbGetFinder();
        PbSettings st = PbGetSettings();
        static const char* triesL[] = {"3 servers", "5 servers", "8 servers"};
        static const int triesV[] = {3, 5, 8};
        static const char* goodL[] = {"40 ms", "60 ms", "80 ms", "100 ms"};
        static const int goodV[] = {40, 60, 80, 100};
        int ti = 1, gi = 1;
        for (int i = 0; i < 3; i++) if (triesV[i] == st.finderTries) ti = i;
        for (int i = 0; i < 4; i++) if (goodV[i] == st.finderGoodMs) gi = i;
        float half = (ImGui::GetContentRegionAvail().x - S(16)) * 0.5f;
        ImGui::BeginGroup();
        SectionLabel("TRY UP TO");
        bool ch = Segmented("pbtries", &ti, triesL, 3, half);
        ImGui::EndGroup();
        ImGui::SameLine(0, S(16));
        ImGui::BeginGroup();
        SectionLabel("GOOD ENOUGH AT");
        ch |= Segmented("pbgood", &gi, goodL, 4, half);
        ImGui::EndGroup();
        if (ch && !f.running) {
            st.finderTries = triesV[ti];
            st.finderGoodMs = goodV[gi];
            PbSetSettings(st);
        }
        Gap(S(10));
        bool inGame = PbRobloxInGame();
        if (f.running) {
            if (Button("Stop", BTN_SECONDARY)) PbStopFinder();
            ImGui::SameLine();
            Spinner(S(10), col::accent);
            ImGui::SameLine();
            TextMuted("%s", f.status.c_str());
        } else {
            if (Button("Find a better server", BTN_PRIMARY, ImVec2(0, 0), inGame)) PbStartFinder();
            if (!inGame) {
                ImGui::SameLine();
                TextMuted(m.gameId == "roblox" ? "Join a game first." : "Open Roblox and join a game first.");
            }
        }
        if (!f.tries.empty()) {
            Gap(S(8));
            if (ImGui::BeginTable("##pbtries", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("Server", ImGuiTableColumnFlags_WidthStretch, 3.f);
                ImGui::TableSetupColumn("Ping", ImGuiTableColumnFlags_WidthStretch, 1.f);
                ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 2.f);
                ImGui::PushFont(F.small);
                ImGui::TableHeadersRow();
                ImGui::PopFont();
                for (auto& t : f.tries) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    if (t.best) { Pill("Best", col::good); ImGui::SameLine(); }
                    ImGui::TextUnformatted(t.location.empty() ? "-" : t.location.c_str());
                    ImGui::TableSetColumnIndex(1);
                    TextColored(t.ping < 0 ? col::faint : PingColor(t.ping), "%s", t.ping < 0 ? "-" : Fmt("%.0f ms", t.ping).c_str());
                    ImGui::TableSetColumnIndex(2);
                    ImGui::PushFont(F.small);
                    TextColored(col::faint, "%s", t.note.c_str());
                    ImGui::PopFont();
                }
                ImGui::EndTable();
            }
        }
        if (f.done) {
            Gap(S(8));
            VerdictBox(f.sev, f.result, {});
        }
        // ---- servers you've been on in this game, lowest ping first
        std::string place;
        PbRobloxInGame(&place);
        std::vector<PbRbxServer> mine = place.empty() ? std::vector<PbRbxServer>() : PbRobloxServers(place);
        Gap(S(8));
        SectionLabel("SERVERS YOU'VE PLAYED ON IN THIS GAME");
        if (mine.empty()) {
            ImGui::PushFont(F.small);
            TextWrappedColored(col::faint, place.empty() ? "Join a Roblox game and the servers you play on show up here with your ping, so you can go back to the best one."
                                                         : "None yet. Stay on a server for a few seconds, or use Find a better server, and it shows up here.");
            ImGui::PopFont();
        } else if (ImGui::BeginTable("##pbrbx", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Server", ImGuiTableColumnFlags_WidthStretch, 3.f);
            ImGui::TableSetupColumn("Your ping", ImGuiTableColumnFlags_WidthStretch, 1.f);
            ImGui::TableSetupColumn("Seen", ImGuiTableColumnFlags_WidthStretch, 1.2f);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 0.9f);
            ImGui::PushFont(F.small);
            ImGui::TableHeadersRow();
            ImGui::PopFont();
            bool busy = f.running;
            for (size_t i = 0; i < mine.size() && i < 10; i++) {
                const PbRbxServer& s = mine[i];
                ImGui::PushID((int)i);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                bool current = s.jobId == m.server.jobId;
                if (i == 0) { Pill("Best", col::good); ImGui::SameLine(); }
                ImGui::TextUnformatted(s.location.empty() ? s.ip.c_str() : s.location.c_str());
                if (current) { ImGui::SameLine(); TextColored(col::faint, "(you're here)"); }
                ImGui::TableSetColumnIndex(1);
                TextColored(PingColor(s.ping), "%.0f ms", s.ping);
                ImGui::TableSetColumnIndex(2);
                ImGui::PushFont(F.small);
                TextColored(col::faint, "%s", Ago(s.seen).c_str());
                ImGui::PopFont();
                ImGui::TableSetColumnIndex(3);
                if (!current && SmallButton("Join", BTN_SECONDARY, !busy)) {
                    if (PbJoinRobloxServer(s.placeId, s.jobId)) Toast(Severity::Good, "Joining that server...");
                    else Toast(Severity::Warning, "Couldn't start Roblox.");
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
            ImGui::PushFont(F.small);
            TextWrappedColored(col::faint, "Servers close when everyone leaves. If one's gone or full, Roblox puts you in another server instead.");
            ImGui::PopFont();
        }
    } else if (gameId == "fortnite") {
        TextWrappedColored(col::muted, "Tests your ping to every Fortnite server location, using the test addresses Epic publishes for each "
                                       "one. Then pick the best one in Fortnite: no app can choose your match server for you.");
        Gap(S(6));
        PbRegionTest rt = PbGetRegionTest();
        if (rt.running) {
            Spinner(S(10), col::accent);
            ImGui::SameLine();
            TextMuted("Pinging every server location... %.0f%%", rt.progress * 100);
        } else if (Button(rt.done ? "Test again" : "Test every Fortnite server", BTN_PRIMARY)) {
            PbStartRegionTest("fortnite");
        }
        if (rt.done && !rt.error.empty()) {
            Gap(S(6));
            TextColored(col::warn, "%s", rt.error.c_str());
        } else if (rt.done && !rt.rows.empty()) {
            const PbRegionRow& b = rt.rows[0];
            Gap(S(8));
            VerdictBox(Severity::Good, Fmt("Closest to you: %s (%s), %.0f ms.", b.name.c_str(), b.region.c_str(), b.ping),
                       {Fmt("In Fortnite: Settings > Game > Matchmaking Region: %s.", b.region.c_str()),
                        Fmt("Then Subregion Preference: %s.", b.name.c_str()),
                        "Epic treats the subregion as a preference, so most matches (not every one) land there."});
            if (ImGui::BeginTable("##pbfn", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("Server", ImGuiTableColumnFlags_WidthStretch, 2.2f);
                ImGui::TableSetupColumn("Region", ImGuiTableColumnFlags_WidthStretch, 1.6f);
                ImGui::TableSetupColumn("Your ping", ImGuiTableColumnFlags_WidthStretch, 1.f);
                ImGui::TableSetupColumn("Jitter", ImGuiTableColumnFlags_WidthStretch, 0.9f);
                ImGui::TableSetupColumn("Lost", ImGuiTableColumnFlags_WidthStretch, 0.7f);
                ImGui::PushFont(F.small);
                ImGui::TableHeadersRow();
                ImGui::PopFont();
                for (auto& r : rt.rows) {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    if (r.best) { Pill("Best", col::good); ImGui::SameLine(); }
                    ImGui::TextUnformatted(r.name.c_str());
                    ImGui::TableSetColumnIndex(1);
                    TextColored(col::muted, "%s", r.region.c_str());
                    ImGui::TableSetColumnIndex(2);
                    if (r.ping < 0) TextColored(col::faint, "no answer");
                    else TextColored(PingColor(r.ping), "%.0f ms", r.ping);
                    ImGui::TableSetColumnIndex(3);
                    TextColored(col::muted, "%s", r.ping < 0 ? "-" : Fmt("%.1f ms", r.jitter).c_str());
                    ImGui::TableSetColumnIndex(4);
                    float loss = r.sent ? 100.f * r.lost / r.sent : 0;
                    TextColored(loss > 0 && r.ping >= 0 ? col::warn : col::muted, "%s", r.ping < 0 ? "-" : Fmt("%.0f%%", loss).c_str());
                }
                ImGui::EndTable();
            }
            ImGui::PushFont(F.small);
            TextWrappedColored(col::faint, "Different modes can run in different data centers inside a location, so your in-game ping can be a "
                                           "few ms off from this.");
            ImGui::PopFont();
        }
        recent("YOUR RECENT FORTNITE MATCHES");
    } else if (gameId == "valorant") {
        TextWrappedColored(col::muted, "Valorant has its own server list with your ping to each server, and it's the accurate one: Riot doesn't "
                                       "publish addresses that other apps can test. To pick yours:");
        Gap(S(4));
        TextWrappedColored(col::text, "1. In Valorant, open the Play tab (you must be solo or the party leader).");
        TextWrappedColored(col::text, "2. Hover over the green ping icon above your player card.");
        TextWrappedColored(col::text, "3. Tick only the servers with the lowest ping.");
        Gap(S(4));
        ImGui::PushFont(F.small);
        TextWrappedColored(col::faint, "You stay in your own region (NA, EU and so on); Server Select picks between that region's servers. "
                                       "The live view above shows your ping during the match.");
        ImGui::PopFont();
        recent("YOUR RECENT VALORANT MATCHES");
    } else {
        TextWrappedColored(col::muted, "XXX-TOOLS finds this game's server from its network traffic while you play. Most games have a region "
                                       "or server setting of their own: pick the one with the lowest ping.");
        recent("YOUR RECENT SESSIONS");
    }
    EndCard();
}

// ---------------------------------------------------------------- route check
void ZoneBar(const PbRoute& r) {
    static const char* names[PB_ZONES] = {"Your home", "Internet provider", "Internet", "Game server"};
    ImU32 colors[PB_ZONES] = {col::good, col::tip, col::warn, col::accent};
    float total = 0;
    for (int z = 0; z < PB_ZONES; z++)
        if (r.zoneSeen[z]) total += std::max(1.f, r.zoneMs[z]);
    if (total <= 0) return;
    float w = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float h = S(14), x = p.x;
    for (int z = 0; z < PB_ZONES; z++) {
        if (!r.zoneSeen[z]) continue;
        float seg = w * std::max(1.f, r.zoneMs[z]) / total;
        dl->AddRectFilled(ImVec2(x, p.y), ImVec2(x + seg - S(2), p.y + h), colors[z], S(4));
        x += seg;
    }
    ImGui::Dummy(ImVec2(w, h + S(6)));
    bool first = true;
    for (int z = 0; z < PB_ZONES; z++) {
        if (!r.zoneSeen[z]) continue;
        if (!first) ImGui::SameLine(0, S(16));
        first = false;
        Dot(colors[z], S(4));
        ImGui::SameLine(0, S(6));
        ImGui::PushFont(F.small);
        TextColored(col::muted, "%s %s%.0f ms", names[z], z == 0 ? "" : "+", r.zoneMs[z]);
        ImGui::PopFont();
    }
}

std::string RouteText(const PbRoute& r) {
    static const char* zn[PB_ZONES] = {"home", "provider", "internet", "server"};
    std::string t = "XXX-TOOLS route check to " + r.targetLabel + " (" + r.target + ")\r\n";
    for (auto& h : r.hops)
        t += Fmt("%2d  %-15s  %-8s  avg %s  best %s  worst %s  lost %d/%d  %s\r\n", h.ttl, h.ip.empty() ? "*" : h.ip.c_str(), zn[h.zone],
                 h.avg < 0 ? "-" : Fmt("%.0f", h.avg).c_str(), h.best < 0 ? "-" : Fmt("%.0f", h.best).c_str(),
                 h.worst < 0 ? "-" : Fmt("%.0f", h.worst).c_str(), h.lost, h.sent, h.name.c_str());
    if (!r.verdict.empty()) t += r.verdict + "\r\n";
    return t;
}

void RouteCard(const PbMonitor& m) {
    PbRoute r = PbGetRoute();
    BeginCard("##pbroute");
    CardTitle("Route check", "Every stop between you and the game server, and how much ping each part adds. Like tracert, but it "
                             "explains the result.", IC_SHIELD);
    if (r.running) {
        if (Button("Stop", BTN_SECONDARY)) PbStopRoute();
        ImGui::SameLine();
        Spinner(S(10), col::accent);
        ImGui::SameLine();
        TextMuted("Checking the route to %s... %.0f%%", r.targetLabel.c_str(), r.progress * 100);
    } else {
        const char* label = m.server.known ? "Check route to the game server" : "Check route to the internet";
        if (Button(label, BTN_PRIMARY)) PbStartRoute("");
        ImGui::SameLine(0, S(12));
        ImGui::SetNextItemWidth(S(220));
        ImGui::InputTextWithHint("##pbrt", "or an address (IP or name)", g_routeInput, sizeof(g_routeInput));
        ImGui::SameLine();
        bool any = strlen(g_routeInput) > 0;
        if (SmallButton("Check", BTN_SECONDARY, any)) PbStartRoute(g_routeInput);
    }
    if (!r.error.empty()) {
        Gap(S(6));
        TextColored(col::warn, "%s", r.error.c_str());
    }
    if ((r.running || r.done) && !r.hops.empty()) {
        Gap(S(8));
        if (r.done) {
            TextBold("Where your ping comes from");
            if (r.totalMs >= 0) {
                ImGui::SameLine(0, S(10));
                TextColored(col::muted, "%.0f ms in total to %s", r.totalMs, r.targetLabel.c_str());
            }
            Gap(S(2));
            ZoneBar(r);
            if (!r.distanceText.empty()) {
                ImGui::PushFont(F.small);
                TextColored(col::faint, "The server is %s. That distance allows about %.0f ms.", r.distanceText.c_str(), r.idealMs);
                ImGui::PopFont();
            }
            Gap(S(8));
            VerdictBox(r.sev, r.verdict, r.tips);
        }
        static const char* zn[PB_ZONES] = {"Your home", "Provider", "Internet", "Server"};
        size_t limit = g_showAllHops || r.hops.size() <= 12 ? r.hops.size() : 12;
        // Loss only matters when it carries on to the end of the route; a router that skips these checks is normal.
        const PbHop& lastHop = r.hops.back();
        float endLoss = lastHop.sent ? 100.f * lastHop.lost / lastHop.sent : 0;
        if (ImGui::BeginTable("##pbhops", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthStretch, 0.35f);
            ImGui::TableSetupColumn("Stop", ImGuiTableColumnFlags_WidthStretch, 4.f);
            ImGui::TableSetupColumn("Part", ImGuiTableColumnFlags_WidthStretch, 1.2f);
            ImGui::TableSetupColumn("Average", ImGuiTableColumnFlags_WidthStretch, 1.f);
            ImGui::TableSetupColumn("Best / worst", ImGuiTableColumnFlags_WidthStretch, 1.4f);
            ImGui::TableSetupColumn("Lost", ImGuiTableColumnFlags_WidthStretch, 0.8f);
            ImGui::PushFont(F.small);
            ImGui::TableHeadersRow();
            ImGui::PopFont();
            for (size_t i = 0; i < limit; i++) {
                const PbHop& h = r.hops[i];
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                TextColored(col::faint, "%d", h.ttl);
                ImGui::TableSetColumnIndex(1);
                if (h.ip.empty()) TextColored(col::faint, "no answer");
                else {
                    ImGui::TextUnformatted(h.ip.c_str());
                    if (!h.name.empty()) {
                        ImGui::SameLine();
                        ImGui::PushFont(F.small);
                        TextColored(col::faint, "%s", h.name.c_str());
                        ImGui::PopFont();
                    }
                }
                ImGui::TableSetColumnIndex(2);
                TextColored(col::muted, "%s", r.done ? zn[h.zone] : "");
                float loss = h.sent ? 100.f * h.lost / h.sent : 0;
                ImGui::TableSetColumnIndex(3);
                TextColored(col::text, "%s", h.avg < 0 ? "-" : Fmt("%.0f ms", h.avg).c_str());
                ImGui::TableSetColumnIndex(4);
                TextColored(col::muted, "%s", h.best < 0 ? "-" : Fmt("%.0f / %.0f", h.best, h.worst).c_str());
                ImGui::TableSetColumnIndex(5);
                if (h.ip.empty()) TextColored(col::faint, "-");
                else TextColored(loss > 1 && endLoss >= 1 ? col::warn : col::muted, "%.0f%%", loss);
            }
            ImGui::EndTable();
        }
        if (limit < r.hops.size() && SmallButton(Fmt("Show all %d stops", (int)r.hops.size()).c_str(), BTN_GHOST)) g_showAllHops = true;
        if (r.done) {
            if (limit < r.hops.size()) ImGui::SameLine();
            if (SmallButton("Copy results", BTN_GHOST)) {
                CopyToClipboard(RouteText(r));
                Toast(Severity::Good, "Route check copied.");
            }
            ImGui::SameLine();
            ImGui::PushFont(F.small);
            TextColored(col::faint, "Handy for your internet provider's support.");
            ImGui::PopFont();
        }
    }
    EndCard();
}

// ---------------------------------------------------------------- busy-home test
void LoadCard() {
    PbLoadTest t = PbGetLoadTest();
    BeginCard("##pbload");
    CardTitle("Lag when the internet is busy", "Does your ping jump when someone at home downloads or streams? That's called "
                                               "bufferbloat, and it's one of the most common causes of lag.", IC_CLOCK);
    switch (t.stage) {
    case 0:
        TextWrappedColored(col::muted, "1. Make sure nobody is downloading or streaming, then press Start. It measures your normal ping (10 s).");
        TextWrappedColored(col::muted, "2. Then start a big download, a game update or a 4K video, on this PC or any device at home, and press "
                                       "Continue. It measures again while busy (20 s).");
        Gap(S(6));
        if (Button("Start", BTN_PRIMARY)) PbLoadTestStart();
        break;
    case 1:
    case 3:
        if (Button("Cancel", BTN_SECONDARY)) PbLoadTestCancel();
        ImGui::SameLine();
        Spinner(S(10), col::accent);
        ImGui::SameLine();
        TextMuted(t.stage == 1 ? "Measuring your normal ping..." : "Measuring while the internet is busy...");
        Gap(S(4));
        Progress(t.progress, ImGui::GetContentRegionAvail().x, S(6), col::accent);
        break;
    case 2:
        TextBold("Normal ping: %.0f ms", t.quiet.median);
        Gap(S(4));
        TextWrappedColored(col::text, "Now start a big download, a game update, or a 4K YouTube or Netflix video, on this PC or another "
                                      "device at home. When it's going, press Continue.");
        Gap(S(6));
        if (Button("Continue", BTN_PRIMARY)) PbLoadTestContinue();
        ImGui::SameLine();
        if (Button("Cancel", BTN_SECONDARY)) PbLoadTestCancel();
        break;
    default: {
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImU32 gc = SevColor(t.sev);
        ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + S(64), p.y + S(64)), WithAlpha(gc, 0.15f), S(12));
        ImGui::PushFont(F.big);
        ImVec2 ts = ImGui::CalcTextSize(t.grade.c_str());
        ImGui::GetWindowDrawList()->AddText(ImVec2(p.x + (S(64) - ts.x) * 0.5f, p.y + (S(64) - ts.y) * 0.5f), gc, t.grade.c_str());
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(S(64), S(64)));
        ImGui::SameLine(0, S(14));
        ImGui::BeginGroup();
        Gap(S(6));
        TextBold("+%.0f ms when busy", t.increase);
        TextColored(col::muted, "Normal %.0f ms, busy %.0f ms", t.quiet.median, t.busy.lost == t.busy.sent ? 0.f : t.busy.median);
        ImGui::PushFont(F.small);
        float bl = 100.f * t.busy.lost / std::max(1, t.busy.sent);
        TextColored(col::faint, "Jitter %.1f \xE2\x86\x92 %.1f ms, lost %.0f%%. This PC used %s down / %s up Mbps while busy.", t.quiet.jitter,
                    t.busy.jitter, bl, MbpsText(t.downMbps).c_str(), MbpsText(t.upMbps).c_str());
        ImGui::PopFont();
        ImGui::EndGroup();
        Gap(S(8));
        VerdictBox(t.sev, t.verdict, t.tips);
        if (SmallButton("Test again", BTN_SECONDARY)) PbLoadTestStart();
        break;
    }
    }
    EndCard();
}

// ---------------------------------------------------------------- tweaks
void TweaksCard() {
    BeginCard("##pbtweaks");
    CardTitle("Ping tweaks", nullptr, IC_BOLT);
    Job& j = PbTweakJob();
    bool busy = j.Running();
    bool applied = PbPriorityApplied();
    float avail = ImGui::GetContentRegionAvail().x;
    ImVec2 start = ImGui::GetCursorPos();
    ImGui::BeginGroup();
    TextBold("Game traffic priority");
    if (applied) { ImGui::SameLine(); Pill("On", col::good); }
    TextWrappedColored(col::muted, "Marks Roblox, Fortnite, Valorant and the games you added as top priority (DSCP 46, the \"voice\" "
                                   "class). Routers and Wi-Fi that support priority send game packets first when your network is busy. "
                                   "If yours doesn't, nothing changes. Applies after a restart.", avail - S(150));
    ImGui::EndGroup();
    ImVec2 end = ImGui::GetCursorPos();
    ImGui::SetCursorPos(ImVec2(start.x + avail - S(110), start.y + S(4)));
    if (applied) { if (SmallButton("Undo", BTN_SECONDARY, !busy)) PbApplyPriorityAsync(false); }
    else if (SmallButton("Apply", BTN_PRIMARY, !busy)) PbApplyPriorityAsync(true);
    ImGui::SetCursorPos(end);
    if (busy || j.Finished()) JobStatus(j, true);
    Gap(S(8));
    TextBold("Wi-Fi and network adapter");
    TextWrappedColored(col::muted, std::string("Wi-Fi Gaming Mode is ") + (WifiGamingModeOn() ? "on" : "off") +
                                       ". It and the adapter tweaks are on the Connection tab.");
    if (SmallButton("Open the Connection tab", BTN_GHOST)) SetNetworkTab(1);
    EndCard();
}

// ---------------------------------------------------------------- honest notes
void AboutCard() {
    BeginCard("##pbabout");
    CardTitle("About paid ping boosters", nullptr, IC_INFO);
    TextBold("How they work");
    TextWrappedColored(col::muted, "Paid boosters (game VPNs) send your game traffic through their own servers instead of your internet "
                                   "provider's normal route. That only lowers your ping when your provider's route to the game is bad. "
                                   "Route check tells you if yours is: look for \"takes the long way around\".");
    Gap(S(8));
    TextBold("What XXX-TOOLS does instead");
    TextWrappedColored(col::muted, "It finds a closer server, shows where your lag really comes from (Wi-Fi, your provider, or the route), "
                                   "and fixes what can be fixed on your PC and home network. Your traffic never goes through anyone "
                                   "else's servers.");
    Gap(S(8));
    TextBold("Tweaks you won't find here, on purpose");
    TextWrappedColored(col::muted, "Some boosters turn off \"Nagle's algorithm\" or \"network throttling\". Roblox, Fortnite and Valorant "
                                   "send game data over UDP, which Nagle doesn't touch, and they send about 30-130 packets a second, far "
                                   "below the throttling limit. Those tweaks don't change their ping.");
    EndCard();
}

} // namespace

void NetworkPingBoostTab() {
    PbWantMonitor();
    PbMonitor m = PbGetMonitor();
    std::string game = GamePicker(m);
    LiveCard(m);
    FinderCard(game, m);
    RouteCard(m);
    ReportsCard();
    LoadCard();
    TweaksCard();
    AboutCard();
}

} // namespace ui
} // namespace sp
