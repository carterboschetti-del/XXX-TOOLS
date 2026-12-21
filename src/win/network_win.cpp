// Network: connection details, ping test, Wi-Fi Gaming Mode, adapter tweaks.
#include <winsock2.h>
#include <ws2tcpip.h>
#include "winutil.h"
#include <atomic>
#include "backup.h"
#include "internal.h"
#include "../core/network.h"
#include "../core/settings.h"
#include <iphlpapi.h>
#include <icmpapi.h>
#include <wlanapi.h>
#include <powrprof.h>
#include <thread>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace sp {

using namespace win;

namespace {

std::mutex g_nm;
NetInfo g_net;
std::atomic<bool> g_netScanning{false};
std::string g_adapterGuid;   // {GUID} of the active adapter
Job g_netJob;

std::string Ipv4ToString(const sockaddr* sa) {
    if (!sa || sa->sa_family != AF_INET) return "";
    const BYTE* b = (const BYTE*)&((const sockaddr_in*)sa)->sin_addr;
    return Fmt("%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}

bool ParseIpv4(const std::string& s, IPAddr& out) {
    unsigned a, b, c, d;
    if (sscanf(s.c_str(), "%u.%u.%u.%u", &a, &b, &c, &d) != 4 || a > 255 || b > 255 || c > 255 || d > 255) return false;
    BYTE bytes[4] = {(BYTE)a, (BYTE)b, (BYTE)c, (BYTE)d};
    memcpy(&out, bytes, 4);
    return true;
}

std::string WifiGen(int phy) {
    switch (phy) {
    case 4: return "802.11a";
    case 5: return "802.11b";
    case 6: return "802.11g";
    case 7: return "Wi-Fi 4 (802.11n)";
    case 8: return "Wi-Fi 5 (802.11ac)";
    case 10: return "Wi-Fi 6 (802.11ax)";
    case 11: return "Wi-Fi 7 (802.11be)";
    default: return "";
    }
}

std::string GuidBraced(const GUID& g) { return "{" + GuidToString(g) + "}"; }

void FillWifi(NetInfo& ni, const std::string& adapterGuid) {
    HANDLE h = nullptr;
    DWORD ver = 0;
    if (WlanOpenHandle(2, nullptr, &ver, &h) != ERROR_SUCCESS) return;
    PWLAN_INTERFACE_INFO_LIST list = nullptr;
    if (WlanEnumInterfaces(h, nullptr, &list) == ERROR_SUCCESS && list) {
        for (DWORD i = 0; i < list->dwNumberOfItems; i++) {
            WLAN_INTERFACE_INFO& itf = list->InterfaceInfo[i];
            if (!IEquals(GuidBraced(itf.InterfaceGuid), adapterGuid)) continue;
            DWORD size = 0;
            WLAN_OPCODE_VALUE_TYPE vt;
            PWLAN_CONNECTION_ATTRIBUTES ca = nullptr;
            if (WlanQueryInterface(h, &itf.InterfaceGuid, wlan_intf_opcode_current_connection, nullptr, &size,
                                   (PVOID*)&ca, &vt) == ERROR_SUCCESS && ca) {
                auto& as = ca->wlanAssociationAttributes;
                ni.ssid.assign((const char*)as.dot11Ssid.ucSSID, as.dot11Ssid.uSSIDLength);
                ni.signal = (int)as.wlanSignalQuality;
                ni.rxMbps = (int)(as.ulRxRate / 1000);
                ni.txMbps = (int)(as.ulTxRate / 1000);
                ni.wifiGen = WifiGen((int)as.dot11PhyType);
                PULONG ch = nullptr;
                if (WlanQueryInterface(h, &itf.InterfaceGuid, wlan_intf_opcode_channel_number, nullptr, &size, (PVOID*)&ch,
                                       &vt) == ERROR_SUCCESS && ch) {
                    ni.channel = (int)*ch;
                    WlanFreeMemory(ch);
                }
                PWLAN_BSS_LIST bss = nullptr;
                if (WlanGetNetworkBssList(h, &itf.InterfaceGuid, &as.dot11Ssid, dot11_BSS_type_infrastructure,
                                          ca->wlanSecurityAttributes.bSecurityEnabled, nullptr, &bss) == ERROR_SUCCESS && bss) {
                    for (DWORD b = 0; b < bss->dwNumberOfItems; b++) {
                        auto& e = bss->wlanBssEntries[b];
                        if (memcmp(e.dot11Bssid, as.dot11Bssid, 6) != 0) continue;
                        ULONG khz = e.ulChCenterFrequency;
                        ni.band = khz < 3000000 ? "2.4 GHz" : khz < 5925000 ? "5 GHz" : "6 GHz";
                        ni.rssi = (int)e.lRssi;
                    }
                    WlanFreeMemory(bss);
                }
                if (ni.band.empty() && ni.channel > 0) ni.band = ni.channel <= 14 ? "2.4 GHz" : "5 GHz";
                WlanFreeMemory(ca);
            }
            PBOOL ac = nullptr;
            if (WlanQueryInterface(h, &itf.InterfaceGuid, wlan_intf_opcode_autoconf_enabled, nullptr, &size, (PVOID*)&ac,
                                   &vt) == ERROR_SUCCESS && ac) {
                ni.autoConfigOn = *ac != FALSE;
                WlanFreeMemory(ac);
            }
        }
        WlanFreeMemory(list);
    }
    WlanCloseHandle(h, nullptr);
}

NetInfo ReadNetInfo(std::string& adapterGuid) {
    NetInfo ni;
    ni.ready = true;
    DWORD bestIf = 0;
    IPAddr google = 0;
    ParseIpv4("8.8.8.8", google);
    GetBestInterface(google, &bestIf);
    ULONG size = 32 * 1024;
    std::vector<BYTE> buf(size);
    ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST;
    ULONG r = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, (PIP_ADAPTER_ADDRESSES)buf.data(), &size);
    if (r == ERROR_BUFFER_OVERFLOW) {
        buf.resize(size);
        r = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, (PIP_ADAPTER_ADDRESSES)buf.data(), &size);
    }
    if (r != NO_ERROR) return ni;
    PIP_ADAPTER_ADDRESSES chosen = nullptr;
    for (auto* a = (PIP_ADAPTER_ADDRESSES)buf.data(); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        if (a->IfIndex == bestIf) { chosen = a; break; }
        if (!chosen && a->FirstGatewayAddress) chosen = a;
    }
    if (!chosen) return ni;
    ni.connected = true;
    ni.adapter = U(chosen->FriendlyName);
    ni.description = U(chosen->Description);
    ni.wifi = chosen->IfType == IF_TYPE_IEEE80211;
    ni.linkMbps = chosen->TransmitLinkSpeed / 1000000ull;
    for (auto* u = chosen->FirstUnicastAddress; u; u = u->Next) {
        std::string ip = Ipv4ToString(u->Address.lpSockaddr);
        if (!ip.empty()) { ni.localIp = ip; break; }
    }
    for (auto* g = chosen->FirstGatewayAddress; g; g = g->Next) {
        std::string ip = Ipv4ToString(g->Address.lpSockaddr);
        if (!ip.empty()) { ni.gateway = ip; break; }
    }
    for (auto* d = chosen->FirstDnsServerAddress; d; d = d->Next) {
        std::string ip = Ipv4ToString(d->Address.lpSockaddr);
        if (!ip.empty()) ni.dns.push_back(ip);
    }
    adapterGuid = chosen->AdapterName;   // "{GUID}"
    if (ni.wifi) FillWifi(ni, adapterGuid);
    return ni;
}

// ---------------------------------------------------------------- ping test
std::mutex g_pm;
PingTestState g_ping;
std::atomic<bool> g_pingStop{false};

void ComputeStats(PingSeries& s) {
    std::vector<float> ok;
    for (float v : s.samples) if (v >= 0) ok.push_back(v);
    s.sent = (int)s.samples.size();
    s.lost = s.sent - (int)ok.size();
    if (ok.empty()) { s.avg = s.min = s.max = s.jitter = 0; s.spikes = 0; return; }
    double sum = 0;
    s.min = ok[0]; s.max = ok[0];
    for (float v : ok) { sum += v; s.min = std::min(s.min, v); s.max = std::max(s.max, v); }
    s.avg = (float)(sum / ok.size());
    double jit = 0;
    int pairs = 0;
    float prev = -1;
    for (float v : s.samples) {
        if (v >= 0 && prev >= 0) { jit += std::fabs(v - prev); pairs++; }
        prev = v;
    }
    s.jitter = pairs ? (float)(jit / pairs) : 0;
    std::vector<float> sorted = ok;
    std::sort(sorted.begin(), sorted.end());
    float median = sorted[sorted.size() / 2];
    float threshold = median + std::max(20.f, median);
    s.spikes = 0;
    for (float v : ok) if (v > threshold) s.spikes++;
}

void PingWorker(PingSeries PingTestState::*member, std::string target, double endTime) {
    IPAddr ip = 0;
    if (!ParseIpv4(target, ip)) return;
    HANDLE icmp = IcmpCreateFile();
    if (icmp == INVALID_HANDLE_VALUE) return;
    char payload[32] = "XXX-TOOLS ping test";
    std::vector<BYTE> reply(sizeof(ICMP_ECHO_REPLY) + sizeof(payload) + 64);
    while (!g_pingStop && NowSeconds() < endTime) {
        double t0 = NowSeconds();
        float rtt = -1;
        DWORD n = IcmpSendEcho(icmp, ip, payload, sizeof(payload), nullptr, reply.data(), (DWORD)reply.size(), 1000);
        if (n > 0) {
            auto* rep = (PICMP_ECHO_REPLY)reply.data();
            if (rep->Status == IP_SUCCESS) rtt = (float)rep->RoundTripTime;
        }
        {
            std::lock_guard<std::mutex> lk(g_pm);
            (g_ping.*member).samples.push_back(rtt);
            ComputeStats(g_ping.*member);
        }
        RequestRedraw();
        double spent = NowSeconds() - t0;
        if (spent < 0.25) Sleep((DWORD)((0.25 - spent) * 1000));
    }
    IcmpCloseHandle(icmp);
}

void BuildVerdict(PingTestState& p, bool wifi) {
    p.tips.clear();
    const PingSeries& r = p.router;
    const PingSeries& n = p.internet;
    float rLoss = r.sent ? 100.f * r.lost / r.sent : 0;
    float nLoss = n.sent ? 100.f * n.lost / n.sent : 0;
    bool routerTested = r.sent > 0 && r.lost < r.sent;
    bool routerBad = routerTested && (rLoss > 1.f || r.spikes >= 2 || r.jitter > 6.f || r.avg > 12.f);
    bool netBad = n.sent > 0 && (nLoss > 2.f || n.avg > 120.f || n.jitter > 25.f);
    if (n.sent > 0 && n.lost == n.sent) {
        p.verdictSev = Severity::Critical;
        p.verdict = "The internet didn't answer at all. Check that you're connected.";
        return;
    }
    if (routerBad) {
        p.verdictSev = Severity::Warning;
        p.verdict = wifi ? "Your Wi-Fi is causing lag spikes: even the router (right next to you) answers slowly or unevenly."
                         : "Your home network is unstable: even the router answers slowly or unevenly.";
        if (wifi) {
            p.tips.push_back("Turn on Wi-Fi Gaming Mode below (stops background Wi-Fi scans).");
            p.tips.push_back("Move closer to the router, or remove things between you and it.");
            p.tips.push_back("Connect to your router's 5 GHz network if it has one.");
            p.tips.push_back("An Ethernet cable (or a powerline adapter) fixes Wi-Fi lag for good.");
        } else {
            p.tips.push_back("Try another Ethernet cable or router port, and restart the router.");
            p.tips.push_back("Check if someone else is downloading or streaming 4K right now.");
        }
    } else if (netBad) {
        p.verdictSev = Severity::Warning;
        p.verdict = "Your home network is fine, but your internet connection is slow or unstable right now.";
        p.tips.push_back("Pause downloads, game updates and video streams on other devices.");
        p.tips.push_back("Restart your router (unplug it for 30 seconds).");
        p.tips.push_back("In each game, pick the server region with the lowest ping.");
        p.tips.push_back("If it stays like this, contact your internet provider.");
    } else {
        p.verdictSev = Severity::Good;
        p.verdict = "Your connection looks healthy.";
        p.tips.push_back("If your in-game ping is still high, the game server is far away: choose the closest region in the game.");
        if (wifi) p.tips.push_back("Wi-Fi can still spike now and then; Wi-Fi Gaming Mode helps with that while you play.");
    }
    if (!routerTested && r.sent > 0)
        p.tips.push_back("Your router doesn't answer pings, so only the internet was tested. That's normal for some routers.");
}

// ---------------------------------------------------------------- Wi-Fi Gaming Mode
std::mutex g_wm;
HANDLE g_wlan = nullptr;
std::atomic<bool> g_wifiModeOn{false};          // read by the UI every frame, without waiting on g_wm
bool g_safetyTask = false;                       // our one-shot recovery task is registered
const char* const kAutoconfMark = "wifi:autoconf_off:";   // + interface GUID: auto-connect was turned off by us
const wchar_t* const kWifiSafetyTask = L"XXX-TOOLS Wi-Fi Safety";

// The Windows name of a network interface ("Wi-Fi", "Wi-Fi 2"), as netsh expects it.
std::wstring InterfaceName(const GUID& g) {
    ULONG size = 32 * 1024;
    std::vector<BYTE> buf(size);
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_ALL_INTERFACES;
    ULONG r = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, (PIP_ADAPTER_ADDRESSES)buf.data(), &size);
    if (r == ERROR_BUFFER_OVERFLOW) {
        buf.resize(size);
        r = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, (PIP_ADAPTER_ADDRESSES)buf.data(), &size);
    }
    if (r != NO_ERROR) return L"";
    std::string want = GuidToString(g);
    for (auto* a = (PIP_ADAPTER_ADDRESSES)buf.data(); a; a = a->Next) {
        std::string n = ToLower(a->AdapterName ? std::string(a->AdapterName) : std::string());
        if (n.size() > 2 && n.front() == '{') n = n.substr(1, n.size() - 2);
        if (n == want && a->FriendlyName) return a->FriendlyName;
    }
    return L"";
}

