#include "dgop/dgop_json.hpp"

namespace dms::dgop {

void serializeCpu(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const CpuSample& c) {
    doc.addDouble(obj, "usage", c.usage);
    doc.addDouble(obj, "frequency", c.frequency);
    doc.addDouble(obj, "temperature", c.temperature);
    doc.addInt(obj, "count", c.count);
    doc.addInt(obj, "physicalCores", c.physicalCores);
    doc.addInt(obj, "sockets", c.sockets);
    doc.addDouble(obj, "baseFrequency", c.baseFrequency);
    doc.addDouble(obj, "maxFrequency", c.maxFrequency);
    doc.addStr(obj, "governor", c.governor);
    doc.addStr(obj, "virtualization", c.virtualization);
    doc.addStr(obj, "model", c.model);
    doc.addStr(obj, "cursor", c.cursor);

    yyjson_mut_val* cores = doc.newArr();
    for (double u : c.coreUsage) {
        yyjson_mut_arr_add_real(doc.raw(), cores, u);
    }
    doc.addVal(obj, "coreUsage", cores);

    yyjson_mut_val* freqs = doc.newArr();
    for (double f : c.coreFrequencies) {
        yyjson_mut_arr_add_real(doc.raw(), freqs, f);
    }
    doc.addVal(obj, "coreFrequencies", freqs);

    yyjson_mut_val* cacheObj = doc.newObj();
    doc.addUInt(cacheObj, "l1d", c.cache.l1d);
    doc.addUInt(cacheObj, "l1i", c.cache.l1i);
    doc.addUInt(cacheObj, "l2", c.cache.l2);
    doc.addUInt(cacheObj, "l3", c.cache.l3);
    doc.addVal(obj, "cache", cacheObj);
}

void serializeMemory(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const MemorySample& m) {
    doc.addUInt(obj, "total", m.totalKb);
    doc.addUInt(obj, "available", m.availableKb);
    doc.addUInt(obj, "free", m.freeKb);
    doc.addUInt(obj, "used", m.usedKb);
    doc.addDouble(obj, "usedPercent", m.usedPercent);
    doc.addUInt(obj, "swaptotal", m.swapTotalKb);
    doc.addUInt(obj, "swapfree", m.swapFreeKb);
    doc.addUInt(obj, "cached", m.cachedKb);
    doc.addUInt(obj, "buffers", m.buffersKb);
    doc.addUInt(obj, "shared", m.sharedKb);
    doc.addUInt(obj, "committed", m.committedKb);
    doc.addUInt(obj, "commitLimit", m.commitLimitKb);
    doc.addUInt(obj, "zramOrig", m.zramOrigKb);
    doc.addUInt(obj, "zramCompr", m.zramComprKb);

    yyjson_mut_val* swaps = doc.newArr();
    for (const auto& s : m.swapDevices) {
        yyjson_mut_val* so = doc.newObj();
        doc.addStr(so, "name", s.name);
        doc.addStr(so, "kind", s.kind);
        doc.addUInt(so, "used", s.used);
        doc.addUInt(so, "size", s.size);
        doc.arrAddVal(swaps, so);
    }
    doc.addVal(obj, "swapDevices", swaps);
}

void serializeMemoryModules(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const MemoryModulesSample& m) {
    doc.addInt(obj, "slots", m.slotCount);
    yyjson_mut_val* arr = doc.newArr();
    for (const auto& mod : m.modules) {
        yyjson_mut_val* mo = doc.newObj();
        doc.addUInt(mo, "size", mod.sizeKb);
        doc.addStr(mo, "type", mod.type);
        doc.addInt(mo, "speed", mod.speedMt);
        doc.addInt(mo, "configuredSpeed", mod.configuredSpeedMt);
        doc.addStr(mo, "formFactor", mod.formFactor);
        doc.addStr(mo, "locator", mod.locator);
        doc.arrAddVal(arr, mo);
    }
    doc.addVal(obj, "modules", arr);
}

void serializeSensors(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const std::vector<SensorSample>& sensors) {
    yyjson_mut_val* arr = doc.newArr();
    for (const auto& s : sensors) {
        yyjson_mut_val* so = doc.newObj();
        doc.addStr(so, "chip", s.chip);
        doc.addStr(so, "device", s.device);
        doc.addStr(so, "label", s.label);
        doc.addStr(so, "kind", s.kind);
        doc.addDouble(so, "value", s.value);
        if (s.max.has_value()) {
            doc.addDouble(so, "max", *s.max);
        }
        if (s.critical.has_value()) {
            doc.addDouble(so, "critical", *s.critical);
        }
        doc.arrAddVal(arr, so);
    }
    doc.addVal(obj, "sensors", arr);
}

void serializeHardware(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const HardwareInfoSample& hw) {
    doc.addStr(obj, "hostname", hw.hostname);
    doc.addStr(obj, "kernel", hw.kernel);
    doc.addStr(obj, "distro", hw.distro);
    doc.addStr(obj, "arch", hw.arch);
    doc.addStr(obj, "initSystem", hw.initSystem);
    yyjson_mut_val* bios = doc.newObj();
    doc.addStr(bios, "motherboard", hw.motherboard);
    doc.addStr(bios, "version", hw.biosVersion);
    doc.addStr(bios, "date", hw.biosDate);
    doc.addVal(obj, "bios", bios);
}

void serializeGpus(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const std::vector<GpuSample>& gpus) {
    yyjson_mut_val* arr = doc.newArr();
    for (const auto& g : gpus) {
        yyjson_mut_val* item = doc.newObj();
        doc.addStr(item, "pciId", g.pciId);
        doc.addStr(item, "busId", g.busId);
        doc.addStr(item, "vendor", g.vendor);
        doc.addStr(item, "name", g.name);
        doc.addStr(item, "displayName", g.displayName);
        doc.addStr(item, "fullName", g.fullName);
        doc.addStr(item, "driver", g.driver);
        doc.addStr(item, "state", g.state);
        if (g.usage.has_value()) {
            doc.addDouble(item, "usage", *g.usage);
        }
        if (g.temperature.has_value()) {
            doc.addDouble(item, "temperature", *g.temperature);
        }
        if (g.hotspot.has_value()) {
            doc.addDouble(item, "hotspot", *g.hotspot);
        }
        if (g.memoryUsed.has_value()) {
            doc.addUInt(item, "memoryUsed", *g.memoryUsed);
        }
        if (g.memoryTotal.has_value()) {
            doc.addUInt(item, "memoryTotal", *g.memoryTotal);
        }
        if (g.gttUsed.has_value()) {
            doc.addUInt(item, "gttUsed", *g.gttUsed);
        }
        if (g.gttTotal.has_value()) {
            doc.addUInt(item, "gttTotal", *g.gttTotal);
        }
        if (g.memoryBusy.has_value()) {
            doc.addDouble(item, "memoryBusy", *g.memoryBusy);
        }
        if (g.coreClock.has_value()) {
            doc.addDouble(item, "coreClock", *g.coreClock);
        }
        if (g.coreClockMax.has_value()) {
            doc.addDouble(item, "coreClockMax", *g.coreClockMax);
        }
        if (g.memoryClock.has_value()) {
            doc.addDouble(item, "memoryClock", *g.memoryClock);
        }
        if (g.memoryClockMax.has_value()) {
            doc.addDouble(item, "memoryClockMax", *g.memoryClockMax);
        }
        if (g.power.has_value()) {
            doc.addDouble(item, "power", *g.power);
        }
        if (g.powerLimit.has_value()) {
            doc.addDouble(item, "powerLimit", *g.powerLimit);
        }
        if (g.fanRpm.has_value()) {
            doc.addInt(item, "fanRpm", *g.fanRpm);
        }
        if (g.fanPercent.has_value()) {
            doc.addDouble(item, "fanPercent", *g.fanPercent);
        }
        if (g.encoderUsage.has_value()) {
            doc.addDouble(item, "encoderUsage", *g.encoderUsage);
        }
        if (g.decoderUsage.has_value()) {
            doc.addDouble(item, "decoderUsage", *g.decoderUsage);
        }
        doc.arrAddVal(arr, item);
    }
    doc.addVal(obj, "gpus", arr);
    doc.addStaticStr(obj, "cursor", "");
}

void serializeProcess(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const ProcessSample& p) {
    doc.addInt(obj, "pid", p.pid);
    doc.addInt(obj, "ppid", p.ppid);
    doc.addDouble(obj, "cpu", p.cpu);
    doc.addDouble(obj, "memoryPercent", p.memoryPercent);
    doc.addUInt(obj, "memoryKB", p.memoryKb);
    doc.addUInt(obj, "rssKB", p.rssKb);
    doc.addStr(obj, "command", p.command);
    doc.addStr(obj, "fullCommand", p.fullCommand);
    doc.addStr(obj, "executablePath", p.executablePath);
    doc.addStr(obj, "username", p.username);
    doc.addInt(obj, "childCount", p.childCount);
    doc.addUInt(obj, "pticks", p.pticks);
    doc.addStr(obj, "status", p.status);
    doc.addInt(obj, "threads", p.threads);
    doc.addInt(obj, "nice", p.nice);
    doc.addUInt(obj, "startTime", p.startTime);
    doc.addBool(obj, "gpuUnmonitored", p.gpuUnmonitored);

    if (p.gpu.has_value()) {
        doc.addDouble(obj, "gpu", *p.gpu);
    }
    if (p.gpuVideo.has_value()) {
        doc.addDouble(obj, "gpuVideo", *p.gpuVideo);
    }
    if (p.vramKb.has_value()) {
        doc.addUInt(obj, "vramKB", *p.vramKb);
    }
    if (p.gpuGttKb.has_value()) {
        doc.addUInt(obj, "gpuGttKB", *p.gpuGttKb);
    }
    if (p.diskRead.has_value()) {
        doc.addDouble(obj, "diskRead", *p.diskRead);
    }
    if (p.diskWrite.has_value()) {
        doc.addDouble(obj, "diskWrite", *p.diskWrite);
    }
    if (p.connections.has_value()) {
        doc.addInt(obj, "connections", *p.connections);
    }
    if (p.localConnections.has_value()) {
        doc.addInt(obj, "localConnections", *p.localConnections);
    }
    if (!p.remotes.empty()) {
        yyjson_mut_val* remArr = doc.newArr();
        for (const auto& r : p.remotes) {
            yyjson_mut_val* ro = doc.newObj();
            doc.addStr(ro, "remote", r.remote);
            doc.addStr(ro, "protocol", r.protocol);
            doc.addBool(ro, "local", r.local);
            doc.arrAddVal(remArr, ro);
        }
        doc.addVal(obj, "remotes", remArr);
    }
    if (p.netRx.has_value()) {
        doc.addDouble(obj, "netRx", *p.netRx);
    }
    if (p.netTx.has_value()) {
        doc.addDouble(obj, "netTx", *p.netTx);
    }
    doc.addBool(obj, "netPartial", p.netPartial);

    if (!p.children.empty()) {
        yyjson_mut_val* childArr = doc.newArr();
        for (const auto& c : p.children) {
            yyjson_mut_val* co = doc.newObj();
            serializeProcess(doc, co, c);
            doc.arrAddVal(childArr, co);
        }
        doc.addVal(obj, "children", childArr);
    }
}

void serializeProcessDetail(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const ProcessSample& base, const ProcessDetailSample& d) {
    serializeProcess(doc, obj, base);
    if (d.uid.has_value()) doc.addUInt(obj, "uid", *d.uid);
    if (d.gid.has_value()) doc.addUInt(obj, "gid", *d.gid);
    if (!d.group.empty()) doc.addStr(obj, "group", d.group);
    if (d.openFiles.has_value()) doc.addInt(obj, "openFiles", *d.openFiles);
    if (d.readTotal.has_value()) doc.addUInt(obj, "readTotal", *d.readTotal);
    if (d.writeTotal.has_value()) doc.addUInt(obj, "writeTotal", *d.writeTotal);
    if (d.userTime.has_value()) doc.addDouble(obj, "userTime", *d.userTime);
    if (d.systemTime.has_value()) doc.addDouble(obj, "systemTime", *d.systemTime);
    if (d.lastCpu.has_value()) doc.addInt(obj, "lastCpu", *d.lastCpu);
    if (!d.affinity.empty()) doc.addStr(obj, "affinity", d.affinity);
    if (!d.policy.empty()) doc.addStr(obj, "policy", d.policy);
    if (d.priority.has_value()) doc.addInt(obj, "priority", *d.priority);
    if (!d.ioClass.empty()) doc.addStr(obj, "ioClass", d.ioClass);
    if (d.ioLevel.has_value()) doc.addInt(obj, "ioLevel", *d.ioLevel);
    if (d.voluntarySwitches.has_value()) doc.addUInt(obj, "voluntarySwitches", *d.voluntarySwitches);
    if (d.involuntarySwitches.has_value()) doc.addUInt(obj, "involuntarySwitches", *d.involuntarySwitches);
    if (d.rssAnonKb.has_value()) doc.addUInt(obj, "rssAnonKB", *d.rssAnonKb);
    if (d.rssFileKb.has_value()) doc.addUInt(obj, "rssFileKB", *d.rssFileKb);
    if (d.rssShmemKb.has_value()) doc.addUInt(obj, "rssShmemKB", *d.rssShmemKb);
    if (d.peakKb.has_value()) doc.addUInt(obj, "peakKB", *d.peakKb);
    if (d.virtualKb.has_value()) doc.addUInt(obj, "virtualKB", *d.virtualKb);
    if (d.swapKb.has_value()) doc.addUInt(obj, "swapKB", *d.swapKb);
    if (d.minorFaults.has_value()) doc.addUInt(obj, "minorFaults", *d.minorFaults);
    if (d.majorFaults.has_value()) doc.addUInt(obj, "majorFaults", *d.majorFaults);
    if (d.oomScore.has_value()) doc.addInt(obj, "oomScore", *d.oomScore);
    if (d.oomScoreAdj.has_value()) doc.addInt(obj, "oomScoreAdj", *d.oomScoreAdj);
    if (!d.tty.empty()) doc.addStr(obj, "tty", d.tty);
    if (d.session.has_value()) doc.addUInt(obj, "session", *d.session);
    if (!d.cwd.empty()) doc.addStr(obj, "cwd", d.cwd);
    if (!d.cgroup.empty()) doc.addStr(obj, "cgroup", d.cgroup);
    if (!d.unit.empty()) doc.addStr(obj, "unit", d.unit);
    doc.addBool(obj, "terminal", d.terminal);

    if (d.privileges.has_value()) {
        yyjson_mut_val* priv = doc.newObj();
        doc.addBool(priv, "setuid", d.privileges->setuid);
        yyjson_mut_val* caps = doc.newArr();
        for (const auto& c : d.privileges->capabilities) {
            doc.arrAddStr(caps, c);
        }
        doc.addVal(priv, "capabilities", caps);
        doc.addVal(obj, "privileges", priv);
    }

    if (d.sandbox.has_value()) {
        yyjson_mut_val* sb = doc.newObj();
        doc.addStr(sb, "kind", d.sandbox->kind);
        doc.addStr(sb, "id", d.sandbox->id);
        doc.addVal(obj, "sandbox", sb);
    }

    yyjson_mut_val* listenArr = doc.newArr();
    for (const auto& l : d.listening) {
        yyjson_mut_val* lo = doc.newObj();
        doc.addStr(lo, "protocol", l.protocol);
        doc.addStr(lo, "address", l.address);
        doc.addUInt(lo, "port", l.port);
        doc.arrAddVal(listenArr, lo);
    }
    doc.addVal(obj, "listening", listenArr);
}

void serializeMeta(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const MetaResponse& res) {
    if (res.cpu.has_value()) {
        yyjson_mut_val* cpuObj = doc.newObj();
        serializeCpu(doc, cpuObj, *res.cpu);
        doc.addVal(obj, "cpu", cpuObj);
    }
    if (res.mem.has_value()) {
        yyjson_mut_val* memObj = doc.newObj();
        serializeMemory(doc, memObj, *res.mem);
        doc.addVal(obj, "memory", memObj);
    }
    if (res.memModules.has_value()) {
        yyjson_mut_val* mmObj = doc.newObj();
        serializeMemoryModules(doc, mmObj, *res.memModules);
        doc.addVal(obj, "memorymodules", mmObj);
    }
    if (res.sensors.has_value()) {
        yyjson_mut_val* senObj = doc.newObj();
        serializeSensors(doc, senObj, *res.sensors);
        doc.addVal(obj, "sensors", senObj);
    }
    if (res.network.has_value()) {
        yyjson_mut_val* arr = doc.newArr();
        for (const auto& n : *res.network) {
            yyjson_mut_val* no = doc.newObj();
            doc.addStr(no, "interface", n.interface);
            doc.addUInt(no, "rx", n.rx);
            doc.addUInt(no, "tx", n.tx);
            doc.arrAddVal(arr, no);
        }
        doc.addVal(obj, "network", arr);
    }
    if (res.netRate.has_value()) {
        yyjson_mut_val* nrObj = doc.newObj();
        yyjson_mut_val* arr = doc.newArr();
        for (const auto& n : res.netRate->interfaces) {
            yyjson_mut_val* no = doc.newObj();
            doc.addStr(no, "interface", n.interface);
            doc.addDouble(no, "rxrate", n.rxRate);
            doc.addDouble(no, "txrate", n.txRate);
            doc.addUInt(no, "rxtotal", n.rxTotal);
            doc.addUInt(no, "txtotal", n.txTotal);
            if (n.mtu > 0) doc.addInt(no, "mtu", n.mtu);
            if (n.speed > 0) doc.addInt(no, "speed", n.speed);
            if (!n.duplex.empty()) doc.addStr(no, "duplex", n.duplex);
            if (!n.linkType.empty()) doc.addStr(no, "linkType", n.linkType);
            if (!n.driver.empty()) doc.addStr(no, "driver", n.driver);
            yyjson_mut_val* v4Arr = doc.newArr();
            for (const auto& a : n.ipv4) doc.arrAddStr(v4Arr, a);
            doc.addVal(no, "ipv4", v4Arr);
            yyjson_mut_val* v6Arr = doc.newArr();
            for (const auto& a : n.ipv6) doc.arrAddStr(v6Arr, a);
            doc.addVal(no, "ipv6", v6Arr);
            doc.arrAddVal(arr, no);
        }
        doc.addVal(nrObj, "interfaces", arr);
        doc.addStr(nrObj, "cursor", res.netRate->cursor);
        doc.addVal(obj, "netrate", nrObj);
    }
    if (res.disk.has_value()) {
        yyjson_mut_val* arr = doc.newArr();
        for (const auto& d : *res.disk) {
            yyjson_mut_val* dio = doc.newObj();
            doc.addStr(dio, "device", d.device);
            doc.addUInt(dio, "read", d.read);
            doc.addUInt(dio, "write", d.write);
            doc.arrAddVal(arr, dio);
        }
        doc.addVal(obj, "disk", arr);
    }
    if (res.diskRate.has_value()) {
        yyjson_mut_val* drObj = doc.newObj();
        yyjson_mut_val* arr = doc.newArr();
        for (const auto& d : res.diskRate->disks) {
            yyjson_mut_val* dio = doc.newObj();
            doc.addStr(dio, "device", d.device);
            doc.addDouble(dio, "readrate", d.readRate);
            doc.addDouble(dio, "writerate", d.writeRate);
            doc.addUInt(dio, "readtotal", d.readTotal);
            doc.addUInt(dio, "writetotal", d.writeTotal);
            if (d.busy.has_value()) doc.addDouble(dio, "busy", *d.busy);
            if (d.responseTime.has_value()) doc.addDouble(dio, "responseTime", *d.responseTime);
            doc.arrAddVal(arr, dio);
        }
        doc.addVal(drObj, "disks", arr);
        doc.addStr(drObj, "cursor", res.diskRate->cursor);
        doc.addVal(obj, "diskrate", drObj);
    }
    if (res.diskMounts.has_value()) {
        yyjson_mut_val* arr = doc.newArr();
        for (const auto& m : *res.diskMounts) {
            yyjson_mut_val* mo = doc.newObj();
            doc.addStr(mo, "device", m.device);
            doc.addStr(mo, "mount", m.mount);
            doc.addStr(mo, "mountpoint", m.mount);
            doc.addStr(mo, "fstype", m.fstype);
            doc.addStr(mo, "size", m.size);
            doc.addStr(mo, "used", m.used);
            doc.addStr(mo, "avail", m.avail);
            doc.addStr(mo, "percent", m.percent);
            doc.addUInt(mo, "totalBytes", m.totalBytes);
            doc.addUInt(mo, "usedBytes", m.usedBytes);
            doc.addUInt(mo, "availBytes", m.availBytes);
            doc.arrAddVal(arr, mo);
        }
        doc.addVal(obj, "diskmounts", arr);
    }
    if (res.system.has_value()) {
        yyjson_mut_val* so = doc.newObj();
        doc.addStr(so, "boottime", res.system->boottime);
        doc.addStr(so, "loadavg", res.system->loadavg);
        doc.addInt(so, "processes", res.system->processes);
        doc.addInt(so, "threads", res.system->threads);
        doc.addInt(so, "openFiles", res.system->openFiles);
        doc.addVal(obj, "system", so);
    }
    if (res.hardware.has_value()) {
        yyjson_mut_val* hwo = doc.newObj();
        serializeHardware(doc, hwo, *res.hardware);
        doc.addVal(obj, "hardware", hwo);
    }
    if (res.gpus.has_value()) {
        yyjson_mut_val* go = doc.newObj();
        serializeGpus(doc, go, *res.gpus);
        doc.addVal(obj, "gpu", go);
    }
    if (res.processes.has_value()) {
        yyjson_mut_val* arr = doc.newArr();
        for (const auto& p : *res.processes) {
            yyjson_mut_val* po = doc.newObj();
            serializeProcess(doc, po, p);
            doc.arrAddVal(arr, po);
        }
        doc.addVal(obj, "processes", arr);
        doc.addStr(obj, "cursor", res.nextProcCursor);
    }
}

}  // namespace dms::dgop
