// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ps2_runtime.h"

namespace vu0_lib {
void sceVu0ApplyMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0MulMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0OuterProduct(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0InnerProduct(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0Normalize(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0TransposeMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0InversMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0DivVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0DivVectorXYZ(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0InterVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0InterVectorXYZ(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0AddVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0SubVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0MulVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0ScaleVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0ScaleVectorXYZ(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0TransMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0CopyVector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0CopyVectorXYZ(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0CopyMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0UnitMatrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0FTOI4Vector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0FTOI0Vector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0ITOF4Vector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void sceVu0ITOF0Vector(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);

void libc_memcpy(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libc_memmove(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libc_memset(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libc_strcmp(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libc_strncmp(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libc_strcpy(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libc_strncpy(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libc_strlen(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libc_strchr(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);

void libm_sinf(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libm_cosf(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libm_tanf(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libm_sqrtf(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libm_acosf(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libm_asinf(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libm_atan2f(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libm_atanf(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libm_floorf(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libm_fabsf(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libm_powf(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);

void libgcc_dpadd(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libgcc_dpsub(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libgcc_dpmul(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libgcc_dpdiv(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libgcc_dpcmp(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libgcc_litodp(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libgcc_dptoli(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libgcc_dptoul(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libgcc_dptofp(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libgcc_fptodp(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libgcc_negdf2(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libgcc_floatdidf(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libgcc_fixdfdi(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
void libgcc_fixunsdfdi(uint8_t *ram, R5900Context *ctx, PS2Runtime *rt);
} // namespace vu0_lib
