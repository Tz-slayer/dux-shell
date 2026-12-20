#include "bluez/sony_mdr.hpp"

#include <QMetaObject>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <deque>
#include <endian.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace dms::bluez::sony {

namespace {

constexpr int kAfBluetooth = 31;
constexpr int kBtProtoL2cap = 0;
constexpr int kBtProtoRfcomm = 3;
constexpr int kSolRfcomm = 18;
constexpr int kRfcommLm = 3;
constexpr uint32_t kRfcommLmAuth = 0x0002;
constexpr uint32_t kRfcommLmEncrypt = 0x0004;
constexpr uint16_t kSdpPsm = 0x0001;
constexpr uint8_t kSdpSearchAttrReq = 0x06;
constexpr uint8_t kSdpSearchAttrRsp = 0x07;
constexpr uint16_t kAttrProtocolDescList = 0x0004;

constexpr const char* kUuidStrV2 = "956c7b26-d49a-4ba8-b03f-b17d393cb6e2";
constexpr const char* kUuidStrV1 = "96cc203e-5068-46ad-b32d-e316f5e069ba";

struct SockaddrRc {
    sa_family_t rc_family;
    uint8_t rc_bdaddr[6];
    uint8_t rc_channel;
};

struct SockaddrL2 {
    sa_family_t l2_family;
    unsigned short l2_psm;
    uint8_t l2_bdaddr[6];
    unsigned short l2_cid;
    uint8_t l2_bdaddr_type;
};

struct FdGuard {
    int fd = -1;
    ~FdGuard() {
        if (fd >= 0) {
            ::close(fd);
        }
    }
    FdGuard() = default;
    explicit FdGuard(int raw) noexcept : fd(raw) {}
    FdGuard(const FdGuard&) = delete;
    FdGuard& operator=(const FdGuard&) = delete;
    int release() noexcept {
        const int out = fd;
        fd = -1;
        return out;
    }
};

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

bool containsAscii(std::string_view haystackLower, std::string_view needle) {
    return haystackLower.find(needle) != std::string_view::npos;
}

void appendU16Be(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

void appendU32Be(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

uint16_t readU16Be(std::span<const uint8_t> s, size_t off) noexcept {
    return static_cast<uint16_t>((static_cast<uint16_t>(s[off]) << 8) | s[off + 1]);
}

uint32_t readU32Be(std::span<const uint8_t> s, size_t off) noexcept {
    return (static_cast<uint32_t>(s[off]) << 24) | (static_cast<uint32_t>(s[off + 1]) << 16) |
           (static_cast<uint32_t>(s[off + 2]) << 8) | static_cast<uint32_t>(s[off + 3]);
}

// Reads RFCOMM channel number from an SDP attribute byte slice containing ProtocolDescriptorList.
uint8_t extractRfcommChannel(std::span<const uint8_t> attrBytes) noexcept {
    for (size_t i = 0; i + 5 <= attrBytes.size(); ++i) {
        // UUID16 (0x19) 0x0003 (RFCOMM_UUID) followed by uint8 (0x08) channel
        if (attrBytes[i] == 0x19 && attrBytes[i + 1] == 0x00 && attrBytes[i + 2] == 0x03 &&
            attrBytes[i + 3] == 0x08) {
            const uint8_t ch = attrBytes[i + 4];
            if (ch >= 1 && ch <= 30) {
                return ch;
            }
        }
    }
    return 0;
}

bool waitWithWake(int wakeFd, int timeoutMs) noexcept {
    pollfd pfd{.fd = wakeFd, .events = POLLIN, .revents = 0};
    const int rc = ::poll(&pfd, 1, timeoutMs);
    return rc > 0 && (pfd.revents & POLLIN) != 0;
}

bool writeAll(int fd, std::span<const uint8_t> data, int wakeFd) noexcept {
    size_t offset = 0;
    while (offset < data.size()) {
        pollfd fds[2] = {
            {.fd = wakeFd, .events = POLLIN, .revents = 0},
            {.fd = fd, .events = POLLOUT, .revents = 0},
        };
        const int rc = ::poll(fds, 2, 3500);
        if (rc <= 0 || (fds[0].revents & POLLIN) != 0) {
            return false;
        }
        const ssize_t n = ::send(fd, data.data() + offset, data.size() - offset, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            return false;
        }
        offset += static_cast<size_t>(n);
    }
    return true;
}

std::optional<uint8_t> querySdpChannel(
    const uint8_t bdaddr[6], const std::array<uint8_t, 16>& uuid128, int wakeFd) {
    FdGuard sock(::socket(kAfBluetooth, SOCK_SEQPACKET | SOCK_CLOEXEC, kBtProtoL2cap));
    if (sock.fd < 0) {
        return std::nullopt;
    }

    SockaddrL2 addr{};
    addr.l2_family = static_cast<sa_family_t>(kAfBluetooth);
    addr.l2_psm = htole16(kSdpPsm);
    std::memcpy(addr.l2_bdaddr, bdaddr, 6);

    const timeval tv{.tv_sec = 3, .tv_usec = 0};
    ::setsockopt(sock.fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(sock.fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    if (::connect(sock.fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
        return std::nullopt;
    }

    std::vector<uint8_t> fullAttrStream;
    std::vector<uint8_t> contState;
    uint16_t txId = 1;

    for (int page = 0; page < 8; ++page) {
        if (waitWithWake(wakeFd, 0)) {
            return std::nullopt;
        }
        const auto req = buildSdpSearchAttrRequest(txId, uuid128, contState);
        if (::send(sock.fd, req.data(), req.size(), MSG_NOSIGNAL) < 0) {
            return std::nullopt;
        }

        uint8_t buf[2048];
        const ssize_t n = ::recv(sock.fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            return std::nullopt;
        }

        std::span<const uint8_t> pdu(buf, static_cast<size_t>(n));
        uint8_t ch = 0;
        std::vector<uint8_t> nextCont;
        if (!parseSdpSearchAttrResponse(pdu, txId, ch, nextCont)) {
            return std::nullopt;
        }
        if (ch > 0) {
            return ch;
        }

        // Accumulate multi-page SDP payloads before scanning across page boundaries.
        const uint16_t byteCount = readU16Be(pdu, 5);
        if (7 + static_cast<size_t>(byteCount) <= pdu.size()) {
            fullAttrStream.insert(
                fullAttrStream.end(), pdu.begin() + 7, pdu.begin() + 7 + static_cast<ptrdiff_t>(byteCount));
            const uint8_t combinedCh = extractRfcommChannel(fullAttrStream);
            if (combinedCh > 0) {
                return combinedCh;
            }
        }
        if (nextCont.empty()) {
            break;
        }
        contState = std::move(nextCont);
        ++txId;
    }
    return std::nullopt;
}

std::optional<std::pair<uint8_t, ProtocolVersion>> resolveSonyChannel(const uint8_t bdaddr[6], int wakeFd) {
    if (const auto chV2 = querySdpChannel(bdaddr, kServiceUuidV2, wakeFd)) {
        return std::pair{*chV2, ProtocolVersion::V2};
    }
    if (const auto chV1 = querySdpChannel(bdaddr, kServiceUuidV1, wakeFd)) {
        return std::pair{*chV1, ProtocolVersion::V1};
    }
    return std::nullopt;
}

class SonyRfcommSession {
public:
    SonyRfcommSession(int fd, ProtocolVersion version, int wakeFd) noexcept
        : fd_(fd), version_(version), wakeFd_(wakeFd) {}
    ~SonyRfcommSession() {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }

    SonyRfcommSession(const SonyRfcommSession&) = delete;
    SonyRfcommSession& operator=(const SonyRfcommSession&) = delete;

    [[nodiscard]] ProtocolVersion version() const noexcept { return version_; }

    bool sendPayload(std::span<const uint8_t> payload) {
        SonyFrame frame{
            .frameType = kFrameTypeDataMdr,
            .sequence = static_cast<uint8_t>(txSeq_ & 1U),
            .payload = std::vector<uint8_t>(payload.begin(), payload.end()),
        };
        const auto packet = encodeFrame(frame);
        if (!writeAll(fd_, packet, wakeFd_)) {
            return false;
        }
        txSeq_ ^= 1U;
        return true;
    }

    std::optional<SonyFrame> readFrame(int timeoutMs) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (true) {
            if (const auto bounds = findFrameBounds(rxBuf_)) {
                const auto [start, end] = *bounds;
                auto decoded = decodeFrameBody(std::span<const uint8_t>(rxBuf_).subspan(start + 1, end - start - 1));
                rxBuf_.erase(rxBuf_.begin(), rxBuf_.begin() + static_cast<ptrdiff_t>(end + 1));
                if (!decoded.has_value()) {
                    continue;
                }
                if (decoded->frameType == kFrameTypeDataMdr) {
                    const auto ack = buildAckFrame(decoded->sequence);
                    writeAll(fd_, ack, wakeFd_);
                    if (lastRxSeq_.has_value() && *lastRxSeq_ == decoded->sequence) {
                        continue;
                    }
                    lastRxSeq_ = decoded->sequence;
                }
                return decoded;
            }

            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                return std::nullopt;
            }
            const int remainingMs = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            pollfd fds[2] = {
                {.fd = wakeFd_, .events = POLLIN, .revents = 0},
                {.fd = fd_, .events = POLLIN, .revents = 0},
            };
            const int rc = ::poll(fds, 2, std::max(1, remainingMs));
            if (rc <= 0 || (fds[0].revents & POLLIN) != 0) {
                if (rc < 0 && errno == EINTR) {
                    continue;
                }
                return std::nullopt;
            }
            uint8_t chunk[1024];
            const ssize_t n = ::recv(fd_, chunk, sizeof(chunk), 0);
            if (n <= 0) {
                eof_ = true;
                return std::nullopt;
            }
            rxBuf_.insert(rxBuf_.end(), chunk, chunk + n);
        }
    }

    [[nodiscard]] bool isEof() const noexcept { return eof_; }

    bool queryBattery(SonyBatteryState& state) {
        if (version_ == ProtocolVersion::V2) {
            if (!initSent_) {
                const uint8_t initPayload[] = {kV2InitRequest, 0x00};
                if (!sendPayload(initPayload)) {
                    return false;
                }
                waitForReply(kV2InitReply, std::nullopt, 1200, state);
                initSent_ = true;
            }
            const uint8_t reqLr[] = {kV2BatteryGet, 0x09};
            if (!sendPayload(reqLr)) {
                return false;
            }
            waitForReply(kV2BatteryRet, 0x09, 1000, state);

            const uint8_t reqCase[] = {kV2BatteryGet, 0x0A};
            if (!sendPayload(reqCase)) {
                return false;
            }
            waitForReply(kV2BatteryRet, 0x0A, 1000, state);

            if (!state.hasReading()) {
                const uint8_t reqMain[] = {kV2BatteryGet, 0x00};
                if (!sendPayload(reqMain)) {
                    return false;
                }
                waitForReply(kV2BatteryRet, 0x00, 1000, state);
            }
            return true;
        }

        // V1 firmware probes single battery and dual/case slots.
        const uint8_t reqMain[] = {kV1BatteryGet, 0x00};
        if (!sendPayload(reqMain)) {
            return false;
        }
        waitForReply(kV1BatteryRet, 0x00, 900, state);

        const uint8_t reqDual[] = {kV1BatteryGet, 0x01};
        if (!sendPayload(reqDual)) {
            return false;
        }
        waitForReply(kV1BatteryRet, 0x01, 900, state);

        if (state.deviceType == "tws") {
            const uint8_t reqCase[] = {kV1BatteryGet, 0x02};
            if (!sendPayload(reqCase)) {
                return false;
            }
            waitForReply(kV1BatteryRet, 0x02, 900, state);
        }
        return true;
    }

private:
    void waitForReply(uint8_t opcode, std::optional<uint8_t> subtype, int timeoutMs, SonyBatteryState& state) {
        for (size_t i = 0; i < unmatched_.size(); ++i) {
            const auto& f = unmatched_[i];
            if (!f.payload.empty() && f.payload[0] == opcode &&
                (!subtype.has_value() || (f.payload.size() > 1 && f.payload[1] == *subtype))) {
                unmatched_.erase(unmatched_.begin() + static_cast<ptrdiff_t>(i));
                return;
            }
        }

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (true) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                return;
            }
            const int rem = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            auto frame = readFrame(std::max(1, rem));
            if (!frame.has_value()) {
                return;
            }
            if (frame->frameType != kFrameTypeDataMdr || frame->payload.empty()) {
                continue;
            }
            parseBatteryNotification(frame->payload, state);
            if (frame->payload[0] == opcode &&
                (!subtype.has_value() || (frame->payload.size() > 1 && frame->payload[1] == *subtype))) {
                return;
            }
            if (unmatched_.size() >= 32) {
                unmatched_.pop_front();
            }
            unmatched_.push_back(std::move(*frame));
        }
    }

    int fd_ = -1;
    ProtocolVersion version_;
    int wakeFd_ = -1;
    uint8_t txSeq_ = 0;
    bool initSent_ = false;
    bool eof_ = false;
    std::optional<uint8_t> lastRxSeq_;
    std::vector<uint8_t> rxBuf_;
    std::deque<SonyFrame> unmatched_;
};

std::unique_ptr<SonyRfcommSession> connectSonyRfcomm(const std::string& mac, int wakeFd) {
    uint8_t bdaddr[6];
    if (!parseMacAddress(mac, bdaddr)) {
        return nullptr;
    }

    std::optional<std::pair<uint8_t, ProtocolVersion>> channelInfo;
    for (int attempt = 0; attempt < 4; ++attempt) {
        if (attempt > 0 && waitWithWake(wakeFd, 1200)) {
            return nullptr;
        }
        if (!channelInfo.has_value()) {
            channelInfo = resolveSonyChannel(bdaddr, wakeFd);
            if (!channelInfo.has_value()) {
                continue;
            }
        }

        FdGuard fd(::socket(kAfBluetooth, SOCK_STREAM | SOCK_CLOEXEC, kBtProtoRfcomm));
        if (fd.fd < 0) {
            return nullptr;
        }

        const uint32_t lm = kRfcommLmAuth | kRfcommLmEncrypt;
        ::setsockopt(fd.fd, kSolRfcomm, kRfcommLm, &lm, sizeof(lm));

        SockaddrRc addr{};
        addr.rc_family = static_cast<sa_family_t>(kAfBluetooth);
        std::memcpy(addr.rc_bdaddr, bdaddr, 6);
        addr.rc_channel = channelInfo->first;

        if (::connect(fd.fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0) {
            return std::make_unique<SonyRfcommSession>(fd.release(), channelInfo->second, wakeFd);
        }
        if (attempt % 2 == 1) {
            channelInfo.reset();
        }
    }
    return nullptr;
}

}  // namespace

std::vector<uint8_t> escapeBytes(std::span<const uint8_t> src) {
    std::vector<uint8_t> out;
    out.reserve(src.size() * 2);
    for (uint8_t b : src) {
        switch (b) {
        case kEndMarker:
            out.push_back(kEscapeMarker);
            out.push_back(kEscapedEnd);
            break;
        case kEscapeMarker:
            out.push_back(kEscapeMarker);
            out.push_back(kEscapedEscape);
            break;
        case kStartMarker:
            out.push_back(kEscapeMarker);
            out.push_back(kEscapedStart);
            break;
        default:
            out.push_back(b);
            break;
        }
    }
    return out;
}

std::optional<std::vector<uint8_t>> unescapeBytes(std::span<const uint8_t> src) {
    std::vector<uint8_t> out;
    out.reserve(src.size());
    for (size_t i = 0; i < src.size(); ++i) {
        const uint8_t b = src[i];
        if (b != kEscapeMarker) {
            out.push_back(b);
            continue;
        }
        if (i + 1 >= src.size()) {
            return std::nullopt;
        }
        ++i;
        switch (src[i]) {
        case kEscapedEnd:
            out.push_back(kEndMarker);
            break;
        case kEscapedEscape:
            out.push_back(kEscapeMarker);
            break;
        case kEscapedStart:
            out.push_back(kStartMarker);
            break;
        default:
            return std::nullopt;
        }
    }
    return out;
}

uint8_t calculateChecksum(std::span<const uint8_t> data) noexcept {
    uint8_t sum = 0;
    for (uint8_t b : data) {
        sum = static_cast<uint8_t>(sum + b);
    }
    return sum;
}

std::vector<uint8_t> encodeFrame(const SonyFrame& frame) {
    std::vector<uint8_t> raw;
    raw.reserve(7 + frame.payload.size());
    raw.push_back(frame.frameType);
    raw.push_back(frame.sequence);
    appendU32Be(raw, static_cast<uint32_t>(frame.payload.size()));
    raw.insert(raw.end(), frame.payload.begin(), frame.payload.end());
    raw.push_back(calculateChecksum(raw));

    const auto escaped = escapeBytes(raw);
    std::vector<uint8_t> packet;
    packet.reserve(escaped.size() + 2);
    packet.push_back(kStartMarker);
    packet.insert(packet.end(), escaped.begin(), escaped.end());
    packet.push_back(kEndMarker);
    return packet;
}

std::optional<SonyFrame> decodeFrameBody(std::span<const uint8_t> body) {
    const auto unescaped = unescapeBytes(body);
    if (!unescaped.has_value() || unescaped->size() < 7) {
        return std::nullopt;
    }

    const uint32_t payloadLen = readU32Be(*unescaped, 2);
    if (payloadLen > unescaped->size() - 7 || 6ULL + payloadLen >= unescaped->size()) {
        return std::nullopt;
    }

    const uint8_t expectedChecksum = (*unescaped)[6 + payloadLen];
    const uint8_t actualChecksum = calculateChecksum(std::span<const uint8_t>(*unescaped).first(6 + payloadLen));
    if (expectedChecksum != actualChecksum) {
        return std::nullopt;
    }

    SonyFrame frame;
    frame.frameType = (*unescaped)[0];
    frame.sequence = (*unescaped)[1];
    frame.payload.assign(
        unescaped->begin() + 6, unescaped->begin() + 6 + static_cast<ptrdiff_t>(payloadLen));
    return frame;
}

std::optional<std::pair<size_t, size_t>> findFrameBounds(std::span<const uint8_t> buf) noexcept {
    std::optional<size_t> startIdx;
    for (size_t i = 0; i < buf.size(); ++i) {
        if (buf[i] == kStartMarker) {
            startIdx = i;
        } else if (buf[i] == kEndMarker && startIdx.has_value()) {
            return std::pair{*startIdx, i};
        }
    }
    return std::nullopt;
}

std::vector<uint8_t> buildAckFrame(uint8_t targetSeq) {
    return encodeFrame(SonyFrame{
        .frameType = kFrameTypeAck,
        .sequence = static_cast<uint8_t>(1U - (targetSeq & 1U)),
        .payload = {},
    });
}

std::vector<uint8_t> buildInitRequest(uint8_t seq) {
    return encodeFrame(SonyFrame{
        .frameType = kFrameTypeDataMdr,
        .sequence = static_cast<uint8_t>(seq & 1U),
        .payload = {kV2InitRequest, 0x00},
    });
}

std::vector<uint8_t> buildBatteryRequest(ProtocolVersion version, uint8_t seq, uint8_t subType) {
    const uint8_t opcode = version == ProtocolVersion::V1 ? kV1BatteryGet : kV2BatteryGet;
    return encodeFrame(SonyFrame{
        .frameType = kFrameTypeDataMdr,
        .sequence = static_cast<uint8_t>(seq & 1U),
        .payload = {opcode, subType},
    });
}

bool parseBatteryNotification(std::span<const uint8_t> payload, SonyBatteryState& state) {
    if (payload.empty()) {
        return false;
    }
    const uint8_t opcode = payload[0];

    if (opcode == kV1BatteryRet) {
        if (payload.size() >= 4 && payload[1] == 0x00) {
            const int level = payload[2];
            if (level <= 100) {
                if (state.deviceType != "tws" && !state.left.has_value() && !state.right.has_value()) {
                    state.deviceType = "single";
                }
                state.main = level;
                state.mainCharging = payload[3] == 1;
            }
            return true;
        }
        if (payload.size() >= 6 && payload[1] == 0x01) {
            const int leftRaw = payload[2];
            const int rightRaw = payload[4];
            if (rightRaw == 0 && leftRaw > 0) {
                state.deviceType = "single";
                state.main = leftRaw;
                state.mainCharging = payload[3] == 1;
            } else {
                state.deviceType = "tws";
                state.left = leftRaw <= 100 ? std::optional<int>(leftRaw) : std::nullopt;
                state.leftCharging = payload[3] == 1;
                state.right = rightRaw <= 100 ? std::optional<int>(rightRaw) : std::nullopt;
                state.rightCharging = payload[5] == 1;
                if (state.left.has_value() && state.right.has_value()) {
                    state.main = std::min(*state.left, *state.right);
                } else {
                    state.main = state.left.has_value() ? state.left : state.right;
                }
                state.mainCharging = state.leftCharging || state.rightCharging;
            }
            return true;
        }
        if (payload.size() >= 4 && payload[1] == 0x02) {
            const int level = payload[2];
            state.deviceType = "tws";
            if (level <= 100) {
                state.caseLevel = level;
                state.caseCharging = payload[3] == 1;
            } else {
                state.caseLevel.reset();
                state.caseCharging = false;
            }
            return true;
        }
        return false;
    }

    if (opcode != kV2BatteryRet && opcode != kV2BatteryNtfy) {
        return false;
    }

    if (payload.size() >= 4 && payload[1] == 0x00) {
        const int level = payload[2];
        if (level <= 100) {
            if (state.deviceType != "tws" && !state.left.has_value() && !state.right.has_value()) {
                state.deviceType = "single";
                state.main = level;
                state.mainCharging = payload[3] == 1;
            } else if (!state.main.has_value()) {
                state.main = level;
                state.mainCharging = payload[3] == 1;
            }
        }
        return true;
    }

    if (payload.size() >= 6 && payload[1] == 0x09) {
        state.deviceType = "tws";
        const int leftRaw = payload[2];
        const int rightRaw = payload[4];
        state.left = leftRaw <= 100 ? std::optional<int>(leftRaw) : std::nullopt;
        state.leftCharging = payload[3] == 1;
        state.right = rightRaw <= 100 ? std::optional<int>(rightRaw) : std::nullopt;
        state.rightCharging = payload[5] == 1;

        if (state.left.has_value() && state.right.has_value()) {
            state.main = std::min(*state.left, *state.right);
        } else if (state.left.has_value()) {
            state.main = state.left;
        } else if (state.right.has_value()) {
            state.main = state.right;
        }
        state.mainCharging = state.leftCharging || state.rightCharging;
        return true;
    }

    if (payload.size() >= 4 && payload[1] == 0x0A) {
        state.deviceType = "tws";
        const int level = payload[2];
        if (level <= 100) {
            state.caseLevel = level;
            state.caseCharging = payload[3] == 1;
        } else {
            state.caseLevel.reset();
            state.caseCharging = false;
        }
        return true;
    }

    return false;
}

bool parseMacAddress(std::string_view mac, uint8_t outBdaddr[6]) noexcept {
    if (mac.size() != 17) {
        return false;
    }
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (int i = 0; i < 6; ++i) {
        const size_t pos = static_cast<size_t>(i) * 3;
        if (i < 5 && mac[pos + 2] != ':') {
            return false;
        }
        const int hi = hexVal(mac[pos]);
        const int lo = hexVal(mac[pos + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        // sockaddr_rc/sockaddr_l2 expect little-endian MAC order.
        outBdaddr[5 - i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

bool matchesSonyAudioDevice(
    std::string_view name, uint32_t deviceClass, std::string_view icon, std::span<const std::string> uuids) {
    const uint32_t majorClass = (deviceClass >> 8) & 0x1FU;
    const std::string lowerIcon = toLowerAscii(icon);
    const bool isAudio = majorClass == 0x04 || containsAscii(lowerIcon, "audio") ||
                         containsAscii(lowerIcon, "headphone") || containsAscii(lowerIcon, "headset");
    if (!isAudio && deviceClass != 0) {
        return false;
    }

    for (const auto& rawUuid : uuids) {
        const std::string lowerUuid = toLowerAscii(rawUuid);
        if (lowerUuid == kUuidStrV2 || lowerUuid == kUuidStrV1) {
            return true;
        }
    }

    const std::string lowerName = toLowerAscii(name);
    return containsAscii(lowerName, "wf-") || containsAscii(lowerName, "wh-") ||
           containsAscii(lowerName, "linkbuds") || containsAscii(lowerName, "sony") ||
           containsAscii(lowerName, "mdr-");
}

std::vector<uint8_t> buildSdpSearchAttrRequest(
    uint16_t txId, const std::array<uint8_t, 16>& uuid128, std::span<const uint8_t> contState) {
    std::vector<uint8_t> params;
    // ServiceSearchPattern: DataElementSeq (0x35, len=18), UUID128 (0x1C, 16 bytes)
    params.push_back(0x35);
    params.push_back(0x12);
    params.push_back(0x1C);
    params.insert(params.end(), uuid128.begin(), uuid128.end());
    // MaximumAttributeByteCount
    appendU16Be(params, 0xFFFF);
    // AttributeIDList: DataElementSeq (0x35, len=3), uint16 (0x09, ProtocolDescriptorList=0x0004)
    params.push_back(0x35);
    params.push_back(0x03);
    params.push_back(0x09);
    appendU16Be(params, kAttrProtocolDescList);
    // ContinuationState
    const uint8_t contLen = static_cast<uint8_t>(std::min<size_t>(16, contState.size()));
    params.push_back(contLen);
    params.insert(params.end(), contState.begin(), contState.begin() + contLen);

    std::vector<uint8_t> pdu;
    pdu.reserve(5 + params.size());
    pdu.push_back(kSdpSearchAttrReq);
    appendU16Be(pdu, txId);
    appendU16Be(pdu, static_cast<uint16_t>(params.size()));
    pdu.insert(pdu.end(), params.begin(), params.end());
    return pdu;
}

bool parseSdpSearchAttrResponse(
    std::span<const uint8_t> pdu, uint16_t expectedTxId, uint8_t& outChannel, std::vector<uint8_t>& outContState) {
    outChannel = 0;
    outContState.clear();
    if (pdu.size() < 8 || pdu[0] != kSdpSearchAttrRsp) {
        return false;
    }
    if (readU16Be(pdu, 1) != expectedTxId) {
        return false;
    }
    const uint16_t paramLen = readU16Be(pdu, 3);
    if (5 + static_cast<size_t>(paramLen) > pdu.size()) {
        return false;
    }
    const uint16_t byteCount = readU16Be(pdu, 5);
    const size_t contOffset = 7 + static_cast<size_t>(byteCount);
    if (contOffset >= pdu.size()) {
        return false;
    }
    const uint8_t contLen = pdu[contOffset];
    if (contLen > 16 || contOffset + 1 + contLen > pdu.size()) {
        return false;
    }

    outChannel = extractRfcommChannel(pdu.subspan(7, byteCount));
    if (contLen > 0) {
        outContState.assign(
            pdu.begin() + static_cast<ptrdiff_t>(contOffset + 1),
            pdu.begin() + static_cast<ptrdiff_t>(contOffset + 1 + contLen));
    }
    return true;
}

struct SonySessionManager::WorkerHandle {
    int wakeFd = -1;
    std::atomic<bool> stopRequested{false};
    std::thread thread;

    ~WorkerHandle() {
        stopRequested.store(true);
        if (wakeFd >= 0) {
            const uint64_t one = 1;
            [[maybe_unused]] const ssize_t n = ::write(wakeFd, &one, sizeof(one));
        }
        if (thread.joinable()) {
            thread.join();
        }
        if (wakeFd >= 0) {
            ::close(wakeFd);
        }
    }
};

SonySessionManager::SonySessionManager(QObject* parent) : IAccessoryBatterySource(parent) {}

SonySessionManager::~SonySessionManager() {
    workers_.clear();
}

void SonySessionManager::syncDevices(const std::vector<SonyDeviceTarget>& devices) {
    std::map<std::string, SonyDeviceTarget> wanted;
    for (const auto& d : devices) {
        if (!d.address.empty()) {
            wanted[d.address] = d;
        }
    }

    bool readingsRemoved = false;
    for (auto it = workers_.begin(); it != workers_.end();) {
        if (wanted.find(it->first) == wanted.end()) {
            readings_.erase(it->first);
            it = workers_.erase(it);
            readingsRemoved = true;
        } else {
            ++it;
        }
    }

    for (const auto& [addr, target] : wanted) {
        if (workers_.find(addr) != workers_.end()) {
            continue;
        }
        auto handle = std::make_unique<WorkerHandle>();
        handle->wakeFd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if (handle->wakeFd < 0) {
            continue;
        }

        WorkerHandle* rawHandle = handle.get();
        handle->thread = std::thread([this, rawHandle, addr]() {
            auto session = connectSonyRfcomm(addr, rawHandle->wakeFd);
            if (!session || rawHandle->stopRequested.load()) {
                return;
            }

            SonyBatteryState state;
            SonyBatteryState published;
            if (!session->queryBattery(state)) {
                return;
            }
            if (state.hasReading() && state != published) {
                published = state;
                QMetaObject::invokeMethod(
                    this, [this, addr, s = state]() { onWorkerReading(addr, s); }, Qt::QueuedConnection);
            }

            auto lastPoll = std::chrono::steady_clock::now();
            while (!rawHandle->stopRequested.load()) {
                const auto frame = session->readFrame(5000);
                if (rawHandle->stopRequested.load() || session->isEof()) {
                    break;
                }
                if (frame.has_value() && frame->frameType == kFrameTypeDataMdr) {
                    if (parseBatteryNotification(frame->payload, state) && state.hasReading() && state != published) {
                        published = state;
                        QMetaObject::invokeMethod(
                            this, [this, addr, s = state]() { onWorkerReading(addr, s); }, Qt::QueuedConnection);
                    }
                }
                const auto now = std::chrono::steady_clock::now();
                if (now - lastPoll >= std::chrono::seconds(30)) {
                    lastPoll = now;
                    if (!session->queryBattery(state)) {
                        break;
                    }
                    if (state.hasReading() && state != published) {
                        published = state;
                        QMetaObject::invokeMethod(
                            this, [this, addr, s = state]() { onWorkerReading(addr, s); }, Qt::QueuedConnection);
                    }
                }
            }
        });
        workers_[addr] = std::move(handle);
    }

    if (readingsRemoved) {
        emit batteryChanged();
    }
}

std::optional<SonyBatteryState> SonySessionManager::readingFor(const std::string& address) const {
    const auto it = readings_.find(address);
    if (it == readings_.end()) {
        return std::nullopt;
    }
    return it->second;
}

void SonySessionManager::onWorkerReading(const std::string& address, const SonyBatteryState& state) {
    if (workers_.find(address) == workers_.end()) {
        return;
    }
    const auto it = readings_.find(address);
    if (it != readings_.end() && it->second == state) {
        return;
    }
    readings_[address] = state;
    emit batteryChanged();
}

}  // namespace dms::bluez::sony
