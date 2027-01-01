// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_display_filters.h"
#include "sys_motech.h"
#include "sys_time.h"
#include <algorithm>
#include <bit>
#include <memory>
#include <optional>
#include <utility>

extern "C" {
#include <motech_crt.h>
#include <motech_oled_care.h>
}

namespace dfs::sys {
namespace {
/** The overlay runs and quads that the CRT filter adds to a show. */
constexpr size_t kLineRuns = 1, kLineQuads = 1;
/** The smallest room for overlay runs and quads, which a growing overlay doubles. */
constexpr size_t kMinRuns = 64, kMinQuads = 4096;
/** The most overlay runs and quads of the game that OLED care holds beside the lines. */
constexpr size_t kMaxRuns = MOTECH_OLED_CARE_MAX_RUNS - kLineRuns;
constexpr size_t kMaxQuads = MOTECH_OLED_CARE_MAX_QUADS - kLineQuads;
/** The vertices OLED care holds for each quad of its room. */
constexpr size_t kVerticesPerQuad = 4;

/** Frees a filter, which leaves the device under it. */
struct FilterDelete {
    /** Destroys the OLED care filter. */
    void operator()(MoTechOledHealthFilter *filter) const {
        motech_oled_care_destroy(filter);
    }
    /** Destroys the CRT filter. */
    void operator()(MoTechCrtFilter *filter) const {
        motech_crt_destroy(filter);
    }
};

/** What the overlay of one show needs. */
struct Room {
    size_t runs = 0, quads = 0;
};

/** The filters of the device thread with the device and the room they were made for. A show goes
 *  through CRT, then OLED care, then the device. The members are freed from the last to the first,
 *  so CRT goes before the filter it drives. */
struct Chain {
    MoTechGpuApi device{};
    Room room;
    std::unique_ptr<MoTechOledHealthFilter, FilterDelete> care;
    std::unique_ptr<MoTechCrtFilter, FilterDelete> crt;

    /** Tells whether the chain drives this device and holds an overlay of this size. */
    bool fits(const MoTechGpuApi &api, const Room &need) const {
        const bool same = device.self == api.self && device.show == api.show;
        return same && need.runs <= room.runs && need.quads <= room.quads;
    }
};

/** Counts the overlay of a show. */
Room room_for(const MoTechGpuShow &show) {
    size_t quads = 0, vertices = 0;
    for (size_t i = 0; i < show.overlay_count; ++i) {
        quads += show.overlay[i].quad_count;
        vertices += show.overlay[i].vertex_count;
    }
    return {show.overlay_count,
            std::max(quads, (vertices + kVerticesPerQuad - 1) / kVerticesPerQuad)};
}

/** Makes both filters around a device, with room to grow, in place of the old ones. */
int make_chain(const MoTechGpuApi &device, const Room &need, std::optional<Chain> &chain) {
    chain.reset();
    Chain made;
    made.device = device;
    made.room = {std::min(std::bit_ceil(std::max(need.runs, kMinRuns)), kMaxRuns),
                 std::min(std::bit_ceil(std::max(need.quads, kMinQuads)), kMaxQuads)};
    MoTechOledHealthFilter *care = nullptr;
    int status =
        motech_oled_care_create(&device, static_cast<uint32_t>(made.room.runs + kLineRuns),
                                static_cast<uint32_t>(made.room.quads + kLineQuads), &care);
    if (status != MOTECH_OK) {
        return status;
    }
    made.care.reset(care);
    MoTechCrtFilter *crt = nullptr;
    status =
        motech_crt_create(motech_oled_care_api(care), static_cast<uint32_t>(made.room.runs), &crt);
    if (status != MOTECH_OK) {
        return status;
    }
    made.crt.reset(crt);
    chain.emplace(std::move(made));
    return MOTECH_OK;
}

/** Gives each filter its own mode and OLED care the time. */
int set_modes(const Chain &chain, const Presentation &placement) {
    MoTechCrtConfig lines{};
    int status = motech_crt_preset(placement.crt, &lines);
    if (status == MOTECH_OK) {
        status = motech_crt_set_config(chain.crt.get(), &lines);
    }
    MoTechOledCareConfig care{};
    if (status == MOTECH_OK) {
        status = motech_oled_care_preset(placement.oled_care, &care);
    }
    if (status == MOTECH_OK) {
        status = motech_oled_care_set_config(chain.care.get(), &care);
    }
    if (status == MOTECH_OK) {
        status = motech_oled_care_set_time(chain.care.get(), monotonic_ns());
    }
    return status;
}
} // namespace

int show_filtered(const MoTechGpuApi &device, const MoTechGpuShow &show,
                  const Presentation &placement) {
    if (placement.crt == MOTECH_CRT_OFF && placement.oled_care == MOTECH_OLED_CARE_OFF) {
        return device.show(device.self, &show);
    }
    thread_local std::optional<Chain> chain;
    int status = MOTECH_OK;
    if (const Room need = room_for(show); !chain || !chain->fits(device, need)) {
        status = make_chain(device, need, chain);
    }
    if (status == MOTECH_OK && chain) {
        status = set_modes(*chain, placement);
    }
    if (status != MOTECH_OK || !chain) {
        return status;
    }
    const MoTechGpuApi *filtered = motech_crt_api(chain->crt.get());
    if (filtered == nullptr) {
        return MOTECH_ERR_INVALID;
    }
    return filtered->show(filtered->self, &show);
}
} // namespace dfs::sys
