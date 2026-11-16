#pragma once

#include <cstdint>
#include <string>

namespace dms::brightness {

/// Abstraction over systemd-logind Session.SetBrightness for D-Bus injection in tests.
class ILogindClient {
public:
    virtual ~ILogindClient() = default;
    [[nodiscard]] virtual bool isAvailable() const = 0;
    virtual bool setBrightness(
        const std::string& subsystem, const std::string& name, uint32_t value, std::string* errOut = nullptr) = 0;
};

/// Calls org.freedesktop.login1 /org/freedesktop/login1/session/auto SetBrightness via QtDBus.
class LogindBackend final : public ILogindClient {
public:
    LogindBackend();

    [[nodiscard]] bool isAvailable() const override { return available_; }
    bool setBrightness(
        const std::string& subsystem, const std::string& name, uint32_t value, std::string* errOut = nullptr) override;

private:
    bool available_ = false;
};

}  // namespace dms::brightness