std::wstring XmlEscW(const std::wstring& s) {
    std::wstring o;
    for (wchar_t c : s) {
        if (c == L'&') o += L"&amp;";
        else if (c == L'<') o += L"&lt;";
        else if (c == L'>') o += L"&gt;";
        else if (c == L'"') o += L"&quot;";
        else o += c;
    }
    return o;
}

// Strong mode turns Wi-Fi auto-connect off, and that setting survives a restart. If XXX-TOOLS can't
// turn it back on (crash, power cut, killed from Task Manager), this one-shot task does it at the next
// start-up or sign-in, running as SYSTEM, then deletes itself. XXX-TOOLS deletes it after a normal revert.
bool RegisterWifiSafetyTask(const std::vector<std::wstring>& names) {
    if (names.empty()) return false;
    std::wstring args = L"/c";
    for (auto& n : names) args += L" netsh wlan set autoconfig enabled=yes interface=\"" + n + L"\" &";
    args += L" schtasks /delete /tn \"" + std::wstring(kWifiSafetyTask) + L"\" /f";
    std::wstring xml =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        L"  <RegistrationInfo><Description>Turns Wi-Fi auto-connect back on if XXX-TOOLS closed unexpectedly while "
        L"Wi-Fi Gaming Mode (Strong mode) was on. Deletes itself after it runs.</Description></RegistrationInfo>\r\n"
        L"  <Triggers>\r\n"
        L"    <BootTrigger><Enabled>true</Enabled><Delay>PT1M</Delay></BootTrigger>\r\n"
        L"    <LogonTrigger><Enabled>true</Enabled><Delay>PT20S</Delay></LogonTrigger>\r\n"
        L"  </Triggers>\r\n"
        L"  <Principals><Principal id=\"Author\"><UserId>S-1-5-18</UserId><RunLevel>HighestAvailable</RunLevel></Principal></Principals>\r\n"
        L"  <Settings>\r\n"
        L"    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\r\n"
        L"    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\r\n"
        L"    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\r\n"
        L"    <StartWhenAvailable>true</StartWhenAvailable>\r\n"
        L"    <ExecutionTimeLimit>PT5M</ExecutionTimeLimit>\r\n"
        L"    <Enabled>true</Enabled>\r\n"
        L"  </Settings>\r\n"
        L"  <Actions Context=\"Author\"><Exec><Command>cmd.exe</Command><Arguments>" + XmlEscW(args) +
        L"</Arguments></Exec></Actions>\r\n"
        L"</Task>\r\n";
    std::string bytes = "\xFF\xFE";
    bytes.append((const char*)xml.data(), xml.size() * sizeof(wchar_t));
    std::wstring path = W(AppDataDir()) + L"\\wifi-safety-task.xml";
    if (!WriteFileBytes(path, bytes)) return false;
    RunResult rr = RunHidden(L"schtasks.exe /create /tn \"" + std::wstring(kWifiSafetyTask) + L"\" /xml \"" + path + L"\" /f", 30000);
    DeleteFileW(path.c_str());
    bool ok = rr.started && !rr.timedOut && rr.exitCode == 0;
    Log("Wi-Fi safety task %s", ok ? "registered" : ("NOT registered: " + Trim(rr.output)).c_str());
    return ok;
}

