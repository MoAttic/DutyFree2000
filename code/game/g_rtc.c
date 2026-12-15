// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_rtc.h"

// The game uses twelve months of 31 days and skips the status and pad bytes.
int dfs_bcd2int(int n) {
    return (int)((unsigned)(n >> 4) * 10u + (n & 15));
}
int dfs_int2bcd(int n) {
    return (int)((unsigned)(n / 10) * 16u + n % 10);
}
unsigned int dfs_clock2u32(const unsigned char *c) {
    unsigned int t = dfs_bcd2int(c[7]);
    t = t * 12 + dfs_bcd2int(c[6]);
    t = t * 31 + dfs_bcd2int(c[5]);
    t = t * 24 + dfs_bcd2int(c[3]);
    t = t * 60 + dfs_bcd2int(c[2]);
    return t * 60 + dfs_bcd2int(c[1]);
}
void dfs_u322clock(unsigned char *c, unsigned int t) {
    c[1] = dfs_int2bcd(t % 60);
    t /= 60;
    c[2] = dfs_int2bcd(t % 60);
    t /= 60;
    c[3] = dfs_int2bcd(t % 24);
    t /= 24;
    c[5] = dfs_int2bcd(t % 31);
    t /= 31;
    c[6] = dfs_int2bcd(t % 12);
    c[7] = dfs_int2bcd(t / 12);
}
