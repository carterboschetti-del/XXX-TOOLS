// Shaders page: screen color filters for games (presets on the left, sliders on the right).
#include "pages.h"
#include "widgets.h"
#include "theme.h"
#include "ui.h"
#include "../core/settings.h"
#include "../core/shader.h"
#include "../core/input.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace sp {
namespace ui {

namespace {

ShaderState g_st;
bool g_loaded = false;
bool g_previewing = false;     // a slider is being dragged: changes are shown live, saved on release
double g_lastPreview = 0;
bool g_comparing = false;
bool g_showRgb = false;
double g_lastSync = -100;
char g_newName[64] = "";
std::string g_deleteName;
bool g_openSave = false, g_openDelete = false;

void Commit(bool sync) {
    SaveShaderState(g_st);
    if (sync) { ShaderSync(); g_lastSync = NowSeconds(); }
}

void TurnOn() {
    g_st.enabled = true;
    g_st.used = true;
    Commit(true);
}

void UsePreset(const ShaderPreset& p) {
    g_st.preset = p.name;
    g_st.params = p.p;
    if (!g_st.enabled) TurnOn();
    else Commit(false);
}

std::string ValueText(const ShaderSlider& sl, float v) {
    if (sl.maxV > 2) return Fmt("%.0f\xC2\xB0", v);   // degrees
    if (std::fabs(v) < 0.005f) return "0.00";
    return Fmt("%+.2f", v);
}

// Track colors for the special sliders (hue wheel, temperature, tint); empty = plain track.
std::vector<unsigned> TrackGradient(const ShaderSlider& sl) {
    if (!strcmp(sl.key, "hu")) return {0xFF0000, 0xFFFF00, 0x00FF00, 0x00FFFF, 0x0000FF, 0xFF00FF, 0xFF0000};
    if (!strcmp(sl.key, "tp")) return {0x60A5FA, 0xE5E7EB, 0xFB923C};
    if (!strcmp(sl.key, "tn")) return {0x22C55E, 0xE5E7EB, 0xD946EF};
    return {};
}

// One slider row: name, reset, value box, then a wide track. Returns true when the value changed;
// *released is set when the user lets go after dragging.
bool DrawShaderSlider(const ShaderSlider& sl, float* v, bool* released) {
    *released = false;
    ImGui::PushID(sl.key);
    float avail = ImGui::GetContentRegionAvail().x;
    bool changed = false;
    bool atDefault = sl.maxV > 2 ? (*v < 0.5f || *v > 359.5f) : std::fabs(*v) < 0.005f;
    ImU32 c = sl.color ? col::rgb(sl.color) : col::accent;

    // ---- header: label (help on hover), reset, value
    ImVec2 rowStart = ImGui::GetCursorPos(), rowScreen = ImGui::GetCursorScreenPos();
    ImGui::PushFont(F.bold);
    ImGui::TextUnformatted(sl.label);
    ImGui::PopFont();
    Tooltip(sl.help);
    std::string val = ValueText(sl, *v);
    ImGui::PushFont(F.small);
    ImVec2 vs = ImGui::CalcTextSize(val.c_str());
    ImGui::PopFont();
    float boxW = std::max(S(54), vs.x + S(16)), boxH = ImGui::GetTextLineHeight() + S(2);
    ImVec2 boxA(rowScreen.x + avail - boxW, rowScreen.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(boxA, ImVec2(boxA.x + boxW, boxA.y + boxH), atDefault ? col::frame : WithAlpha(c, 0.16f), S(6));
    ImGui::PushFont(F.small);
    dl->AddText(ImVec2(boxA.x + (boxW - vs.x) * 0.5f, boxA.y + (boxH - vs.y) * 0.5f), atDefault ? col::faint : col::text, val.c_str());
    ImGui::PopFont();
    if (!atDefault) {
        ImGui::SameLine();
        ImGui::SetCursorPosX(rowStart.x + avail - boxW - S(30));
        ImGui::PushStyleColor(ImGuiCol_Text, col::faint);
        ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, col::hover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, col::hover);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(4), 0));
        std::string undo = F.icons ? Icon(IC_UNDO) : std::string("x");
        if (ImGui::Button((undo + "##reset").c_str())) { *v = 0; changed = true; *released = true; }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(4);
        Tooltip("Back to 0");
    }

