#include "dgop/net_diag.hpp"

#include "dgop/proc_helpers.hpp"

#include <arpa/inet.h>
#include <linux/inet_diag.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/sock_diag.h>
#include <linux/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <charconv>
#include <cstring>

namespace dms::dgop {

namespace {

bool parseHexU32(std::string_view hex, uint32_t& out) noexcept {
    auto [ptr, ec] = std::from_chars(hex.data(), hex.data() + hex.size(), out, 16);
    return ec == std::errc{} && ptr == hex.data() + hex.size();
}

bool parseHexU16(std::string_view hex, uint16_t& out) noexcept {
    uint32_t tmp = 0;
    if (!parseHexU32(hex, tmp) || tmp > 0xFFFFU) {
        return false;
    }
    out = static_cast<uint16_t>(tmp);
    return true;
}

bool isPrivateOrLocalV4(uint32_t netOrderAddr) noexcept {
    const uint32_t h = ntohl(netOrderAddr);
    const uint8_t b0 = static_cast<uint8_t>((h >> 24) & 0xFFU);
    const uint8_t b1 = static_cast<uint8_t>((h >> 16) & 0xFFU);
    if (b0 == 127 || b0 == 10 || b0 == 0) {
        return true;
    }
    if (b0 == 172 && b1 >= 16 && b1 <= 31) {
        return true;
    }
    if (b0 == 192 && b1 == 168) {
        return true;
    }
    if (b0 == 169 && b1 == 254) {
        return true;
    }
    // RFC 6598 CGNAT (100.64.0.0/10), also used by Tailscale
    if (b0 == 100 && b1 >= 64 && b1 <= 127) {
        return true;
    }
    return false;
}

bool isPrivateOrLocalV6(const struct in6_addr& addr) noexcept {
    if (IN6_IS_ADDR_LOOPBACK(&addr) || IN6_IS_ADDR_UNSPECIFIED(&addr) || IN6_IS_ADDR_LINKLOCAL(&addr) ||
        IN6_IS_ADDR_SITELOCAL(&addr)) {
        return true;
    }
    // Unique local IPv6 (fc00::/7), includes Tailscale fd7a:115c:a1e0::/48
    if ((addr.s6_addr[0] & 0xFEU) == 0xFCU) {
        return true;
    }
    if (IN6_IS_ADDR_V4MAPPED(&addr)) {
        uint32_t v4 = 0;
        std::memcpy(&v4, addr.s6_addr + 12, sizeof(v4));
        return isPrivateOrLocalV4(v4);
    }
    return false;
}

bool decodeProcAddr(std::string_view token, bool ipv6, std::string& addrOut, uint16_t& portOut, bool& localOut) {
    const size_t colon = token.find(':');
    if (colon == std::string_view::npos) {
        return false;
    }
    const std::string_view hexIp = token.substr(0, colon);
    const std::string_view hexPort = token.substr(colon + 1);
    if (!parseHexU16(hexPort, portOut)) {
        return false;
    }

    char buf[INET6_ADDRSTRLEN]{};
    if (!ipv6) {
        if (hexIp.size() != 8) {
            return false;
        }
        uint32_t addr = 0;
        if (!parseHexU32(hexIp, addr)) {
            return false;
        }
        if (::inet_ntop(AF_INET, &addr, buf, sizeof(buf)) == nullptr) {
            return false;
        }
        addrOut = buf;
        localOut = isPrivateOrLocalV4(addr);
        return true;
    }

    if (hexIp.size() != 32) {
        return false;
    }
    struct in6_addr addr6 {};
    uint32_t words[4]{};
    for (size_t i = 0; i < 4; ++i) {
        if (!parseHexU32(hexIp.substr(i * 8, 8), words[i])) {
            return false;
        }
    }
    std::memcpy(&addr6, words, sizeof(addr6));
    if (::inet_ntop(AF_INET6, &addr6, buf, sizeof(buf)) == nullptr) {
        return false;
    }
    addrOut = buf;
    localOut = isPrivateOrLocalV6(addr6);
    return true;
}

void parseProcNetFile(const std::string& path, std::string_view proto, bool ipv6, SocketMap& out) {
    const std::string content = readFileDynamic(path, 4 * 1024 * 1024);
    if (content.empty()) {
        return;
    }
    std::string_view sv(content);
    // Skip header line.
    const size_t firstNl = sv.find('\n');
    if (firstNl == std::string_view::npos) {
        return;
    }
    sv.remove_prefix(firstNl + 1);

    while (!sv.empty()) {
        const size_t nl = sv.find('\n');
        std::string_view line = (nl == std::string_view::npos) ? sv : sv.substr(0, nl);
        sv = (nl == std::string_view::npos) ? std::string_view{} : sv.substr(nl + 1);

        // sl local_address rem_address st tx_queue:rx_queue tr:tm->when retrnsmt uid timeout inode
        if (nextWsToken(line).empty()) {
            continue;
        }
        const std::string_view localTok = nextWsToken(line);
        const std::string_view remTok = nextWsToken(line);
        const std::string_view stateTok = nextWsToken(line);
        if (nextWsToken(line).empty() || nextWsToken(line).empty() || nextWsToken(line).empty() ||
            nextWsToken(line).empty() || nextWsToken(line).empty()) {
            continue;
        }
        const std::string_view inodeTok = nextWsToken(line);
        uint64_t inode = 0;
        if (!parseU64(inodeTok, inode) || inode == 0) {
            continue;
        }

        uint32_t stateHex = 0;
        if (!parseHexU32(stateTok, stateHex)) {
            continue;
        }

        std::string localAddr;
        uint16_t localPort = 0;
        bool dummyLocal = false;
        if (!decodeProcAddr(localTok, ipv6, localAddr, localPort, dummyLocal)) {
            continue;
        }

        std::string remoteAddr;
        uint16_t remotePort = 0;
        bool isLocalRemote = false;
        if (!decodeProcAddr(remTok, ipv6, remoteAddr, remotePort, isLocalRemote)) {
            continue;
        }

        // TCP_LISTEN == 0x0A, UDP unconnected socket with zero remote port and state 0x07 is listening.
        const bool isListen = (proto == "tcp") ? (stateHex == 0x0AU) : (remotePort == 0 && stateHex == 0x07U);

        SocketEntry entry;
        entry.protocol = std::string(proto);
        entry.localAddr = std::move(localAddr);
        entry.localPort = localPort;
        entry.remotePort = remotePort;
        entry.listening = isListen;
        entry.localRemote = isLocalRemote;
        if (remotePort > 0) {
            entry.remoteEndpoint = ipv6 ? ("[" + remoteAddr + "]:" + std::to_string(remotePort))
                                        : (remoteAddr + ":" + std::to_string(remotePort));
        }
        out.emplace(inode, std::move(entry));
    }
}

void queryTcpDiagBytesForFamily(int nlFd, uint8_t family, SocketMap& out) {
    struct Req {
        struct nlmsghdr nlh;
        struct inet_diag_req_v2 req;
    } packet{};

    packet.nlh.nlmsg_len = sizeof(packet);
    packet.nlh.nlmsg_type = SOCK_DIAG_BY_FAMILY;
    packet.nlh.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
    packet.nlh.nlmsg_seq = static_cast<uint32_t>(family);
    packet.req.sdiag_family = family;
    packet.req.sdiag_protocol = IPPROTO_TCP;
    packet.req.idiag_ext = 1U << (INET_DIAG_INFO - 1);
    packet.req.idiag_states = 0xFFFFU;

    if (::send(nlFd, &packet, sizeof(packet), 0) < 0) {
        return;
    }

    std::array<char, 32768> buf{};
    bool done = false;
    while (!done) {
        const ssize_t n = ::recv(nlFd, buf.data(), buf.size(), 0);
        if (n <= 0) {
            break;
        }
        int nlRem = static_cast<int>(n);
        for (const auto* nlh = reinterpret_cast<const struct nlmsghdr*>(buf.data());
             NLMSG_OK(nlh, static_cast<unsigned int>(nlRem));
             nlh = NLMSG_NEXT(nlh, nlRem)) {
            if (nlh->nlmsg_type == NLMSG_DONE) {
                done = true;
                break;
            }
            if (nlh->nlmsg_type == NLMSG_ERROR) {
                done = true;
                break;
            }
            if (nlh->nlmsg_len < NLMSG_LENGTH(sizeof(struct inet_diag_msg))) {
                continue;
            }
            const auto* diag = static_cast<const struct inet_diag_msg*>(NLMSG_DATA(nlh));
            if (diag->idiag_inode == 0) {
                continue;
            }
            auto it = out.find(static_cast<uint64_t>(diag->idiag_inode));
            if (it == out.end()) {
                continue;
            }

            int attrLen = static_cast<int>(nlh->nlmsg_len - NLMSG_LENGTH(sizeof(*diag)));
            for (const auto* attr = reinterpret_cast<const struct rtattr*>(diag + 1);
                 RTA_OK(attr, attrLen);
                 attr = RTA_NEXT(attr, attrLen)) {
                if (attr->rta_type == INET_DIAG_INFO && RTA_PAYLOAD(attr) >= offsetof(struct tcp_info, tcpi_bytes_received) + sizeof(uint64_t)) {
                    struct tcp_info info {};
                    const size_t copyLen = std::min(sizeof(info), static_cast<size_t>(RTA_PAYLOAD(attr)));
                    std::memcpy(&info, RTA_DATA(attr), copyLen);
                    it->second.hasByteCounters = true;
                    it->second.rxBytes = info.tcpi_bytes_received;
                    it->second.txBytes = info.tcpi_bytes_acked;
                    break;
                }
            }
        }
    }
}

void enrichTcpDiagBytes(SocketMap& out) {
    if (out.empty()) {
        return;
    }
    const int nlFd = ::socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_SOCK_DIAG);
    if (nlFd < 0) {
        return;
    }
    struct timeval tv {};
    tv.tv_sec = 0;
    tv.tv_usec = 250000;
    ::setsockopt(nlFd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    queryTcpDiagBytesForFamily(nlFd, AF_INET, out);
    queryTcpDiagBytesForFamily(nlFd, AF_INET6, out);
    ::close(nlFd);
}

}  // namespace

SocketMap readSocketTable(const std::string& procRoot, bool includeByteCounters) {
    SocketMap sockets;
    sockets.reserve(256);
    parseProcNetFile(procRoot + "/net/tcp", "tcp", false, sockets);
    parseProcNetFile(procRoot + "/net/tcp6", "tcp", true, sockets);
    parseProcNetFile(procRoot + "/net/udp", "udp", false, sockets);
    parseProcNetFile(procRoot + "/net/udp6", "udp", true, sockets);
    if (includeByteCounters) {
        enrichTcpDiagBytes(sockets);
    }
    return sockets;
}

}  // namespace dms::dgop
