// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys/sys_public.h"
#include "ui_steel_caps.h"
#include <optional>

enum class InputFamily { KBM, XBOX, SWITCH, PS4, PS5, PS2 };
using dfs::sys::PadType;
InputFamily input_family(PadType type, std::string_view guid, std::string_view name);

struct MenuPad {
    int instance;
    InputFamily family;
    bool operator==(const MenuPad &) const = default;
};

class MenuDevices {
  public:
    void assign(unsigned port, std::optional<MenuPad> pad);
    void keyboard_mouse() {
        use_pad_ = false;
    }
    void gamepad() {
        use_pad_ = true;
    }
    InputFamily port_family(unsigned port) const;
    InputFamily menu_family() const {
        return use_pad_ ? port_family(0) : InputFamily::KBM;
    }

  private:
    std::array<std::optional<MenuPad>, 4> ports_{};
    bool use_pad_ = false;
};

enum class MenuPrompt { Move, Confirm, Back };
const PromptImage &button_icon(InputFamily family, MenuPrompt prompt);
