// SPDX-License-Identifier: GPL-3.0-or-later
// The pad state the guest reads: host input, the scripted press list and the rumble hook.
#include "in_public.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {
constexpr unsigned kButtonCount = 16;
constexpr unsigned kAxisCount = 4;
constexpr uint8_t kAxisNeutral = 128;
constexpr int kAxisMax = 255;
constexpr int kDecimal = 10;

/** One scripted press: the first frame, how long it holds and the input it presents. */
struct Press {
    uint64_t from, hold;
    PadInput input;
};

std::vector<Press> g_script;
/** The pad of every player that was ever selected, and whether it is plugged in. */
std::vector<PadInput> g_host(1);
std::vector<bool> g_connected(1, true);
unsigned g_player = 0;
void (*g_rumble)(unsigned, uint8_t, uint8_t) = nullptr;
bool g_suppressed = false;

/** The built in list: the press list that takes the front end from the title to 1935 Tomb. */
const char *const k_default_list =
    "800:10:start,880:10:up,960:10:cross,1040:10:cross,1120:10:up,1180:8:right,1230:8:right,1280:8:"
    "right,1340:10:cross,1500:10:cross,1620:10:cross,1800:10:up,1900:10:cross,2100:10:cross,2300:"
    "10:cross,2500:10:cross";

/** The bit of a named pad button in the button mask, or minus one for a name that is no button. */
int button_index(const std::string &n) {
    static const std::array<const char *, kButtonCount> names = {
        "select", "l3", "r3", "start", "up",       "right",  "down",  "left",
        "l2",     "r2", "l1", "r1",    "triangle", "circle", "cross", "square"};
    for (size_t i = 0; i < names.size(); ++i) {
        if (n == names[i]) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

/** The axis a name such as rx or ly=200 addresses, or minus one for a name that is no axis. */
int axis_index(const std::string &n) {
    static const std::array<const char *, kAxisCount> names = {"rx", "ry", "lx", "ly"};
    for (size_t i = 0; i < names.size(); ++i) {
        const std::string name = names[i];
        if (n == name || n.rfind(name + "=", 0) == 0) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

/** Applies one plus separated name of a press: a button bit or an axis value after an equals. */
void apply_press_name(Press &press, const std::string &name) {
    const int button = button_index(name);
    const int axis = axis_index(name);
    if (button >= 0) {
        press.input.buttons = static_cast<uint16_t>(press.input.buttons | (1u << button));
        return;
    }
    if (axis < 0) {
        return;
    }
    const size_t eq = name.find('=');
    if (eq != std::string::npos) {
        const int64_t value = std::strtol(name.c_str() + eq + 1, nullptr, kDecimal);
        press.input.axes[axis] = static_cast<uint8_t>(std::clamp<int64_t>(value, 0, kAxisMax));
    }
}

/** True when a press presents any button or moves any axis off center. */
bool press_has_input(const Press &press) {
    if (press.input.buttons != 0) {
        return true;
    }
    return std::any_of(std::begin(press.input.axes), std::end(press.input.axes),
                       [](uint8_t axis) { return axis != kAxisNeutral; });
}

/** Parses one from:hold:names item. Empty when it is malformed or presents nothing. */
std::optional<Press> parse_press(const std::string &item) {
    const size_t a = item.find(':');
    const size_t b = a == std::string::npos ? a : item.find(':', a + 1);
    if (b == std::string::npos) {
        return std::nullopt;
    }
    Press press{};
    press.from = std::strtoull(item.c_str(), nullptr, kDecimal);
    press.hold = std::strtoull(item.c_str() + a + 1, nullptr, kDecimal);
    std::fill(std::begin(press.input.axes), std::end(press.input.axes), kAxisNeutral);
    const std::string values = item.substr(b + 1);
    size_t pos = 0;
    while (pos <= values.size()) {
        size_t next = values.find('+', pos);
        if (next == std::string::npos) {
            next = values.size();
        }
        apply_press_name(press, values.substr(pos, next - pos));
        pos = next + 1;
    }
    if (press.hold == 0 || !press_has_input(press)) {
        return std::nullopt;
    }
    return press;
}
} // namespace

int pad_script(const char *list, const char *window) {
    g_script.clear();
    const bool interactive = window != nullptr && *window != '\0' && std::strcmp(window, "0") != 0;
    const char *const fallback = interactive ? "" : k_default_list;
    const std::string s = list != nullptr ? list : fallback;
    size_t at = 0;
    while (at < s.size()) {
        size_t end = s.find(',', at);
        if (end == std::string::npos) {
            end = s.size();
        }
        if (const auto press = parse_press(s.substr(at, end - at))) {
            g_script.push_back(*press);
        }
        at = end + 1;
    }
    return static_cast<int>(g_script.size());
}

void pad_clear() {
    g_rumble = nullptr;
    g_script.clear();
    pad_host_clear();
    g_host.resize(1);
    g_connected.assign(1, true);
    g_suppressed = false;
}

void pad_host_button(unsigned button, bool down) {
    PadInput &input = g_host[g_player];
    if (button >= kButtonCount) {
        return;
    }
    const auto bit = static_cast<uint16_t>(1u << button);
    if (down) {
        input.buttons = static_cast<uint16_t>(input.buttons | bit);
    } else {
        input.buttons = static_cast<uint16_t>(input.buttons & ~bit);
    }
}

void pad_host_commit(const MoTechTickInput &input) {
    g_host[g_player].buttons = static_cast<uint16_t>(input.active_in_window);
}

void pad_host_axis(unsigned axis, int value) {
    if (axis < kAxisCount) {
        g_host[g_player].axes[axis] = static_cast<uint8_t>(std::clamp(value, 0, kAxisMax));
    }
}

void pad_host_look(LookTurn turn) {
    g_host[g_player].look = turn;
}

void pad_host_clear() {
    for (auto &input : g_host) {
        input = {};
    }
    g_player = 0;
}

void pad_host_player(unsigned player, bool connected) {
    if (player >= g_host.size()) {
        g_host.resize(size_t{player} + 1);
        g_connected.resize(g_host.size());
    }
    g_player = player;
    g_connected[player] = connected;
}

void pad_host_rumble(void (*rumble)(unsigned, uint8_t, uint8_t)) {
    g_rumble = rumble;
}

void pad_host_suppress(bool suppressed) {
    g_suppressed = suppressed;
}

PadInput pad_input(uint64_t frame, unsigned player) {
    if (player >= g_host.size() || g_suppressed) {
        return {};
    }
    PadInput result = g_host[player];
    if (player != 0) {
        return result;
    }
    for (const auto &p : g_script) {
        if (frame < p.from || frame - p.from >= p.hold) {
            continue;
        }
        result.buttons = static_cast<uint16_t>(result.buttons | p.input.buttons);
        for (unsigned i = 0; i < kAxisCount; ++i) {
            if (result.axes[i] == kAxisNeutral && p.input.axes[i] != kAxisNeutral) {
                result.axes[i] = p.input.axes[i];
            }
        }
    }
    return result;
}

uint16_t pad_held(uint64_t vsync) {
    return pad_input(vsync).buttons;
}

bool pad_connected(unsigned player) {
    return player < g_connected.size() && g_connected[player];
}

bool pad_suppressed() {
    return g_suppressed;
}

void pad_rumble(unsigned player, uint8_t small, uint8_t large) {
    if (g_rumble != nullptr && !g_suppressed && pad_connected(player)) {
        g_rumble(player, small, large);
    }
}
