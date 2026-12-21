// Timer Resolution page (Tools).
#include "pages.h"
#include "widgets.h"
#include "ui.h"
#include "../core/settings.h"
#include "../core/timer.h"
#include <algorithm>
#include <cmath>

namespace sp {
namespace ui {

static std::string MsText(int units, int decimals = 3) { return Fmt("%.*f ms", decimals, TimerMs(units)); }

// "2,000" timer checks per second for a resolution.
static std::string PerSecond(int units) {
    long n = units > 0 ? std::lround(10000000.0 / units) : 0;
    std::string s = std::to_string(n);
    for (int i = (int)s.size() - 3; i > 0; i -= 3) s.insert((size_t)i, ",");
    return s;
}

static void SetRes(Settings& cfg, int units, bool* changed) {
    if (cfg.timerRes == units) return;
    cfg.timerRes = units;
    *changed = true;
    TimerResApplyNow();
}

// A labelled value under the big number in the status card.
static void Fact(const char* label, const std::string& value, ImU32 c, const char* help) {
    SectionLabel(label);
    ImGui::PushFont(F.h2);
    TextColored(c, "%s", value.c_str());
    ImGui::PopFont();
    if (help) Tooltip(help);
}

// ------------------------------------------------------------------ test results
// Before/after: one bar per row, length = how long a 1 ms wait really took.
static void DrawCompare(const TimerTestResults& r) {
    float avail = ImGui::GetContentRegionAvail().x;
    float labelW = S(230), valueW = S(170);
    float barW = std::max(S(60), avail - labelW - valueW - S(20));
    double maxAvg = 1.0;
    for (auto& s : r.rows) maxAvg = std::max(maxAvg, s.avgMs);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (size_t i = 0; i < r.rows.size(); i++) {
        const SleepStats& s = r.rows[i];
        bool mine = s.res != 0;
        ImGui::AlignTextToFramePadding();
        if (mine) TextBold("With %s", MsText(s.res).c_str());
        else TextColored(col::muted, "No request (Windows default)");
        ImGui::SameLine(labelW);
        ImVec2 p = ImGui::GetCursorScreenPos();
        float h = ImGui::GetFrameHeight(), th = S(10), cy = p.y + h * 0.5f;
        ImGui::Dummy(ImVec2(barW, h));
        dl->AddRectFilled(ImVec2(p.x, cy - th * 0.5f), ImVec2(p.x + barW, cy + th * 0.5f), col::btn, th * 0.5f);
        float w = std::max(th, (float)(s.avgMs / maxAvg) * barW);
        dl->AddRectFilled(ImVec2(p.x, cy - th * 0.5f), ImVec2(p.x + w, cy + th * 0.5f), mine ? col::accent : col::faint, th * 0.5f);
        // where 1.000 ms (perfect) sits on the bar
        float x1 = p.x + (float)(1.0 / maxAvg) * barW;
        dl->AddRectFilled(ImVec2(x1 - S(1), cy - S(9)), ImVec2(x1 + S(1), cy + S(9)), col::good);
        ImGui::SameLine(0, S(12));
        ImGui::AlignTextToFramePadding();
        TextColored(mine ? col::text : col::muted, "%.3f ms", s.avgMs);
        ImGui::SameLine(0, S(6));
        ImGui::AlignTextToFramePadding();
        TextColored(col::faint, "\xC2\xB1%.3f", s.jitterMs);
        Tooltip(Fmt("%d waits of 1 ms. Average %.3f ms, fastest %.3f ms, slowest %.3f ms, jitter %.3f ms.", s.samples, s.avgMs,
                    s.minMs, s.maxMs, s.jitterMs).c_str());
    }
    ImGui::PushFont(F.small);
    TextColored(col::faint, "Green line = a perfect 1.000 ms.");
    ImGui::PopFont();
}

// Auto-tune: one bar per value tried, height = average error (lower is better). The winner is highlighted.
static void DrawTune(const TimerTestResults& r) {
    std::vector<int> idx;
    const SleepStats* ref = nullptr;
    for (int i = 0; i < (int)r.rows.size(); i++) {
        if (r.rows[i].reference) ref = &r.rows[i];
        else idx.push_back(i);
    }
    if (idx.empty()) return;
    double maxErr = 0.001;
    for (int i : idx) maxErr = std::max(maxErr, r.rows[i].errMs);
    maxErr *= 1.1;

    ImGui::PushFont(F.small);
    TextColored(col::faint, "Average error of a 1 ms wait (lower is better)");
    ImGui::PopFont();
    float avail = ImGui::GetContentRegionAvail().x;
    float chartH = S(120), axisH = S(18);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(avail, chartH + axisH));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int g = 1; g <= 3; g++) {
        float y = p.y + chartH - chartH * g / 3.f;
        dl->AddLine(ImVec2(p.x, y), ImVec2(p.x + avail, y), col::grid);
    }
    dl->AddLine(ImVec2(p.x, p.y + chartH), ImVec2(p.x + avail, p.y + chartH), col::border);
    int n = (int)idx.size();
    float slot = avail / n, gap = std::max(S(2), slot * 0.22f);
    int hovered = -1;
    ImGui::PushFont(F.small);
    for (int k = 0; k < n; k++) {
        const SleepStats& s = r.rows[idx[k]];
        bool best = idx[k] == r.best;
        float x0 = p.x + slot * k + gap * 0.5f, x1 = p.x + slot * (k + 1) - gap * 0.5f;
        float h = std::max(S(2), (float)(s.errMs / maxErr) * chartH);
        bool hov = ImGui::IsMouseHoveringRect(ImVec2(p.x + slot * k, p.y), ImVec2(p.x + slot * (k + 1), p.y + chartH));
        if (hov) hovered = idx[k];
        ImU32 c = best ? col::accent : WithAlpha(col::accent, hov ? 0.55f : 0.28f);
        dl->AddRectFilled(ImVec2(x0, p.y + chartH - h), ImVec2(x1, p.y + chartH), c, S(3), ImDrawFlags_RoundCornersTop);
        if (k % 5 == 0 || best) {
            std::string lab = Fmt("%.3f", TimerMs(s.res));
            ImVec2 ts = ImGui::CalcTextSize(lab.c_str());
            float cx = (x0 + x1) * 0.5f - ts.x * 0.5f;
            cx = std::max(p.x, std::min(p.x + avail - ts.x, cx));
            bool clash = !best && r.best >= 0 && std::abs(k - (int)(std::find(idx.begin(), idx.end(), r.best) - idx.begin())) < 3;
            if (!clash) dl->AddText(ImVec2(cx, p.y + chartH + S(3)), best ? col::accentHi : col::faint, lab.c_str());
        }
    }
    ImGui::PopFont();
    if (hovered >= 0) {
        const SleepStats& s = r.rows[hovered];
        ImGui::SetTooltip("%s\nA 1 ms wait took %.3f ms on average (%.3f - %.3f)\nOff by %.3f ms on average, jitter %.3f ms",
                          MsText(s.res, 4).c_str(), s.avgMs, s.minMs, s.maxMs, s.errMs, s.jitterMs);
    }
    if (r.best >= 0) {
        const SleepStats& b = r.rows[r.best];
        Gap(S(2));
        Dot(col::accent, S(4.5f));
        ImGui::SameLine(0, S(8));
        TextBold("Best for this PC: %s", MsText(b.res).c_str());
        ImGui::SameLine(0, S(10));
        TextColored(col::muted, "off by %.3f ms on average, jitter \xC2\xB1%.3f ms", b.errMs, b.jitterMs);
        if (ref) {
            ImGui::PushFont(F.small);
            TextColored(col::faint, "For comparison, 1.000 ms (what most games ask for) was off by %.3f ms.", ref->errMs);
            ImGui::PopFont();
        }
    }
}

