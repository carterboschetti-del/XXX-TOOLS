// Auto Clicker and Macros pages.
#include "pages.h"
#include "widgets.h"
#include "ui.h"
#include "../core/settings.h"
#include "../core/input.h"
#include <algorithm>
#include <cstring>

namespace sp {
namespace ui {

// ================================================================== Auto Clicker
static void HotkeyButton(int slot, int vk, int mods) {
    ImGui::PushID(slot);
    bool capturing = KeyCaptureSlot() == slot;
    std::string label = capturing ? std::string("Press a key... (Esc cancels)") : "Hotkey: " + HotkeyLabel(vk, mods);
    TextBold("%s", label.c_str());
    ImGui::SameLine();
    if (capturing) { if (SmallButton("Cancel")) CancelKeyCapture(); g_animating = true; }
    else if (SmallButton("Change")) BeginKeyCapture(slot);
    ImGui::PopID();
}

void PageClicker() {
    Settings& cfg = Cfg();
    ClickerStatus cs = GetClickerStatus();
    std::string hk = HotkeyLabel(cfg.hkClickerVk, cfg.hkClickerMods);
    PageHeader("Auto Clicker", Fmt("Clicks for you at the speed you choose. Press %s anywhere to start or stop.", hk.c_str()).c_str());
    bool changed = false;

    // ---- status + start/stop
    BeginCard("##status", 0, cs.running ? col::activeCard : 0);
    float avail = ImGui::GetContentRegionAvail().x;
    ImVec2 start = ImGui::GetCursorPos();
    ImGui::BeginGroup();
    ImGui::PushFont(F.h2);
    if (cs.picking) TextColored(col::accentHi, "Click anywhere on screen to pick the spot (right-click cancels)");
    else if (cs.countdownMs > 0) TextColored(col::warn, "Starting in %.1f s - move your mouse where you want to click", cs.countdownMs / 1000.f);
    else if (cs.running && cs.paused) TextColored(col::warn, "Paused");
    else if (cs.running) TextColored(col::accentHi, "Clicking");
    else TextColored(col::muted, "Stopped");
    ImGui::PopFont();
    if (cs.running && cs.paused) TextColored(col::warn, "%s", cs.pauseReason.c_str());
    else TextColored(col::muted, "%llu clicks%s", (unsigned long long)cs.clicks, cs.running ? Fmt("  |  %.0f per second", cs.cps).c_str() : "");
    ImGui::EndGroup();
    ImVec2 end = ImGui::GetCursorPos();
    ImGui::SetCursorPos(ImVec2(start.x + avail - S(330), start.y + S(4)));
    if (Button(Fmt("Start (%s)", hk.c_str()).c_str(), BTN_PRIMARY, ImVec2(S(160), S(44)), !cs.running)) ClickerStart(3000);
    Tooltip("Starts after 3 seconds so you can move your mouse away. The hotkey starts instantly.");
    ImGui::SameLine();
    if (Button(Fmt("Stop (%s)", hk.c_str()).c_str(), BTN_DANGER, ImVec2(S(160), S(44)), cs.running)) ClickerStop();
    ImGui::SetCursorPos(end);
    if (cs.running) g_animating = true;
    EndCard();

    // ---- interval
    BeginCard("##interval");
    CardTitle("Click interval", "How long to wait between clicks.", IC_CLOCK);
    const char* labels[] = {"hours", "mins", "secs", "milliseconds"};
    int* vals[] = {&cfg.clkHours, &cfg.clkMins, &cfg.clkSecs, &cfg.clkMs};
    int maxs[] = {99, 59, 59, 999};
    if (ImGui::BeginTable("##iv", 4, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextRow();   // labels and fields on separate rows so they line up
        for (int i = 0; i < 4; i++) { ImGui::TableSetColumnIndex(i); SectionLabel(labels[i]); }
        ImGui::TableNextRow();
        for (int i = 0; i < 4; i++) {
            ImGui::TableSetColumnIndex(i);
            changed |= StepperInt(labels[i], vals[i], 0, maxs[i], 1, -S(8));
        }
        ImGui::EndTable();
    }
    int ms = ClickerIntervalMs();
    float cps = 1000.f / ms;
    Gap(S(2));
    ImGui::PushFont(F.bold);
    if (cps >= 1) TextColored(col::accentHi, "= %s clicks per second", cps >= 10 ? Fmt("%.0f", cps).c_str() : Fmt("%.1f", cps).c_str());
    else TextColored(col::accentHi, "= one click every %.1f seconds", ms / 1000.f);
    ImGui::PopFont();
    SectionLabel("QUICK PICKS");
    struct Preset { const char* label; int ms; } presets[] = {{"Fastest (1 ms)", 1}, {"10 ms", 10}, {"50 ms", 50}, {"100 ms", 100}, {"0.5 s", 500}, {"1 s", 1000}};
    for (auto& p : presets) {
        bool sel = ms == p.ms && cfg.clkHours == 0 && cfg.clkMins == 0;
        if (SmallButton(p.label, sel ? BTN_PRIMARY : BTN_SECONDARY)) {
            cfg.clkHours = cfg.clkMins = 0;
            cfg.clkSecs = p.ms / 1000;
            cfg.clkMs = p.ms % 1000;
            changed = true;
        }
        ImGui::SameLine(0, S(6));
    }
    ImGui::NewLine();
    ImGui::PushFont(F.small);
    TextWrappedColored(col::faint, "1 ms (1,000 clicks per second) is the real limit: Windows can't time anything shorter, and a game "
                                   "only reads your mouse once per frame. Very fast clicking can also make a slow PC lag.");
    ImGui::PopFont();
    EndCard();

    // ---- options + repeat side by side
    BeginCard("##opts", HalfWidth());
    CardTitle("Click options", nullptr, IC_MOUSE);
    SectionLabel("MOUSE BUTTON");
    const char* buttons[] = {"Left", "Right", "Middle"};
    changed |= Segmented("btn", &cfg.clkButton, buttons, 3);
    SectionLabel("CLICK TYPE");
    const char* types[] = {"Single", "Double"};
    changed |= Segmented("type", &cfg.clkType, types, 2);
    SectionLabel("HOLD EACH CLICK FOR (MS)");
    changed |= StepperInt("hold", &cfg.clkHoldMs, 0, 1000, 5, S(170));
    ImGui::SameLine();
    HelpMarker("0 = instant click. Some games only notice a click if the button stays down a few milliseconds; try 10-20 if clicks get missed.");
    EndCard(false);
    ImGui::SameLine(0, S(14));
    BeginCard("##repeat", HalfWidth());
    CardTitle("Click repeat", nullptr, IC_REFRESH);
    if (ImGui::RadioButton("Repeat until stopped", cfg.clkRepeatMode == 0)) { cfg.clkRepeatMode = 0; changed = true; }
    if (ImGui::RadioButton("Repeat", cfg.clkRepeatMode == 1)) { cfg.clkRepeatMode = 1; changed = true; }
    ImGui::SameLine();
    if (cfg.clkRepeatMode != 1) ImGui::BeginDisabled();
    changed |= StepperInt("count", &cfg.clkRepeatCount, 1, 1000000, 10, S(150));
    ImGui::SameLine();
    ImGui::TextUnformatted("times");
    if (cfg.clkRepeatMode != 1) ImGui::EndDisabled();
    Gap(S(36));
    EndCard();

    // ---- position
    BeginCard("##pos");
    CardTitle("Cursor position", nullptr, IC_TARGET);
    if (ImGui::RadioButton("Wherever my mouse is", cfg.clkPosMode == 0)) { cfg.clkPosMode = 0; changed = true; }
    if (ImGui::RadioButton("Always click this spot:", cfg.clkPosMode == 1)) { cfg.clkPosMode = 1; changed = true; }
    ImGui::SameLine();
    if (cfg.clkPosMode != 1) ImGui::BeginDisabled();
    TextColored(col::muted, "X");
    ImGui::SameLine();
    changed |= StepperInt("x", &cfg.clkX, -20000, 20000, 1, S(130));
    ImGui::SameLine();
    TextColored(col::muted, "Y");
    ImGui::SameLine();
    changed |= StepperInt("y", &cfg.clkY, -20000, 20000, 1, S(130));
    if (cfg.clkPosMode != 1) ImGui::EndDisabled();
    ImGui::SameLine();
    if (SmallButton(cs.picking ? "Picking..." : "Pick on screen", BTN_PRIMARY, !cs.picking && !cs.running)) {
        StartPickLocation();
        MinimizeApp();
    }
    EndCard();

    // ---- hotkey + safety
    BeginCard("##hk");
    CardTitle("Hotkey and safety", nullptr, IC_SHIELD);
    HotkeyButton(HK_CLICKER, cfg.hkClickerVk, cfg.hkClickerMods);
    std::string prob = HotkeyProblem();
    if (!prob.empty()) TextColored(col::warn, "%s", prob.c_str());
    Gap(S(6));
    changed |= SettingRow("safety", "Safety lock for Valorant and Fortnite",
                          "Pauses the clicker and macros while Valorant or Fortnite is the active window. Riot bans accounts for "
                          "auto-clickers, and Epic says third-party tools are used at your own risk.",
                          &cfg.safetyLock, true, cfg.safetyLock ? "On" : "OFF", cfg.safetyLock ? col::good : col::bad);
    if (!cfg.safetyLock) TextColored(col::bad, "Safety lock is off: using the clicker in Valorant or Fortnite risks a ban.");
    EndCard();
    if (changed) MarkSettingsDirty();
}

// ================================================================== Macros
static std::vector<std::string> g_macroList;
static double g_lastList = -100;
static Macro g_macro;
static bool g_loaded = false;
static char g_renameBuf[64] = {0};
static bool g_renaming = false;
static int g_captureStep = -1;
static int g_spamKey = 'E';
static int g_spamMs = 100;
static bool g_spamCapture = false;
static bool g_confirmDelete = false;

void MacrosOnRecordingSaved(const std::string& name) {
    Cfg().macSelected = name;
    g_loaded = false;   // reload from disk on the next frame
    g_lastList = -100;
}

static void SaveCurrent() {
    if (!g_macro.name.empty()) SaveMacro(g_macro);
}

static void SelectMacro(const std::string& name) {
    Cfg().macSelected = name;
    MarkSettingsDirty();
    g_loaded = LoadMacro(name, g_macro);
    if (!g_loaded) g_macro = Macro();
}

static const char* StepTypeName(StepType t) {
    switch (t) {
    case StepType::KeyDown: return "Key down";
    case StepType::KeyUp: return "Key up";
    case StepType::KeyPress: return "Press key";
    case StepType::MouseDown: return "Mouse down";
    case StepType::MouseUp: return "Mouse up";
    case StepType::Click: return "Click";
    case StepType::MoveTo: return "Move mouse";
    case StepType::Scroll: return "Scroll";
    case StepType::Wait: return "Wait";
    default: return "?";
    }
}

static void StepsTable(bool locked) {
    bool dirty = false;
    int removeAt = -1, moveUp = -1, moveDown = -1;
    if (g_macro.steps.empty()) {
        TextMuted("No steps yet. Press Record and do your clicks and key presses, or add steps with the buttons below.");
    } else {
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(S(5), S(4)));
    const ImGuiStyle& st = ImGui::GetStyle();
    float rowH = ImGui::GetFrameHeight() + st.CellPadding.y * 2;
    float headH = ImGui::GetTextLineHeight() + st.CellPadding.y * 2;
    // Narrow window: keep the columns readable and scroll sideways instead of squashing them.
    float availW = ImGui::GetContentRegionAvail().x;
    float minW = S(660);
    float innerW = std::max(availW, minW);
    float tableH = std::min(S(460), headH + rowH * (float)g_macro.steps.size() + S(6) + (availW < minW ? st.ScrollbarSize : 0.f));
    if (ImGui::BeginTable("##steps", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX | ImGuiTableFlags_SizingFixedFit,
                          ImVec2(0, tableH), innerW)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, S(22));
        ImGui::TableSetupColumn("Wait (ms)", ImGuiTableColumnFlags_WidthFixed, S(70));
        ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, S(112));
        ImGui::TableSetupColumn("Key / button", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Where (x, y)", ImGuiTableColumnFlags_WidthFixed, S(140));
        ImGui::TableSetupColumn("Hold (ms)", ImGuiTableColumnFlags_WidthFixed, S(64));
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, F.icons ? S(90) : S(80));
        ImGui::PushFont(F.small);
        ImGui::TableHeadersRow();
        ImGui::PopFont();
        ImGuiListClipper clip;
        clip.Begin((int)g_macro.steps.size());
        while (clip.Step()) {
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; i++) {
                MacroStep& s = g_macro.steps[i];
                ImGui::PushID(i);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::AlignTextToFramePadding();
                TextColored(col::faint, "%d", i + 1);
                if (locked) ImGui::BeginDisabled();
                ImGui::TableSetColumnIndex(1);
                ImGui::SetNextItemWidth(-1);
                if (ImGui::InputInt("##d", &s.delayMs, 0, 0)) { s.delayMs = std::max(0, std::min(s.delayMs, 3600000)); dirty = true; }
                Tooltip("Milliseconds to wait before this step (1000 = 1 second).");
                ImGui::TableSetColumnIndex(2);
                ImGui::SetNextItemWidth(-1);
                if (ImGui::BeginCombo("##t", StepTypeName(s.type))) {
                    for (int t = 0; t < (int)StepType::COUNT; t++)
                        if (ImGui::Selectable(StepTypeName((StepType)t), (int)s.type == t)) { s.type = (StepType)t; dirty = true; }
                    ImGui::EndCombo();
                }
                ImGui::TableSetColumnIndex(3);
                bool keyStep = s.type == StepType::KeyDown || s.type == StepType::KeyUp || s.type == StepType::KeyPress;
                bool mouseStep = s.type == StepType::MouseDown || s.type == StepType::MouseUp || s.type == StepType::Click;
                if (keyStep) {
                    bool cap = g_captureStep == i && KeyCaptureSlot() == KEY_CAPTURE_GENERIC;
                    if (SmallButton(cap ? "Press a key..." : KeyName(s.key).c_str(), cap ? BTN_PRIMARY : BTN_SECONDARY)) {
                        g_captureStep = i;
                        BeginKeyCapture(KEY_CAPTURE_GENERIC);
                    }
                    Tooltip("Click, then press the key you want.");
                } else if (mouseStep) {
                    const char* btns[] = {"Left", "Right", "Middle"};
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::Combo("##b", &s.button, btns, 3)) dirty = true;
                } else if (s.type == StepType::Scroll) {
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::InputInt("##amt", &s.amount, 120, 120)) dirty = true;
                    Tooltip("120 = one notch up, -120 = one notch down.");
                } else {
                    ImGui::AlignTextToFramePadding();
                    TextColored(col::faint, "-");
                }
                ImGui::TableSetColumnIndex(4);
                if (mouseStep || s.type == StepType::MoveTo) {
                    if (s.x < 0) {
                        ImGui::AlignTextToFramePadding();
                        TextColored(col::muted, "Current spot");
                        ImGui::SameLine();
                        if (SmallButton("Set")) { s.x = 0; s.y = 0; dirty = true; }
                    } else {
                        ImGui::SetNextItemWidth(S(48));
                        if (ImGui::InputInt("##x", &s.x, 0, 0)) dirty = true;
                        ImGui::SameLine(0, S(3));
                        ImGui::SetNextItemWidth(S(48));
                        if (ImGui::InputInt("##y", &s.y, 0, 0)) dirty = true;
                        ImGui::SameLine(0, S(3));
                        if (SmallButton("Any")) { s.x = s.y = -1; dirty = true; }
                        Tooltip("Click wherever your mouse is, instead of this exact spot.");
                    }
                } else { ImGui::AlignTextToFramePadding(); TextColored(col::faint, "-"); }
                ImGui::TableSetColumnIndex(5);
                if (s.type == StepType::KeyPress || s.type == StepType::Click) {
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::InputInt("##h", &s.holdMs, 0, 0)) { s.holdMs = std::max(1, std::min(s.holdMs, 60000)); dirty = true; }
                    Tooltip("How long the key/button stays down, in milliseconds.");
                } else { ImGui::AlignTextToFramePadding(); TextColored(col::faint, "-"); }
                ImGui::TableSetColumnIndex(6);
                if (SmallButton(F.icons ? Icon(IC_UP).c_str() : "^")) moveUp = i;
                ImGui::SameLine(0, S(3));
                if (SmallButton(F.icons ? Icon(IC_DOWN).c_str() : "v")) moveDown = i;
                ImGui::SameLine(0, S(3));
                if (SmallButton(F.icons ? Icon(IC_CLOSE).c_str() : "x", BTN_DANGER)) removeAt = i;
                if (locked) ImGui::EndDisabled();
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
    }
    if (removeAt >= 0) { g_macro.steps.erase(g_macro.steps.begin() + removeAt); dirty = true; }
    if (moveUp > 0) { std::swap(g_macro.steps[moveUp], g_macro.steps[moveUp - 1]); dirty = true; }
    if (moveDown >= 0 && moveDown + 1 < (int)g_macro.steps.size()) { std::swap(g_macro.steps[moveDown], g_macro.steps[moveDown + 1]); dirty = true; }
    // Captured key for a step
    int vk = 0, mods = 0;
    if (g_captureStep >= 0 && TakeCapturedKey(KEY_CAPTURE_GENERIC, vk, mods)) {
        if (g_captureStep < (int)g_macro.steps.size()) { g_macro.steps[g_captureStep].key = vk; dirty = true; }
        g_captureStep = -1;
    }
    if (dirty) SaveCurrent();
}