void RemoveWifiSafetyTask() {
    RunResult rr = RunHidden(L"schtasks.exe /delete /tn \"" + std::wstring(kWifiSafetyTask) + L"\" /f", 15000);
    RunHidden(L"schtasks.exe /delete /tn \"XXX Wi-Fi Safety\" /f", 15000);   // name used before XXX-TOOLS
    Log("Wi-Fi safety task removed (%s)", rr.exitCode == 0 ? "ok" : "it wasn't there");
}

bool OpenWlan(std::string& msg) {
    if (g_wlan) return true;
    DWORD ver = 0;
    if (WlanOpenHandle(2, nullptr, &ver, &g_wlan) != ERROR_SUCCESS) { g_wlan = nullptr; msg = "No Wi-Fi adapter found."; return false; }
    return true;
}

bool WlanTurnOn(bool strong, std::string& msg) {
    if (!OpenWlan(msg)) return false;
    PWLAN_INTERFACE_INFO_LIST list = nullptr;
    if (WlanEnumInterfaces(g_wlan, nullptr, &list) != ERROR_SUCCESS || !list) { msg = "No Wi-Fi adapter found."; return false; }
    std::vector<WLAN_INTERFACE_INFO> conn;
    for (DWORD i = 0; i < list->dwNumberOfItems; i++)
        if (list->InterfaceInfo[i].isState == wlan_interface_state_connected) conn.push_back(list->InterfaceInfo[i]);
    WlanFreeMemory(list);
    if (conn.empty()) { msg = "Wi-Fi Gaming Mode couldn't start: you're not connected to Wi-Fi."; return false; }

    // Strong mode only with the safety net in place; otherwise fall back to the normal mode.
    if (strong) {
        bool needTask = !g_safetyTask;
        std::vector<std::wstring> names;
        for (auto& itf : conn) {
            std::wstring n = InterfaceName(itf.InterfaceGuid);
            if (n.empty()) { needTask = true; names.clear(); break; }
            names.push_back(n);
            std::string v;
            if (!backup::GetExtra(kAutoconfMark + GuidToString(itf.InterfaceGuid), v)) needTask = true;
        }
        if (names.empty()) strong = false;
        else if (needTask) {
            // Also cover adapters still marked from before (e.g. unplugged when auto-connect was restored).
            for (auto& kv : backup::ExtrasWithPrefix(kAutoconfMark)) {
                std::wstring n = W(kv.second);
                if (!n.empty() && std::find(names.begin(), names.end(), n) == names.end()) names.push_back(n);
            }
            if (RegisterWifiSafetyTask(names)) g_safetyTask = true;
            else {
                Log("Strong mode skipped: the Wi-Fi safety task couldn't be set up");
                strong = false;
            }
        }
    }

    int changed = 0;
    DWORD lastErr = 0;
    for (auto& itf : conn) {
        BOOL bgScan = FALSE, streaming = TRUE, autoconf = FALSE;
        DWORD e1 = WlanSetInterface(g_wlan, &itf.InterfaceGuid, wlan_intf_opcode_background_scan_enabled, sizeof(BOOL), &bgScan, nullptr);
        DWORD e2 = WlanSetInterface(g_wlan, &itf.InterfaceGuid, wlan_intf_opcode_media_streaming_mode, sizeof(BOOL), &streaming, nullptr);
        DWORD e3 = ERROR_SUCCESS;
        if (strong) {
            std::string mark = kAutoconfMark + GuidToString(itf.InterfaceGuid), old;
            bool had = backup::GetExtra(mark, old);
            backup::SetExtra(mark, U(InterfaceName(itf.InterfaceGuid)), false);   // remember BEFORE changing it
            e3 = WlanSetInterface(g_wlan, &itf.InterfaceGuid, wlan_intf_opcode_autoconf_enabled, sizeof(BOOL), &autoconf, nullptr);
            if (e3 != ERROR_SUCCESS && !had) backup::ClearExtra(mark);
        }
        if (e1 == ERROR_SUCCESS || e2 == ERROR_SUCCESS || (strong && e3 == ERROR_SUCCESS)) changed++;
        else lastErr = e1 ? e1 : e2;
    }
    if (!changed) {
        msg = Fmt("Wi-Fi Gaming Mode couldn't start (error %lu).", (unsigned long)lastErr);
        return false;
    }
    msg = strong ? "Wi-Fi Gaming Mode on: background scans and auto-connect paused."
                 : "Wi-Fi Gaming Mode on: background scans paused.";
    return true;
}

