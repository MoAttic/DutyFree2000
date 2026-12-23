// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_gpu.h"
#include <deque>
#include <stdexcept>
#include <utility>

namespace dfs::sys {
namespace {
/** The lists waiting for the device thread, and the two hooks the host installed. */
struct GpuQueue {
    std::mutex lock;
    std::mutex service; /**< Held from taking the lists to the end of their replay. */
    std::deque<GpuCommandList> lists;
    std::atomic<size_t> pending{0};
    std::atomic<void (*)()> wait_hook{nullptr};
    std::atomic<void (*)()> enqueue_hook{nullptr};
};

/** The one queue of the process. */
GpuQueue &queue() {
    static GpuQueue instance;
    return instance;
}
} // namespace

/** Appends the list in order and wakes the device thread through the enqueue hook. */
void gpu_enqueue(GpuCommandList list) {
    auto &q = queue();
    {
        const std::lock_guard guard(q.lock);
        q.lists.push_back(std::move(list));
        q.pending.fetch_add(1, std::memory_order_acq_rel);
    }
    if (auto *hook = q.enqueue_hook.load(std::memory_order_acquire)) {
        hook();
    }
}

/** Takes every queued list and replays them in order on the device. The presenter and the wait hook
 *  of a producer both serve the queue, so one servicer at a time takes and replays, and no list
 *  runs before the lists ahead of it. */
size_t gpu_service(GpuDevice &device) {
    auto &q = queue();
    const std::lock_guard serving(q.service);
    std::deque<GpuCommandList> work;
    {
        const std::lock_guard guard(q.lock);
        work.swap(q.lists);
    }
    size_t ran = 0;
    for (auto &list : work) {
        device.replay(list);
        q.pending.fetch_sub(1, std::memory_order_acq_rel);
        ++ran;
    }
    return ran;
}

/** Records a readback command and sleeps until the device thread filled it. */
std::vector<uint32_t> gpu_readback(GpuTarget target, Rect rect) {
    if (target == kNoGpuName || rect.w <= 0 || rect.h <= 0) {
        throw std::invalid_argument("Readback names no target or no pixels");
    }
    auto readback = std::make_shared<GpuReadback>();
    readback->rect = rect;
    GpuCommandList list;
    GpuCommand command;
    command.kind = GpuCommand::Kind::Readback;
    command.target = target;
    command.rect = rect;
    command.readback = readback;
    list.commands.push_back(std::move(command));
    gpu_enqueue(std::move(list));
    std::unique_lock guard(readback->lock);
    readback->ready.wait(guard, [&] { return readback->done; });
    return std::move(readback->pixels);
}

/** Reads how many lists wait for the device. */
size_t gpu_pending() {
    return queue().pending.load(std::memory_order_acquire);
}

/** Stores the hook the GS queue runs while its producer waits. */
void set_gpu_wait_hook(void (*hook)()) {
    queue().wait_hook.store(hook, std::memory_order_release);
}

/** Runs the wait hook, which is how a waiting producer services the device. */
void gpu_run_wait_hook() {
    if (auto *hook = queue().wait_hook.load(std::memory_order_acquire)) {
        hook();
    }
}

/** Stores the hook that wakes a sleeping device thread after an enqueue. */
void set_gpu_enqueue_hook(void (*hook)()) {
    queue().enqueue_hook.store(hook, std::memory_order_release);
}
} // namespace dfs::sys
