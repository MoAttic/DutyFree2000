// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

int geom_boxBox(const float *lo, const float *hi, const float *otherLo, const float *otherHi);
int geom_lineSphere(const float *origin, const float *dir, const float *center, float radiusSquared,
                    float *hit, float *normal);
int geom_lineBox(const float *origin, const float *dir, const float *lo, const float *hi,
                 float *hit, float *normal);
float geom_pointLine(const float *point, const float *start, const float *dir, float *closest);
float geom_pointSegment(const float *point, const float *start, const float *end, float *closest);
float geom_segmentPlane(const float *start, const float *end, const float *plane,
                        const float *normal, float *segmentHit, float *planeHit);

#ifdef __cplusplus
}
#endif
