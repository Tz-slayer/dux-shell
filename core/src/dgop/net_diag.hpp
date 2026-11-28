#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

namespace dms::dgop {

struct SocketEntry {
    std::string protocol;  // "tcp" | "udp"
    std::string localAddr;
    uint16_t localPort = 0;
    std::string remoteEndpoint;  // "ip:port" or "[ip6]:port"
    uint16_t remotePort = 0;
    bool listening = false;
    bool localRemote = false;
    bool hasByteCounters = false;
    uint64_t rxBytes = 0;
    uint64_t txBytes = 0;
};

using SocketMap = std::unordered_map<uint64_t, SocketEntry>;

/// Reads /proc/net/{tcp,tcp6,udp,udp6} and enriches TCP sockets with NETLINK_SOCK_DIAG byte counters.
SocketMap readSocketTable(const std::string& procRoot, bool includeByteCounters);

}  // namespace dms::dgop