// Puts everything back. Returns false while an adapter still has auto-connect off (e.g. it was unplugged):
// that marker stays saved, so XXX-TOOLS tries again next time it starts (and the safety task stays too).
bool WlanTurnOff(std::string& msg) {
    auto marks = backup::ExtrasWithPrefix(kAutoconfMark);
    if (!OpenWlan(msg)) {
        msg = marks.empty() ? "Wi-Fi settings restored." : "Couldn't reach Wi-Fi to turn auto-connect back on. XXX-TOOLS will try again next time it starts.";
        return marks.empty();
    }
    PWLAN_INTERFACE_INFO_LIST list = nullptr;
    if (WlanEnumInterfaces(g_wlan, nullptr, &list) == ERROR_SUCCESS && list) {
        for (DWORD i = 0; i < list->dwNumberOfItems; i++) {
            WLAN_INTERFACE_INFO& itf = list->InterfaceInfo[i];
            BOOL bgScan = TRUE, streaming = FALSE, autoconf = TRUE;
            WlanSetInterface(g_wlan, &itf.InterfaceGuid, wlan_intf_opcode_background_scan_enabled, sizeof(BOOL), &bgScan, nullptr);
            WlanSetInterface(g_wlan, &itf.InterfaceGuid, wlan_intf_opcode_media_streaming_mode, sizeof(BOOL), &streaming, nullptr);
            std::string mark = kAutoconfMark + GuidToString(itf.InterfaceGuid);
            std::string v;
            if (backup::GetExtra(mark, v)) {
                DWORD e = WlanSetInterface(g_wlan, &itf.InterfaceGuid, wlan_intf_opcode_autoconf_enabled, sizeof(BOOL), &autoconf, nullptr);
                if (e == ERROR_SUCCESS) backup::ClearExtra(mark);
                else Log("Couldn't turn Wi-Fi auto-connect back on for %s (error %lu)", v.c_str(), (unsigned long)e);
            }
        }
        WlanFreeMemory(list);
    }
    size_t left = backup::ExtrasWithPrefix(kAutoconfMark).size();
    if (left == 0 && (!marks.empty() || g_safetyTask)) {
        RemoveWifiSafetyTask();
        g_safetyTask = false;
    }
    if (left) {
        msg = "Wi-Fi Gaming Mode off, but auto-connect couldn't be turned back on for an adapter that isn't there right now. "
              "XXX-TOOLS will try again next time it starts.";
        return false;
    }
    msg = "Wi-Fi Gaming Mode off: normal Wi-Fi scanning restored.";
    return true;
}

