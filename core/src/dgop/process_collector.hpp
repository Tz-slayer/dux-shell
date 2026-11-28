#pragma once

#include "dgop/dgop_types.hpp"

#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace dms::dgop {

/// Samples process list metrics, per-process IO/network/GPU/tree grouping, and full single-process details.
class ProcessCollector {
public:
    explicit ProcessCollector(std::string procRoot = "/proc");

    [[nodiscard]] std::vector<ProcessSample> sampleProcesses(
        const ProcessSampleOptions& opts, std::string_view cursorIn, std::string& cursorOut);

    [[nodiscard]] std::optional<std::pair<ProcessSample, ProcessDetailSample>> sampleSingleProcess(
        int32_t pid, uint64_t totalMemKb);

private:
    struct PrevPidSample {
        uint64_t pticks = 0;
        uint64_t ioRead = 0;
        uint64_t ioWrite = 0;
        uint64_t netRx = 0;
        uint64_t netTx = 0;
        uint64_t gpuNs = 0;
        uint64_t gpuVideoNs = 0;
    };

    struct CursorState {
        uint64_t tsMs = 0;
        uint64_t totalTicks = 0;
        std::unordered_map<int32_t, PrevPidSample> perPid;
    };

    [[nodiscard]] static bool parseProcCursor(std::string_view cursor, CursorState& out);
    [[nodiscard]] static std::string formatProcCursor(
        uint64_t tsMs, uint64_t totalTicks, const std::vector<ProcessSample>& rawProcs);

    std::string procRoot_;
    std::mutex mu_;
    CursorState lastState_;
};

}  // namespace dms::dgop
