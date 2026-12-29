#pragma once

#include "varn/runtime/EventLoop.h"
#include "varn/runtime/TaskPool.h"
#include "varn/runtime/WorkLedger.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>

namespace varn::runtime
{

class Scheduler
{
public:
    // How long a worker of a pool waits idle for a job before it retires, unless the options keep the workers of that pool.
    static constexpr std::chrono::milliseconds kWorkerKeepAlive{10000};

    struct Options
    {
        std::size_t taskThreads = 0;
        std::size_t ioThreads = 0;

        // The keep-alive of each pool, where none keeps every worker the pool started until the scheduler stops, so a burst after a quiet time starts no thread.
        std::optional<std::chrono::milliseconds> taskKeepAlive = kWorkerKeepAlive;
        std::optional<std::chrono::milliseconds> ioKeepAlive = kWorkerKeepAlive;
    };

    Scheduler();
    explicit Scheduler(Options options);
    ~Scheduler();

    Scheduler(const Scheduler&) = delete;
    Scheduler& operator=(const Scheduler&) = delete;

    bool poll();
    EventLoop::PollResult poll(std::chrono::nanoseconds budget);
    void stop();
    bool stopped() const { return stopFlag.load(std::memory_order_acquire); }
    bool hasWorkInFlight() const;

    EventLoop& mainLoop();
    TaskPool& taskPool();
    TaskPool& ioPool();

private:
    std::shared_ptr<WorkLedger> workLedger;
    EventLoop loop;
    TaskPool taskWorkers;
    TaskPool ioWorkers;
    std::atomic<bool> stopFlag{false};

#if !defined(VARN_THREADS)
    bool drainPools(std::chrono::steady_clock::time_point deadline);
    bool poolsHaveJobs();
#endif
};

} // namespace varn::runtime