// ---------------------------------------------------------------- adapter class key
const wchar_t* kNetClass = L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e972-e325-11ce-bfc1-08002be10318}";
const GUID kSubWireless = {0x19cbb8fa, 0x5279, 0x450e, {0x9f, 0xac, 0x8a, 0x3d, 0x5f, 0xed, 0xd0, 0xc1}};
const GUID kWirelessPs = {0x12bbebe6, 0x58d6, 0x4636, {0x95, 0xbb, 0x32, 0x17, 0xef, 0x86, 0x7c, 0x1a}};

std::wstring AdapterClassKey(const std::string& adapterGuid) {
    for (auto& sub : RegSubkeys(HKEY_LOCAL_MACHINE, kNetClass)) {
        std::wstring path = std::wstring(kNetClass) + L"\\" + sub;
        std::wstring id;
        if (RegGetString(HKEY_LOCAL_MACHINE, path, L"NetCfgInstanceId", id) && IEquals(U(id), adapterGuid)) return path;
    }
    return L"";
}

std::string ActiveAdapterGuid(NetInfo* niOut = nullptr) {
    std::string guid;
    NetInfo ni = ReadNetInfo(guid);
    if (niOut) *niOut = ni;
    return guid;
}

void TuningSync(bool on, std::vector<std::string>& log) {
    if (on) {
        NetInfo ni;
        ActiveAdapterGuid(&ni);
        if (!ni.connected) { log.push_back("No active network adapter found."); return; }
        std::string script =
            "$ErrorActionPreference='SilentlyContinue'\n"
            "$n = " + PsQuoteU(ni.adapter) + "\n"
            "function SetProp($disp, $pattern) {\n"
            "  $p = Get-NetAdapterAdvancedProperty -Name $n -DisplayName $disp\n"
            "  if ($p) {\n"
            "    $v = $p.ValidDisplayValues | Where-Object { $_ -match $pattern } | Select-Object -First 1\n"
            "    if ($v -and $p.DisplayValue -ne $v) {\n"
            "      try { Set-NetAdapterAdvancedProperty -Name $n -DisplayName $disp -DisplayValue $v -NoRestart -ErrorAction Stop; \"SET`t$disp`t$($p.DisplayValue)`t$v\" } catch { \"FAIL`t$disp\" }\n"
            "    } elseif ($v) { \"SAME`t$disp`t$v\" }\n"
            "  }\n"
            "}\n"
            "SetProp 'Roaming Aggressiveness' 'Lowest'\n"
            "SetProp 'Preferred Band' 'Prefer 5'\n"
            "SetProp 'MIMO Power Save Mode' 'No SMPS'\n"
            "SetProp 'Energy Efficient Ethernet' '^(Off|Disabled)$'\n"
            "SetProp 'Green Ethernet' '^(Off|Disabled)$'\n"
            "SetProp 'Power Saving Mode' '^(Off|Disabled)$'\n"
            "SetProp 'Advanced EEE' '^(Off|Disabled)$'\n";
        RunResult r = RunPowerShell(script, 120000);
        int set = 0;
        for (auto& line : Split(r.output, '\n')) {
            auto f = Split(Trim(line), '\t');
            if (f[0] == "SET" && f.size() >= 4) {
                backup::SetExtra("nettune:" + ni.adapter + ":" + f[1], f[2]);
                log.push_back(f[1] + ": " + f[2] + " -> " + f[3]);
                set++;
            } else if (f[0] == "SAME" && f.size() >= 3) {
                log.push_back(f[1] + " was already " + f[2]);
            } else if (f[0] == "FAIL" && f.size() >= 2) {
                log.push_back("Couldn't change " + f[1]);
            }
        }
        if (set == 0 && log.empty()) log.push_back("Your adapter doesn't have any of these settings, so nothing needed changing.");
        else if (set > 0) log.push_back("Restart your PC (or the adapter) for these to take effect.");
        Log("Adapter tuning applied (%d changes)", set);
    } else {
        auto saved = backup::ExtrasWithPrefix("nettune:");
        if (saved.empty()) return;
        std::string script = "$ErrorActionPreference='SilentlyContinue'\n";
        for (auto& kv : saved) {
            std::string rest = kv.first.substr(8);
            size_t colon = rest.rfind(':');
            if (colon == std::string::npos) continue;
            std::string adapter = rest.substr(0, colon), prop = rest.substr(colon + 1);
            script += "Set-NetAdapterAdvancedProperty -Name " + PsQuoteU(adapter) + " -DisplayName " + PsQuoteU(prop) +
                      " -DisplayValue " + PsQuoteU(kv.second) + " -NoRestart\n";
            log.push_back(prop + " restored to " + kv.second);
        }
        RunPowerShell(script, 120000);
        for (auto& kv : saved) backup::ClearExtra(kv.first);
        Log("Adapter tuning reverted");
    }
}

} // namespace

