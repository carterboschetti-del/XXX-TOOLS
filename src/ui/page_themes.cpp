// Themes page: the app's colors and background picture.
#include "pages.h"
#include "widgets.h"
#include "theme.h"
#include "ui.h"
#include "../core/settings.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cmath>

namespace sp {
namespace ui {

namespace {

float Lum(unsigned hex) {
    auto ch = [](unsigned v) {
        float c = v / 255.f;
        return c <= 0.03928f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    };
    return 0.2126f * ch((hex >> 16) & 255) + 0.7152f * ch((hex >> 8) & 255) + 0.0722f * ch(hex & 255);
}

// WCAG contrast ratio between two colors (1 = same, 21 = black on white).
float Contrast(unsigned a, unsigned b) {
    float x = Lum(a), y = Lum(b);
    return (std::max(x, y) + 0.05f) / (std::min(x, y) + 0.05f);
}

bool SameTheme(const ThemeColors& a, const ThemeColors& b) {
    return a.accent == b.accent && a.bg == b.bg && a.panel == b.panel && a.sidebar == b.sidebar && a.text == b.text;
}

// A small picture of a theme: sidebar, a panel, an accent button and the name.
bool ThemeTile(const ThemePreset& p, bool selected, float w, float h, bool secret = false) {
    ImGui::PushID(p.name);
    ImVec2 a = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton("##tile", ImVec2(w, h));
    bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 b(a.x + w, a.y + h);
    float r = S(10);
    dl->AddRectFilled(a, b, col::rgb(p.c.bg), r);
    dl->AddRectFilled(a, ImVec2(a.x + w * 0.24f, b.y), col::rgb(p.c.sidebar), r, ImDrawFlags_RoundCornersLeft);
    for (int i = 0; i < 3; i++)   // menu lines in the sidebar
        dl->AddRectFilled(ImVec2(a.x + S(8), a.y + S(12) + i * S(10)), ImVec2(a.x + w * 0.24f - S(8), a.y + S(16) + i * S(10)),
                          i == 0 ? col::rgb(p.c.accent) : col::rgb(p.c.text, 70), S(2));
    ImVec2 pa(a.x + w * 0.24f + S(8), a.y + S(9)), pb(b.x - S(8), a.y + h * 0.52f);
    dl->AddRectFilled(pa, pb, col::rgb(p.c.panel), S(6));
    dl->AddRectFilled(ImVec2(pa.x + S(7), pa.y + S(7)), ImVec2(pa.x + S(7) + (pb.x - pa.x) * 0.45f, pa.y + S(11)), col::rgb(p.c.text, 160), S(2));
    dl->AddRectFilled(ImVec2(pa.x + S(7), pb.y - S(13)), ImVec2(pa.x + S(7) + (pb.x - pa.x) * 0.32f, pb.y - S(6)), col::rgb(p.c.accent), S(3));
    if (secret) {   // a few tiny drips along the top
        const float xs[] = {0.34f, 0.47f, 0.71f, 0.86f}, ls[] = {10.f, 18.f, 7.f, 13.f};
        for (int i = 0; i < 4; i++) {
            float x = a.x + w * xs[i];
            dl->AddRectFilled(ImVec2(x - S(1.5f), a.y + S(1)), ImVec2(x + S(1.5f), a.y + S(ls[i])), IM_COL32(110, 9, 15, 240));
            dl->AddCircleFilled(ImVec2(x, a.y + S(ls[i])), S(2.4f), IM_COL32(120, 10, 16, 240), 10);
        }
    }
    ImGui::PushFont(F.small);
    ImVec2 ts = ImGui::CalcTextSize(p.name);
    dl->AddText(ImVec2(a.x + w * 0.24f + S(9), b.y - ts.y - S(8)), col::rgb(p.c.text), p.name);
    if (secret) {
        const char* tag = "SECRET";
        ImVec2 gs = ImGui::CalcTextSize(tag);
        ImVec2 g0(b.x - gs.x - S(18), b.y - gs.y - S(10));
        dl->AddRectFilled(g0, ImVec2(b.x - S(6), b.y - S(6)), IM_COL32(229, 56, 59, 60), S(8));
        dl->AddText(ImVec2(g0.x + S(6), g0.y + S(2)), IM_COL32(255, 90, 95, 255), tag);
    }
    ImGui::PopFont();
    if (selected) dl->AddRect(ImVec2(a.x - S(1), a.y - S(1)), ImVec2(b.x + S(1), b.y + S(1)), col::accent, r + S(1), 0, S(2.5f));
    else dl->AddRect(a, b, hovered ? col::accentHi : col::border, r, 0, 1.f);
    return clicked;
}

bool ColorRow(const char* label, const char* desc, unsigned* v) {
    ImGui::PushID(label);
    ImGui::AlignTextToFramePadding();
    TextBold("%s", label);
    ImGui::SameLine(S(150));
    float c3[3] = {((*v >> 16) & 255) / 255.f, ((*v >> 8) & 255) / 255.f, (*v & 255) / 255.f};
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);   // so dark colors still show on dark panels
    ImGui::PushStyleColor(ImGuiCol_Border, col::faint);
    bool changed = ImGui::ColorEdit3("##c", c3, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel | ImGuiColorEditFlags_NoAlpha |
                                                      ImGuiColorEditFlags_PickerHueBar);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if (changed) {
        auto q = [](float f) { return (unsigned)std::lround(std::max(0.f, std::min(1.f, f)) * 255.f); };
        *v = (q(c3[0]) << 16) | (q(c3[1]) << 8) | q(c3[2]);
    }
    ImGui::SameLine(0, S(10));
    ImGui::AlignTextToFramePadding();
    TextColored(col::faint, "%s", HexColor(*v).c_str());
    ImGui::SameLine(S(290));
    ImGui::AlignTextToFramePadding();
    TextColored(col::muted, "%s", desc);
    ImGui::PopID();
    return changed;
}

// A slim slider in the same style as the Shaders page: label, track, value.
bool PercentSlider(const char* label, const char* desc, int* v, int lo, int hi, const char* suffix) {
    ImGui::PushID(label);
    ImGui::AlignTextToFramePadding();
    TextBold("%s", label);
    ImGui::SameLine(S(190));
    float w = std::max(S(120), std::min(S(360), ImGui::GetContentRegionAvail().x - S(70)));
    float h = ImGui::GetFrameHeight();
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##slider", ImVec2(w, h));
    bool active = ImGui::IsItemActive(), hovered = ImGui::IsItemHovered();
    if (active || hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    float pad = S(8), x0 = p.x + pad, x1 = p.x + w - pad;
    bool changed = false;
    if (active) {
        float t = std::max(0.f, std::min(1.f, (ImGui::GetIO().MousePos.x - x0) / std::max(1.f, x1 - x0)));
        int nv = lo + (int)std::lround(t * (hi - lo));
        if (nv != *v) { *v = nv; changed = true; }
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float cy = p.y + h * 0.5f, th = S(5);
    float xv = x0 + (float)(*v - lo) / std::max(1, hi - lo) * (x1 - x0);
    dl->AddRectFilled(ImVec2(x0, cy - th * 0.5f), ImVec2(x1, cy + th * 0.5f), col::btn, th * 0.5f);
    if (xv > x0 + 0.5f) dl->AddRectFilled(ImVec2(x0, cy - th * 0.5f), ImVec2(xv, cy + th * 0.5f), col::accent, th * 0.5f);
    float kr = (active || hovered) ? S(8) : S(7);
    dl->AddCircleFilled(ImVec2(xv, cy), kr + S(2), col::white, 24);
    dl->AddCircleFilled(ImVec2(xv, cy), kr, col::accent, 24);
    ImGui::SameLine(0, S(12));
    ImGui::AlignTextToFramePadding();
    TextColored(col::text, "%d%s", *v, suffix);
    if (desc && *desc) {
        ImGui::PushFont(F.small);
        TextWrappedColored(col::faint, desc);
        ImGui::PopFont();
    }
    ImGui::PopID();
    Gap(S(2));
    if (changed) g_animating = true;
    return changed;
}

} // namespace

void PageThemes() {
    Settings& cfg = Cfg();
    PageHeader("Themes", "Make XXX-TOOLS look the way you like: pick a theme or your own colors, and add a background picture. "
                         "Changes show up right away.");
    ThemeColors cur = ThemeFromSettings();

    // ---- ready-made themes
    BeginCard("##presets");
    CardTitle("Color themes", "Click one to use it. You can still change any color below.", IC_THEME);
    {
        const auto& presets = ThemePresets();
        bool jag = JagUnlocked();
        size_t count = presets.size() + (jag ? 1 : 0);
        float avail = ImGui::GetContentRegionAvail().x;
        int perRow = std::max(2, std::min(jag ? 4 : 5, (int)((avail + S(12)) / (S(150) + S(12)))));
        float w = (avail - S(12) * (perRow - 1)) / perRow, h = S(84);
        for (size_t i = 0; i < count; i++) {
            if (i % perRow != 0) ImGui::SameLine(0, S(12));
            else if (i) Gap(S(4));
            if (i == presets.size()) {   // the secret one, last
                ThemePreset j{"Jag", JagThemeColors()};
                if (ThemeTile(j, JagModeOn(), w, h, true)) {
                    UseJagTheme();
                    cur = JagThemeColors();
                }
                continue;
            }
            bool sel = SameTheme(presets[i].c, cur) && !JagModeOn();
            if (ThemeTile(presets[i], sel, w, h)) {
                UsePresetTheme(presets[i]);
                cur = presets[i].c;
            }
        }
    }
    EndCard();

    // ---- custom colors
    BeginCard("##colors");
    CardTitle("Your colors", "Click a color to change it. Buttons and faded text adjust to it automatically.", IC_EDIT);
    {
        ThemeColors t = cur;
        bool changed = false;
        changed |= ColorRow("Accent", "Buttons, switches and highlights", &t.accent);
        changed |= ColorRow("Background", "Behind everything", &t.bg);
        changed |= ColorRow("Panels", "Boxes like this one", &t.panel);
        changed |= ColorRow("Sidebar", "The menu on the left", &t.sidebar);
        changed |= ColorRow("Text", "Words and titles", &t.text);
        if (changed) {
            std::string name = JagModeOn() ? "Jag (your colors)" : "Custom";
            if (!JagModeOn())
                for (auto& p : ThemePresets()) if (SameTheme(p.c, t)) name = p.name;
            ThemeToSettings(t, name);
            cur = t;
        }
        float textOnPanel = Contrast(cur.text, cur.panel), textOnBg = Contrast(cur.text, cur.bg);
        if (std::min(textOnPanel, textOnBg) < 3.f) {
            Gap(S(2));
            TextColored(col::warn, "Text may be hard to read with these colors. Try a lighter text or a darker background.");
        }
        Gap(S(6));
        if (SmallButton("Back to Black & White")) UsePresetTheme(ThemePresets()[0]);
        ImGui::SameLine();
        TextColored(col::faint, "Theme: %s", cfg.themeName.c_str());
    }
    EndCard();

    // ---- background picture
    BeginCard("##bg");
    CardTitle("Background picture", "Use any picture from your PC. XXX-TOOLS keeps its own copy, so you can move or delete the "
                                     "original.", IC_PHOTO);
    bool loading = BackgroundLoading();
    int tw = 0, th = 0;
    void* tex = BackgroundTexture(&tw, &th);
    if (loading) {
        Spinner(S(9), col::accent);
        ImGui::SameLine(0, S(8));
        TextMuted("Loading your picture...");
        Gap(S(4));
    }
    if (tex && !cfg.bgPicture.empty()) {
        float pw = S(260), ph = pw * th / std::max(1, tw);
        if (ph > S(170)) { ph = S(170); pw = ph * tw / std::max(1, th); }
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(pw, ph));
        ImGui::GetWindowDrawList()->AddImageRounded((ImTextureID)tex, p, ImVec2(p.x + pw, p.y + ph), ImVec2(0, 0), ImVec2(1, 1),
                                                    IM_COL32_WHITE, S(10));
        ImGui::GetWindowDrawList()->AddRect(p, ImVec2(p.x + pw, p.y + ph), col::border, S(10));
        ImGui::SameLine(0, S(18));
        ImGui::BeginGroup();
        TextBold("%d x %d", tw, th);
        Gap(S(4));
        std::string msg;
        if (Button("Change picture...", BTN_SECONDARY)) {
            if (ChooseBackgroundPicture(&msg)) Toast(Severity::Good, msg);
            else if (!msg.empty()) Toast(Severity::Warning, msg);
        }
        Gap(S(2));
        if (Button("Remove picture", BTN_DANGER)) {
            RemoveBackgroundPicture();
            Toast(Severity::Good, "Background picture removed.");
        }
        ImGui::EndGroup();
        Gap(S(8));
        if (SettingRow("##bgshow", "Show the picture", "Turn it off to go back to the plain background (your picture stays saved).",
                       &cfg.bgShow))
            MarkSettingsDirty();
        if (PercentSlider("Darken", "Darker makes text easier to read on busy pictures.", &cfg.bgDim, 0, 90, "%"))
            MarkSettingsDirty();
        if (PercentSlider("Blur", "Softens the picture behind the panels.", &cfg.bgBlur, 0, 10, "")) MarkSettingsDirty();
        if (PercentSlider("See-through panels", "How much of the picture shows through the boxes.", &cfg.bgSeeThrough, 0, 60, "%"))
            MarkSettingsDirty();
    } else if (!loading) {
        TextMuted("No picture yet. PNG, JPG, BMP and GIF all work. Big photos are shrunk to fit, so they stay fast.");
        Gap(S(6));
        std::string msg;
        if (Button("Choose a picture...")) {
            if (ChooseBackgroundPicture(&msg)) Toast(Severity::Good, msg);
            else if (!msg.empty()) Toast(Severity::Warning, msg);
        }
        Gap(S(4));
    }
    if (JagModeOn()) {
        Gap(S(4));
        if (SettingRow("##blood", "Blood", "A few drips and splatters on the background (Jag theme). Works with or without a picture.",
                       &cfg.jagBlood))
            MarkSettingsDirty();
    }
    EndCard();

    // ---- mod codes
    static char code[32] = "";
    static int codeState = 0;   // 0 nothing yet, 1 right code, 2 wrong code
    BeginCard("##codes");
    CardTitle("Mod codes", "Got a code? Type it here.", IC_SHIELD);
    {
        ImGui::SetNextItemWidth(S(220));
        bool enter = ImGui::InputTextWithHint("##code", "Type a code", code, sizeof(code), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if (Button("Enter", BTN_SECONDARY) || enter) {
            codeState = CheckModCode(code) ? 1 : 2;
            if (codeState == 2) Toast(Severity::Warning, "That code doesn't do anything.");
        }
        if (codeState == 1 && !JagUnlocked()) {
            Gap(S(6));
            TextColored(col::good, "Code accepted! You found a secret theme: Jag.");
            Gap(S(4));
            if (Button("Unlock Jag")) {
                cfg.secretUnlocked = true;
                MarkSettingsDirty();
                UseJagTheme();
            }
        } else if (codeState == 2) {
            Gap(S(4));
            TextColored(col::muted, "That code doesn't do anything. Check it and try again.");
        }
        if (JagUnlocked()) {
            Gap(S(6));
            TextColored(col::accentHi, "Jag is unlocked.");
            ImGui::SameLine();
            TextColored(col::muted, "It's the last one under Color themes.");
        }
    }
    EndCard();
}

} // namespace ui
} // namespace sp
