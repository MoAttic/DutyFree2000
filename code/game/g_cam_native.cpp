// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_cam_native.h"
extern "C" {
#include "g_math.h"
}
#include "g_look.h"
#include "g_public.h"
#include "sys/sys_interp.h"

namespace {
/** Record offsets, sizes and limits of cam/cam.c. */
constexpr uint32_t kMinPlayerAddressBytes = 0x00100000u;
} // namespace

/** Returns the camera mode. */
void CamUnit::camGetMode() {
    result(*memory<uint32_t>(globals.camera));
}

/** The camera record of the current player. Zero when there is no player yet or the pointer is not
 *  inside RAM. */
uint32_t camera_player(const GuestCall &call) {
    if (!call.ram || !call.globals.currentplayer) {
        return 0;
    }
    const uint32_t player = call.word(call.globals.currentplayer);
    const uint32_t offset = player & kPhysicalAddressMask;
    const bool misplaced = player < kMinPlayerAddressBytes || (player & kWordAlignMask);
    const bool scratch = (player >> kRegionShiftBits) == kScratchRegion;
    if (misplaced || scratch || offset > PS2_RAM_SIZE - kPlayerSize) {
        return 0;
    }
    return player;
}

/** Called after every guest matrix multiply. camTick ends by writing the combined matrix of the
 *  current player, after it has set tanX, so that multiply is where the horizontal tangent gets
 *  widened with the projection. */
void game_view_after_multiply(uint8_t *ram, uint32_t destination) {
    const GuestSymbols *at = game_symbols();
    if (!at) {
        return;
    }
    const GuestCall call{ram, nullptr, nullptr, *at};
    const uint32_t player = camera_player(call);
    if (!player || call.word(player + kPlayerCombined) != destination) {
        return;
    }
    for (auto &slot : g_view_slots) {
        if (slot.player != player && slot.player) {
            continue;
        }
        slot.player = player;
        float *tan_x = call.memory<float>(player + kPlayerTanX);
        *tan_x = dfs_viewTanX(*tan_x, slot.last);
        // One snapshot per guest tick, since camTick ends here. A new camera player is a cut.
        static uint32_t last_player = 0;
        dfs::sys::live_camera().tick(player != last_player, look_leads(call, player));
        last_player = player;
        return;
    }
}

/** Where the selected edition keeps the pointer to its current player. */
uint32_t game_view_player_pointer() {
    const GuestSymbols *at = game_symbols();
    return at ? at->currentplayer : 0;
}

/** Sets the camera mode. A change is a cut to a scene, a death camera or back. */
void CamUnit::camSetMode() {
    uint32_t &mode = slot(globals.camera);
    const bool changed = mode != arg(0);
    mode = arg(0);
    if (changed) {
        look_cut();
    }
}
