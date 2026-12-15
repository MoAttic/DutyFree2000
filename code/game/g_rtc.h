// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
int dfs_bcd2int(int n);
int dfs_int2bcd(int n);
unsigned int dfs_clock2u32(const unsigned char *c);
void dfs_u322clock(unsigned char *c, unsigned int t);
#ifdef __cplusplus
}
#endif
