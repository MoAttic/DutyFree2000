// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_workers.h"
#include "sys_threads.h"
#include <algorithm>
#include <stdexcept>

namespace dfs::sys {
uint32_t processor_workers() {
    return std::clamp<uint32_t>(std::thread::hardware_concurrency(), 1, MOTECH_WORKERS_MOST);
}

WorkerPool::WorkerPool(uint32_t workers) {
    if (workers < 1 || workers > MOTECH_WORKERS_MOST) {
        throw std::invalid_argument("The number of workers is out of range");
    }
    threads_.reserve(workers - 1);
    try {
        while (threads_.size() + 1 < workers) {
            threads_.emplace_back([this] { serve(); });
        }
    } catch (...) {
        stop();
        throw;
    }
}

WorkerPool::~WorkerPool() {
    stop();
}

MoTechWorkers WorkerPool::table() {
    MoTechWorkers table{};
    table.table = MOTECH_TABLE_HEADER(MoTechWorkers);
    table.self = this;
    table.threads = uint32_t(threads_.size()) + 1;
    table.run = [](void *self, MoTechWork work, void *context, uint32_t parts) {
        static_cast<WorkerPool *>(self)->run(work, context, parts);
    };
    return table;
}

void WorkerPool::run(MoTechWork work, void *context, uint32_t parts) {
    std::unique_lock held(lock_);
    work_ = work;
    context_ = context;
    claimed_ = ended_ = 0;
    parts_ = parts;
    wake_.notify_all();
    take_parts(held);
    done_.wait(held, [this] { return ended_ == parts_; });
}

void WorkerPool::take_parts(std::unique_lock<std::mutex> &held) {
    while (claimed_ < parts_) {
        const uint32_t part = claimed_++;
        const MoTechWork work = work_;
        void *const context = context_;
        held.unlock();
        work(context, part);
        held.lock();
        if (++ended_ == parts_) {
            done_.notify_one();
        }
    }
}

void WorkerPool::serve() {
    const ThreadRole role(kPixelRole);
    std::unique_lock held(lock_);
    while (!stops_) {
        take_parts(held);
        wake_.wait(held, [this] { return stops_ || claimed_ < parts_; });
    }
}

void WorkerPool::stop() {
    {
        const std::lock_guard held(lock_);
        stops_ = true;
    }
    wake_.notify_all();
    for (std::thread &thread : threads_) {
        thread.join();
    }
    threads_.clear();
}
} // namespace dfs::sys
