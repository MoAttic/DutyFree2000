// SPDX-License-Identifier: GPL-3.0-or-later
/** When the presenter shows its last frame again, because the window changed its size and the game
 *  may not hand over a new one soon. */
#pragma once
#include <cstdint>

namespace dfs::sys {
/** The shows a new window size asks for. An EGL surface takes the size only with the swap after the
 *  change, so the first show can still have the old one. */
inline constexpr int kResizeShows = 2;

/** The shows a new window size still asks for. Its owner guards it. */
class ResizeRedraw {
  public:
    /** The window has a new size, or is a new window. */
    void resized() {
        owed_ = kResizeShows;
    }
    /** A frame was shown, whose targets hold what the lists up to that count drew. */
    void shown(uint64_t lists) {
        lists_ = lists;
        has_frame_ = true;
        if (owed_ > 0) {
            --owed_;
        }
    }
    /** Says whether the last frame is to be shown again. It is not once more lists were replayed,
     *  since they may have half drawn its target, and the next frame brings the picture. */
    bool due(uint64_t replayed) const {
        return owed_ > 0 && has_frame_ && replayed == lists_;
    }

  private:
    uint64_t lists_ = 0;
    int owed_ = 0;
    bool has_frame_ = false;
};
} // namespace dfs::sys
