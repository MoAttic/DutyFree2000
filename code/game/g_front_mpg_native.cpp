// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_front_mpg_native.h"
#include "g_cast.h"
#include "g_demo_native.h"
#include "g_public.h"
#include <cstddef>

namespace {
/** Record offsets, sizes and limits of front/front_mpg.c. */
constexpr int kActingSoundCount = 4;
constexpr int kConcatFrameBytes = 48;
constexpr int kFrontPageSelectOffset = 28;
constexpr int kFrontPageValueOffset = 24;
constexpr int kMtreeBoxIdOffset = 8;
constexpr int kMtreeEntryBytes = 8;
constexpr int kSoundBack = 142;
constexpr int kSoundForward = 143;
constexpr int kSoundStopFrameBytes = 32;
constexpr int kSplitMessageBytes = 260;

/** Places in the state of the front end: the mode it chose last and the timer before a demo. */
constexpr uint32_t kLastModeOffset = 0, kDemoTimerOffset = 52;

/** Front end modes: nothing chosen since the start, and a demo. */
constexpr uint32_t kModeBoot = 0, kModeDemo = 1;

/** Seconds the title screen stays idle before a demo. Its timer counts the fields of the console.
 */
constexpr uint32_t kIdleSeconds = 90;

/** Returns the guest address of the current menu tree entry. */
uint32_t treeEntry(GuestCall &c) {
    return c.globals.mtree + kMtreeEntryBytes * c.word(c.globals.mtreepos);
}
} // namespace

/** Fills the menu tree state bytes with one value. */
void FrontMpgUnit::setStates() {
    std::memset(memory<uint8_t>(globals.mtreepos - kWordBytes, kWordBytes), sarg(0), kWordBytes);
}

/** Moves the menu tree back to its root. */
void FrontMpgUnit::pageRoot() {
    slot(globals.mtreepos) = 0;
}

/** Leaves the current menu page and plays the back sound. */
void FrontMpgUnit::pageOut() {
    for (unsigned i = 0; i < kActingSoundCount; i++) {
        nestedCall(globals.actingsoundStop, kSoundStopFrameBytes, {i});
    }
    auto &pos = slot(globals.mtreepos);
    if (int32_t(--pos) >= 0) {
        auto front = word(globals.front);
        slot(front + kFrontPageValueOffset) = word(treeEntry(*this) + kWordBytes);
        slot(front + kFrontPageSelectOffset) = 0;
    } else {
        pos = UINT32_MAX;
    }
    guestCall(globals.soundStart, kSoundBack);
}

/** Enters a menu page and plays the forward sound. */
void FrontMpgUnit::pageIn() {
    ++slot(globals.mtreepos);
    slot(treeEntry(*this)) = 0;
    *memory<uint16_t>(word(arg(0)) + kMtreeBoxIdOffset) = *memory<uint16_t>(arg(0) + kWordBytes);
    guestCall(globals.soundStart, kSoundForward);
}

/** Rebuilds the menu tree title text from the current entry. */
void FrontMpgUnit::makemtreeTitle() {
    auto title = word(treeEntry(*this));
    *memory<uint8_t>(globals.mtreetitle) = 0;
    if (title) {
        nestedCall(globals.concat, kConcatFrameBytes, {globals.mtreetitle, title});
    }
}

/** Sets the title of the current menu tree entry. */
void FrontMpgUnit::pageSetTitle() {
    slot(treeEntry(*this)) = arg(0);
    makemtreeTitle();
}

/** Sets the page of the current menu tree entry and its title. */
void FrontMpgUnit::pageSet() {
    slot(treeEntry(*this) + kWordBytes) = arg(1);
    pageSetTitle();
}

/** Clears one split screen message slot. */
void FrontMpgUnit::splitMessageClear() {
    *memory<uint32_t>(globals.splitmsgs + kSplitMessageBytes * arg(0)) = 0;
}

/** Goes to the character before the chosen one. */
void FrontMpgUnit::fxSelectCharLeft() {
    cast_browse(*this, false);
}

/** Goes to the character behind the chosen one. */
void FrontMpgUnit::fxSelectCharRight() {
    cast_browse(*this, true);
}

/** The guest calls this right after it listed who may be a bot. */
void FrontMpgUnit::botsetInit() {
    cast_offer_bots(*this);
    runBody();
}

/** Draws the character of a player on Character Select. */
void FrontMpgUnit::drawChar() {
    cast_draw(*this);
}

/** The idle timer of the title screen over the demos of the host. The position in the list is the
 *  guest's own demo counter, so a saved state holds it. */
void FrontMpgUnit::demoplaybackTick() {
    const auto idle = static_cast<int32_t>(kIdleSeconds * globals.frameRate);
    int32_t &timer = *memory<int32_t>(globals.mpg + kDemoTimerOffset);
    uint32_t &mode = slot(globals.mpg + kLastModeOffset);
    if (nestedCall(globals.joyBut, 0, {0})) {
        timer = idle;
    }
    auto start = [&](uint32_t number) {
        nestedCall(globals.demoStart, 0, {number});
        mode = kModeDemo;
        timer = idle;
    };
    const GameDemoHooks &hooks = demo_hooks();
    if (hooks.play_first && mode == kModeBoot) {
        start(hooks.play_first);
    } else if (--timer == -1) {
        uint8_t &counter = *memory<uint8_t>(globals.curdemo);
        const size_t position = counter >= 1 && counter <= hooks.cycle.size() ? counter - 1 : 0;
        start(hooks.cycle.at(position));
        counter = static_cast<uint8_t>((position + 1) % hooks.cycle.size() + 1);
    }
}
