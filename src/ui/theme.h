// XXX-TOOLS UI themes: the app's colors and the optional background picture (Themes page).
#pragma once
#include "imgui.h"
#include <string>
#include <vector>

namespace sp {
namespace ui {

// The five colors a theme is made of (0xRRGGBB). Everything else is worked out from them.
struct ThemeColors { unsigned accent, bg, panel, sidebar, text; };
struct ThemePreset { const char* name; ThemeColors c; };
const std::vector<ThemePreset>& ThemePresets();   // the regular themes (the secret Jag theme isn't in this list)
ThemeColors DefaultThemeColors();                 // "Black & White"
ThemeColors JagThemeColors();                     // the secret red theme
ThemeColors ThemeFromSettings();
void ThemeToSettings(const ThemeColors& c, const std::string& name);   // saves and applies

unsigned ParseHexColor(const std::string& s, unsigned fallback);
std::string HexColor(unsigned rgb);

void UsePresetTheme(const ThemePreset& p);        // a regular theme (turns the Jag extras off)

// ---- the secret: a mod code unlocks the Jag theme (red, a little blood) and the Jag startup
bool CheckModCode(const std::string& code);       // true for the secret code
bool JagUnlocked();
bool JagModeOn();                                 // the Jag theme is in use
void UseJagTheme();
bool BloodVisible();

void ApplyTheme();          // palette + Dear ImGui colors + window caption, from the settings
void ApplyStyleColors();    // Dear ImGui colors from the current palette (ApplyStyle calls this too)

// ---- background picture
void LoadBackgroundFromSettings();               // starts loading the saved picture (if any)
bool ChooseBackgroundPicture(std::string* msg);  // file dialog -> copy into the app folder -> load
void RemoveBackgroundPicture();
void UpdateBackground();                         // once per frame: finish loading, redo the blur when changed
bool BackgroundLoading();
bool HasBackgroundPicture();                     // a picture is set and loaded
void* BackgroundTexture(int* w, int* h);         // the sharp picture (for the preview on the Themes page)
bool PictureVisible();                           // a picture is shown behind the app right now
bool BackgroundLayerActive();                    // a picture or the blood: the main window must be see-through
void DrawAppBackground();                        // draws it behind every window (call before the root window)
void DrawBlood(ImDrawList* dl, ImVec2 a, ImVec2 b, float alpha);   // a few drips and splatters in the a..b area
ImU32 PanelColor();                              // card color (see-through over a picture)
ImU32 SidebarColor();

} // namespace ui
} // namespace sp
