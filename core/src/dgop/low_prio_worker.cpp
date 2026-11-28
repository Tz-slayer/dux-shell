#include "dgop/low_prio_worker.hpp"

#include <sys/resource.h>
#include <unistd.h>

namespace dms::dgop {

LowPrioWorker::LowPrioWorker() : thread_(&LowPrioWorker::workerLoop, this) {}

LowPrioWorker::~LowPrioWorker() {
    stop();
}

void LowPrioWorker::stop() {
    {
        std::lock_guard lock(mu_);
        if (stopping_) {
            return;
        }
        stopping_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) {
        thread_.join();
    }
}

bool LowPrioWorker::enqueue(std::function<void()> job) {
    {
        std::lock_guard lock(mu_);
        if (stopping_) {
            return false;
        }
        queue_.push_back(std::move(job));
    }
    cv_.notify_one();
    return true;
}

void LowPrioWorker::workerLoop() {
    // Lower scheduling priority of this worker thread relative to compositor/UI threads.
    setpriority(PRIO_PROCESS, 0, 10);

    while (true) {
        std::function<void()> job;
        {
            std::unique_lock lock(mu_);
            cv_.wait(lock, [this]() { return stopping_ || !queue_.empty(); });
            if (stopping_ && queue_.empty()) {
                return;
            }
            job = std::move(queue_.front());
            queue_.pop_front();
        }
        if (job) {
            job();
        }
    }
}

}  // namespace dms::dgop