    // ---- track
    float h = S(22), pad = S(9);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##track", ImVec2(avail, h));
    bool active = ImGui::IsItemActive(), hovered = ImGui::IsItemHovered();
    if (hovered || active) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    float x0 = p.x + pad, x1 = p.x + avail - pad;
    if (active) {
        float t = std::max(0.f, std::min(1.f, (ImGui::GetIO().MousePos.x - x0) / std::max(1.f, x1 - x0)));
        float nv = sl.minV + t * (sl.maxV - sl.minV);
        nv = sl.maxV > 2 ? std::round(nv) : std::round(nv * 100.f) / 100.f;
        if (sl.maxV > 2 && nv >= 360.f) nv = 359.f;
        if (nv != *v) { *v = nv; changed = true; }
    }
    if (hovered && ImGui::IsMouseDoubleClicked(0)) { *v = 0; changed = true; *released = true; }
    if (ImGui::IsItemDeactivated()) *released = true;

    float cy = p.y + h * 0.5f, th = S(5);
    auto xOf = [&](float value) { return x0 + (value - sl.minV) / (sl.maxV - sl.minV) * (x1 - x0); };
    std::vector<unsigned> grad = TrackGradient(sl);
    if (!grad.empty()) {
        float segW = (x1 - x0) / (grad.size() - 1);
        for (size_t i = 0; i + 1 < grad.size(); i++) {
            ImU32 ca = col::rgb(grad[i], 200), cb = col::rgb(grad[i + 1], 200);
            dl->AddRectFilledMultiColor(ImVec2(x0 + segW * i, cy - th * 0.5f), ImVec2(x0 + segW * (i + 1), cy + th * 0.5f), ca, cb, cb, ca);
        }
    } else {
        dl->AddRectFilled(ImVec2(x0, cy - th * 0.5f), ImVec2(x1, cy + th * 0.5f), col::btn, th * 0.5f);
        float from = sl.minV < 0 ? xOf(0) : x0, to = xOf(*v);
        if (std::fabs(to - from) > 0.5f)
            dl->AddRectFilled(ImVec2(std::min(from, to), cy - th * 0.5f), ImVec2(std::max(from, to), cy + th * 0.5f), c, th * 0.5f);
        if (sl.minV < 0) dl->AddRectFilled(ImVec2(xOf(0) - S(1), cy - S(5)), ImVec2(xOf(0) + S(1), cy + S(5)), col::faint);
    }
    float kx = xOf(*v), kr = (active || hovered) ? S(8) : S(7);
    ImU32 knob = c;
    if (!grad.empty()) {
        float rgb[3] = {0, 0, 0};
        if (!strcmp(sl.key, "hu")) ImGui::ColorConvertHSVtoRGB(*v / 360.f, 1.f, 1.f, rgb[0], rgb[1], rgb[2]);
        else { rgb[0] = rgb[1] = rgb[2] = 0.9f; }
        knob = ImGui::ColorConvertFloat4ToU32(ImVec4(rgb[0], rgb[1], rgb[2], 1.f));
    }
    dl->AddCircleFilled(ImVec2(kx, cy), kr + S(2), col::white, 24);
    dl->AddCircleFilled(ImVec2(kx, cy), kr, knob, 24);
    Gap(S(4));
    ImGui::PopID();
    if (changed) g_animating = true;
    return changed;
}

