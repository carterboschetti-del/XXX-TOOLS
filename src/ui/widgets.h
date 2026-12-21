// Theme + custom widgets for a clean, modern look.
#pragma once
#include "imgui.h"
#include "../core/common.h"
#include <string>
#include <vector>

namespace sp {
namespace ui {

struct Fonts {
    ImFont* body = nullptr;
    ImFont* bold = nullptr;
    ImFont* small = nullptr;
    ImFont* h2 = nullptr;
    ImFont* title = nullptr;
    ImFont* big = nullptr;
    bool icons = false;
};
extern Fonts F;
extern float g_scale;
extern bool g_animating;   // set by widgets that are mid-animation

inline float S(float v) { return v * g_scale; }

namespace col {
constexpr ImU32 rgb(unsigned hex, unsigned a = 255) {
    return ((ImU32)a << 24) | ((hex & 0xFF) << 16) | (hex & 0xFF00) | ((hex >> 16) & 0xFF);
}
// The palette. These start as the "Red & Black" theme and are recomputed by ApplyTheme() (theme.cpp)
// from the five colors picked on the Themes page.
inline ImU32 bg = rgb(0x0A0A0A);
inline ImU32 sidebar = rgb(0x050505);
inline ImU32 card = rgb(0x131313);
inline ImU32 cardHi = rgb(0x1A1A1A);
inline ImU32 border = rgb(0x272727);
inline ImU32 hover = rgb(0x1E1E1E);
inline ImU32 accent = rgb(0xF5F5F5);
inline ImU32 accentHi = rgb(0xFFFFFF);
inline ImU32 accentLo = rgb(0xC9C9C9);
inline ImU32 accentSoft = rgb(0xFFFFFF, 30);
inline ImU32 onAccent = rgb(0x0A0A0A);      // text on accent-colored buttons
inline ImU32 knobOn = rgb(0x0A0A0A);        // the knob of a switch that's on
inline ImU32 text = rgb(0xF2F2F2);
inline ImU32 muted = rgb(0xA9A1A1);
inline ImU32 faint = rgb(0x716868);
inline ImU32 good = rgb(0x34D399);
inline ImU32 warn = rgb(0xFBBF24);
inline ImU32 bad = rgb(0xF87171);
inline ImU32 tip = rgb(0xD4D4D8);
inline ImU32 toggleOff = rgb(0x3A3434);
inline ImU32 white = rgb(0xFFFFFF);
inline ImU32 frame = rgb(0x0F0F0F);         // input boxes, tracks inside cards
inline ImU32 frameHi = rgb(0x1A1515);
inline ImU32 frameAct = rgb(0x231A1A);
inline ImU32 btn = rgb(0x2A2323);           // secondary buttons, progress tracks
inline ImU32 btnHi = rgb(0x332A2A);
inline ImU32 btnAct = rgb(0x3D3030);
inline ImU32 ghostAct = rgb(0x33262A);
inline ImU32 dangerBg = rgb(0x3A1F24);
inline ImU32 dangerHi = rgb(0x4A262C);
inline ImU32 dangerAct = rgb(0x572C33);
inline ImU32 goodBtn = rgb(0x1F5D46);
inline ImU32 goodBtnHi = rgb(0x23704F);
inline ImU32 goodBtnAct = rgb(0x1B4F3C);
inline ImU32 grid = rgb(0x241D1D);          // chart grid lines
inline ImU32 activeCard = rgb(0x241011);    // a card that's "running" (auto clicker on)
inline ImU32 scroll = rgb(0x2C2727);
inline ImU32 scrollHi = rgb(0x3A3131);
inline ImU32 scrollAct = rgb(0x473838);
inline ImU32 tableHeader = rgb(0x181414);
inline ImU32 tableLine = rgb(0x1F1A1A);
inline ImU32 pillText = rgb(0x0A0A0A);      // text on filled pills
}

ImVec4 V4(ImU32 c);
ImU32 WithAlpha(ImU32 c, float a);
ImU32 SevColor(Severity s);
const char* SevLabel(Severity s);
std::string Icon(unsigned codepoint);   // UTF-8 string of an icon glyph ("" if no icon font)

// Icon codepoints (Segoe Fluent Icons / Segoe MDL2 Assets)
enum : unsigned {
    IC_HOME = 0xE80F, IC_BOOST = 0xEC4A, IC_TWEAKS = 0xE9E9, IC_WIFI = 0xE701, IC_CLEAN = 0xE74D,
    IC_STARTUP = 0xE7E8, IC_MOUSE = 0xE962, IC_KEYBOARD = 0xE765, IC_PC = 0xE977, IC_SETTINGS = 0xE713,
    IC_CHECK = 0xE73E, IC_WARN = 0xE7BA, IC_INFO = 0xE946, IC_BOLT = 0xE945, IC_REFRESH = 0xE72C,
    IC_ADD = 0xE710, IC_EDIT = 0xE70F, IC_PLAY = 0xE768, IC_STOP = 0xE71A, IC_RECORD = 0xE7C8,
    IC_UP = 0xE70E, IC_DOWN = 0xE70D, IC_GAME = 0xE7FC, IC_FOLDER = 0xE8B7, IC_UNDO = 0xE7A7,
    IC_SHIELD = 0xEA18, IC_CLOCK = 0xE823, IC_TARGET = 0xE81D, IC_COPY = 0xE8C8, IC_CLOSE = 0xE711,
    IC_SHADER = 0xE706, IC_THEME = 0xE790, IC_PHOTO = 0xE8B9, IC_EYE = 0xE890, IC_SAVE = 0xE74E, IC_PASTE = 0xE77F,
    IC_TIMER = 0xE916, IC_MIC = 0xE720, IC_HEADPHONE = 0xE7F6,
};

// ---- layout helpers
void PageHeader(const char* title, const char* subtitle);
bool BeginCard(const char* id, float width = 0.f, ImU32 bgCol = 0);
void EndCard(bool gapAfter = true);
void CardTitle(const char* title, const char* subtitle = nullptr, unsigned icon = 0);
void SectionLabel(const char* text);
void Gap(float px);
float HalfWidth();   // width for two cards side by side

// ---- text
void TextColored(ImU32 c, const char* fmt, ...) SP_PRINTF(2, 3);
void TextMuted(const char* fmt, ...) SP_PRINTF(1, 2);
void TextWrappedColored(ImU32 c, const std::string& s, float wrapWidth = 0.f);
void TextBold(const char* fmt, ...) SP_PRINTF(1, 2);
void Tooltip(const char* text);
void HelpMarker(const char* text);

// ---- controls
enum ButtonKind { BTN_PRIMARY = 0, BTN_SECONDARY, BTN_DANGER, BTN_GHOST, BTN_GOOD };
bool Button(const char* label, ButtonKind kind = BTN_PRIMARY, ImVec2 size = ImVec2(0, 0), bool enabled = true);
bool SmallButton(const char* label, ButtonKind kind = BTN_SECONDARY, bool enabled = true);
bool Toggle(const char* id, bool* v, bool enabled = true);
// A settings row: title + description on the left, a switch on the right. Returns true when flipped.
bool SettingRow(const char* id, const char* title, const char* desc, bool* v, bool enabled = true,
                const char* badge = nullptr, ImU32 badgeCol = 0);
bool LinkText(const char* label);
void Pill(const char* text, ImU32 c, bool filled = false);
void Dot(ImU32 c, float radius);
void StatusIcon(Severity s, float size);
void Spinner(float radius, ImU32 c);
void Progress(float frac, float width, float height, ImU32 c);
void Sparkline(const std::vector<float>& v, ImVec2 size, ImU32 c, float maxV = 100.f);
void Meter(const char* label, float pct, const std::string& value, ImU32 c, const std::vector<float>* hist);
void ScoreRing(int score, float radius);
bool NavItem(const char* icon, const char* label, bool selected, const char* badge, ImU32 badgeCol, float height = 0.f);
bool Segmented(const char* id, int* value, const char* const* labels, int count, float width = 0.f);
bool StepperInt(const char* id, int* v, int minV, int maxV, int step, float width);
void JobStatus(Job& job, bool showLines = true);

} // namespace ui
} // namespace sp
