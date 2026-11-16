#include "cups/cups_manager.hpp"

#include <cups/cups.h>
#include <cups/ipp.h>

#include <filesystem>

namespace dms::cups {

namespace {

std::string printerStateString(int stateNum) {
    switch (stateNum) {
        case IPP_PSTATE_IDLE:
            return "idle";
        case IPP_PSTATE_PROCESSING:
            return "processing";
        case IPP_PSTATE_STOPPED:
            return "stopped";
        default:
            return "unknown";
    }
}

std::string jobStateString(ipp_jstate_t st) {
    switch (st) {
        case IPP_JSTATE_PENDING:
            return "pending";
        case IPP_JSTATE_HELD:
            return "held";
        case IPP_JSTATE_PROCESSING:
            return "processing";
        case IPP_JSTATE_STOPPED:
            return "stopped";
        case IPP_JSTATE_CANCELED:
            return "canceled";
        case IPP_JSTATE_ABORTED:
            return "aborted";
        case IPP_JSTATE_COMPLETED:
            return "completed";
        default:
            return "unknown";
    }
}

bool sendPrinterIppOp(const std::string& printerName, ipp_op_t op, std::string* errOut) {
    http_t* http = httpConnect2(cupsServer(), ippPort(), nullptr, AF_UNSPEC, cupsEncryption(), 1, 3000, nullptr);
    if (http == nullptr) {
        if (errOut != nullptr) {
            *errOut = cupsLastErrorString();
        }
        return false;
    }
    ipp_t* request = ippNewRequest(op);
    const std::string uri = "ipp://localhost/printers/" + printerName;
    ippAddString(request, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri", nullptr, uri.c_str());
    ippAddString(request, IPP_TAG_OPERATION, IPP_TAG_NAME, "requesting-user-name", nullptr, cupsUser());

    ipp_t* response = cupsDoRequest(http, request, "/admin/");
    const bool ok = (response != nullptr && ippGetStatusCode(response) <= IPP_STATUS_OK_CONFLICTING);
    if (!ok && errOut != nullptr) {
        *errOut = cupsLastErrorString();
    }
    if (response != nullptr) {
        ippDelete(response);
    }
    httpClose(http);
    return ok;
}

}  // namespace

bool LibCupsBackend::isAvailable() const {
    return std::filesystem::exists("/var/run/cups/cups.sock") || std::filesystem::exists("/run/cups/cups.sock");
}

bool LibCupsBackend::getPrinters(std::vector<Printer>& out, std::string*) {
    out.clear();
    cups_dest_t* dests = nullptr;
    const int numDests = cupsGetDests(&dests);
    for (int i = 0; i < numDests; ++i) {
        const cups_dest_t& d = dests[i];
        Printer p;
        p.name = d.name ? d.name : "";
        p.isDefault = (d.is_default != 0);
        if (const char* v = cupsGetOption("device-uri", d.num_options, d.options)) {
            p.uri = v;
        }
        if (const char* v = cupsGetOption("printer-state", d.num_options, d.options)) {
            p.state = printerStateString(std::atoi(v));
        }
        if (const char* v = cupsGetOption("printer-state-message", d.num_options, d.options)) {
            p.stateMessage = v;
        }
        if (const char* v = cupsGetOption("printer-location", d.num_options, d.options)) {
            p.location = v;
        }
        if (const char* v = cupsGetOption("printer-info", d.num_options, d.options)) {
            p.info = v;
        }
        if (const char* v = cupsGetOption("printer-make-and-model", d.num_options, d.options)) {
            p.makeModel = v;
        }
        if (const char* v = cupsGetOption("printer-is-shared", d.num_options, d.options)) {
            p.isShared = (std::string_view(v) == "true");
        }
        if (const char* v = cupsGetOption("printer-is-accepting-jobs", d.num_options, d.options)) {
            p.acceptingJobs = (std::string_view(v) == "true");
        }
        out.push_back(std::move(p));
    }
    cupsFreeDests(numDests, dests);
    return true;
}

bool LibCupsBackend::getJobs(const std::string& printerName, std::vector<PrintJob>& out, std::string*) {
    out.clear();
    cups_job_t* jobs = nullptr;
    const int n = cupsGetJobs(&jobs, printerName.empty() ? nullptr : printerName.c_str(), 0, CUPS_WHICHJOBS_ACTIVE);
    for (int i = 0; i < n; ++i) {
        out.push_back(PrintJob{
            .id = jobs[i].id,
            .name = jobs[i].title ? jobs[i].title : "",
            .printer = jobs[i].dest ? jobs[i].dest : "",
            .user = jobs[i].user ? jobs[i].user : "",
            .state = jobStateString(jobs[i].state),
            .size = jobs[i].size,
            .timeCreated = static_cast<int64_t>(jobs[i].creation_time),
        });
    }
    cupsFreeJobs(n, jobs);
    return true;
}

bool LibCupsBackend::pausePrinter(const std::string& printerName, std::string* errOut) {
    return sendPrinterIppOp(printerName, IPP_OP_PAUSE_PRINTER, errOut);
}

bool LibCupsBackend::resumePrinter(const std::string& printerName, std::string* errOut) {
    return sendPrinterIppOp(printerName, IPP_OP_RESUME_PRINTER, errOut);
}

bool LibCupsBackend::cancelJob(const std::string& printerName, int jobId, std::string* errOut) {
    if (cupsCancelJob2(CUPS_HTTP_DEFAULT, printerName.c_str(), jobId, 0) != IPP_STATUS_OK) {
        if (errOut != nullptr) {
            *errOut = cupsLastErrorString();
        }
        return false;
    }
    return true;
}

bool LibCupsBackend::purgeJobs(const std::string& printerName, std::string* errOut) {
    if (cupsCancelJob2(CUPS_HTTP_DEFAULT, printerName.c_str(), CUPS_JOBID_ALL, 1) != IPP_STATUS_OK) {
        if (errOut != nullptr) {
            *errOut = cupsLastErrorString();
        }
        return false;
    }
    return true;
}

bool LibCupsBackend::acceptJobs(const std::string& printerName, bool accept, std::string* errOut) {
    return sendPrinterIppOp(printerName, accept ? IPP_OP_ENABLE_PRINTER : IPP_OP_DISABLE_PRINTER, errOut);
}

bool LibCupsBackend::setPrinterShared(const std::string&, bool, std::string* errOut) {
    if (errOut != nullptr) {
        *errOut = "admin attribute requires cups-pk-helper";
    }
    return false;
}

bool LibCupsBackend::setPrinterLocation(const std::string&, const std::string&, std::string* errOut) {
    if (errOut != nullptr) {
        *errOut = "admin attribute requires cups-pk-helper";
    }
    return false;
}

bool LibCupsBackend::setPrinterInfo(const std::string&, const std::string&, std::string* errOut) {
    if (errOut != nullptr) {
        *errOut = "admin attribute requires cups-pk-helper";
    }
    return false;
}

int LibCupsBackend::printTestPage(const std::string& printerName, std::string* errOut) {
    static constexpr char kTestText[] = "Dux Modular Shell CUPS Test Page\n";
    const int jobId = cupsCreateJob(CUPS_HTTP_DEFAULT, printerName.c_str(), "DMS Test Page", 0, nullptr);
    if (jobId == 0) {
        if (errOut != nullptr) {
            *errOut = cupsLastErrorString();
        }
        return 0;
    }
    cupsStartDocument(CUPS_HTTP_DEFAULT, printerName.c_str(), jobId, "testpage.txt", CUPS_FORMAT_TEXT, 1);
    cupsWriteRequestData(CUPS_HTTP_DEFAULT, kTestText, sizeof(kTestText) - 1);
    cupsFinishDocument(CUPS_HTTP_DEFAULT, printerName.c_str());
    return jobId;
}

CupsManager::CupsManager(std::unique_ptr<ICupsBackend> backend, QObject* parent)
    : QObject(parent), backend_(std::move(backend)) {}

void CupsManager::registerIpc(ipc::IpcServer& server) {
    if (!isAvailable()) {
        return;
    }
    server.addCapability("cups");
    server.registerSubscriptionService("cups", [this](ipc::JsonMutDoc& doc) {
        std::vector<Printer> printers;
        backend_->getPrinters(printers);
        yyjson_mut_val* obj = doc.newObj();
        yyjson_mut_val* arr = doc.newArr();
        for (const auto& p : printers) {
            yyjson_mut_val* item = doc.newObj();
            doc.addStr(item, "name", p.name);
            doc.addStr(item, "uri", p.uri);
            doc.addStr(item, "state", p.state);
            doc.addStr(item, "location", p.location);
            doc.addStr(item, "info", p.info);
            doc.addBool(item, "isDefault", p.isDefault);
            doc.addBool(item, "acceptingJobs", p.acceptingJobs);
            doc.arrAddVal(arr, item);
        }
        doc.addVal(obj, "printers", arr);
        return obj;
    });

    server.router().handlePrefix("cups.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        std::string err;
        if (req.method == "cups.getPrinters") {
            std::vector<Printer> printers;
            if (!backend_->getPrinters(printers, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondWith(req.id, [&printers](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& p : printers) {
                    yyjson_mut_val* item = doc.newObj();
                    doc.addStr(item, "name", p.name);
                    doc.addStr(item, "uri", p.uri);
                    doc.addStr(item, "state", p.state);
                    doc.addStr(item, "stateMessage", p.stateMessage);
                    doc.addStr(item, "location", p.location);
                    doc.addStr(item, "info", p.info);
                    doc.addStr(item, "makeModel", p.makeModel);
                    doc.addBool(item, "isDefault", p.isDefault);
                    doc.addBool(item, "isShared", p.isShared);
                    doc.addBool(item, "acceptingJobs", p.acceptingJobs);
                    doc.arrAddVal(arr, item);
                }
                return arr;
            });
            return;
        }
        if (req.method == "cups.getJobs") {
            const std::string printer(ipc::json::getStr(req.params, "printerName").value_or(""));
            std::vector<PrintJob> jobs;
            if (!backend_->getJobs(printer, jobs, &err)) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondWith(req.id, [&jobs](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* arr = doc.newArr();
                for (const auto& j : jobs) {
                    yyjson_mut_val* item = doc.newObj();
                    doc.addInt(item, "id", j.id);
                    doc.addStr(item, "name", j.name);
                    doc.addStr(item, "printer", j.printer);
                    doc.addStr(item, "user", j.user);
                    doc.addStr(item, "state", j.state);
                    doc.addInt(item, "size", j.size);
                    doc.addInt(item, "timeCreated", j.timeCreated);
                    doc.arrAddVal(arr, item);
                }
                return arr;
            });
            return;
        }

        const auto printer = ipc::json::getStr(req.params, "printerName");
        if (!printer.has_value() || printer->empty()) {
            conn.respondError(req.id, "printerName is required");
            return;
        }
        const std::string pName(*printer);
        bool ok = false;
        if (req.method == "cups.pausePrinter") {
            ok = backend_->pausePrinter(pName, &err);
        } else if (req.method == "cups.resumePrinter") {
            ok = backend_->resumePrinter(pName, &err);
        } else if (req.method == "cups.purgeJobs") {
            ok = backend_->purgeJobs(pName, &err);
        } else if (req.method == "cups.acceptJobs") {
            ok = backend_->acceptJobs(pName, true, &err);
        } else if (req.method == "cups.rejectJobs") {
            ok = backend_->acceptJobs(pName, false, &err);
        } else if (req.method == "cups.cancelJob") {
            const auto jid = ipc::json::getInt(req.params, "jobID");
            if (!jid.has_value()) {
                conn.respondError(req.id, "jobID is required");
                return;
            }
            ok = backend_->cancelJob(pName, static_cast<int>(*jid), &err);
        } else if (req.method == "cups.printTestPage") {
            const int jid = backend_->printTestPage(pName, &err);
            if (jid <= 0) {
                conn.respondError(req.id, err);
                return;
            }
            conn.respondWith(req.id, [jid](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                doc.addBool(obj, "success", true);
                doc.addInt(obj, "jobId", jid);
                doc.addStaticStr(obj, "message", "test page sent");
                return obj;
            });
            return;
        } else {
            conn.respondError(req.id, "unknown method: " + std::string(req.method));
            return;
        }

        if (!ok) {
            conn.respondError(req.id, err);
            return;
        }
        conn.respondSuccess(req.id);
    });
}

}  // namespace dms::cups