// One row in the preset list.
bool PresetRow(const std::string& name, bool selected, bool edited, bool deletable, bool* deleteClicked) {
    ImGui::PushID(name.c_str());
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x, h = S(34);
    ImGui::SetNextItemAllowOverlap();
    bool clicked = ImGui::InvisibleButton("##row", ImVec2(w, h));
    bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (selected) {
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col::accentSoft, S(8));
        dl->AddRectFilled(ImVec2(p.x, p.y + S(8)), ImVec2(p.x + S(3), p.y + h - S(8)), col::accent, S(2));
    } else if (hovered) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col::hover, S(8));
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    dl->AddCircleFilled(ImVec2(p.x + S(14), p.y + h * 0.5f), S(3), selected ? col::accent : col::faint, 12);
    ImGui::PushFont(selected ? F.bold : F.body);
    ImVec2 ts = ImGui::CalcTextSize(name.c_str());
    dl->AddText(ImVec2(p.x + S(26), p.y + (h - ts.y) * 0.5f), selected || hovered ? col::text : col::muted, name.c_str());
    ImGui::PopFont();
    if (edited) {
        ImGui::PushFont(F.small);
        ImVec2 es = ImGui::CalcTextSize("edited");
        dl->AddText(ImVec2(p.x + S(26) + ts.x + S(8), p.y + (h - es.y) * 0.5f + S(1)), col::faint, "edited");
        ImGui::PopFont();
    }
    if (deletable && (hovered || selected)) {
        float bw = S(26);
        ImGui::SetCursorScreenPos(ImVec2(p.x + w - bw - S(4), p.y + (h - bw) * 0.5f));
        if (ImGui::InvisibleButton("##del", ImVec2(bw, bw))) { *deleteClicked = true; clicked = false; }
        bool dh = ImGui::IsItemHovered();
        ImVec2 c(p.x + w - bw * 0.5f - S(4), p.y + h * 0.5f);
        if (dh) dl->AddCircleFilled(c, bw * 0.5f, col::dangerBg, 16);
        float k = S(4.5f);
        dl->AddLine(ImVec2(c.x - k, c.y - k), ImVec2(c.x + k, c.y + k), dh ? col::bad : col::faint, S(1.6f));
        dl->AddLine(ImVec2(c.x - k, c.y + k), ImVec2(c.x + k, c.y - k), dh ? col::bad : col::faint, S(1.6f));
        if (dh) Tooltip("Delete this preset");
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h));
        ImGui::Dummy(ImVec2(w, 0));
    }
    ImGui::PopID();
    return clicked;
}

// Strips of known colors, so the effect is easy to see (they change with the shader like the rest of the screen).
void ColorTestStrip() {
    float w = ImGui::GetContentRegionAvail().x, h = S(12);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const unsigned hue[] = {0xFF0000, 0xFFFF00, 0x00FF00, 0x00FFFF, 0x0000FF, 0xFF00FF, 0xFF0000};
    float seg = w / 6.f;
    for (int i = 0; i < 6; i++)
        dl->AddRectFilledMultiColor(ImVec2(p.x + seg * i, p.y), ImVec2(p.x + seg * (i + 1), p.y + h), col::rgb(hue[i]), col::rgb(hue[i + 1]),
                                    col::rgb(hue[i + 1]), col::rgb(hue[i]));
    dl->AddRectFilledMultiColor(ImVec2(p.x, p.y + h + S(4)), ImVec2(p.x + w, p.y + 2 * h + S(4)), col::rgb(0x000000), col::rgb(0xFFFFFF),
                                col::rgb(0xFFFFFF), col::rgb(0x000000));
    const unsigned sw[] = {0x0B0B0D, 0x1E1B18, 0x3A2E26, 0xC68863, 0xE8B796, 0x4F7A2B, 0x2E5E8A, 0x87BEEB, 0xB33A2E, 0xE0C341};
    float sw0 = w / 10.f;
    for (int i = 0; i < 10; i++)
        dl->AddRectFilled(ImVec2(p.x + sw0 * i, p.y + 2 * h + S(8)), ImVec2(p.x + sw0 * (i + 1) - S(2), p.y + 3 * h + S(8)), col::rgb(sw[i]));
    ImGui::Dummy(ImVec2(w, 3 * h + S(8)));
}

