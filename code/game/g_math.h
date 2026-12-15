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
void dfs_matrixPerspective(GuestTrig trig, float m[4][4], float aspect, float fovy, float near, float far);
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
