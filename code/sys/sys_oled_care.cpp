// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_oled_care.h"
#include "sys_time.h"
#include <algorithm>
#include <bit>
#include <memory>

extern "C" {
#include <motech_oled_care.h>
}

namespace dfs::sys {
namespace {
/** The smallest room for overlay runs and quads, which a growing overlay doubles. */
constexpr size_t kMinRuns = 64, kMinQuads = 4096;
/** The vertices the filter holds for each quad of its room. */
constexpr size_t kVerticesPerQuad = 4;

/** Frees a filter. */
struct FilterDelete {
    /** Destroys the filter, which leaves its device. */
    void operator()(MoTechOledHealthFilter *filter) const {
        motech_oled_care_destroy(filter);
    }
};

/** The filter of the device thread with the device and the room it was made for. */
struct Care {
    std::unique_ptr<MoTechOledHealthFilter, FilterDelete> filter;
    void *device = nullptr;
    size_t runs = 0, quads = 0;
};
} // namespace

int show_with_care(const MoTechGpuApi &device, const MoTechGpuShow &show, uint32_t mode) {
    if (mode == MOTECH_OLED_CARE_OFF) {
        return device.show(device.self, &show);
    }
    size_t quads = 0, vertices = 0;
    for (size_t i = 0; i < show.overlay_count; ++i) {
        quads += show.overlay[i].quad_count;
        vertices += show.overlay[i].vertex_count;
    }
    quads = std::max(quads, (vertices + kVerticesPerQuad - 1) / kVerticesPerQuad);
    thread_local Care care;
    const bool other = !care.filter || care.device != device.self;
    const bool outgrown = show.overlay_count > care.runs || quads > care.quads;
    if (other || outgrown) {
        const size_t run_room = std::bit_ceil(std::max(show.overlay_count, kMinRuns));
        const size_t quad_room = std::bit_ceil(std::max(quads, kMinQuads));
        MoTechOledHealthFilter *made = nullptr;
        if (const int status = motech_oled_care_create(&device, static_cast<uint32_t>(run_room),
                                                       static_cast<uint32_t>(quad_room), &made);
            status != MOTECH_OK) {
            return status;
        }
        care = {std::unique_ptr<MoTechOledHealthFilter, FilterDelete>(made), device.self, run_room,
                quad_room};
    }
    MoTechOledCareConfig config{};
    int status = motech_oled_care_preset(mode, &config);
    if (status == MOTECH_OK) {
        status = motech_oled_care_set_config(care.filter.get(), &config);
    }
    if (status == MOTECH_OK) {
        status = motech_oled_care_set_time(care.filter.get(), monotonic_ns());
    }
    if (status != MOTECH_OK) {
        return status;
    }
    const MoTechGpuApi *filtered = motech_oled_care_api(care.filter.get());
    if (filtered == nullptr) {
        return MOTECH_ERR_INVALID;
    }
    return filtered->show(filtered->self, &show);
}
} // namespace dfs::sys