bool GoodHotkey(int vk, int mods) {
    bool fkey = vk >= 0x70 && vk <= 0x87;   // F1..F24
    return vk && (fkey || (mods & (kModCtrl | kModAlt)));
}

void HotkeyRow(const char* name, int slot, int* vk, int* mods) {
    ImGui::PushID(slot);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(name);
    ImGui::SameLine(S(200));
    bool capturing = KeyCaptureSlot() == slot;
    ImGui::AlignTextToFramePadding();
    TextBold("%s", capturing ? "Press keys... (Esc cancels)" : (*vk ? HotkeyLabel(*vk, *mods).c_str() : "None"));
    ImGui::SameLine(S(420));
    if (capturing) {
        if (SmallButton("Cancel")) CancelKeyCapture();
        g_animating = true;
    } else {
        if (SmallButton("Change")) BeginKeyCapture(slot);
        ImGui::SameLine();
        if (*vk && SmallButton("Clear", BTN_GHOST)) { *vk = 0; *mods = 0; Commit(false); }
    }
    int cvk = 0, cmods = 0;
    if (TakeCapturedKey(slot, cvk, cmods)) {
        if (GoodHotkey(cvk, cmods)) { *vk = cvk; *mods = cmods; Commit(false); }
        else Toast(Severity::Warning, "Use Ctrl or Alt with that key (or an F key), so it doesn't get in the way when you type.");
    }
    ImGui::PopID();
}

} // namespace

