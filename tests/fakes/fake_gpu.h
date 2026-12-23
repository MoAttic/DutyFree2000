// SPDX-License-Identifier: GPL-3.0-or-later
// A recording fake of the GPU device for unit tests. It never allocates a pixel.
#pragma once
#include "sys/sys_gpu.h"
#include <map>
#include <stdexcept>
#include <vector>

namespace dfs::test {
/** A device that remembers every command and show and stores no pixel. Its size limit is an input
 *  so a test can prove the fail fast path without a GPU. */
class FakeGpuDevice final : public sys::GpuDevice {
  public:
    /** Starts a device whose targets and textures may be at most max_side pixels on a side. */
    explicit FakeGpuDevice(int max_side) : max_side_(max_side) {}
    /** Records every command of a list, serves a readback with zero pixels and throws TooLarge for
     *  a target or texture past the size limit. */
    void replay(sys::GpuCommandList &list) override {
        for (const auto &c : list.commands) {
            if (c.kind == sys::GpuCommand::Kind::CreateTarget ||
                c.kind == sys::GpuCommand::Kind::CreateTexture) {
                if (c.size.w > max_side_ || c.size.h > max_side_) {
                    throw std::length_error("TooLarge");
                }
                sizes_[c.target ? c.target : c.texture] = c.size;
            }
            if (c.kind == sys::GpuCommand::Kind::Readback && c.readback) {
                std::lock_guard lock(c.readback->lock);
                c.readback->pixels.assign(size_t(c.rect.w) * size_t(c.rect.h), 0);
                c.readback->done = true;
                c.readback->ready.notify_all();
            }
            commands_.push_back(c);
        }
        ++replays_;
    }
    /** Records one show with the display and the destination rectangle it was placed in. */
    void show(const sys::GpuDisplay &display, sys::Rect dest, sys::Presentation,
              const sys::OverlayFrame *) override {
        shows_.push_back({display, dest});
    }
    /** The size limit this device was built with. */
    int max_size() const override {
        return max_side_;
    }
    /** The fake has no timer. */
    std::optional<uint64_t> last_gpu_ns() const override {
        return std::nullopt;
    }
    /** One recorded show. */
    struct Show {
        sys::GpuDisplay display;
        sys::Rect dest;
    };
    /** Every command replayed so far, in order. */
    const std::vector<sys::GpuCommand> &commands() const {
        return commands_;
    }
    /** Every show so far, in order. */
    const std::vector<Show> &shows() const {
        return shows_;
    }
    /** How many lists were replayed. */
    size_t replays() const {
        return replays_;
    }
    /** The size a target or texture was created with. Throws for an unknown name. */
    sys::Size size_of(uint32_t name) const {
        return sizes_.at(name);
    }

  private:
    int max_side_;
    std::vector<sys::GpuCommand> commands_;
    std::vector<Show> shows_;
    std::map<uint32_t, sys::Size> sizes_;
    size_t replays_ = 0;
};
} // namespace dfs::test
