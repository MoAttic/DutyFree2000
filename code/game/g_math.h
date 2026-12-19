// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    void *context;
    float (*call)(void *, uint32_t, float);
    uint32_t sine, cosine, arcsine, arccosine;
} GuestTrig;

void dfs_matrixAxis(GuestTrig trig, float m[4][4], unsigned axis, float angle);
void dfs_matrixRotZXY(GuestTrig trig, float m[4][4], float rx, float ry, float rz);
// The host view. aspect_scale is how much wider than 4 by 3 the picture is shown (one is the
// original) and fov_degrees is the vertical field of view, zero for the one the game asks for. Call
// from the guest thread.
#define DFS_VIEW_MAX_SCALE 4.0f
#define DFS_VIEW_MIN_FOV 10
#define DFS_VIEW_MAX_FOV 150
void dfs_viewSet(float aspect_scale, int fov_degrees);
float dfs_viewAspectScale(void);
// The field of view in degrees to use for what the game asked for. With no override it is
// guest_degrees. With one set it is guest_degrees times the override over 60, clamped to the safe
// bounds, so a zoomed view keeps its ratio. A guest value of zero or less gives the override
// itself.
float dfs_viewFov(float guest_degrees);
// The set field of view in degrees, zero when the game's own is used.
int dfs_viewFovOverride(void);
// Widens a horizontal tangent the guest just wrote. last holds the value returned and the scale it
// used, zeroed at first, so a value already widened at the current scale is never widened twice.
float dfs_viewTanX(float tan_x, float last[2]);
// Hor plus: a wider aspect_scale only narrows the horizontal axis of the projection, the vertical
// field stays.
void dfs_matrixPerspective(GuestTrig trig, float m[4][4], float aspect, float fovy, float near,
                           float far);
void dfs_matrixroll(GuestTrig trig, float m[4][4], const float *axis, float angle);
void dfs_matrix2Euler(GuestTrig trig, float m[4][4], float euler[3]);
void dfs_rot2fquat(GuestTrig trig, const float *rot, float *q);
void dfs_quaternionSlerp(GuestTrig trig, const float *q1, const float *q2, float *out, float t);
void dfs_quaternionSlerp2(GuestTrig trig, const float *q1, const float *q2, float *out, float t,
                          float *frame);
void dfs_matrixLook(float m[4][4], float px, float py, float pz, float dx, float dy, float dz,
                    float ux, float uy, float uz);
void dfs_matrixLookAt(float m[4][4], float eye[3], float target[3], float up[3]);
void dfs_axisQuaternion(float *q, unsigned axis, float cosine, float sine);
void dfs_v3Normalize(float *dst, const float *src);
void dfs_v3NormalizeFaster(float *dst, const float *src);
void dfs_bubbleSort(const int32_t *items, uint32_t *out, int n, uint32_t base);
#ifdef __cplusplus
}
#endif
