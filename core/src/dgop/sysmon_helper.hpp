#pragma once

#include "dgop/proc_sampler.hpp"
#include "ipc/json_codec.hpp"

#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace dms::dgop {

struct HelperProcEntry {
    int32_t pid = 0;
    int32_t ppid = 0;
    std::string comm;
    std::string exe;
};

[[nodiscard]] std::optional<int> parseHelperSignal(std::string_view name) noexcept;
[[nodiscard]] std::optional<int> parseHelperNice(yyjson_val* params) noexcept;

/// Reads (pid -> {ppid, comm, exe}) from `/proc` (or test fixture root).
[[nodiscard]] std::unordered_map<int32_t, HelperProcEntry> readHelperProcTable(
    std::string_view procRoot = "/proc");

/// Computes descendant PIDs of `rootPid` in DFS order, stopping at any process in `skipNames`.
[[nodiscard]] std::vector<int32_t> collectTreeDescendants(
    int32_t rootPid,
    const std::unordered_map<int32_t, HelperProcEntry>& table,
    const std::unordered_set<std::string>& skipNames,
    bool parentFirst);

/// Returns signaling order: root-first for SIGSTOP, children-first otherwise.
[[nodiscard]] std::vector<int32_t> computeSignalOrder(
    int32_t rootPid,
    int sig,
    const std::unordered_map<int32_t, HelperProcEntry>& table,
    const std::unordered_set<std::string>& skipNames);

/// Computes merged descendants whose executable matches the root's executable.
[[nodiscard]] std::vector<int32_t> collectMergedExeChildren(
    int32_t rootPid,
    const std::unordered_map<int32_t, HelperProcEntry>& table,
    const std::unordered_set<std::string>& skipNames);

/// Processes one NDJSON helper request (`dgop.*`, `process.*`, `drives.smart`).
bool handleSysmonHelperCall(
    ProcSampler& sampler,
    std::string_view method,
    yyjson_val* params,
    ipc::JsonMutDoc& doc,
    yyjson_mut_val*& resultOut,
    std::string& errorOut,
    int32_t selfPid = 0);

/// Entrypoint for `dms sysmon-helper`: reads NDJSON requests on stdin, writes responses on stdout.
int runSysmonHelper();

}  // namespace dms::dgop
