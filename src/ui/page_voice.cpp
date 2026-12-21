// Voice Changer page (Tools).
#include "pages.h"
#include "widgets.h"
#include "ui.h"
#include "../core/settings.h"
#include "../core/voice.h"
#include "../core/input.h"
#include <algorithm>
#include <cmath>

namespace sp {
namespace ui {

// Label column: narrower in the side panel.
static float VoiceLabelW() { return ImGui::GetContentRegionAvail().x < S(460) ? S(92) : S(150); }

// A slim slider like the Themes page's, for floats. bipolar: the fill grows from the middle (pitch).
static bool VoiceSlider(const char* label, const char* help, float* v, float lo, float hi, float step, bool bipolar,
                        const std::string& valueText, const char* leftHint = nullptr, const char* rightHint = nullptr) {
    ImGui::PushID(label);
    ImGui::AlignTextToFramePadding();
    TextBold("%s", label);
    if (help) Tooltip(help);
    float labelW = VoiceLabelW();
    ImGui::SameLine(labelW);
    float w = std::max(S(100), ImGui::GetContentRegionAvail().x - labelW - S(72));   // room for the value on the right
    float h = ImGui::GetFrameHeight();
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##s", ImVec2(w, h));
    bool active = ImGui::IsItemActive(), hovered = ImGui::IsItemHovered();
    if (active || hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    float pad = S(9), x0 = p.x + pad, x1 = p.x + w - pad;
    bool changed = false;
    if (active) {
        float t = std::max(0.f, std::min(1.f, (ImGui::GetIO().MousePos.x - x0) / std::max(1.f, x1 - x0)));
        float nv = lo + std::round(t * (hi - lo) / step) * step;
        if (std::fabs(nv - *v) > step * 0.01f) { *v = nv; changed = true; }
    }
    if (hovered && ImGui::IsMouseDoubleClicked(0)) {   // double-click: back to the middle / start
        float def = bipolar ? 0.f : lo;
        if (*v != def) { *v = def; changed = true; }
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float cy = p.y + h * 0.5f, th = S(5);
    float xv = x0 + (*v - lo) / (hi - lo) * (x1 - x0);
    float xs = bipolar ? x0 + (0 - lo) / (hi - lo) * (x1 - x0) : x0;
    dl->AddRectFilled(ImVec2(x0, cy - th * 0.5f), ImVec2(x1, cy + th * 0.5f), col::btn, th * 0.5f);
    if (bipolar) dl->AddRectFilled(ImVec2(xs - S(1), cy - S(6)), ImVec2(xs + S(1), cy + S(6)), col::faint);
    if (std::fabs(xv - xs) > 0.5f)
        dl->AddRectFilled(ImVec2(std::min(xs, xv), cy - th * 0.5f), ImVec2(std::max(xs, xv), cy + th * 0.5f), col::accent, th * 0.5f);
    float kr = (active || hovered) ? S(8) : S(7);
    dl->AddCircleFilled(ImVec2(xv, cy), kr + S(2), col::white, 24);
    dl->AddCircleFilled(ImVec2(xv, cy), kr, col::accent, 24);
    ImGui::SameLine(0, S(14));
    ImGui::AlignTextToFramePadding();
    TextColored(col::text, "%s", valueText.c_str());
    if (leftHint || rightHint) {
        ImGui::PushFont(F.small);
        float y = ImGui::GetCursorScreenPos().y - S(4);
        if (leftHint) dl->AddText(ImVec2(x0 - S(2), y), col::faint, leftHint);
        if (rightHint) {
            float tw = ImGui::CalcTextSize(rightHint).x;
            dl->AddText(ImVec2(x1 - tw + S(2), y), col::faint, rightHint);
        }
        ImGui::Dummy(ImVec2(0, ImGui::GetTextLineHeight() - S(4)));
        ImGui::PopFont();
    }
    ImGui::PopID();
    return changed;
}

// A device dropdown. "" = automatic choice, shown as autoLabel.
static bool DeviceCombo(const char* id, std::string* value, const std::vector<AudioDevice>& list, const std::string& autoLabel,
                        float width) {
    std::string preview = autoLabel;
    for (auto& d : list) if (d.id == *value) preview = d.name;
    bool missing = !value->empty() && preview == autoLabel;
    if (missing) preview = "(not plugged in) - using " + autoLabel;
    bool changed = false;
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo(id, preview.c_str())) {
        if (ImGui::Selectable(autoLabel.c_str(), value->empty())) { value->clear(); changed = true; }
        for (auto& d : list) {
            std::string label = d.name + (d.cable ? "  (virtual cable)" : "") + (d.isDefault ? "  (Windows default)" : "");
            ImGui::PushID(d.id.c_str());
            if (ImGui::Selectable(label.c_str(), d.id == *value)) { *value = d.id; changed = true; }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return changed;
}

void PageVoice() {
    Settings& cfg = Cfg();
    VoiceStatus vs = GetVoiceStatus();
    auto mics = ListMicrophones();
    auto speakers = ListSpeakers();
    for (auto& d : speakers) if (d.cable) vs.cableInstalled = true;
    bool changed = false;
    PageHeader("Voice Changer",
               "Change your voice live with natural-sounding voices, effects and shortcut keys. Works in Discord and games through a free "
               "virtual cable (see the bottom of this page).");

    // ---- status
    BeginCard("##vstatus", 0, vs.running ? col::activeCard : 0);
    float avail = ImGui::GetContentRegionAvail().x;
    ImVec2 start = ImGui::GetCursorPos();
    ImGui::BeginGroup();
    SectionLabel("VOICE CHANGER");
    ImGui::PushFont(F.h2);
    if (vs.running) TextColored(col::accentHi, "On");
    else TextColored(col::muted, "Off");
    ImGui::PopFont();
    if (vs.running) {
        TextColored(col::muted, "%s", vs.out.empty() ? "Your changed voice isn't going anywhere yet."
                                                     : ("Your changed voice goes to " + vs.out).c_str());
        // microphone level
        ImVec2 p = ImGui::GetCursorScreenPos();
        float mw = std::min(S(360), avail - S(220)), mh = S(8);
        ImGui::Dummy(ImVec2(mw, mh + S(6)));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        float lv = std::min(1.f, std::sqrt(vs.level));   // sqrt: quiet speech still moves the bar
        dl->AddRectFilled(ImVec2(p.x, p.y + S(3)), ImVec2(p.x + mw, p.y + S(3) + mh), col::btn, mh * 0.5f);
        if (lv > 0.01f) dl->AddRectFilled(ImVec2(p.x, p.y + S(3)), ImVec2(p.x + mw * lv, p.y + S(3) + mh),
                                          vs.level > 0.95f ? col::warn : col::accent, mh * 0.5f);
        ImGui::PushFont(F.small);
        TextColored(col::faint, "Microphone: %s  |  delay about %d ms", vs.mic.c_str(), vs.latencyMs);
        ImGui::PopFont();
        g_animating = true;   // live meter
    } else {
        TextColored(col::muted, "Turn it on to start changing your voice.");
    }
    ImGui::EndGroup();
    ImVec2 end = ImGui::GetCursorPos();
    ImGui::SetCursorPos(ImVec2(start.x + avail - S(170), start.y + S(18)));
    if (!vs.running) {
        if (Button("Turn on", BTN_PRIMARY, ImVec2(S(170), S(44)))) {
            cfg.voiceOn = true;
            changed = true;
            VoiceStart();
        }
    } else if (Button("Turn off", BTN_DANGER, ImVec2(S(170), S(44)))) {
        cfg.voiceOn = false;
        changed = true;
        VoiceStop();
    }
    ImGui::SetCursorPos(end);
    if (!vs.error.empty()) {
        Gap(S(4));
        StatusIcon(Severity::Warning, S(16));
        ImGui::SameLine(0, S(8));
        TextWrappedColored(col::warn, vs.error);
    } else if (vs.running && vs.out.empty() && vs.monitor.empty()) {
        Gap(S(4));
        TextWrappedColored(col::warn, "Nothing plays your changed voice yet: install VB-CABLE (bottom of this page) or turn on Hear myself.");
    }
    EndCard();

    // ---- the voice (2.7.2: a grid of voices like the big voice-changer apps, plus a panel to fine-tune)
    static int s_cat = 0;
    const auto& presets = VoicePresets();
    int selIdx = -1;
    for (size_t i = 0; i < presets.size(); i++) if (cfg.voicePreset == presets[i].name) selIdx = (int)i;
    auto isFav = [&](const char* n) { return cfg.voiceFavs.find(std::string("|") + n + "|") != std::string::npos; };

    float total = ImGui::GetContentRegionAvail().x;
    float panelW = std::max(S(360), total * 0.40f);
    float gridW = total - panelW - S(12);
    BeginCard("##vgrid", gridW);
    CardTitle("Voices", "Click a voice to use it. Changes apply straight away, even while you talk.", IC_MIC);
    // category chips
    for (int c = 0; c < (int)(sizeof(kVoiceCategories) / sizeof(kVoiceCategories[0])); c++) {
        ImGui::PushID(c);
        if (SmallButton(kVoiceCategories[c], s_cat == c ? BTN_PRIMARY : BTN_SECONDARY)) s_cat = c;
        ImGui::PopID();
        float next = ImGui::GetItemRectMax().x + S(6) + S(80);
        if (next < ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x) ImGui::SameLine(0, S(6));
    }
    Gap(S(10));
    // grid of round voice buttons
    float cell = S(104), rad = S(34);
    int cols = std::max(1, (int)((ImGui::GetContentRegionAvail().x + S(4)) / cell));
    int shown = 0;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (size_t i = 0; i < presets.size(); i++) {
        const VoicePreset& pr = presets[i];
        const char* cat = kVoiceCategories[s_cat];
        if (s_cat == 1 ? !isFav(pr.name) : (s_cat > 1 && std::string(cat) != pr.category)) continue;
        if (shown % cols) ImGui::SameLine(0, 0);
        shown++;
        ImGui::PushID((int)i);
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##v", ImVec2(cell, cell));
        bool hov = ImGui::IsItemHovered(), sel = (int)i == selIdx;
        if (hov) { ImGui::SetMouseCursor(ImGuiMouseCursor_Hand); Tooltip(pr.blurb); }
        if (ImGui::IsItemClicked()) {
            ApplyVoicePreset((int)i);
            selIdx = (int)i;
        }
        ImVec2 c(p0.x + cell * 0.5f, p0.y + rad + S(6));
        ImU32 base = IM_COL32((pr.color >> 16) & 255, (pr.color >> 8) & 255, pr.color & 255, 255);
        ImU32 dark = IM_COL32(((pr.color >> 16) & 255) * 6 / 10, ((pr.color >> 8) & 255) * 6 / 10, (pr.color & 255) * 6 / 10, 255);
        if (sel) dl->AddCircleFilled(c, rad + S(5), col::accent, 48);
        else if (hov) dl->AddCircleFilled(c, rad + S(3), col::faint, 48);
        dl->AddCircleFilled(c, rad, dark, 48);
        dl->AddCircleFilled(ImVec2(c.x - S(4), c.y - S(5)), rad * 0.8f, base, 48);   // soft highlight
        char letter[2] = {pr.name[0], 0};
        ImGui::PushFont(F.h2);
        ImVec2 ts = ImGui::CalcTextSize(letter);
        dl->AddText(ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), IM_COL32(255, 255, 255, 240), letter);
        ImGui::PopFont();
        if (isFav(pr.name)) dl->AddText(ImVec2(c.x + rad * 0.55f, c.y - rad - S(2)), col::warn, "*");
        int vk = 0, mods = 0;
        if (VoiceKeyGet(cfg.voiceKeys, pr.name, vk, mods)) {
            ImGui::PushFont(F.small);
            std::string k = HotkeyLabel(vk, mods);
            ImVec2 ks = ImGui::CalcTextSize(k.c_str());
            ImVec2 kp(c.x - ks.x * 0.5f, c.y + rad - ks.y + S(4));
            dl->AddRectFilled(ImVec2(kp.x - S(4), kp.y - S(1)), ImVec2(kp.x + ks.x + S(4), kp.y + ks.y + S(1)), col::btn, S(4));
            dl->AddText(kp, col::text, k.c_str());
            ImGui::PopFont();
        }
        ImVec2 ns = ImGui::CalcTextSize(pr.name);
        dl->AddText(ImVec2(c.x - ns.x * 0.5f, c.y + rad + S(8)), sel ? col::accentHi : col::text, pr.name);
        ImGui::PopID();
    }
    if (!shown) TextMuted("No favorites yet: pick a voice and press the star on the right.");
    EndCard(false);

    ImGui::SameLine(0, S(12));
    BeginCard("##vpanel", panelW);
    {
        const VoicePreset* pr = selIdx >= 0 ? &presets[selIdx] : nullptr;
        ImGui::PushFont(F.h2);
        TextColored(col::text, "%s", pr ? pr->name : "Custom voice");
        ImGui::PopFont();
        TextWrappedColored(col::muted, pr ? pr->blurb : "Your own mix of the sliders below.");
        if (pr) {
            Gap(S(4));
            bool fav = isFav(pr->name);
            if (SmallButton(fav ? "* Favorite" : "Add to favorites", fav ? BTN_PRIMARY : BTN_SECONDARY)) {
                std::string tag = std::string("|") + pr->name + "|";
                if (fav) cfg.voiceFavs.erase(cfg.voiceFavs.find(tag), tag.size() - 1);
                else cfg.voiceFavs += (cfg.voiceFavs.empty() ? "|" : "") + std::string(pr->name) + "|";
                changed = true;
            }
            ImGui::SameLine(0, S(6));
            int slot = HK_VOICE_BASE + selIdx, vk = 0, mods = 0;
            bool has = VoiceKeyGet(cfg.voiceKeys, pr->name, vk, mods);
            if (KeyCaptureSlot() == slot) {
                if (SmallButton("Press a key... (Esc)")) CancelKeyCapture();
                g_animating = true;
            } else if (SmallButton(has ? ("Shortcut: " + HotkeyLabel(vk, mods)).c_str() : "Add shortcut")) {
                BeginKeyCapture(slot);
            }
            if (has) {
                ImGui::SameLine(0, S(4));
                if (SmallButton("x")) { cfg.voiceKeys = VoiceKeySet(cfg.voiceKeys, pr->name, 0, 0); changed = true; ReregisterHotkeys(); }
                Tooltip("Remove this shortcut");
            }
        }
        Gap(S(10));
        SectionLabel("TUNE IT");
        bool any = false;
        std::string pitchText = std::fabs(cfg.voicePitch) < 0.05f ? std::string("Normal") : Fmt("%+.1f", cfg.voicePitch);
        any |= VoiceSlider("Pitch", "How high or low your voice is. 12 is an octave. Double-click for normal.", &cfg.voicePitch,
                           -12.f, 12.f, 0.5f, true, pitchText, "Deeper", "Higher");
        float size = (cfg.voiceFormant - 1.f) * 100.f;
        if (VoiceSlider("Voice size", "The body of your voice, separate from pitch. Left sounds bigger (man, giant), right "
                        "smaller (girl, kid). Keeping this natural is what stops the robot sound.",
                        &size, -40.f, 60.f, 1.f, true, std::fabs(size) < 0.5f ? std::string("Yours") : Fmt("%+d", (int)std::lround(size)),
                        "Bigger", "Smaller")) {
            cfg.voiceFormant = 1.f + size / 100.f;
            any = true;
        }
        float bass = (float)cfg.voiceBass, mid = (float)cfg.voiceMid, tre = (float)cfg.voiceTreble;
        float rev = (float)cfg.voiceReverb, room = (float)cfg.voiceRoom, vol = (float)cfg.voiceVolume;
        auto eqText = [](int v) { return v == 50 ? std::string("Flat") : Fmt("%+d dB", (int)std::lround((v - 50) * 0.24f)); };
        if (VoiceSlider("Bass", "Low end: boom and weight.", &bass, 0, 100, 1, false, eqText(cfg.voiceBass))) { cfg.voiceBass = (int)bass; any = true; }
        if (VoiceSlider("Mid", "The middle: how forward and clear you sound.", &mid, 0, 100, 1, false, eqText(cfg.voiceMid))) { cfg.voiceMid = (int)mid; any = true; }
        if (VoiceSlider("Treble", "Highs: crisp, airy detail.", &tre, 0, 100, 1, false, eqText(cfg.voiceTreble))) { cfg.voiceTreble = (int)tre; any = true; }
        if (VoiceSlider("Reverb", "How much echo is added.", &rev, 0, 100, 1, false,
                        cfg.voiceReverb ? Fmt("%d%%", cfg.voiceReverb) : std::string("Off"))) { cfg.voiceReverb = (int)rev; any = true; }
        if (VoiceSlider("Room size", "Small rooms give a short echo, big ones a long, open one.", &room, 0, 100, 1, false,
                        Fmt("%d%%", cfg.voiceRoom))) { cfg.voiceRoom = (int)room; any = true; }
        if (VoiceSlider("Volume", "How loud your changed voice is. 100% is your microphone's own level.", &vol, 0, 200, 5, false,
                        Fmt("%d%%", cfg.voiceVolume))) { cfg.voiceVolume = (int)vol; any = true; }
        static const char* fxNames[] = {"None", "Robot", "Radio", "Alien", "Phone", "Megaphone", "Whisper"};
        ImGui::AlignTextToFramePadding();
        float lw = VoiceLabelW();
        TextBold("Effect");
        ImGui::SameLine(lw);
        ImGui::SetNextItemWidth(std::max(S(140), ImGui::GetContentRegionAvail().x));
        int fxi = std::max(0, std::min(6, cfg.voiceEffect));
        if (ImGui::Combo("##fx", &fxi, fxNames, 7)) { cfg.voiceEffect = fxi; any = true; }
        if (any) {
            // still the picked voice if the sliders match it, otherwise a custom mix
            if (pr && !(std::fabs(cfg.voicePitch - pr->pitch) < 0.01f && std::fabs(cfg.voiceFormant - pr->formant) < 0.005f &&
                        cfg.voiceReverb == pr->reverb && cfg.voiceRoom == pr->room && cfg.voiceEffect == pr->effect &&
                        cfg.voiceBass == pr->bass && cfg.voiceMid == pr->mid && cfg.voiceTreble == pr->treble))
                cfg.voicePreset.clear();
            changed = true;
            VoiceParamsChanged();
        }
        Gap(S(8));
        SectionLabel("ON/OFF SHORTCUT");
        if (KeyCaptureSlot() == HK_VOICE_TOGGLE) {
            if (SmallButton("Press a key... (Esc cancels)")) CancelKeyCapture();
            g_animating = true;
        } else if (SmallButton(cfg.hkVoiceVk ? ("Turn on/off: " + HotkeyLabel(cfg.hkVoiceVk, cfg.hkVoiceMods)).c_str()
                                             : "Add an on/off shortcut")) {
            BeginKeyCapture(HK_VOICE_TOGGLE);
        }
        if (!HotkeyProblem().empty()) TextWrappedColored(col::warn, HotkeyProblem());
    }
    EndCard();

    // ---- devices + hear myself
    std::vector<AudioDevice> realMics;
    for (auto& m : mics) if (!m.cable) realMics.push_back(m);   // "CABLE Output" is our own output coming back
    BeginCard("##vdev", HalfWidth());
    CardTitle("Devices", nullptr, IC_SETTINGS);
    float cw = ImGui::GetContentRegionAvail().x;
    SectionLabel("MICROPHONE");
    if (DeviceCombo("##mic", &cfg.voiceMic, realMics, "Windows default microphone", cw)) { changed = true; VoiceRestart(); }
    Gap(S(4));
    SectionLabel("SEND MY CHANGED VOICE TO");
    std::string autoOut = vs.cableInstalled ? "VB-CABLE (CABLE Input)" : "VB-CABLE (not installed)";
    if (DeviceCombo("##out", &cfg.voiceOut, speakers, autoOut, cw)) { changed = true; VoiceRestart(); }
    ImGui::PushFont(F.small);
    TextWrappedColored(col::faint, "Leave this on VB-CABLE to use your voice in Discord and games. Picking your speakers here plays "
                                   "it out loud instead.");
    ImGui::PopFont();
    EndCard(false);
    ImGui::SameLine(0, S(14));
    BeginCard("##vmon", HalfWidth());
    CardTitle("Hear myself", nullptr, IC_HEADPHONE);
    if (SettingRow("mon", "Hear my changed voice", "Plays it on your headphones too, so you can hear what others hear.",
                   &cfg.voiceMonitor, true)) {
        changed = true;
        VoiceRestart();
    }
    if (cfg.voiceMonitor) {
        SectionLabel("ON");
        if (DeviceCombo("##mondev", &cfg.voiceMonitorDev, speakers, "Windows default output", ImGui::GetContentRegionAvail().x)) {
            changed = true;
            VoiceRestart();
        }
    }
    ImGui::PushFont(F.small);
    TextWrappedColored(col::warn, "Use headphones: with speakers, the microphone hears your changed voice and it squeals.");
    ImGui::PopFont();
    EndCard();

    // ---- setup for Discord / games
    BeginCard("##vsetup");
    CardTitle("Use it in Discord and games", nullptr, IC_INFO);
    ImGui::AlignTextToFramePadding();
    TextBold("VB-CABLE:");
    ImGui::SameLine(0, S(8));
    Pill(vs.cableInstalled ? "Installed" : "Not installed", vs.cableInstalled ? col::good : col::warn);
    if (!vs.cableInstalled) {
        ImGui::SameLine(0, S(12));
        if (SmallButton("Get VB-CABLE (free)", BTN_PRIMARY)) OpenUrl("https://vb-audio.com/Cable/");
        Tooltip("Opens vb-audio.com. Download VB-CABLE Driver Pack, unzip it, run VBCABLE_Setup_x64.exe as administrator "
                "and press Install Driver.");
    }
    Gap(S(4));
    struct Step { bool done; const char* text; };
    Step steps[] = {
        {vs.cableInstalled, "Install VB-CABLE from vb-audio.com (free): unzip it, right-click VBCABLE_Setup_x64.exe > Run as "
                            "administrator > Install Driver, then restart your PC."},
        {vs.running && !vs.out.empty(), "Turn the Voice Changer on (above). It sends your changed voice to \"CABLE Input\" by itself."},
        {false, "In Discord (Settings > Voice & Video) or the game's audio settings, pick \"CABLE Output\" as your microphone."},
    };
    for (int i = 0; i < 3; i++) {
        ImGui::PushID(i);
        float x0 = ImGui::GetCursorPosX();
        if (steps[i].done) StatusIcon(Severity::Good, S(16));
        else TextColored(col::faint, "%d.", i + 1);
        ImGui::SameLine();
        ImGui::SetCursorPosX(x0 + S(28));   // text starts at the same place whether there's a tick or a number
        TextWrappedColored(steps[i].done ? col::muted : col::text, steps[i].text);
        Gap(S(2));
        ImGui::PopID();
    }
    ImGui::PushFont(F.small);
    TextWrappedColored(col::faint, "Tip: turn off Discord's Noise Suppression (Krisp) if the echo gets cut off. XXX-TOOLS has to be "
                                   "running (the tray is fine) for your voice to reach CABLE Output.");
    ImGui::PopFont();
    EndCard();

    if (changed) MarkSettingsDirty();
}

} // namespace ui
} // namespace sp
