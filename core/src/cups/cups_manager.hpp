#pragma once

#include "ipc/ipc_server.hpp"

#include <QObject>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dms::cups {

struct Printer {
    std::string name;
    std::string uri;
    std::string state;
    std::string stateMessage;
    std::string location;
    std::string info;
    std::string makeModel;
    bool isDefault = false;
    bool isShared = false;
    bool acceptingJobs = true;
};

struct PrintJob {
    int id = 0;
    std::string name;
    std::string printer;
    std::string user;
    std::string state;
    int size = 0;
    int64_t timeCreated = 0;
};

class ICupsBackend {
public:
    virtual ~ICupsBackend() = default;

    [[nodiscard]] virtual bool isAvailable() const = 0;
    virtual bool getPrinters(std::vector<Printer>& out, std::string* errOut = nullptr) = 0;
    virtual bool getJobs(const std::string& printerName, std::vector<PrintJob>& out, std::string* errOut = nullptr) = 0;
    virtual bool pausePrinter(const std::string& printerName, std::string* errOut = nullptr) = 0;
    virtual bool resumePrinter(const std::string& printerName, std::string* errOut = nullptr) = 0;
    virtual bool cancelJob(const std::string& printerName, int jobId, std::string* errOut = nullptr) = 0;
    virtual bool purgeJobs(const std::string& printerName, std::string* errOut = nullptr) = 0;
    virtual bool acceptJobs(const std::string& printerName, bool accept, std::string* errOut = nullptr) = 0;
    virtual bool setPrinterShared(const std::string& printerName, bool shared, std::string* errOut = nullptr) = 0;
    virtual bool setPrinterLocation(const std::string& printerName, const std::string& loc, std::string* errOut = nullptr) = 0;
    virtual bool setPrinterInfo(const std::string& printerName, const std::string& info, std::string* errOut = nullptr) = 0;
    virtual int printTestPage(const std::string& printerName, std::string* errOut = nullptr) = 0;
};

/// Real libcups implementation using CUPS destinations & IPP operations.
class LibCupsBackend final : public ICupsBackend {
public:
    [[nodiscard]] bool isAvailable() const override;
    bool getPrinters(std::vector<Printer>& out, std::string* errOut = nullptr) override;
    bool getJobs(const std::string& printerName, std::vector<PrintJob>& out, std::string* errOut = nullptr) override;
    bool pausePrinter(const std::string& printerName, std::string* errOut = nullptr) override;
    bool resumePrinter(const std::string& printerName, std::string* errOut = nullptr) override;
    bool cancelJob(const std::string& printerName, int jobId, std::string* errOut = nullptr) override;
    bool purgeJobs(const std::string& printerName, std::string* errOut = nullptr) override;
    bool acceptJobs(const std::string& printerName, bool accept, std::string* errOut = nullptr) override;
    bool setPrinterShared(const std::string& printerName, bool shared, std::string* errOut = nullptr) override;
    bool setPrinterLocation(const std::string& printerName, const std::string& loc, std::string* errOut = nullptr) override;
    bool setPrinterInfo(const std::string& printerName, const std::string& info, std::string* errOut = nullptr) override;
    int printTestPage(const std::string& printerName, std::string* errOut = nullptr) override;
};

/// CUPS printer and job manager over ICupsBackend / libcups.
class CupsManager : public QObject {
    Q_OBJECT

public:
    explicit CupsManager(std::unique_ptr<ICupsBackend> backend = nullptr, QObject* parent = nullptr);

    [[nodiscard]] bool isAvailable() const { return backend_ != nullptr && backend_->isAvailable(); }
    void registerIpc(ipc::IpcServer& server);

private:
    std::unique_ptr<ICupsBackend> backend_;
};

}  // namespace dms::cups
