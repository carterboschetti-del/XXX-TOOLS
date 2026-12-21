// Settings persistence: a tiny key=value INI file.
#include "settings.h"
#include "common.h"
#include <map>
#include <cstdlib>

namespace sp {

static Settings g_cfg;
static std::recursive_mutex g_cfgMutex;
static std::atomic<bool> g_dirty{false};

Settings& Cfg() { return g_cfg; }
std::recursive_mutex& CfgMutex() { return g_cfgMutex; }
Settings CfgSnapshot() { std::lock_guard<std::recursive_mutex> lk(g_cfgMutex); return g_cfg; }
void MarkSettingsDirty() { g_dirty = true; }

static std::string SettingsPath() { return AppDataDir() + "\\settings.ini"; }

// Each field is described once; the same table drives load and save.
struct Field {
    const char* key;
    enum Kind { Int, Bool, Float, Str, List } kind;
    void* ptr;
};

static std::vector<Field> Fields(Settings& s) {
    return {
        {"clkHours", Field::Int, &s.clkHours}, {"clkMins", Field::Int, &s.clkMins},
        {"clkSecs", Field::Int, &s.clkSecs}, {"clkMs", Field::Int, &s.clkMs},
        {"clkButton", Field::Int, &s.clkButton}, {"clkType", Field::Int, &s.clkType},
        {"clkRepeatMode", Field::Int, &s.clkRepeatMode}, {"clkRepeatCount", Field::Int, &s.clkRepeatCount},
        {"clkPosMode", Field::Int, &s.clkPosMode}, {"clkX", Field::Int, &s.clkX}, {"clkY", Field::Int, &s.clkY},
        {"clkHoldMs", Field::Int, &s.clkHoldMs},
        {"hkClickerVk", Field::Int, &s.hkClickerVk}, {"hkClickerMods", Field::Int, &s.hkClickerMods},
        {"hkMacroPlayVk", Field::Int, &s.hkMacroPlayVk}, {"hkMacroPlayMods", Field::Int, &s.hkMacroPlayMods},
        {"hkMacroRecVk", Field::Int, &s.hkMacroRecVk}, {"hkMacroRecMods", Field::Int, &s.hkMacroRecMods},
        {"macRepeatMode", Field::Int, &s.macRepeatMode}, {"macRepeatCount", Field::Int, &s.macRepeatCount},
        {"macSpeed", Field::Float, &s.macSpeed}, {"macRecordMoves", Field::Bool, &s.macRecordMoves},
        {"macSelected", Field::Str, &s.macSelected},
        {"safetyLock", Field::Bool, &s.safetyLock},
        {"autoBoost", Field::Bool, &s.autoBoost}, {"boostCloseApps", Field::Bool, &s.boostCloseApps},
        {"boostForceClose", Field::Bool, &s.boostForceClose}, {"boostPower", Field::Bool, &s.boostPower},
        {"boostWifi", Field::Bool, &s.boostWifi}, {"wifiStrongMode", Field::Bool, &s.wifiStrongMode},
        {"boostStandby", Field::Bool, &s.boostStandby}, {"boostReopen", Field::Bool, &s.boostReopen},
        {"boostNotify", Field::Bool, &s.boostNotify},
        {"closeList", Field::List, &s.closeList}, {"customGames", Field::List, &s.customGames},
        {"themeName", Field::Str, &s.themeName}, {"themeAccent", Field::Str, &s.themeAccent},
        {"themeBg", Field::Str, &s.themeBg}, {"themePanel", Field::Str, &s.themePanel},
        {"themeSidebar", Field::Str, &s.themeSidebar}, {"themeText", Field::Str, &s.themeText},
        {"bgPicture", Field::Str, &s.bgPicture}, {"bgShow", Field::Bool, &s.bgShow}, {"bgDim", Field::Int, &s.bgDim},
        {"bgBlur", Field::Int, &s.bgBlur}, {"bgSeeThrough", Field::Int, &s.bgSeeThrough},
        {"secretUnlocked", Field::Bool, &s.secretUnlocked},
        {"jagMode", Field::Bool, &s.jagMode}, {"jagBlood", Field::Bool, &s.jagBlood}, {"autoUpdate", Field::Bool, &s.autoUpdate},
        {"cleanRecent", Field::Bool, &s.cleanRecent}, {"cleanAtStartup", Field::Bool, &s.cleanAtStartup},
        {"timerOn", Field::Bool, &s.timerOn}, {"timerRes", Field::Int, &s.timerRes},
        {"timerMode", Field::Int, &s.timerMode}, {"timerBatteryPause", Field::Bool, &s.timerBatteryPause},
        {"timerTuned", Field::Int, &s.timerTuned}, {"timerBoot", Field::Str, &s.timerBoot},
        {"voiceOn", Field::Bool, &s.voiceOn}, {"voicePitch", Field::Float, &s.voicePitch},
        {"voiceReverb", Field::Int, &s.voiceReverb}, {"voiceRoom", Field::Int, &s.voiceRoom},
        {"voiceVolume", Field::Int, &s.voiceVolume}, {"voiceMic", Field::Str, &s.voiceMic}, {"voiceOut", Field::Str, &s.voiceOut},
        {"voiceMonitor", Field::Bool, &s.voiceMonitor}, {"voiceMonitorDev", Field::Str, &s.voiceMonitorDev},
        {"voiceFormant", Field::Float, &s.voiceFormant}, {"voiceEffect", Field::Int, &s.voiceEffect},
        {"voiceBass", Field::Int, &s.voiceBass}, {"voiceMid", Field::Int, &s.voiceMid}, {"voiceTreble", Field::Int, &s.voiceTreble},
        {"voicePreset", Field::Str, &s.voicePreset}, {"voiceFavs", Field::Str, &s.voiceFavs}, {"voiceKeys", Field::Str, &s.voiceKeys},
        {"hkVoiceVk", Field::Int, &s.hkVoiceVk}, {"hkVoiceMods", Field::Int, &s.hkVoiceMods},
        {"robloxCap", Field::Int, &s.robloxCap}, {"fortniteCap", Field::Int, &s.fortniteCap},
        {"trayOnClose", Field::Bool, &s.trayOnClose}, {"startWithWindows", Field::Bool, &s.startWithWindows},
        {"firstRunDone", Field::Bool, &s.firstRunDone}, {"trayHintShown", Field::Bool, &s.trayHintShown},
        {"settingsVersion", Field::Int, &s.settingsVersion},
        {"lastPage", Field::Int, &s.lastPage},
    };
}

void LoadSettings() {
    std::lock_guard<std::recursive_mutex> lk(g_cfgMutex);
    std::string text;
    if (!ReadTextFile(SettingsPath(), text)) return;
    std::map<std::string, std::string> kv;
    for (auto& rawLine : Split(text, '\n')) {
        std::string line = Trim(rawLine);
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        kv[Trim(line.substr(0, eq))] = Trim(line.substr(eq + 1));
    }
    // Settings from 1.0 (no version): start with Windows was off by default then. 1.1 keeps XXX-TOOLS
    // running after a restart, so turn it on once for those too.
    int ver = kv.count("settingsVersion") ? atoi(kv["settingsVersion"].c_str()) : 0;
    if (ver < 2) kv["startWithWindows"] = "1";   // 1.1 keeps XXX-TOOLS running after a restart
    if (ver < 3) {
        // 1.2: if no apps were picked yet, Boost now closes the usual background apps (and re-opens them after).
        if (Trim(kv["closeList"]).empty()) {
            std::string joined;
            for (auto& n : DefaultCloseList()) joined += (joined.empty() ? "" : "|") + n;
            kv["closeList"] = joined;
            kv["boostReopen"] = "1";
        }
    }
    if (ver < 4) {
        // 2.1: the default theme is white instead of red. Anyone still on the old red default moves to it.
        auto is = [&](const char* k, const char* v) { return kv.count(k) && ToLower(Trim(kv[k])) == v; };
        if (is("themeAccent", "#e5383b") && is("themeBg", "#0a0a0a") && is("themePanel", "#131313") &&
            is("themeSidebar", "#050505") && is("themeText", "#f2f2f2")) {
            kv["themeAccent"] = "#F5F5F5";
            kv["themeName"] = "Black & White";
        }
    }
    if (ver < 4) {
        kv["settingsVersion"] = "4";
        MarkSettingsDirty();
    }
    for (auto& f : Fields(g_cfg)) {
        auto it = kv.find(f.key);
        if (it == kv.end()) continue;
        const std::string& v = it->second;
        switch (f.kind) {
        case Field::Int: *(int*)f.ptr = atoi(v.c_str()); break;
        case Field::Bool: *(bool*)f.ptr = (v == "1" || v == "true"); break;
        case Field::Float: *(float*)f.ptr = (float)atof(v.c_str()); break;
        case Field::Str: *(std::string*)f.ptr = v; break;
        case Field::List: {
            auto& list = *(std::vector<std::string>*)f.ptr;
            list.clear();
            for (auto& item : Split(v, '|')) if (!Trim(item).empty()) list.push_back(ToLower(Trim(item)));
            break;
        }
        }
    }
    // Clamp anything a hand-edited file could break.
    auto clamp = [](int& v, int lo, int hi) { if (v < lo) v = lo; if (v > hi) v = hi; };
    clamp(g_cfg.clkHours, 0, 99); clamp(g_cfg.clkMins, 0, 59); clamp(g_cfg.clkSecs, 0, 59); clamp(g_cfg.clkMs, 0, 999);
    clamp(g_cfg.clkButton, 0, 2); clamp(g_cfg.clkType, 0, 1); clamp(g_cfg.clkRepeatMode, 0, 1);
    clamp(g_cfg.clkRepeatCount, 1, 1000000); clamp(g_cfg.clkPosMode, 0, 1); clamp(g_cfg.clkHoldMs, 0, 1000);
    clamp(g_cfg.macRepeatMode, 0, 1); clamp(g_cfg.macRepeatCount, 1, 100000);
    if (g_cfg.macSpeed < 0.25f) g_cfg.macSpeed = 0.25f;
    if (g_cfg.macSpeed > 4.f) g_cfg.macSpeed = 4.f;
    clamp(g_cfg.robloxCap, 30, 240); clamp(g_cfg.fortniteCap, 0, 360);
    clamp(g_cfg.lastPage, 0, 20);
    clamp(g_cfg.voiceReverb, 0, 100); clamp(g_cfg.voiceRoom, 0, 100); clamp(g_cfg.voiceVolume, 0, 200);
    if (!(g_cfg.voicePitch >= -12.f && g_cfg.voicePitch <= 12.f)) g_cfg.voicePitch = 0.f;
    if (!(g_cfg.voiceFormant >= 0.6f && g_cfg.voiceFormant <= 1.6f)) g_cfg.voiceFormant = 1.f;
    clamp(g_cfg.voiceEffect, 0, 6); clamp(g_cfg.voiceBass, 0, 100); clamp(g_cfg.voiceMid, 0, 100); clamp(g_cfg.voiceTreble, 0, 100);
    clamp(g_cfg.timerRes, 1, 156250); clamp(g_cfg.timerMode, 0, 1); clamp(g_cfg.timerTuned, 0, 156250);
    clamp(g_cfg.bgDim, 0, 90); clamp(g_cfg.bgBlur, 0, 10); clamp(g_cfg.bgSeeThrough, 0, 60);
    // The picture must be a plain file name inside the app folder.
    if (g_cfg.bgPicture.find_first_of("\\/:") != std::string::npos) g_cfg.bgPicture.clear();
}

void SaveSettings() {
    std::string out = "# XXX-TOOLS settings\n";
    {
        std::lock_guard<std::recursive_mutex> lk(g_cfgMutex);
        for (auto& f : Fields(g_cfg)) {
            out += f.key;
            out += "=";
            switch (f.kind) {
            case Field::Int: out += std::to_string(*(int*)f.ptr); break;
            case Field::Bool: out += *(bool*)f.ptr ? "1" : "0"; break;
            case Field::Float: out += Fmt("%.3f", *(float*)f.ptr); break;
            case Field::Str: out += *(std::string*)f.ptr; break;
            case Field::List: out += Join(*(std::vector<std::string>*)f.ptr, "|"); break;
            }
            out += "\n";
        }
    }
    WriteTextFile(SettingsPath(), out);
    g_dirty = false;
}

void SaveSettingsIfDirty() {
    if (g_dirty.exchange(false)) SaveSettings();
}

} // namespace sp
