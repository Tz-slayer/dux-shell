#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <thread>

namespace dms::dgop {

/// Single dedicated background worker thread running at lowered OS scheduling priority.
/// Mirrors core/internal/server/dgop/worker.go so /proc and sysfs sampling never preempts foreground UI.
class LowPrioWorker {
public:
    LowPrioWorker();
    ~LowPrioWorker();

    LowPrioWorker(const LowPrioWorker&) = delete;
    LowPrioWorker& operator=(const LowPrioWorker&) = delete;

    /// Executes `fn` on the low-priority worker thread and waits for its result.
    template <typename Fn>
    auto runSync(Fn&& fn) -> decltype(fn()) {
        using Result = decltype(fn());
        std::packaged_task<Result()> task(std::forward<Fn>(fn));
        auto future = task.get_future();
        enqueue([&task]() { task(); });
        return future.get();
    }

    void stop();

private:
    void enqueue(std::function<void()> job);
    void workerLoop();

    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> queue_;
    bool stopping_ = false;
    std::thread thread_;
};

}  // namespace dms::dgop
