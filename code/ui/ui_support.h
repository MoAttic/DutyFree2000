// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
/**
 * The one time support screen of the third boot: the boot counter that decides it, its copy, the
 * rows the player picks from and the swipe it comes and goes with. MoTech holds the trigger and the
 * copy. The swipe is that of the unlock notice of the game (goodieMessage): sound 145, in from the
 * right and out to the left, each half a second on a sine.
 */
#include "client/in_pointer.h"
#include "sys/sys_public.h"
#include "ui/ui_options.h"
#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
extern "C" {
#include <motech/support_splash.h>
#include <motech/support_tap.h>
}

/** The rows of the screen from the top, and how many there are. */
inline constexpr size_t kSupportLink = 0, kSupportWork = 1, kSupportContinue = 2, kSupportRows = 3;
/** How long the screen takes to swipe in and to swipe out, in seconds. */
inline constexpr double kSupportSlideSeconds = 0.5;
/** Where a row lies: its left edge and width in units, its top and height in field lines. */
struct SupportBox {
    float x, line, width, lines;
};
/** The place of a row on the canvas of the menu. */
SupportBox support_box(size_t row);
/** The layout the screen is drawn and pointed at in, for an output of the given size. */
MenuLayout support_layout(int width, int height);

/** The point of a window inside a picture that is placed in that window and drawn in a design of
 *  its own size, in the pixels of the design. None outside the picture. */
std::optional<MoTechPointerPoint> support_placed_point(dfs::sys::Rect placed, dfs::sys::Size design,
                                                       float x, float y);

/** The phase of a touch event: TouchDown, TouchUp, and a cancel for any other. */
MoTechSupportTouchPhase support_phase(dfs::sys::EventType type);

/** Where the screen stands. */
enum class SupportPhase { In, Rest, Out, Done };

/** The open screen: the row in focus and the clock of its swipes. It takes input only at rest. */
class SupportScreen {
  public:
    explicit SupportScreen(const MoTechSupportSplash &copy) : copy_(copy) {}
    /** Opens a link in the browser of the player. */
    std::function<void(const char *)> open_url;
    /** Plays a sound of the game. */
    std::function<void(MenuCue)> play;
    /** Plays the unlock sound that the swipe starts with. */
    void begin();
    /** Moves the swipe and the flash of the focus on by an elapsed time in seconds. */
    void advance(double seconds);
    /** Up and Down move the focus, Confirm presses the row in focus and Back continues. */
    void step(OptionsKey key);
    /** Moves the focus to the row under a point of the layout. */
    void hover(std::optional<MoTechPointerPoint> point, const MenuLayout &layout);
    /** Presses the row under a point of the layout. */
    void click(std::optional<MoTechPointerPoint> point, const MenuLayout &layout);
    /** Takes one finger at a point of the layout, none for a finger off it. A finger that goes down
     *  and comes up in one row presses it. This screen alone takes touch. */
    void touch(uint64_t finger, MoTechSupportTouchPhase phase,
               std::optional<MoTechPointerPoint> point, const MenuLayout &layout);
    /** Sends the screen on its way out. */
    void dismiss();
    SupportPhase phase() const {
        return phase_;
    }
    bool done() const {
        return phase_ == SupportPhase::Done;
    }
    /** How far the screen stands from its place, in widths of the output: 1 is off to the right and
     *  -1 off to the left. */
    float slide() const;
    size_t selected() const {
        return selected_;
    }
    /** The time the screen has been open, in seconds. */
    double clock() const {
        return clock_;
    }
    const MoTechSupportSplash &copy() const {
        return copy_;
    }

  private:
    std::optional<size_t> row_at(std::optional<MoTechPointerPoint> point,
                                 const MenuLayout &layout) const;
    void press();
    void sound(MenuCue cue) const;

    MoTechSupportSplash copy_;
    MoTechSupportTap tap_{};
    SupportPhase phase_ = SupportPhase::In;
    size_t selected_ = kSupportContinue;
    double phase_seconds_ = 0.0, clock_ = 0.0;
};

/** What keeps the screen closed: a run with no window, or one that TestBench drives, which names
 *  itself with the SHIMMY_TESTBENCH variable. */
MoTechSupportSplashRun support_run(bool headless, const char *testbench);

/**
 * Counts this boot in the folder and answers the copy of the screen when it is the third one. The
 * count is on disk before the answer. A run that keeps the screen closed counts no boot. Throws
 * std::runtime_error when the count cannot be read or written.
 */
std::optional<MoTechSupportSplash> support_on_boot(const std::filesystem::path &folder,
                                                   MoTechSupportSplashRun run);
