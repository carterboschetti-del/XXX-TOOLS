// XXX-TOOLS - user settings, saved to %APPDATA%\XXX-TOOLS\settings.ini
#pragma once
#include <string>
#include <vector>
#include <mutex>

namespace sp {

inline std::vector<std::string> DefaultCloseList() {
    return {"chrome.exe", "msedge.exe", "firefox.exe", "opera.exe", "brave.exe", "vivaldi.exe", "onedrive.exe", "dropbox.exe", "googledrivefs.exe", "creative cloud.exe", "adobe desktop service.exe", "itunes.exe", "wallpaper32.exe", "wallpaper64.exe", "battle.net.exe", "eadesktop.exe", "upc.exe", "galaxyclient.exe"};
}

struct Settings {
    // ---- Auto clicker (OP-style)
    int clkHours = 0, clkMins = 0, clkSecs = 0, clkMs = 100;
    int clkButton = 0;       // 0 left, 1 right, 2 middle
    int clkType = 0;         // 0 single, 1 double
    int clkRepeatMode = 0;   // 0 until stopped, 1 fixed count
    int clkRepeatCount = 100;
    int clkPosMode = 0;      // 0 wherever the cursor is, 1 fixed spot
    int clkX = 0, clkY = 0;
    int clkHoldMs = 0;       // how long the button stays down
    int hkClickerVk = 0x75, hkClickerMods = 0;     // F6

    // ---- Macros
    int hkMacroPlayVk = 0x76, hkMacroPlayMods = 0; // F7
    int hkMacroRecVk = 0x77, hkMacroRecMods = 0;   // F8
    int macRepeatMode = 0;   // 0 play N times, 1 until stopped
    int macRepeatCount = 1;
    float macSpeed = 1.0f;
    bool macRecordMoves = false;
    std::string macSelected;

    // ---- Safety lock: pause clicker/macros in anti-cheat games
    bool safetyLock = true;

    // ---- Game Boost
    bool autoBoost = true;
    bool boostCloseApps = true;
    bool boostForceClose = false;
    bool boostPower = true;
    bool boostWifi = true;
    bool wifiStrongMode = false;
    bool boostStandby = false;
    bool boostReopen = true;           // re-open what Boost closed (browsers, OneDrive...) after the game
    bool boostNotify = true;
    // Lower-case exe names Boost closes. Starts with background apps that are safe to close while gaming
    // (browsers, cloud sync, launchers you don't game in, wallpaper engines); never Discord, Office or Roblox Studio.
    std::vector<std::string> closeList = DefaultCloseList();
    std::vector<std::string> customGames;  // extra game exe names for Auto Boost

    // ---- Cleaner
    bool cleanRecent = false;          // also delete temp files from the last 24 hours
    bool cleanAtStartup = false;       // quiet temp clean when Windows starts

    // ---- Themes page (2.0): the app's colors (#RRGGBB) and background picture
    std::string themeName = "Black & White";
    std::string themeAccent = "#F5F5F5", themeBg = "#0A0A0A", themePanel = "#131313", themeSidebar = "#050505",
                themeText = "#F2F2F2";
    std::string bgPicture;             // file name inside the XXX-TOOLS folder ("" = no picture)
    bool bgShow = true;
    int bgDim = 55;                    // % darker over the picture, so text stays readable
    int bgBlur = 0;                    // 0..10
    int bgSeeThrough = 15;             // % see-through panels over the picture (0..60)

    // ---- Startup animation and the secret (2.1)
    bool secretUnlocked = false;       // the mod code was entered: Jag theme + Jag startup
    bool jagMode = false;              // the Jag theme's extras are on (blood on the background)
    bool jagBlood = true;              // ...and the blood is shown

    // ---- Updates (2.1)
    bool autoUpdate = true;            // install a waiting update by itself (at start, or while hidden and idle)

    // ---- Timer Resolution (2.2)
    bool timerOn = false;              // hold a faster system timer while XXX-TOOLS runs
    int timerRes = 5000;               // what to ask for, in 100 ns units (5000 = 0.5 ms)
    int timerMode = 0;                 // 0 always, 1 only while a game runs (Game Boost is on)
    bool timerBatteryPause = true;     // let a laptop on battery use the normal timer
    int timerTuned = 0;                // the value auto-tune found best on this PC (0 = not run yet)
    std::string timerBoot;             // "<boot time>:<GlobalTimerResolutionRequests when Windows started>"

    // ---- Voice Changer (2.6)
    bool voiceOn = false;              // running (turned back on when XXX-TOOLS starts)
    float voicePitch = 0.f;            // semitones, -12 .. +12
    int voiceReverb = 0;               // 0-100
    int voiceRoom = 50;                // 0-100
    int voiceVolume = 100;             // 0-200 %
    std::string voiceMic;              // microphone endpoint id ("" = Windows default)
    std::string voiceOut;              // where the changed voice goes ("" = VB-CABLE if it's installed)
    bool voiceMonitor = false;         // "Hear myself"
    std::string voiceMonitorDev;       // headphones for Hear myself ("" = Windows default)
    // 2.7.2
    float voiceFormant = 1.f;          // voice size, 0.6 .. 1.6 (1 = yours)
    int voiceEffect = 0;               // VoiceEffect
    int voiceBass = 50, voiceMid = 50, voiceTreble = 50;   // 0-100, 50 = flat
    std::string voicePreset = "Normal";   // the voice picked on the grid ("" = custom)
    std::string voiceFavs;             // starred voices, "|Deep|Girl|"
    std::string voiceKeys;             // per-voice hotkeys, "Deep=vk,mods;Girl=vk,mods"
    int hkVoiceVk = 0, hkVoiceMods = 0;   // turn the voice changer on/off

    // ---- FPS caps written to game config files
    int robloxCap = 120;
    int fortniteCap = 120;

    // ---- General
    bool trayOnClose = true;
    bool startWithWindows = true;     // so Auto Boost, hotkeys and Wi-Fi Gaming Mode keep working after a restart
    int settingsVersion = 4;          // 2 = 1.1: start with Windows on; 3 = 1.2: apps to close picked for you; 4 = 2.1: white default theme
    bool firstRunDone = false;
    bool trayHintShown = false;
    int lastPage = 0;
};

Settings& Cfg();                    // the live settings (UI thread edits these)
std::recursive_mutex& CfgMutex();   // lock while reading/writing from other threads
Settings CfgSnapshot();             // thread-safe copy
void LoadSettings();
void SaveSettings();
void MarkSettingsDirty();
void SaveSettingsIfDirty();         // called by the UI loop every few seconds

} // namespace sp
