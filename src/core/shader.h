// XXX-TOOLS - Shaders: screen color filters for games (brightness, contrast, saturation, ...).
//
// How it works on Windows (the same way TacticalVision's classic mode does):
//  * per-color curves (brightness, contrast, exposure, gamma, shadows, highlights, temperature,
//    tint, RGB) go into the graphics card's gamma ramp: free, and they work in every game, even
//    exclusive fullscreen;
//  * colors that mix channels (saturation, vibrance, hue) go into a Windows Magnification API color
//    matrix, which Windows' desktop compositor applies to the whole screen. That works in windowed
//    and borderless games and costs very little.
// Nothing is injected into games. A small background copy of XXX-TOOLS ("--shader-host") owns the
// effect, so it keeps working when the main window is closed and can come back after a restart.
//
// This header is platform-neutral (the math and the saved file are tested on Linux too).
#pragma once
#include <string>
#include <vector>
#include <cstdint>

namespace sp {

// Every slider is 0 at "no change". Ranges are in ShaderSliders().
struct ShaderParams {
    float brightness = 0, contrast = 0, exposure = 0, gamma = 0, shadows = 0, highlights = 0;  // -1..1
    float saturation = 0, vibrance = 0;   // -1..1
    float hue = 0;                         // 0..360 degrees
    float temperature = 0, tint = 0;       // -1..1: warmer +, cooler - / magenta +, green -
    float red = 0, green = 0, blue = 0;    // -1..1
};
bool SameParams(const ShaderParams& a, const ShaderParams& b);   // equal as shown on the sliders (2 decimals)
bool ParamsAreNeutral(const ShaderParams& p);
bool ParamsNeedMatrix(const ShaderParams& p);   // saturation, vibrance or hue in use (the part that needs the compositor)
bool ParamsNeedRamp(const ShaderParams& p);     // anything that goes into the gamma ramp

enum ShaderGroup { SG_BASIC = 0, SG_COLOR = 1, SG_RGB = 2 };
struct ShaderSlider {
    const char* key;        // short name used in shader.ini and preset codes
    const char* label;
    const char* help;
    float ShaderParams::*field;
    float minV, maxV;
    int group;
    unsigned color;         // 0xRRGGBB for the slider (0 = the theme's accent color)
};
const std::vector<ShaderSlider>& ShaderSliders();

struct ShaderPreset { std::string name; ShaderParams p; bool builtIn = false; };
const std::vector<ShaderPreset>& BuiltInShaderPresets();

constexpr int kShaderGames = 3;   // Roblox, Valorant, Fortnite
const char* ShaderGameName(int i);
const wchar_t* ShaderGameExe(int i);   // lower-case exe name prefix

// Windows RegisterHotKey modifier bits (MOD_ALT = 1, MOD_CONTROL = 2, MOD_SHIFT = 4).
constexpr int kModAlt = 1, kModCtrl = 2, kModShift = 4;

// Saved to %APPDATA%\XXX-TOOLS\shader.ini, shared by the app and the background shader process.
struct ShaderState {
    bool enabled = false;            // the shader is on
    bool used = false;               // turned on at least once: the background process should run
    std::string preset;              // preset the sliders came from ("" = your own settings)
    ShaderParams params;             // what is applied
    std::vector<ShaderPreset> userPresets;
    bool keepRunning = true;         // keep working when XXX-TOOLS is closed
    bool startWithWindows = true;    // the background process starts when you sign in
    bool onlyInGames = false;        // only while a game is running
    std::string gamePreset[kShaderGames];   // preset to switch to while that game runs ("" = keep the current one)
    int hkToggleVk = 'V', hkToggleMods = kModCtrl | kModAlt;   // Ctrl+Alt+V: on / off
    int hkNextVk = 'N', hkNextMods = kModCtrl | kModAlt;       // Ctrl+Alt+N: next preset
};

std::string SerializeParams(const ShaderParams& p);            // "br=0.2,ct=0.15" (only non-zero values)
ShaderParams ParseParams(const std::string& s);                // unknown keys are ignored, values clamped
std::string ShaderStateToText(const ShaderState& s);
ShaderState ShaderStateFromText(const std::string& text);
std::string PresetCode(const ShaderPreset& p);                 // shareable text: "XXT1;Name;br=0.2,..."
bool PresetFromCode(const std::string& code, ShaderPreset* out);
std::string SanitizePresetName(const std::string& name);       // no separators, at most ~28 characters
const ShaderPreset* FindShaderPreset(const ShaderState& s, const std::string& name);   // built-in or yours
std::vector<std::string> AllShaderPresetNames(const ShaderState& s);                  // built-in first
std::string UniquePresetName(const ShaderState& s, const std::string& wanted);

// What the background process should show right now. builtInRunning[i]: that game is running;
// anyGame: any game (built-in or added in Settings) is running. Returns false = show normal colors.
bool EffectiveShader(const ShaderState& s, const bool builtInRunning[kShaderGames], bool anyGame,
                     ShaderParams* out, std::string* label);

// ---- color math
// Gamma ramp: 3 x 256 entries (red, green, blue), 0..65535, never decreasing.
void BuildGammaRamp(const ShaderParams& p, uint16_t ramp[3][256]);
bool RampIsIdentity(const uint16_t ramp[3][256]);
// Color matrix for MagSetFullscreenColorEffect: 5x5, row vector [R G B A 1] times the matrix.
void BuildColorMatrix(const ShaderParams& p, float m[5][5]);
bool MatrixIsIdentity(const float m[5][5]);
// The whole effect on one color (matrix, clipped to 0..1 like the screen, then the curves). For tests.
void ApplyShaderToColor(const ShaderParams& p, float rgb[3]);

// ---- platform side (win/shader_win.cpp; the preview harness has stand-ins)
ShaderState LoadShaderState();
bool SaveShaderState(const ShaderState& s);      // writes shader.ini and tells the background process
void ShaderLivePreview(const ShaderParams& p, bool on);   // show now without saving (slider drags, "hold to compare")
void ShaderEndLivePreview();                     // back to the saved state
void ShaderSync();                               // start/stop the background process and its sign-in task to match shader.ini
bool ShaderStateChangedOutside();                // true once after a hotkey changed shader.ini in the background
struct ShaderHostInfo {
    bool running = false;
    std::string showing;                         // e.g. "Gaming" or "Vibrant (Valorant)", empty when off
    std::vector<std::string> problems;           // things that didn't work, in plain words
    bool restartForStrongChanges = false;        // Windows refused a strong brightness/gamma change until a restart
};
ShaderHostInfo GetShaderHostInfo();
void ShaderPauseHotkeys(bool pause);             // while the app captures a new hotkey
int RunShaderHost();                             // "XXX-TOOLS.exe --shader-host" (Windows only)

} // namespace sp
