// XXX-TOOLS - auto clicker, macros and hotkeys.
#pragma once
#include "common.h"

namespace sp {

// ------------------------------------------------------------------ auto clicker
struct ClickerStatus {
    bool running = false;
    bool paused = false;          // safety lock or waiting
    std::string pauseReason;
    uint64_t clicks = 0;
    float cps = 0;                // measured clicks per second
    int countdownMs = 0;          // > 0 while waiting to start
    bool picking = false;         // waiting for the user to click a spot
};

void ClickerStart(int delayMs);   // settings are read from Cfg() when it starts
void ClickerStop();
void ClickerToggle();             // hotkey
ClickerStatus GetClickerStatus();
void StartPickLocation();         // next left click anywhere sets the fixed position
int ClickerIntervalMs();          // total interval from the settings (min 1)

// ------------------------------------------------------------------ macros
enum class StepType { KeyDown = 0, KeyUp, KeyPress, MouseDown, MouseUp, Click, MoveTo, Scroll, Wait, COUNT };

struct MacroStep {
    StepType type = StepType::KeyPress;
    int key = 0;          // virtual-key code for keyboard steps
    int button = 0;       // 0 left, 1 right, 2 middle
    int x = -1, y = -1;   // -1 = current cursor position
    int delayMs = 0;      // wait BEFORE this step
    int holdMs = 30;      // KeyPress / Click: how long it is held
    int amount = 120;     // Scroll: wheel delta (+ up, - down)
};

struct Macro {
    std::string name;
    std::vector<MacroStep> steps;
};

std::vector<std::string> ListMacros();
bool LoadMacro(const std::string& name, Macro& out);
bool SaveMacro(const Macro& m);
bool DeleteMacro(const std::string& name);
bool RenameMacro(const std::string& from, const std::string& to);
std::string UniqueMacroName(const std::string& base);

struct MacroStatus {
    bool recording = false, playing = false, paused = false;
    std::string pauseReason;
    int loop = 0, loops = 0, step = 0, steps = 0;
    int recordedSteps = 0;
    std::string playingName;
};

void MacroStartRecording(bool recordMoves);
bool MacroStopRecording(Macro& out);   // returns the recorded steps
void MacroPlay(const Macro& m, int repeatMode, int count, float speed);
void MacroStop();
MacroStatus GetMacroStatus();
// Hotkey helpers: toggle playback / recording of the selected macro.
void MacroHotkeyPlay();
void MacroHotkeyRecord();
// Recordings finished from a hotkey are handed to the UI through this.
bool TakeFinishedRecording(Macro& out);

std::string KeyName(int vk);
std::vector<int> CommonKeys();        // keys offered in the step editor

// ------------------------------------------------------------------ hotkeys
enum HotkeySlot { HK_CLICKER = 1, HK_MACRO_PLAY = 2, HK_MACRO_REC = 3,
                  HK_SHADER_TOGGLE = 4, HK_SHADER_NEXT = 5,   // captured here, registered by the background shader process
                  KEY_CAPTURE_GENERIC = 10,
                  HK_VOICE_TOGGLE = 20, HK_VOICE_BASE = 100 /* + voice index (2.7.2) */ };
std::string HotkeyLabel(int vk, int mods);
void BeginKeyCapture(int slot);      // next key pressed in XXX-TOOLS is captured
int KeyCaptureSlot();                // 0 when not capturing
void CancelKeyCapture();
bool TakeCapturedKey(int slot, int& vk, int& mods);
void ReregisterHotkeys();
std::string HotkeyProblem();         // non-empty if a hotkey could not be registered

} // namespace sp