// ================================================================== public
void RefreshNetInfo() {
    bool expected = false;
    if (!g_netScanning.compare_exchange_strong(expected, true)) return;
    std::thread([] {
        std::string guid;
        NetInfo ni = ReadNetInfo(guid);
        {
            std::lock_guard<std::mutex> lk(g_nm);
            g_net = ni;
            g_adapterGuid = guid;
        }
        g_netScanning = false;
        RequestRedraw();
    }).detach();
}

NetInfo GetNetInfo() { std::lock_guard<std::mutex> lk(g_nm); return g_net; }

void StartPingTest(int seconds) {
    {
        std::lock_guard<std::mutex> lk(g_pm);
        if (g_ping.running) return;
        g_ping = PingTestState();
        g_ping.running = true;
        g_ping.seconds = seconds;
        g_ping.router.label = "Your router";
        g_ping.internet.label = "Internet (Cloudflare 1.1.1.1)";
        g_ping.internet2.label = "Internet (Google 8.8.8.8)";
        g_ping.internet.target = "1.1.1.1";
        g_ping.internet2.target = "8.8.8.8";
    }
    g_pingStop = false;
    std::thread([seconds] {
        std::string guid;
        NetInfo ni = ReadNetInfo(guid);
        {
            std::lock_guard<std::mutex> lk(g_nm);
            g_net = ni;
        }
        double start = NowSeconds();
        double end = start + seconds;
        {
            std::lock_guard<std::mutex> lk(g_pm);
            g_ping.router.target = ni.gateway;
        }
        Log("Ping test started (%d s)", seconds);
        std::thread a, b, c;
        if (!ni.gateway.empty()) a = std::thread(PingWorker, &PingTestState::router, ni.gateway, end);
        b = std::thread(PingWorker, &PingTestState::internet, std::string("1.1.1.1"), end);
        c = std::thread(PingWorker, &PingTestState::internet2, std::string("8.8.8.8"), end);
        while (!g_pingStop && NowSeconds() < end) {
            Sleep(200);
            std::lock_guard<std::mutex> lk(g_pm);
            g_ping.progress = (float)std::min(1.0, (NowSeconds() - start) / seconds);
        }
        if (a.joinable()) a.join();
        b.join();
        c.join();
        {
            std::lock_guard<std::mutex> lk(g_pm);
            // Use the better of the two internet targets as "the internet".
            if (g_ping.internet2.sent > 0 &&
                (g_ping.internet.lost > g_ping.internet2.lost ||
                 (g_ping.internet.lost == g_ping.internet2.lost && g_ping.internet2.avg < g_ping.internet.avg)))
                std::swap(g_ping.internet, g_ping.internet2);
            BuildVerdict(g_ping, ni.wifi);
            g_ping.running = false;
            g_ping.done = true;
            g_ping.progress = 1.f;
            Log("Ping test: router %.0f ms, internet %.0f ms avg, jitter %.1f ms, loss %d/%d", g_ping.router.avg,
                g_ping.internet.avg, g_ping.internet.jitter, g_ping.internet.lost, g_ping.internet.sent);
        }
        RequestRedraw();
    }).detach();
}

