#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dms::dgop {

bool readSmallFd(const char* path, char* buf, size_t cap, size_t& outLen) noexcept;
std::string readFileDynamic(const std::string& path, size_t maxBytes = 1024 * 1024);

std::string_view trimView(std::string_view sv) noexcept;
std::string trimCopy(std::string_view sv);
std::string_view nextWsToken(std::string_view& sv) noexcept;

bool parseU64(std::string_view sv, uint64_t& out) noexcept;
bool parseI64(std::string_view sv, int64_t& out) noexcept;
bool parseNextU64(std::string_view& sv, uint64_t& out) noexcept;
bool parseNextI64(std::string_view& sv, int64_t& out) noexcept;

std::string formatSizeHuman(uint64_t bytes);
std::string readSymlinkTarget(const std::string& path);

const std::string& resolveUsernameCached(uint32_t uid, std::unordered_map<uint32_t, std::string>& cache);
const std::string& resolveGroupnameCached(uint32_t gid, std::unordered_map<uint32_t, std::string>& cache);

std::vector<std::string> decodeCapabilities(uint64_t capEff);
std::string decodeTtyNr(uint64_t ttyNr);
std::string formatCpuList(const std::vector<int>& cpus);
std::string extractSystemdUnit(std::string_view cgroupText);

uint64_t monotonicNowMs() noexcept;

}  // namespace dms::dgop
