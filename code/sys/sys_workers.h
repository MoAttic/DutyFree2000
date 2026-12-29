// SPDX-License-Identifier: GPL-3.0-or-later
/** The threads that the game lends to MoTech for work that is split into parts, such as the rows of
 *  a picture that the processor draws. */
#pragma once
#include "motech/workers.h"
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace dfs::sys {
/** One worker for each processor this machine offers, inside the limits of the contract. */
uint32_t processor_workers();

/** Threads that wait for work. The caller of a run takes parts too, so one worker starts none. */
class WorkerPool {
  public:
    /** Starts the threads. Throws std::invalid_argument for a number outside the contract. */
    explicit WorkerPool(uint32_t workers);
    WorkerPool(const WorkerPool &) = delete;
    WorkerPool &operator=(const WorkerPool &) = delete;
    /** Ends the threads. No run may be going on. */
    ~WorkerPool();
    /** The table for MoTech, valid as long as the pool. */
    MoTechWorkers table();

  private:
    /** Does every part and returns after the last one has ended. */
    void run(MoTechWork work, void *context, uint32_t parts);
    /** Does parts until none is left to claim. */
    void take_parts(std::unique_lock<std::mutex> &held);
    /** Waits for work until the pool ends. */
    void serve();
    /** Lets the threads run out and joins them. */
    void stop();

    // One lock guards everything. A thread that wakes late finds no part left to claim, so it never
    // touches the context of a run that is over.
    std::mutex lock_;
    std::condition_variable wake_, done_;
    MoTechWork work_ = nullptr;
    void *context_ = nullptr;
    uint32_t parts_ = 0, claimed_ = 0, ended_ = 0;
    bool stops_ = false;
    std::vector<std::thread> threads_;
};
} // namespace dfs::sys