void PageShaders() {
    if (!g_loaded || ShaderStateChangedOutside()) {
        if (!g_previewing) { g_st = LoadShaderState(); g_loaded = true; }
    }
    ShaderHostInfo info = GetShaderHostInfo();
    PageHeader("Shaders", "Make games brighter and more colorful by changing your screen's colors. Works in every game, and keeps "
                          "working when XXX-TOOLS is closed. Move any slider to see it live.");

    // ================================================================ on/off bar
    BeginCard("##bar", 0, g_st.enabled ? col::activeCard : 0);
    {
        float avail = ImGui::GetContentRegionAvail().x;
        ImVec2 start = ImGui::GetCursorPos();
        bool on = g_st.enabled;
        ImGui::SetCursorPosY(start.y + S(6));
        if (Toggle("##shaderOn", &on)) {
            if (on) TurnOn();
            else { g_st.enabled = false; Commit(false); }
        }
        ImGui::SameLine(0, S(14));
        ImGui::SetCursorPosY(start.y);
        ImGui::BeginGroup();
        ImGui::PushFont(F.h2);
        if (g_st.enabled) TextColored(col::accentHi, "Shader is ON");
        else TextColored(col::text, "Shader is OFF");
        ImGui::PopFont();
        std::string sub;
        if (!g_st.enabled) sub = "Turn it on, pick a preset or move a slider. Your screen goes back to normal when it's off.";
        else if (!info.showing.empty()) sub = "Showing: " + info.showing;
        else if (g_st.onlyInGames) sub = "Waiting for a game (it's set to work only while you play).";
        else sub = "Starting...";
        TextColored(col::muted, "%s", sub.c_str());
        ImGui::EndGroup();

        // right side: compare + reset
        float bw = S(150);
        ImGui::SetCursorPos(ImVec2(start.x + avail - bw * 2 - S(10), start.y + S(4)));
        bool canCompare = g_st.enabled && info.running;
        Button("Hold to compare", BTN_SECONDARY, ImVec2(bw, 0), canCompare);
        bool holding = canCompare && ImGui::IsItemActive();
        if (holding && !g_comparing) { g_comparing = true; ShaderLivePreview(ShaderParams(), false); }
        else if (!holding && g_comparing) { g_comparing = false; ShaderEndLivePreview(); }
        if (holding) g_animating = true;
        Tooltip("Shows your normal colors while you hold the button.");
        ImGui::SameLine(0, S(10));
        if (Button("Reset sliders", BTN_GHOST, ImVec2(bw, 0), !ParamsAreNeutral(g_st.params))) {
            g_st.params = ShaderParams();
            g_st.preset.clear();
            Commit(false);
        }
        ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), start.y + S(52)));
        Gap(S(2));
        ImGui::PushFont(F.small);
        std::string keys = "Hotkeys work anywhere, even in games: ";
        keys += g_st.hkToggleVk ? HotkeyLabel(g_st.hkToggleVk, g_st.hkToggleMods) + " turns it on or off" : std::string("no on/off key set");
        if (g_st.hkNextVk) keys += ", " + HotkeyLabel(g_st.hkNextVk, g_st.hkNextMods) + " switches to the next preset";
        TextWrappedColored(col::faint, keys + ".");
        ImGui::PopFont();
        if (g_st.used && !info.running && NowSeconds() - g_lastSync > 5) {
            Gap(S(2));
            TextColored(col::warn, "The background shader helper isn't running.");
            ImGui::SameLine();
            if (SmallButton("Start it")) { ShaderSync(); g_lastSync = NowSeconds(); }
        }
        for (auto& pr : info.problems) TextWrappedColored(col::warn, pr);
        if (info.restartForStrongChanges)
            TextWrappedColored(col::tip, "Windows limits strong brightness and gamma changes until your PC restarts once after "
                                         "turning Shaders on for the first time. A softer version is used until then.");
    }
    EndCard();

    // ================================================================ presets (left) + sliders (right)
    float full = ImGui::GetContentRegionAvail().x;
    float leftW = std::max(S(220), std::min(S(270), full * 0.26f));

    BeginCard("##presets", leftW);
    CardTitle("Presets", nullptr, IC_SAVE);
    const ShaderPreset* cur = FindShaderPreset(g_st, g_st.preset);
    bool edited = cur && !SameParams(cur->p, g_st.params);
    SectionLabel("READY-MADE");
    for (auto& p : BuiltInShaderPresets()) {
        bool sel = cur && IEquals(cur->name, p.name);
        bool del = false;
        if (PresetRow(p.name, sel, sel && edited, false, &del)) UsePreset(p);
    }
    Gap(S(6));
    SectionLabel("YOURS");
    if (g_st.userPresets.empty()) {
        ImGui::PushFont(F.small);
        TextWrappedColored(col::faint, "Set the sliders the way you like, then save them here.");
        ImGui::PopFont();
    }
    for (size_t i = 0; i < g_st.userPresets.size(); i++) {
        ShaderPreset p = g_st.userPresets[i];
        bool sel = cur && IEquals(cur->name, p.name);
        bool del = false;
        if (PresetRow(p.name, sel, sel && edited, true, &del)) UsePreset(p);
        if (del) { g_deleteName = p.name; g_openDelete = true; }
    }
    Gap(S(8));
    if (Button("Save as new preset", BTN_PRIMARY, ImVec2(-1, 0))) {
        std::string suggestion = UniquePresetName(g_st, cur && !cur->builtIn ? cur->name : std::string("My preset"));
        snprintf(g_newName, sizeof(g_newName), "%s", suggestion.c_str());
        g_openSave = true;
    }
    if (cur && !cur->builtIn && edited) {
        Gap(S(2));
        if (Button(("Save changes to " + cur->name).c_str(), BTN_SECONDARY, ImVec2(-1, 0))) {
            for (auto& u : g_st.userPresets) if (IEquals(u.name, cur->name)) u.p = g_st.params;
            Commit(false);
            Toast(Severity::Good, "Saved " + g_st.preset);
        }
    }
    Gap(S(4));
    if (SmallButton("Copy code")) {
        ShaderPreset share;
        share.name = g_st.preset.empty() ? std::string("My preset") : g_st.preset;
        share.p = g_st.params;
        ImGui::SetClipboardText(PresetCode(share).c_str());
        Toast(Severity::Good, "Preset code copied. Paste it to a friend - they click Paste code to add it.");
    }
    Tooltip("Copies the current sliders as a short code you can share.");
    ImGui::SameLine();
    if (SmallButton("Paste code")) {
        const char* clip = ImGui::GetClipboardText();
        ShaderPreset in;
        if (clip && PresetFromCode(clip, &in)) {
            in.name = UniquePresetName(g_st, in.name);
            in.builtIn = false;
            g_st.userPresets.push_back(in);
            UsePreset(in);
            Toast(Severity::Good, "Added preset " + in.name);
        } else Toast(Severity::Warning, "Copy a preset code first (it starts with XXT1).");
    }
    EndCard(false);

    ImGui::SameLine(0, S(14));
    BeginCard("##adjust", full - leftW - S(14));
    {
        std::string title = g_st.preset.empty() ? std::string("Your settings") : g_st.preset + (edited ? " (edited)" : "");
        CardTitle(title.c_str(), nullptr, IC_SHADER);
        ImGui::PushFont(F.small);
        TextColored(col::faint, "COLOR TEST - watch these change as you move the sliders");
        ImGui::PopFont();
        ColorTestStrip();
        Gap(S(10));
        bool anyChange = false, anyRelease = false;
        int lastGroup = -1;
        for (auto& sl : ShaderSliders()) {
            if (sl.group == SG_RGB && !g_showRgb) continue;
            if (sl.group != lastGroup) {
                if (lastGroup >= 0) Gap(S(6));
                SectionLabel(sl.group == SG_BASIC ? "BASIC" : sl.group == SG_COLOR ? "COLOR" : "RGB CHANNELS");
                Gap(S(2));
                lastGroup = sl.group;
            }
            bool released = false;
            if (DrawShaderSlider(sl, &(g_st.params.*sl.field), &released)) anyChange = true;
            if (released) anyRelease = true;
        }
        Gap(S(4));
        if (SmallButton(g_showRgb ? "Hide RGB channels" : "Show RGB channels", BTN_GHOST)) g_showRgb = !g_showRgb;
        if (anyChange) {
            if (!g_st.enabled) TurnOn();   // moving a slider turns the shader on, so you see what it does
            g_previewing = true;
            double now = NowSeconds();
            if (now - g_lastPreview > 0.04) { ShaderLivePreview(g_st.params, true); g_lastPreview = now; }
        }
        if (anyRelease) {
            g_previewing = false;
            Commit(false);   // saves and the background process shows the saved state again
        }
    }
    EndCard();

    // ================================================================ options
    BeginCard("##options");
    CardTitle("Options", nullptr, IC_SETTINGS);
    if (SettingRow("##keep", "Keep working when XXX-TOOLS is closed",
                   "A tiny background helper keeps your colors and hotkeys working. It uses almost no memory or CPU.",
                   &g_st.keepRunning))
        Commit(true);
    if (SettingRow("##startwin", "Turn on by itself after a restart",
                   "Your shader comes back when you sign in to Windows, even if you don't open XXX-TOOLS.", &g_st.startWithWindows,
                   g_st.keepRunning))
        Commit(true);
    if (SettingRow("##games", "Only while a game is running",
                   "Normal colors on the desktop. The shader turns on when Roblox, Valorant, Fortnite or a game you added in "
                   "Settings is running.",
                   &g_st.onlyInGames))
        Commit(false);
    Gap(S(6));
    TextBold("Preset for each game");
    TextMuted("Switch to a different preset automatically while that game runs.");
    Gap(S(2));
    for (int i = 0; i < kShaderGames; i++) {
        ImGui::PushID(i);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(ShaderGameName(i));
        ImGui::SameLine(S(200));
        ImGui::SetNextItemWidth(S(220));
        std::string preview = g_st.gamePreset[i].empty() ? std::string("Same as now") : g_st.gamePreset[i];
        if (ImGui::BeginCombo("##gp", preview.c_str())) {
            if (ImGui::Selectable("Same as now", g_st.gamePreset[i].empty())) { g_st.gamePreset[i].clear(); Commit(false); }
            for (auto& n : AllShaderPresetNames(g_st))
                if (ImGui::Selectable(n.c_str(), IEquals(n, g_st.gamePreset[i]))) { g_st.gamePreset[i] = n; Commit(false); }
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }
    Gap(S(8));
    TextBold("Hotkeys");
    Gap(S(2));
    HotkeyRow("Turn on / off", HK_SHADER_TOGGLE, &g_st.hkToggleVk, &g_st.hkToggleMods);
    HotkeyRow("Next preset", HK_SHADER_NEXT, &g_st.hkNextVk, &g_st.hkNextMods);
    EndCard();

    // ================================================================ good to know
    BeginCard("##info");
    CardTitle("Good to know", nullptr, IC_INFO);
    const char* tips[] = {
        "Works in windowed and borderless fullscreen. In exclusive fullscreen only the Basic sliders, Temperature, Tint and RGB "
        "work - set the game to borderless / windowed fullscreen to use Saturation, Vibrance and Hue too.",
        "Saturation, Vibrance and Hue make Windows draw the screen through its desktop compositor, which can cost a tiny bit "
        "of FPS. Everything else is done by your graphics card's color table and is free.",
        "It doesn't touch your games: it changes the screen's colors, like your monitor's own color settings. Still, check "
        "a game's rules if you're unsure.",
        "Turn HDR off in Windows display settings for the best results. Night light or other color apps can fight with "
        "the shader; XXX-TOOLS puts your colors back if something changes them.",
        "Your normal colors come back as soon as you turn the shader off.",
    };
    for (const char* t : tips) {
        ImGui::PushStyleColor(ImGuiCol_Text, col::accent);
        ImGui::TextUnformatted("\xE2\x80\xA2");
        ImGui::PopStyleColor();
        ImGui::SameLine(0, S(8));
        TextWrappedColored(col::muted, t);
    }
    EndCard();

    // ================================================================ dialogs
    if (g_openSave) { ImGui::OpenPopup("Save preset"); g_openSave = false; }
    if (g_openDelete) { ImGui::OpenPopup("Delete preset?"); g_openDelete = false; }
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(S(420), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(24), S(20)));
    if (ImGui::BeginPopupModal("Save preset", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize)) {
        TextMuted("Name your preset:");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        bool enter = ImGui::InputText("##name", g_newName, sizeof(g_newName), ImGuiInputTextFlags_EnterReturnsTrue);
        Gap(S(6));
        std::string clean = SanitizePresetName(g_newName);
        bool exists = FindShaderPreset(g_st, clean) != nullptr;
        if (exists) TextColored(col::warn, "That name is taken. Pick another.");
        if ((Button("Save", BTN_PRIMARY, ImVec2(0, 0), !clean.empty() && !exists) || (enter && !clean.empty() && !exists))) {
            ShaderPreset p;
            p.name = clean;
            p.p = g_st.params;
            g_st.userPresets.push_back(p);
            g_st.preset = clean;
            Commit(false);
            Toast(Severity::Good, "Saved preset " + clean);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (Button("Cancel", BTN_SECONDARY)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(S(420), 0));
    if (ImGui::BeginPopupModal("Delete preset?", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize)) {
        TextWrappedColored(col::text, "Delete \"" + g_deleteName + "\"? This can't be undone.");
        Gap(S(6));
        if (Button("Delete", BTN_DANGER)) {
            auto& v = g_st.userPresets;
            v.erase(std::remove_if(v.begin(), v.end(), [](const ShaderPreset& p) { return IEquals(p.name, g_deleteName); }), v.end());
            for (auto& gp : g_st.gamePreset) if (IEquals(gp, g_deleteName)) gp.clear();
            if (IEquals(g_st.preset, g_deleteName)) g_st.preset.clear();
            Commit(false);
            Toast(Severity::Good, "Deleted " + g_deleteName);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (Button("Cancel", BTN_SECONDARY)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

} // namespace ui
} // namespace sp
