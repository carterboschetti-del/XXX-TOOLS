// Functions shared between Windows modules (not used by the UI directly).
#pragma once
#include "winutil.h"
#include <string>
#include <vector>
#include <cstdint>

namespace sp {
namespace internal {
std::vector<GUID> AllPowerSchemes();        // every power plan on this PC
void ApplyWirelessPowerAllPlans();          // Wi-Fi adapter power saving -> Maximum Performance in every plan

void RevertNetworkChanges(std::vector<std::string>& log);
void RevertPingBooster(std::vector<std::string>& log);   // game traffic priority (pingboost_win.cpp)
void RevertStartupChanges(std::vector<std::string>& log);
void RevertGameChanges(std::vector<std::string>& log);
uint64_t QuickCleanTemp(std::vector<std::string>& log);
void AdapterPowerFixSync(bool on, std::vector<std::string>& log);
bool ApplyTweakSync(int tweakId, bool on, std::string& msg);
void NoteShaderChangedOutside();            // the main window got WM_APP_SHADER
void ShaderAppClosing();                    // stops the shader helper too, unless it should keep running

bool MainWindowHidden();                    // the window is hidden in the tray
// Updates (update_win.cpp)
void UpdateNoteStart(const std::string& updatedFrom);   // once, right after the settings load ("" = normal start)
bool UpdateInstallAtStart(HANDLE* single, bool hidden);  // a newer version was put in place and started: quit now
bool UpdateWantsIdleInstall();              // a checked update is waiting and may be installed by itself
bool FinishPendingUpdate(HANDLE* single);   // the very last step of closing: swap in the new exe and start it

} // namespace internal
} // namespace sp