void StopPingTest() { g_pingStop = true; }
PingTestState GetPingTest() { std::lock_guard<std::mutex> lk(g_pm); return g_ping; }

bool SetWifiGamingMode(bool on, bool strong, std::string* msg) {
    std::lock_guard<std::mutex> lk(g_wm);
    std::string m;
    bool ok;
    bool wasOn = g_wifiModeOn;
    if (on) {
        backup::SetExtra("wifi:mode_on", "1", false);     // saved first, so a crash mid-way is still recovered
        ok = WlanTurnOn(strong, m);
        if (ok) g_wifiModeOn = true;
        else if (!g_wifiModeOn) {
            std::string ignore;
            WlanTurnOff(ignore);                           // undo anything half-applied
            backup::ClearExtra("wifi:mode_on");
        }
    } else {
        ok = WlanTurnOff(m);
        g_wifiModeOn = false;
        backup::ClearExtra("wifi:mode_on");
        if (g_wlan) { WlanCloseHandle(g_wlan, nullptr); g_wlan = nullptr; }
    }
    if (msg) *msg = m;
    if (!(on && ok && wasOn)) Log("%s", m.c_str());   // the 30-second refresh while gaming isn't logged each time
    RefreshNetInfo();
    return ok;
}

bool WifiGamingModeOn() { return g_wifiModeOn.load(); }

