#pragma once

#include "dgop/dgop_types.hpp"
#include "ipc/json_codec.hpp"

#include <vector>

namespace dms::dgop {

struct MetaResponse {
    std::optional<CpuSample> cpu;
    std::optional<MemorySample> mem;
    std::optional<MemoryModulesSample> memModules;
    std::optional<std::vector<SensorSample>> sensors;
    std::optional<std::vector<NetIfaceSample>> network;
    std::optional<NetRateResponse> netRate;
    std::optional<std::vector<DiskStatSample>> disk;
    std::optional<DiskRateResponse> diskRate;
    std::optional<std::vector<DiskMountSample>> diskMounts;
    std::optional<SystemInfoSample> system;
    std::optional<HardwareInfoSample> hardware;
    std::optional<std::vector<GpuSample>> gpus;
    std::optional<std::vector<ProcessSample>> processes;
    std::string nextProcCursor;
};

void serializeCpu(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const CpuSample& c);
void serializeMemory(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const MemorySample& m);
void serializeMemoryModules(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const MemoryModulesSample& m);
void serializeSensors(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const std::vector<SensorSample>& sensors);
void serializeHardware(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const HardwareInfoSample& hw);
void serializeGpus(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const std::vector<GpuSample>& gpus);
void serializeProcess(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const ProcessSample& p);
void serializeProcessDetail(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const ProcessSample& base, const ProcessDetailSample& d);
void serializeMeta(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const MetaResponse& res);

}  // namespace dms::dgop
