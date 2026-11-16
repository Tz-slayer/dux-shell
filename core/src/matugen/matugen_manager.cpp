#include "matugen/matugen_manager.hpp"

#include <QStandardPaths>

namespace dms::matugen {

MatugenManager::MatugenManager(RunFn runner, QObject* parent)
    : QObject(parent), runner_(std::move(runner)) {
    smartSupported_ = !QStandardPaths::findExecutable(QStringLiteral("matugen")).isEmpty();

    if (!runner_) {
        runner_ = [this](const Options& opts, std::function<void(bool ok, std::string err)> done) {
            if (!smartSupported_) {
                done(false, "matugen binary not found");
                return;
            }
            auto* proc = new QProcess(this);
            activeProc_ = proc;

            QStringList args;
            if (opts.kind == "color" || opts.kind == "hex") {
                args << QStringLiteral("color") << QStringLiteral("hex") << QString::fromStdString(opts.value);
            } else {
                args << QStringLiteral("image") << QString::fromStdString(opts.value);
            }
            if (!opts.mode.empty()) {
                args << QStringLiteral("-m") << QString::fromStdString(opts.mode);
            }
            if (!opts.matugenType.empty()) {
                args << QStringLiteral("-t") << QString::fromStdString(opts.matugenType);
            }

            connect(proc, &QProcess::finished, this, [this, proc, cb = std::move(done)](int code, QProcess::ExitStatus st) {
                if (activeProc_ == proc) {
                    activeProc_ = nullptr;
                }
                const QString stderrStr = QString::fromUtf8(proc->readAllStandardError()).trimmed();
                proc->deleteLater();
                if (st == QProcess::NormalExit && code == 0) {
                    cb(true, {});
                } else {
                    cb(false, stderrStr.isEmpty() ? "matugen failed" : stderrStr.toStdString());
                }
            });
            proc->start(QStringLiteral("matugen"), args);
        };
    }
}

MatugenManager::~MatugenManager() {
    if (activeProc_ != nullptr) {
        activeProc_->kill();
        activeProc_->waitForFinished(500);
        activeProc_ = nullptr;
    }
}

void MatugenManager::submit(const Options& opts, std::optional<Waiter> waiter) {
    if (running_) {
        // Supersede older queued runs while informing their waiters they were cancelled.
        if (ipcServer_ != nullptr) {
            for (const auto& w : pendingWaiters_) {
                ipcServer_->respondAsync(w.connId, w.reqId, [](ipc::JsonMutDoc& doc) {
                    yyjson_mut_val* obj = doc.newObj();
                    doc.addBool(obj, "success", false);
                    doc.addStaticStr(obj, "message", "cancelled");
                    return obj;
                });
            }
        }
        pendingWaiters_.clear();
        pending_ = opts;
        if (waiter.has_value()) {
            pendingWaiters_.push_back(std::move(*waiter));
        }
        return;
    }

    pending_ = opts;
    if (waiter.has_value()) {
        pendingWaiters_.push_back(std::move(*waiter));
    }
    startNext();
}

void MatugenManager::startNext() {
    if (!pending_.has_value()) {
        running_ = false;
        return;
    }
    Options opts = std::move(*pending_);
    pending_.reset();
    activeWaiters_ = std::move(pendingWaiters_);
    pendingWaiters_.clear();
    running_ = true;

    runner_(opts, [this](bool ok, std::string err) { finishCurrent(ok, err); });
}

void MatugenManager::finishCurrent(bool ok, const std::string& err) {
    running_ = false;
    auto waiters = std::move(activeWaiters_);
    activeWaiters_.clear();

    if (ipcServer_ != nullptr) {
        for (const auto& w : waiters) {
            if (ok) {
                ipcServer_->respondAsync(w.connId, w.reqId, [](ipc::JsonMutDoc& doc) {
                    yyjson_mut_val* obj = doc.newObj();
                    doc.addBool(obj, "success", true);
                    doc.addStaticStr(obj, "message", "completed");
                    return obj;
                });
            } else {
                ipcServer_->respondAsyncError(w.connId, w.reqId, err);
            }
        }
    }

    if (pending_.has_value()) {
        startNext();
    }
}

void MatugenManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    server.router().handle("matugen.status", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        conn.respondWith(req.id, [this](ipc::JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            doc.addBool(obj, "running", isRunning());
            doc.addBool(obj, "pending", hasPending());
            doc.addBool(obj, "smartSupported", supportsSmart());
            return obj;
        });
    });

    server.router().handle("matugen.queue", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        Options opts;
        opts.kind = std::string(ipc::json::getStr(req.params, "kind").value_or(""));
        opts.value = std::string(ipc::json::getStr(req.params, "value").value_or(""));
        opts.mode = std::string(ipc::json::getStr(req.params, "mode").value_or(""));
        opts.matugenType = std::string(ipc::json::getStr(req.params, "matugenType").value_or(""));
        opts.contrast = ipc::json::getDouble(req.params, "contrast").value_or(0.0);

        const bool wait = ipc::json::getBool(req.params, "wait").value_or(true);
        if (!wait) {
            submit(opts, std::nullopt);
            conn.respondSuccess(req.id, "queued");
            return;
        }
        submit(opts, Waiter{.connId = conn.connectionId(), .reqId = req.id});
    });
}

}  // namespace dms::matugen