void RecoverWifiGamingMode() {
    std::string v;
    if (backup::GetExtra("wifi:mode_on", v) || !backup::ExtrasWithPrefix(kAutoconfMark).empty()) {
        Log("Wi-Fi Gaming Mode was left on (XXX-TOOLS closed unexpectedly): turning it off");
        SetWifiGamingMode(false, false, nullptr);
    }
}

// Wi-Fi power saving is stored per power plan: set it in every plan, so switching plans can't bring it back.
void internal::ApplyWirelessPowerAllPlans() {
    GUID active{};
    GUID* ap = nullptr;
    bool haveActive = PowerGetActiveScheme(nullptr, &ap) == ERROR_SUCCESS && ap;
    if (haveActive) { active = *ap; LocalFree(ap); }
    for (auto& scheme : internal::AllPowerSchemes()) {
        DWORD ac = 0, dc = 0;
        if (PowerReadACValueIndex(nullptr, &scheme, &kSubWireless, &kWirelessPs, &ac) != ERROR_SUCCESS) continue;
        PowerReadDCValueIndex(nullptr, &scheme, &kSubWireless, &kWirelessPs, &dc);
        backup::SetExtra("wlanps:" + GuidToString(scheme), Fmt("%lu,%lu", (unsigned long)ac, (unsigned long)dc));   // first time only
        PowerWriteACValueIndex(nullptr, &scheme, &kSubWireless, &kWirelessPs, 0);
        PowerWriteDCValueIndex(nullptr, &scheme, &kSubWireless, &kWirelessPs, 0);
    }
    if (haveActive) PowerSetActiveScheme(nullptr, &active);   // takes effect now
}

void internal::AdapterPowerFixSync(bool on, std::vector<std::string>& log) {
    if (on) {
        NetInfo ni;
        std::string guid = ActiveAdapterGuid(&ni);
        if (ni.wifi) {
            internal::ApplyWirelessPowerAllPlans();
            log.push_back("Wi-Fi power saving set to Maximum Performance (in every power plan).");
        }
        std::wstring key = guid.empty() ? L"" : AdapterClassKey(guid);
        if (!key.empty()) {
            // 0x18 = "Allow the computer to turn off this device to save power" unticked.
            if (backup::SetDword("netpower", HKEY_LOCAL_MACHINE, key, L"PnPCapabilities", 0x18))
                log.push_back("Windows won't switch off " + ni.adapter + " to save power (after a restart).");
        } else {
            log.push_back("Couldn't find the network adapter's settings.");
        }
        Log("Adapter power fix applied");
    } else {
        for (auto& kv : backup::ExtrasWithPrefix("wlanps:")) {
            GUID scheme;
            if (!StringToGuid(kv.first.substr(7), scheme)) continue;
            auto parts = Split(kv.second, ',');
            DWORD ac = parts.size() > 0 ? (DWORD)atoi(parts[0].c_str()) : 0;
            DWORD dc = parts.size() > 1 ? (DWORD)atoi(parts[1].c_str()) : 0;
            PowerWriteACValueIndex(nullptr, &scheme, &kSubWireless, &kWirelessPs, ac);
            PowerWriteDCValueIndex(nullptr, &scheme, &kSubWireless, &kWirelessPs, dc);
            backup::ClearExtra(kv.first);
            log.push_back("Wi-Fi power saving restored.");
        }
        if (backup::HasGroup("netpower")) {
            backup::RestoreGroup("netpower", nullptr);
            log.push_back("Adapter power management restored (after a restart).");
        }
        Log("Adapter power fix reverted");
    }
}

Job& NetTweakJob() { return g_netJob; }

void ApplyAdapterPowerFixAsync(bool on) {
    g_netJob.Start([on](Job& job) {
        job.SetStatus(on ? "Turning off adapter power saving..." : "Restoring adapter power settings...");
        std::vector<std::string> log;
        internal::AdapterPowerFixSync(on, log);
        for (auto& l : log) job.AddLine(l);
        job.SetStatus("Done. Restart your PC to finish.");
    });
}

void ApplyAdapterTuningAsync(bool on) {
    g_netJob.Start([on](Job& job) {
        job.SetStatus(on ? "Tuning your network adapter..." : "Restoring adapter settings...");
        std::vector<std::string> log;
        TuningSync(on, log);
        for (auto& l : log) job.AddLine(l);
        job.SetStatus("Done.");
    });
}

bool AdapterPowerFixApplied() { return backup::HasGroup("netpower") || !backup::ExtrasWithPrefix("wlanps:").empty(); }
bool AdapterTuningApplied() { return !backup::ExtrasWithPrefix("nettune:").empty(); }

void internal::RevertNetworkChanges(std::vector<std::string>& log) {
    internal::RevertPingBooster(log);
    if (WifiGamingModeOn()) { std::string m; SetWifiGamingMode(false, false, &m); log.push_back(m); }
    internal::AdapterPowerFixSync(false, log);
    TuningSync(false, log);
}

} // namespace sp
