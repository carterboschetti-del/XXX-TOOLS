// XXX-TOOLS - connection info, ping test and Wi-Fi Gaming Mode.
#pragma once
#include "common.h"

namespace sp {

struct NetInfo {
    bool ready = false;
    bool connected = false;
    std::string adapter;        // "Wi-Fi"
    std::string description;    // "Intel(R) Wi-Fi 6 AX201 160MHz"
    bool wifi = false;
    uint64_t linkMbps = 0;
    std::string localIp, gateway;
    std::vector<std::string> dns;
    // Wi-Fi only
    std::string ssid;
    int signal = -1;            // 0..100
    int rssi = 0;               // dBm (0 = unknown)
    std::string band;           // "2.4 GHz", "5 GHz", "6 GHz"
    int channel = 0;
    std::string wifiGen;        // "Wi-Fi 6 (802.11ax)"
    int rxMbps = 0, txMbps = 0;
    bool autoConfigOn = true;   // Windows WLAN auto config (scanning)
};

void RefreshNetInfo();          // async
NetInfo GetNetInfo();

struct PingSeries {
    std::string label, target;
    std::vector<float> samples;     // ms, -1 = lost
    int sent = 0, lost = 0, spikes = 0;
    float avg = 0, min = 0, max = 0, jitter = 0;
};

struct PingTestState {
    bool running = false, done = false;
    float progress = 0;
    int seconds = 15;
    PingSeries router, internet, internet2;
    Severity verdictSev = Severity::Good;
    std::string verdict;
    std::vector<std::string> tips;
};

void StartPingTest(int seconds);
void StopPingTest();
PingTestState GetPingTest();

// Wi-Fi Gaming Mode: stops background Wi-Fi scans (a common cause of ping
// spikes every 30-120 s). Strong mode also pauses Wi-Fi auto-connect.
bool SetWifiGamingMode(bool on, bool strong, std::string* msg);
bool WifiGamingModeOn();
void RecoverWifiGamingMode();   // called at start-up in case XXX-TOOLS crashed while it was on

Job& NetTweakJob();
void ApplyAdapterPowerFixAsync(bool on);   // adapter power saving off (needs restart)
void ApplyAdapterTuningAsync(bool on);     // roaming lowest, prefer 5 GHz, energy-efficient Ethernet off
bool AdapterPowerFixApplied();
bool AdapterTuningApplied();

} // namespace sp
