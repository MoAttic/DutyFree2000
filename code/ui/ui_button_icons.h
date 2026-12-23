// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys/sys_public.h"
#include "ui_steel_caps.h"
#include <optional>

/** How many ports the prompts track a pad for. */
inline constexpr size_t kPromptPorts = 4;
/** The input device families whose button prompts differ. */
enum class InputFamily { KBM, XBOX, SWITCH, PS4, PS5, PS2 };
using dfs::sys::PadType;
/** Identifies the prompt family of a pad from its reported type, its GUID and its name. */
InputFamily input_family(PadType type, std::string_view guid, std::string_view name);

/** A plugged pad: its host instance and the prompt family it gets. */
struct MenuPad {
    int instance;
    InputFamily family;
    bool operator==(const MenuPad &) const = default;
};

/** Remembers which pad each port holds and whether the menu shows pad or keyboard prompts. */
class MenuDevices {
  public:
    /** Sets the pad of a port, or none. The first port also decides the prompt device. */
    void assign(unsigned port, std::optional<MenuPad> pad);
    /** Shows keyboard and mouse prompts. */
    void keyboard_mouse() {
        use_pad_ = false;
    }
    /** Shows pad prompts. */
    void gamepad() {
        use_pad_ = true;
    }
    /** The prompt family of a port, the keyboard family for an empty or unknown port. */
    InputFamily port_family(unsigned port) const;
    /** The prompt family the menu shows now. */
    InputFamily menu_family() const {
        return use_pad_ ? port_family(0) : InputFamily::KBM;
    }

  private:
    std::array<std::optional<MenuPad>, kPromptPorts> ports_{};
    bool use_pad_ = false;
};

/** The three prompts of the menu footer. */
enum class MenuPrompt { Move, Confirm, Back };
/** The prompt image of a family and prompt. */
const PromptImage &button_icon(InputFamily family, MenuPrompt prompt);
