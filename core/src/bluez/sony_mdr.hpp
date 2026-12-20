#pragma once

#include <QObject>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dms::bluez::sony {

inline constexpr uint8_t kStartMarker = 0x3E;
inline constexpr uint8_t kEndMarker = 0x3C;
inline constexpr uint8_t kEscapeMarker = 0x3D;

inline constexpr uint8_t kEscapedEnd = 0x2C;
inline constexpr uint8_t kEscapedEscape = 0x2D;
inline constexpr uint8_t kEscapedStart = 0x2E;

inline constexpr uint8_t kFrameTypeAck = 0x01;
inline constexpr uint8_t kFrameTypeDataMdr = 0x0C;

inline constexpr uint8_t kV1BatteryGet = 0x10;
inline constexpr uint8_t kV1BatteryRet = 0x11;
inline constexpr uint8_t kV2InitRequest = 0x00;
inline constexpr uint8_t kV2InitReply = 0x01;
inline constexpr uint8_t kV2BatteryGet = 0x22;
inline constexpr uint8_t kV2BatteryRet = 0x23;
inline constexpr uint8_t kV2BatteryNtfy = 0x25;

inline constexpr std::array<uint8_t, 16> kServiceUuidV2 = {
    0x95, 0x6C, 0x7B, 0x26, 0xD4, 0x9A, 0x4B, 0xA8, 0xB0, 0x3F, 0xB1, 0x7D, 0x39, 0x3C, 0xB6, 0xE2,
};

inline constexpr std::array<uint8_t, 16> kServiceUuidV1 = {
    0x96, 0xCC, 0x20, 0x3E, 0x50, 0x68, 0x46, 0xAD, 0xB3, 0x2D, 0xE3, 0x16, 0xF5, 0xE0, 0x69, 0xBA,
};

enum class ProtocolVersion : uint8_t {
    V1 = 1,
    V2 = 2,
};

struct SonyFrame {
    uint8_t frameType = 0;
    uint8_t sequence = 0;
    std::vector<uint8_t> payload;

    bool operator==(const SonyFrame&) const = default;
};

struct SonyBatteryState {
    std::string deviceType = "unknown";  // "unknown", "tws", or "single"
    std::optional<int> left;
    bool leftCharging = false;
    std::optional<int> right;
    bool rightCharging = false;
    std::optional<int> caseLevel;
    bool caseCharging = false;
    std::optional<int> main;
    bool mainCharging = false;

    [[nodiscard]] bool hasReading() const noexcept {
        return left.has_value() || right.has_value() || caseLevel.has_value() || main.has_value();
    }

    bool operator==(const SonyBatteryState&) const = default;
};

struct SonyDeviceTarget {
    std::string address;
    std::string name;
    std::vector<std::string> uuids;
};

[[nodiscard]] std::vector<uint8_t> escapeBytes(std::span<const uint8_t> src);
[[nodiscard]] std::optional<std::vector<uint8_t>> unescapeBytes(std::span<const uint8_t> src);
[[nodiscard]] uint8_t calculateChecksum(std::span<const uint8_t> data) noexcept;
[[nodiscard]] std::vector<uint8_t> encodeFrame(const SonyFrame& frame);
[[nodiscard]] std::optional<SonyFrame> decodeFrameBody(std::span<const uint8_t> body);
[[nodiscard]] std::optional<std::pair<size_t, size_t>> findFrameBounds(std::span<const uint8_t> buf) noexcept;

[[nodiscard]] std::vector<uint8_t> buildAckFrame(uint8_t targetSeq);
[[nodiscard]] std::vector<uint8_t> buildInitRequest(uint8_t seq);
[[nodiscard]] std::vector<uint8_t> buildBatteryRequest(ProtocolVersion version, uint8_t seq, uint8_t subType);

/// Parses a V1 (0x11) or V2 (0x23/0x25) Sony battery payload into state.
bool parseBatteryNotification(std::span<const uint8_t> payload, SonyBatteryState& state);

/// Parses AA:BB:CC:DD:EE:FF into little-endian Bluetooth sockaddr order.
bool parseMacAddress(std::string_view mac, uint8_t outBdaddr[6]) noexcept;

/// Returns true if the connected audio device looks like a Sony MDR headset/earbud.
[[nodiscard]] bool matchesSonyAudioDevice(
    std::string_view name, uint32_t deviceClass, std::string_view icon, std::span<const std::string> uuids);

/// Builds and parses L2CAP SDP ServiceSearchAttribute requests for RFCOMM channel discovery.
[[nodiscard]] std::vector<uint8_t> buildSdpSearchAttrRequest(
    uint16_t txId, const std::array<uint8_t, 16>& uuid128, std::span<const uint8_t> contState);
[[nodiscard]] bool parseSdpSearchAttrResponse(
    std::span<const uint8_t> pdu,
    uint16_t expectedTxId,
    uint8_t& outChannel,
    std::vector<uint8_t>& outContState);

/// Abstract provider so BluezManager can swap real RFCOMM workers for fakes in tests.
class IAccessoryBatterySource : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    ~IAccessoryBatterySource() override = default;

    virtual void syncDevices(const std::vector<SonyDeviceTarget>& devices) = 0;
    [[nodiscard]] virtual std::optional<SonyBatteryState> readingFor(const std::string& address) const = 0;

signals:
    void batteryChanged();
};

/// Manages background RFCOMM workers for connected Sony audio accessories without busy-waiting.
class SonySessionManager final : public IAccessoryBatterySource {
    Q_OBJECT

public:
    explicit SonySessionManager(QObject* parent = nullptr);
    ~SonySessionManager() override;

    void syncDevices(const std::vector<SonyDeviceTarget>& devices) override;
    [[nodiscard]] std::optional<SonyBatteryState> readingFor(const std::string& address) const override;

private:
    struct WorkerHandle;
    void onWorkerReading(const std::string& address, const SonyBatteryState& state);

    std::map<std::string, std::unique_ptr<WorkerHandle>> workers_;
    std::map<std::string, SonyBatteryState> readings_;
};

}  // namespace dms::bluez::sony