// ================================================================== page
void PageTimer() {
    Settings& cfg = Cfg();
    TimerResInfo info = GetTimerResInfo();
    Job& job = TimerJob();
    bool changed = false;
    PageHeader("Timer Resolution",
               "Makes Windows check its timers up to 2,000 times a second instead of 64, so games, frame caps and your inputs "
               "wake up on time. Smoother frame pacing and lower input delay.");

    if (!info.supported) {
        BeginCard("##tns");
        StatusIcon(Severity::Warning, S(22));
        ImGui::SameLine(0, S(10));
        TextBold("Timer resolution isn't available on this version of Windows.");
        EndCard();
        return;
    }

    // ---- status: what the timer runs at right now, on/off
    BeginCard("##tstatus", 0, info.holding ? col::activeCard : 0);
    float avail = ImGui::GetContentRegionAvail().x;
    ImVec2 start = ImGui::GetCursorPos();
    ImGui::BeginGroup();
    SectionLabel("CURRENT TIMER RESOLUTION");
    ImGui::PushFont(F.big);
    TextColored(info.current < info.coarsest ? col::accentHi : col::text, "%s", MsText(info.current).c_str());
    ImGui::PopFont();
    ImU32 sc = info.holding ? col::good : (cfg.timerOn ? col::warn : col::faint);
    Pill(info.state.c_str(), sc);
    ImGui::SameLine(0, S(10));
    TextColored(col::muted, "%s timer checks per second", PerSecond(info.current).c_str());
    ImGui::EndGroup();
    ImVec2 end = ImGui::GetCursorPos();
    ImGui::SetCursorPos(ImVec2(start.x + avail - S(170), start.y + S(18)));
    bool busy = job.Running();
    if (!cfg.timerOn) {
        if (Button("Turn on", BTN_PRIMARY, ImVec2(S(170), S(44)), !busy)) {
            cfg.timerOn = true;
            changed = true;
            TimerResApplyNow();
        }
        Tooltip("XXX-TOOLS holds the faster timer while it runs, including from the tray.");
    } else {
        if (Button("Turn off", BTN_DANGER, ImVec2(S(170), S(44)), !busy)) {
            cfg.timerOn = false;
            changed = true;
            TimerResApplyNow();
        }
        Tooltip("Gives the timer back to Windows.");
    }
    ImGui::SetCursorPos(end);
    Gap(S(6));
    if (ImGui::BeginTable("##facts", 3, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        Fact("FASTEST THIS PC ALLOWS", MsText(info.finest), col::text, "The best resolution Windows offers on this PC.");
        ImGui::TableSetColumnIndex(1);
        Fact("WINDOWS DEFAULT", MsText(info.coarsest), col::muted, "What the timer runs at when no app asks for a faster one.");
        ImGui::TableSetColumnIndex(2);
        int asks = info.holding ? info.requested : 0;
        Fact("XXX-TOOLS ASKS FOR", asks ? MsText(asks) : std::string("Nothing"), asks ? col::accentHi : col::faint,
             "The value XXX-TOOLS is holding right now.");
        ImGui::EndTable();
    }
    ImGui::PushFont(F.small);
    if (info.holding && info.current + 5 < info.requested)
        TextWrappedColored(col::faint, "Another app asked for an even faster timer, so Windows is using that right now.");
    else if (!info.holding && info.current < info.coarsest)
        TextWrappedColored(col::faint, cfg.timerOn ? "Another app (a game, browser or music app) is asking for a faster timer right now."
                                                   : "Another app (a game, browser or music app) is asking for a faster timer right now. "
                                                     "Turn this on to keep it fast when they don't.");
    ImGui::PopFont();
    EndCard();

    // ---- which value to ask for
    BeginCard("##tres");
    CardTitle("Resolution", "Lower means Windows checks its timers more often. Pick a quick value or type your own.", IC_TIMER);
    SectionLabel("QUICK PICKS");
    struct Pick { std::string label; int units; const char* tip; };
    std::vector<Pick> picks;
    if (cfg.timerTuned > 0)
        picks.push_back({"Best for my PC (" + MsText(cfg.timerTuned) + ")", cfg.timerTuned, "The most accurate value auto-tune found on this PC."});
    picks.push_back({"Fastest (" + MsText(info.finest) + ")", info.finest, "The fastest timer this PC allows."});
    if (info.finest <= 5070) picks.push_back({"0.507 ms", 5070, "A popular pick: on many PCs it's more accurate than 0.500 ms."});
    if (info.finest <= 10000) picks.push_back({"1.000 ms", 10000, "What most games ask for by themselves."});
    for (size_t i = 0; i < picks.size(); i++) {
        ImGui::PushID((int)i);
        bool sel = cfg.timerRes == picks[i].units;
        if (SmallButton(picks[i].label.c_str(), sel ? BTN_PRIMARY : BTN_SECONDARY)) SetRes(cfg, picks[i].units, &changed);
        Tooltip(picks[i].tip);
        ImGui::PopID();
        ImGui::SameLine(0, S(6));
    }
    ImGui::NewLine();
    SectionLabel("EXACT VALUE (MS)");
    double ms = TimerMs(cfg.timerRes);
    ImGui::SetNextItemWidth(S(210));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(10), S(7)));
    if (ImGui::InputDouble("##res", &ms, 0.001, 0.01, "%.4f")) {
        int units = (int)std::lround(ms * 10000.0);
        units = std::max(info.finest, std::min(info.coarsest, units));
        if (units != cfg.timerRes) {
            cfg.timerRes = units;   // the background thread picks it up within a second
            changed = true;
        }
    }
    ImGui::PopStyleVar();
    ImGui::SameLine(0, S(12));
    ImGui::AlignTextToFramePadding();
    TextColored(col::muted, "= %s checks per second", PerSecond(std::max(info.finest, cfg.timerRes)).c_str());
    ImGui::PushFont(F.small);
    if (cfg.timerRes > 10000)
        TextWrappedColored(col::warn, "Above 1 ms does little for games: most of them already ask for 1 ms themselves.");
    else
        TextWrappedColored(col::faint, "The fastest value isn't always the most accurate. Auto-tune (below) tests this PC and picks "
                                       "the value where a 1 ms wait lands closest to 1 ms.");
    ImGui::PopFont();
    EndCard();

    // ---- test + auto-tune
    BeginCard("##ttest");
    CardTitle("Test and auto-tune",
              "Games and frame caps wait by asking Windows to \"wake me in 1 ms\" (Sleep). This measures how long that really "
              "takes. Closer to 1.000 ms is better.",
              IC_TARGET);
    if (Button("Auto-tune", BTN_PRIMARY, ImVec2(S(150), 0), !busy)) TimerAutoTuneAsync();
    Tooltip("Tries 21 values from 0.500 to 0.540 ms (about 5 seconds) and switches to the most accurate one. "
            "Close your game first for the cleanest result.");
    ImGui::SameLine(0, S(10));
    if (Button(Fmt("Test %s", MsText(std::max(info.finest, cfg.timerRes)).c_str()).c_str(), BTN_SECONDARY, ImVec2(S(170), 0), !busy))
        TimerTestAsync();
    Tooltip("Measures a 1 ms wait with no request (Windows default) and with your value, so you can see the difference.");
    if (busy) {
        ImGui::SameLine(0, S(10));
        if (Button("Stop", BTN_GHOST, ImVec2(S(90), 0))) job.Cancel();
    }
    Gap(S(4));
    JobStatus(job, false);
    TimerTestResults r = GetTimerTestResults();
    if (!busy && r.kind == 1) { Gap(S(4)); DrawCompare(r); }
    else if (!busy && r.kind == 2) {
        Gap(S(4));
        DrawTune(r);
        if (r.best >= 0 && cfg.timerRes != r.rows[r.best].res) {
            if (SmallButton(Fmt("Use %s", MsText(r.rows[r.best].res).c_str()).c_str(), BTN_PRIMARY)) SetRes(cfg, r.rows[r.best].res, &changed);
        }
    } else if (!busy && !job.Finished()) {
        ImGui::PushFont(F.small);
        TextColored(col::faint, "No test yet. Results can change after driver, BIOS or Windows updates, so run it again then.");
        ImGui::PopFont();
    }
    EndCard();

    // ---- when + games side by side
    BeginCard("##twhen", HalfWidth());
    CardTitle("When it's on", nullptr, IC_BOOST);
    SectionLabel("USE IT");
    const char* modes[] = {"Always", "Only while gaming"};
    if (Segmented("mode", &cfg.timerMode, modes, 2)) { changed = true; TimerResApplyNow(); }
    ImGui::PushFont(F.small);
    TextWrappedColored(col::faint, cfg.timerMode == 1 ? "Follows Game Boost: on while Roblox, Valorant, Fortnite or a game you added "
                                                        "is running, off the rest of the time."
                                                      : "Stays on the whole time XXX-TOOLS runs, including from the tray.");
    if (cfg.timerMode == 1 && !cfg.autoBoost)
        TextWrappedColored(col::warn, "Auto Boost is off (Game Boost page), so this only turns on when you press Boost now.");
    ImGui::PopFont();
    Gap(S(6));
    if (SettingRow("bat", "Pause on battery",
                   "A faster timer wakes the CPU more often, which costs a little battery. Plugged in, it always runs.",
                   &cfg.timerBatteryPause, true, info.onBattery ? "On battery now" : nullptr, col::warn)) {
        changed = true;
        TimerResApplyNow();
    }
    if (!cfg.startWithWindows) {
        ImGui::PushFont(F.small);
        TextWrappedColored(col::warn, "Start with Windows is off (Settings), so after a restart the timer stays normal until you open XXX-TOOLS.");
        ImGui::PopFont();
    }
    EndCard(false);
    ImGui::SameLine(0, S(14));
    BeginCard("##tgames", HalfWidth());
    CardTitle("Make games use it", nullptr, IC_GAME);
    if (info.globalAvailable) {
        bool needsRestart = info.globalSet != info.globalActive;
        const char* badge = needsRestart ? "Restart needed" : info.globalActive ? "Working" : nullptr;
        ImU32 bc = needsRestart ? col::warn : col::good;
        bool g = info.globalSet;
        if (SettingRow("global", "Apply to every app and game",
                       "Windows 11 only speeds up apps that ask for a faster timer themselves. This makes the timer count for "
                       "every app and game again. Windows reads it when it starts.",
                       &g, true, badge, bc)) {
            std::string msg;
            bool ok = SetGlobalTimerRequests(g, &msg);
            Toast(ok ? Severity::Good : Severity::Warning, msg);
        }
        ImGui::PushFont(F.small);
        if (needsRestart) TextWrappedColored(col::warn, "Restart your PC to finish (Restart, not Shut down).");
        else if (cfg.timerOn && !info.globalSet)
            TextWrappedColored(col::faint, "Recommended with the timer on: without it, only games that ask for a faster timer get it.");
        ImGui::PopFont();
    } else if (info.perProcess) {
        TextWrappedColored(col::muted, "On Windows 10, a timer request only speeds up apps that ask for one. Most games do, and Windows "
                                       "then gives them the fastest value any app asked for, so they get this one too.");
        ImGui::PushFont(F.small);
        TextWrappedColored(col::faint, "The switch that makes it count for every app only exists on Windows 11.");
        ImGui::PopFont();
    } else {
        TextWrappedColored(col::muted, "On this version of Windows the timer is shared, so every app and game gets it automatically.");
    }
    EndCard();

    // ---- good to know
    BeginCard("##tinfo");
    CardTitle("Good to know", nullptr, IC_INFO);
    const char* notes[] = {
        "It won't raise your FPS on its own. It makes waits precise, which smooths frame pacing and can lower input delay in "
        "games that cap their FPS or wait between frames.",
        "It lasts while XXX-TOOLS runs. Quitting XXX-TOOLS (tray icon > Quit) gives the timer back to Windows.",
        "Settings > Undo all changes turns it off and puts the Windows 11 switch back the way it was.",
    };
    for (const char* n : notes) TextWrappedColored(col::muted, std::string("\xE2\x80\xA2  ") + n);
    EndCard();

    if (changed) MarkSettingsDirty();
}

} // namespace ui
} // namespace sp
