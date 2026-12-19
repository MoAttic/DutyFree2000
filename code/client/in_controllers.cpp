// SPDX-License-Identifier: GPL-3.0-or-later
#include "in_public.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>

struct Press {
    uint64_t from, hold;
    PadInput input;
};
static std::vector<Press> g_script;
static PadInput g_host[4];
static bool g_connected[4] = {true, false, false, false};
static unsigned g_player;
static void (*g_rumble)(unsigned, uint8_t, uint8_t);
static bool g_suppressed;

static int button_index(const std::string &n) {
    static const char *names[] = {"select",   "l3",     "r3",    "start", "up", "right",
                                  "down",     "left",   "l2",    "r2",    "l1", "r1",
                                  "triangle", "circle", "cross", "square"};
    for (int i = 0; i < 16; ++i)
        if (n == names[i])
            return i;
    return -1;
}
static int axis_index(const std::string &n) {
    if (n.rfind("rx=", 0) == 0 || n == "rx")
        return 0;
    if (n.rfind("ry=", 0) == 0 || n == "ry")
        return 1;
    if (n.rfind("lx=", 0) == 0 || n == "lx")
        return 2;
    if (n.rfind("ly=", 0) == 0 || n == "ly")
        return 3;
    return -1;
}
// The built in list: the press list that takes the front end from the title to 1935 Tomb.
static const char *k_default_list =
    "800:10:start,880:10:up,960:10:cross,1040:10:cross,1120:10:up,1180:8:right,1230:8:right,1280:8:"
    "right,1340:10:cross,1500:10:cross,1620:10:cross,1800:10:up,1900:10:cross,2100:10:cross,2300:"
    "10:cross,2500:10:cross";

int pad_script(const char *list, const char *window) {
    g_script.clear();
    const bool interactive = window && *window && std::strcmp(window, "0") != 0;
    std::string s = list ? list : (interactive ? "" : k_default_list);
    size_t at = 0;
    while (at < s.size()) {
        size_t end = s.find(',', at);
        if (end == std::string::npos)
            end = s.size();
        std::string item = s.substr(at, end - at);
        at = end + 1;
        size_t a = item.find(':'), b = a == std::string::npos ? a : item.find(':', a + 1);
        if (b == std::string::npos)
            continue;
        Press p{};
        p.from = std::strtoull(item.c_str(), nullptr, 10);
        p.hold = std::strtoull(item.c_str() + a + 1, nullptr, 10);
        p.input.axes[0] = p.input.axes[1] = p.input.axes[2] = p.input.axes[3] = 128;
        std::string values = item.substr(b + 1);
        size_t pos = 0;
        while (pos <= values.size()) {
            size_t next = values.find('+', pos);
            if (next == std::string::npos)
                next = values.size();
            std::string v = values.substr(pos, next - pos);
            int bi = button_index(v), ai = axis_index(v);
            if (bi >= 0)
                p.input.buttons |= (uint16_t)(1u << bi);
            else if (ai >= 0) {
                size_t eq = v.find('=');
                if (eq != std::string::npos)
                    p.input.axes[ai] = (uint8_t)std::clamp(std::atoi(v.c_str() + eq + 1), 0, 255);
            }
            pos = next + 1;
        }
        if (p.hold && (p.input.buttons || p.input.axes[0] != 128 || p.input.axes[1] != 128 ||
                       p.input.axes[2] != 128 || p.input.axes[3] != 128))
            g_script.push_back(p);
    }
    return (int)g_script.size();
}

void pad_clear() {
    g_rumble = nullptr;
    g_script.clear();
    pad_host_clear();
    for (unsigned player = 0; player < 4; ++player)
        g_connected[player] = player == 0;
    g_suppressed = false;
}
void pad_host_button(unsigned b, bool down) {
    auto &input = g_host[g_player];
    if (b < 16) {
        if (down)
            input.buttons |= (uint16_t)(1u << b);
        else
            input.buttons &= (uint16_t)~(1u << b);
    }
}
void pad_host_axis(unsigned a, int v) {
    if (a < 4)
        g_host[g_player].axes[a] = (uint8_t)std::clamp(v, 0, 255);
}
void pad_host_clear() {
    for (auto &input : g_host)
        input = {};
    g_player = 0;
}
void pad_host_player(unsigned player, bool connected) {
    if (player >= 4)
        return;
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
    if (player >= 4 || g_suppressed)
        return {};
    PadInput result = g_host[player];
    if (player != 0)
        return result;
    for (const auto &p : g_script)
        if (frame >= p.from && frame - p.from < p.hold) {
            result.buttons |= p.input.buttons;
            for (int i = 0; i < 4; ++i)
                if (result.axes[i] == 128 && p.input.axes[i] != 128)
                    result.axes[i] = p.input.axes[i];
        }
    return result;
}
uint16_t pad_held(uint64_t v) {
    return pad_input(v).buttons;
}

bool pad_connected(unsigned player) {
    return player < 4 && g_connected[player];
}
bool pad_suppressed() {
    return g_suppressed;
}
void pad_rumble(unsigned player, uint8_t small, uint8_t large) {
    if (g_rumble && !g_suppressed && pad_connected(player))
        g_rumble(player, small, large);
}
