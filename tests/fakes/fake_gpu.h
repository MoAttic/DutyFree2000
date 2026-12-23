// tests/fakes/fake_gpu.h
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
    explicit FakeGpuDevice(int max_side) : max_side_(max_side) {}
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
    void show(const sys::GpuDisplay &display, sys::Rect dest, sys::Presentation,
              const sys::OverlayFrame *) override {
        shows_.push_back({display, dest});
    }
    int max_size() const override { return max_side_; }
    std::optional<uint64_t> last_gpu_ns() const override { return std::nullopt; }
    struct Show { sys::GpuDisplay display; sys::Rect dest; };
    const std::vector<sys::GpuCommand> &commands() const { return commands_; }
    const std::vector<Show> &shows() const { return shows_; }
    size_t replays() const { return replays_; }
    sys::Size size_of(uint32_t name) const { return sizes_.at(name); }

  private:
    int max_side_;
    std::vector<sys::GpuCommand> commands_;
    std::vector<Show> shows_;
    std::map<uint32_t, sys::Size> sizes_;
    size_t replays_ = 0;
};
} // namespace dfs::test
