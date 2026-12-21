#pragma once
#include "../core/system.h"

namespace sp {
namespace ui {

void PageHome();
void PageBoost();
void PageTweaks();
void PageNetwork();
void NetworkPingBoostTab();   // Network > Lower ping (page_pingboost.cpp)
void SetNetworkTab(int tab);  // 0 = Lower ping, 1 = Connection
void PageCleaner();
void PageStartup();
void PageClicker();
void PageMacros();
void PageSpecs();
void PageSettings();
void PageShaders();
void PageThemes();
void PageTimer();
void PageVoice();

// Shared between pages
void ApplyHealthFix(const HealthItem& item);
void OpenOptimizeDialog();
void DrawOptimizeDialog();
void DrawGlobalModals();
void MacrosOnRecordingSaved(const std::string& name);
extern const char* kGuideUrl;

} // namespace ui
} // namespace sp
