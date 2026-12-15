// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
float move_floor_height(const float *a, const float *b, const float *c, float x, float z);
float move_wall_distance_sq(const float *pos, const float *wall, float *normal, float limit,
                            float backface);
#ifdef __cplusplus
}
#endif
