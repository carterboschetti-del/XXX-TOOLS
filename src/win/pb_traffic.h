// XXX-TOOLS - traffic watcher for Ping Booster: which app uses the internet, and which address a game
// talks to (its server). Reads Windows' own network events (ETW, "Microsoft-Windows-Kernel-Network"),
// the same source Resource Monitor uses. Nothing is captured or saved: only byte counts per app and
// per address, kept for about a second.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace sp {
namespace pbtraffic {

struct Flow {
    uint32_t pid = 0;
    bool udp = true;
    bool v6 = false;
    uint8_t addr[16] = {};   // the other side (IPv4 uses the first 4 bytes)
    uint16_t port = 0;       // the other side's port
    uint64_t bytesIn = 0, bytesOut = 0;
    uint32_t pktsIn = 0, pktsOut = 0;
    std::string AddrText() const;
};

struct PidUse { uint32_t pid = 0; uint64_t bytesIn = 0, bytesOut = 0; };

bool Start(std::string* why);   // needs administrator rights; true if it's running
void Stop();
bool Running();
// Everything counted since the last call (call about once a second).
void Collect(std::vector<PidUse>& perPid, std::vector<Flow>& flows);
// This PC's own IPv4 addresses ("192.168.1.20"), to tell incoming from outgoing for sure.
void SetLocalAddresses(const std::vector<std::string>& v4);

} // namespace pbtraffic
} // namespace sp