void PageMacros() {
    Settings& cfg = Cfg();
    MacroStatus ms = GetMacroStatus();
    if (NowSeconds() - g_lastList > 3) { g_macroList = ListMacros(); g_lastList = NowSeconds(); }
    if (!g_loaded && !cfg.macSelected.empty()) SelectMacro(cfg.macSelected);
    if (g_loaded && g_macro.name != cfg.macSelected && !cfg.macSelected.empty()) SelectMacro(cfg.macSelected);   // hotkey recording
    std::string play = HotkeyLabel(cfg.hkMacroPlayVk, cfg.hkMacroPlayMods), rec = HotkeyLabel(cfg.hkMacroRecVk, cfg.hkMacroRecMods);
    PageHeader("Macros", Fmt("Record a set of clicks and key presses once, then replay it. %s = play/stop, %s = record/stop.",
                             play.c_str(), rec.c_str()).c_str());
    bool changed = false;
    bool locked = ms.recording || ms.playing;

    // ---- left column: list + key spam
    float leftW = S(268);
    ImGui::BeginGroup();
    BeginCard("##list", leftW);
    CardTitle("Your macros", nullptr, IC_KEYBOARD);
    if (g_macroList.empty()) TextMuted("None yet.");
    for (auto& name : g_macroList) {
        bool sel = name == cfg.macSelected;
        ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0, 0.5f));
        if (ImGui::Selectable(name.c_str(), sel, 0, ImVec2(0, S(30))) && !locked) { SelectMacro(name); g_renaming = false; }
        ImGui::PopStyleVar();
    }
    Gap(S(4));
    if (SmallButton("New", BTN_PRIMARY, !locked)) {
        Macro m;
        m.name = UniqueMacroName("My macro");
        SaveMacro(m);
        g_lastList = -100;
        SelectMacro(m.name);
    }
    ImGui::SameLine(0, S(6));
    if (SmallButton("Rename", BTN_SECONDARY, g_loaded && !locked)) {
        g_renaming = true;
        snprintf(g_renameBuf, sizeof(g_renameBuf), "%s", g_macro.name.c_str());
    }
    ImGui::SameLine(0, S(6));
    if (SmallButton("Delete", BTN_DANGER, g_loaded && !locked)) g_confirmDelete = true;
    if (g_renaming) {
        ImGui::SetNextItemWidth(-1);
        bool enter = ImGui::InputText("##rn", g_renameBuf, sizeof(g_renameBuf), ImGuiInputTextFlags_EnterReturnsTrue);
        if (SmallButton("Save name", BTN_PRIMARY) || enter) {
            std::string to = Trim(g_renameBuf);
            if (!to.empty() && RenameMacro(g_macro.name, to)) {
                g_lastList = -100;
                g_renaming = false;
                SelectMacro(to);
            } else Toast(Severity::Warning, "That name is taken or not allowed.");
        }
        ImGui::SameLine();
        if (SmallButton("Cancel")) g_renaming = false;
    }
    EndCard();

    BeginCard("##spam", leftW);
    CardTitle("Quick key spam", "Makes a macro that presses one key over and over.", IC_REFRESH);
    SectionLabel("KEY");
    bool cap = g_spamCapture && KeyCaptureSlot() == KEY_CAPTURE_GENERIC;
    if (SmallButton(cap ? "Press a key..." : KeyName(g_spamKey).c_str(), cap ? BTN_PRIMARY : BTN_SECONDARY)) {
        g_spamCapture = true;
        g_captureStep = -1;
        BeginKeyCapture(KEY_CAPTURE_GENERIC);
    }
    int vk = 0, mods = 0;
    if (g_spamCapture && g_captureStep < 0 && TakeCapturedKey(KEY_CAPTURE_GENERIC, vk, mods)) { g_spamKey = vk; g_spamCapture = false; }
    SectionLabel("EVERY (MS)");
    StepperInt("spamms", &g_spamMs, 10, 600000, 10, -1);
    if (SmallButton("Create spam macro", BTN_PRIMARY, !locked)) {
        Macro m;
        m.name = UniqueMacroName("Spam " + KeyName(g_spamKey));
        MacroStep s;
        s.type = StepType::KeyPress;
        s.key = g_spamKey;
        s.holdMs = std::min(30, std::max(1, g_spamMs / 2));
        s.delayMs = std::max(1, g_spamMs - s.holdMs);
        m.steps.push_back(s);
        SaveMacro(m);
        g_lastList = -100;
        SelectMacro(m.name);
        cfg.macRepeatMode = 1;
        changed = true;
        Toast(Severity::Good, "Created \"" + m.name + "\". Press Play to start.");
    }
    EndCard(false);
    ImGui::EndGroup();
    ImGui::SameLine(0, S(14));

    // ---- right column: editor
    ImGui::BeginGroup();
    BeginCard("##editor");
    if (!g_loaded) {
        CardTitle("No macro selected", "Press New (or Quick key spam) to make one.");
        EndCard(false);
        ImGui::EndGroup();
        if (changed) MarkSettingsDirty();
        return;
    }
    CardTitle(g_macro.name.c_str(), Fmt("%d steps", (int)g_macro.steps.size()).c_str(), IC_EDIT);

    // Record / play controls
    if (ms.recording) {
        if (Button(Fmt("Stop recording (%s)", rec.c_str()).c_str(), BTN_DANGER)) {
            Macro r;
            if (MacroStopRecording(r)) {
                g_macro.steps = r.steps;
                SaveCurrent();
                Toast(Severity::Good, Fmt("Recorded %d steps", (int)r.steps.size()));
            }
        }
        ImGui::SameLine();
        Dot(col::bad, S(5));
        ImGui::SameLine();
        TextColored(col::bad, "Recording... %d events. Switch to your game and do your moves.", ms.recordedSteps);
        g_animating = true;
    } else if (ms.playing) {
        if (Button(Fmt("Stop (%s)", play.c_str()).c_str(), BTN_DANGER)) MacroStop();
        ImGui::SameLine();
        if (ms.paused) TextColored(col::warn, "%s", ms.pauseReason.c_str());
        else TextColored(col::accentHi, "Playing step %d of %d%s", ms.step, ms.steps,
                         ms.loops ? Fmt("  |  round %d of %d", ms.loop, ms.loops).c_str() : Fmt("  |  round %d", ms.loop).c_str());
        g_animating = true;
    } else {
        if (Button(Fmt("Record (%s)", rec.c_str()).c_str(), BTN_DANGER)) MacroStartRecording(cfg.macRecordMoves);
        Tooltip("Records what you do in OTHER windows. Your old steps are replaced when you stop.");
        ImGui::SameLine();
        if (Button(Fmt("Play (%s)", play.c_str()).c_str(), BTN_PRIMARY, ImVec2(0, 0), !g_macro.steps.empty())) {
            SaveCurrent();
            MacroPlay(g_macro, cfg.macRepeatMode, cfg.macRepeatCount, cfg.macSpeed);
        }
    }
    Gap(S(4));
    // Playback options
    if (ImGui::RadioButton("Play", cfg.macRepeatMode == 0)) { cfg.macRepeatMode = 0; changed = true; }
    ImGui::SameLine();
    if (cfg.macRepeatMode != 0) ImGui::BeginDisabled();
    changed |= StepperInt("rc", &cfg.macRepeatCount, 1, 100000, 1, S(130));
    if (cfg.macRepeatMode != 0) ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextUnformatted("times");
    ImGui::SameLine(0, S(24));
    if (ImGui::RadioButton("Repeat until stopped", cfg.macRepeatMode == 1)) { cfg.macRepeatMode = 1; changed = true; }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Speed");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(S(220));
    changed |= ImGui::SliderFloat("##speed", &cfg.macSpeed, 0.25f, 4.f, "%.2fx");
    ImGui::SameLine(0, S(24));
    changed |= ImGui::Checkbox("Record mouse movement", &cfg.macRecordMoves);
    Tooltip("Off: only clicks, scrolls and keys are recorded (cleaner and smaller). On: the cursor path is recorded too.");
    Gap(S(6));

    StepsTable(locked);
    Gap(S(4));
    auto addStep = [&](StepType t) {
        MacroStep s;
        s.type = t;
        s.delayMs = t == StepType::Wait ? 1000 : 100;
        s.key = 'E';
        s.holdMs = 30;
        g_macro.steps.push_back(s);
        SaveCurrent();
    };
    if (!locked) {
        SectionLabel("ADD A STEP");
        if (SmallButton("+ Press key")) addStep(StepType::KeyPress);
        ImGui::SameLine(0, S(6));
        if (SmallButton("+ Click")) addStep(StepType::Click);
        ImGui::SameLine(0, S(6));
        if (SmallButton("+ Wait")) addStep(StepType::Wait);
        ImGui::SameLine(0, S(6));
        if (SmallButton("+ Move mouse")) { addStep(StepType::MoveTo); g_macro.steps.back().x = 0; g_macro.steps.back().y = 0; SaveCurrent(); }
        ImGui::SameLine(0, S(6));
        if (SmallButton("+ Scroll")) addStep(StepType::Scroll);
        ImGui::SameLine(0, S(6));
        if (SmallButton("Clear all", BTN_DANGER, !g_macro.steps.empty())) { g_macro.steps.clear(); SaveCurrent(); }
    }
    Gap(S(4));
    ImGui::PushFont(F.small);
    TextWrappedColored(col::faint, Cfg().safetyLock ? "Safety lock is on: macros pause while Valorant or Fortnite is the active window."
                                                    : "Safety lock is OFF (Auto Clicker page). Macros in Valorant or Fortnite risk a ban.");
    ImGui::PopFont();
    EndCard(false);
    ImGui::EndGroup();

    if (g_confirmDelete) { ImGui::OpenPopup("Delete macro?"); g_confirmDelete = false; }
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(24), S(20)));
    if (ImGui::BeginPopupModal("Delete macro?", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
        TextBold("Delete \"%s\"?", g_macro.name.c_str());
        TextMuted("This can't be undone.");
        if (Button("Delete", BTN_DANGER)) {
            DeleteMacro(g_macro.name);
            g_macro = Macro();
            g_loaded = false;
            cfg.macSelected.clear();
            g_lastList = -100;
            changed = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (Button("Cancel", BTN_SECONDARY)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if (changed) MarkSettingsDirty();
}

} // namespace ui
} // namespace sp
