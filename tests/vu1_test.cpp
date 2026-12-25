// SPDX-License-Identifier: GPL-3.0-or-later
// Unit tests of the VU1 interpreter, one group for each class of instruction. Each test writes a
// small program into micro memory with the encoders below, runs it and compares registers or
// memory. No game byte is used.
#include "dfs_check.h"
#include "vu/vu1.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static std::vector<std::vector<uint8_t>> g_kicks;
void vu1_xgkick(const uint8_t *data, uint32_t qa) {
    uint32_t a = qa & 0x3FF, n = 1;
    uint64_t lo;
    std::memcpy(&lo, data + a * 16, 8);
    uint32_t nloop = lo & 0x7FFF, flg = (lo >> 58) & 3, nreg = lo >> 60;
    if (!nreg)
        nreg = 16;
    n += flg == 0 ? nloop * nreg : flg == 1 ? (nloop * nreg + 1) / 2 : nloop;
    g_kicks.emplace_back(data + a * 16, data + (a + n) * 16);
}
uint32_t vif1_top() {
    return 0x40;
}
uint32_t vif1_itop() {
    return 0x20;
}

static uint32_t fb(float f) {
    uint32_t b;
    std::memcpy(&b, &f, 4);
    return b;
}
static float bf(uint32_t b) {
    float f;
    std::memcpy(&f, &b, 4);
    return f;
}

// ---- encoders ----
static const uint32_t X = 8, Y = 4, Z = 2, W = 1, XYZW = 15;
static uint32_t U(uint32_t op11, uint32_t dest, uint32_t ft, uint32_t fs, uint32_t fd) {
    // op11: the low 6 bits go to bits 0-5, the next 5 to bits 6-10, fd overrides bits 6-10 only for
    // the plain forms
    uint32_t low = op11 & 0x3F, form = (op11 >> 6) & 0x1F;
    bool special = low >= 0x3C;
    return (dest << 21) | (ft << 16) | (fs << 11) | ((special ? form : fd) << 6) | low;
}
static uint32_t Lw(uint32_t op7, uint32_t dest, uint32_t ft, uint32_t fs, uint32_t imm) {
    return (op7 << 25) | (dest << 21) | (ft << 16) | (fs << 11) | (imm & 0x7FF);
}
static uint32_t Ls(uint32_t op11, uint32_t dest, uint32_t ft, uint32_t fs) {
    return (0x40u << 25) | (dest << 21) | (ft << 16) | (fs << 11) | op11;
}
static const uint32_t NOPU = 0x000002FF, NOPL = 0x8000033C; // upper NOP, lower NOP (MOVE vf0, vf0)

struct Prog {
    std::vector<uint64_t> w;
    void add(uint32_t up, uint32_t lo) {
        w.push_back((uint64_t)up << 32 | lo);
    }
    void end() {
        add(0x40000000u | NOPU, NOPL);
        add(NOPU, NOPL);
    } // the E bit, then its delay slot
    void load(VU1 *v) {
        std::memcpy(v->micro, w.data(), w.size() * 8);
    }
};
static VU1 *fresh() {
    static VU1 v;
    vu1_reset(&v);
    return &v;
}
static void setv(VU1 *v, int r, float x, float y, float z, float w) {
    v->vf[r][0] = fb(x);
    v->vf[r][1] = fb(y);
    v->vf[r][2] = fb(z);
    v->vf[r][3] = fb(w);
}
static float vf(VU1 *v, int r, int l) {
    return bf(v->vf[r][l]);
}
static void run(VU1 *v, Prog &p, uint32_t pc = 0) {
    p.load(v);
    vu1_execute(v, pc, 100000);
}

// the upper opcodes, as their 11 bit numbers
enum {
    ADDx = 0x00,
    SUBx = 0x04,
    MADDx = 0x08,
    MSUBx = 0x0C,
    MAXx = 0x10,
    MINIx = 0x14,
    MULx = 0x18,
    MULq = 0x1C,
    MAXi = 0x1D,
    MULi = 0x1E,
    MINIi = 0x1F,
    ADDq = 0x20,
    MADDq = 0x21,
    ADDi = 0x22,
    MADDi = 0x23,
    SUBq = 0x24,
    MSUBq = 0x25,
    SUBi = 0x26,
    MSUBi = 0x27,
    ADD = 0x28,
    MADD = 0x29,
    MUL = 0x2A,
    MAX = 0x2B,
    SUB = 0x2C,
    MSUB = 0x2D,
    OPMSUB = 0x2E,
    MINI = 0x2F,
    ADDAx = 0x03C,
    SUBAx = 0x07C,
    MADDAx = 0x0BC,
    MSUBAx = 0x0FC,
    MULAx = 0x1BC,
    ITOF0 = 0x13C,
    FTOI0 = 0x17C,
    ITOF4 = 0x13D,
    FTOI4 = 0x17D,
    ITOF12 = 0x13E,
    FTOI12 = 0x17E,
    ITOF15 = 0x13F,
    FTOI15 = 0x17F,
    MULAq = 0x1FC,
    ABS = 0x1FD,
    MULAi = 0x1FE,
    CLIP = 0x1FF,
    ADDA = 0x2BC,
    SUBA = 0x2FC,
    MADDA = 0x2BD,
    MSUBA = 0x2FD,
    MULA = 0x2BE,
    OPMULA = 0x2FE,
    ADDAq = 0x23C,
    ADDAi = 0x23E
};
enum {
    MOVE = 0x33C,
    MR32 = 0x33D,
    LQI = 0x37C,
    SQI = 0x37D,
    LQD = 0x37E,
    SQD = 0x37F,
    DIV = 0x3BC,
    SQRT = 0x3BD,
    RSQRT = 0x3BE,
    MTIR = 0x3FC,
    MFIR = 0x3FD,
    ILWR = 0x3FE,
    ISWR = 0x3FF,
    RGET = 0x43D,
    XTOP = 0x6BC,
    XITOP = 0x6BD,
    XGKICK = 0x6FC,
    ESUM = 0x77E,
    ESQRT = 0x7BC,
    ERCPR = 0x7BE,
    MFP = 0x67C
};

static void test_fmac() {
    VU1 *v = fresh();
    Prog p;
    setv(v, 1, 1, 2, 3, 4);
    setv(v, 2, 10, 20, 30, 40);
    p.add(U(ADD, XYZW, 2, 1, 3), NOPL);       // vf3 = vf1 + vf2
    p.add(U(SUB, XYZW, 2, 1, 4), NOPL);       // vf4 = vf1 - vf2
    p.add(U(MUL, XYZW, 2, 1, 5), NOPL);       // vf5 = vf1 * vf2
    p.add(U(ADDx + 1, XYZW, 2, 1, 6), NOPL);  // vf6 = vf1 + vf2.y
    p.add(U(MULx + 3, Y | Z, 2, 1, 7), NOPL); // vf7.yz = vf1 * vf2.w
    p.add(U(ADDx, X | Z, 2, 1, 2), NOPL);     // both lanes use the original vf2.x
    p.end();
    run(v, p);
    CHECK(vf(v, 3, 0) == 11 && vf(v, 3, 3) == 44);
    CHECK(vf(v, 2, 0) == 11 && vf(v, 2, 1) == 20 && vf(v, 2, 2) == 13 && vf(v, 2, 3) == 40);
    CHECK(vf(v, 4, 1) == -18 && vf(v, 4, 2) == -27);
    CHECK(vf(v, 5, 2) == 90);
    CHECK(vf(v, 6, 0) == 21 && vf(v, 6, 3) == 24);
    CHECK(vf(v, 7, 0) == 0 && vf(v, 7, 1) == 80 && vf(v, 7, 2) == 120 && vf(v, 7, 3) == 0);
    CHECK(v->vi[0] == 0);
    // writes to vf0 are dropped
    v = fresh();
    Prog q;
    setv(v, 1, 1, 1, 1, 1);
    q.add(U(ADD, XYZW, 1, 1, 0), NOPL);
    q.end();
    run(v, q);
    CHECK(vf(v, 0, 3) == 1 && vf(v, 0, 0) == 0);
}
static void test_q_i() {
    VU1 *v = fresh();
    Prog p;
    setv(v, 1, 1, 2, 3, 4);
    v->q = 2.0f;
    v->i_reg = 0.5f;
    p.add(U(MULq, XYZW, 0, 1, 2), NOPL);
    p.add(U(ADDi, XYZW, 0, 1, 3), NOPL);
    p.add(U(SUBq, XYZW, 0, 1, 4), NOPL);
    p.end();
    run(v, p);
    CHECK(vf(v, 2, 3) == 8 && vf(v, 3, 1) == 2.5f && vf(v, 4, 0) == -1);
    // the I bit loads the lower half as a float
    v = fresh();
    Prog r;
    setv(v, 1, 2, 2, 2, 2);
    r.add(0x80000000u | U(MULi, XYZW, 0, 1, 5), fb(3.0f));
    r.end();
    run(v, r);
    CHECK(vf(v, 5, 0) == 6 && vf(v, 5, 3) == 6 && v->i_reg == 3.0f);
}
static void test_acc() {
    VU1 *v = fresh();
    Prog p;
    setv(v, 1, 1, 2, 3, 4);
    setv(v, 2, 2, 2, 2, 2);
    p.add(U(MULA, XYZW, 2, 1, 0), NOPL);      // ACC = vf1 * vf2
    p.add(U(MADD, XYZW, 2, 1, 3), NOPL);      // vf3 = ACC + vf1 * vf2
    p.add(U(MSUB, XYZW, 2, 1, 4), NOPL);      // vf4 = ACC - vf1 * vf2
    p.add(U(ADDA, XYZW, 2, 1, 0), NOPL);      // ACC = vf1 + vf2
    p.add(U(MADDx + 0, XYZW, 2, 1, 5), NOPL); // vf5 = ACC + vf1 * vf2.x
    p.end();
    run(v, p);
    CHECK(vf(v, 3, 0) == 4 && vf(v, 3, 3) == 16);
    CHECK(vf(v, 4, 0) == 0 && vf(v, 4, 3) == 0);
    CHECK(vf(v, 5, 0) == 3 + 2 && vf(v, 5, 1) == 4 + 4 && vf(v, 5, 3) == 6 + 8);
}
static void test_minmax_conv() {
    VU1 *v = fresh();
    Prog p;
    setv(v, 1, 1, -5, 3, 100);
    setv(v, 2, 2, 2, 2, 2);
    p.add(U(MAX, XYZW, 2, 1, 3), NOPL);
    p.add(U(MINI, XYZW, 2, 1, 4), NOPL);
    p.add(U(ABS, XYZW, 5, 1, 0), NOPL);   // vf5 = |vf1| (ft is the destination)
    p.add(U(FTOI4, XYZW, 6, 2, 0), NOPL); // vf6 = int(vf2 * 16)
    p.add(U(ITOF0, XYZW, 7, 6, 0), NOPL); // vf7 = float(vf6)
    p.add(U(ITOF4, XYZW, 8, 6, 0), NOPL); // vf8 = float(vf6) / 16
    p.end();
    run(v, p);
    CHECK(vf(v, 3, 1) == 2 && vf(v, 3, 3) == 100);
    CHECK(vf(v, 4, 1) == -5 && vf(v, 4, 3) == 2);
    CHECK(vf(v, 5, 1) == 5);
    CHECK((int32_t)v->vf[6][0] == 32);
    CHECK(vf(v, 7, 0) == 32 && vf(v, 8, 0) == 2);
    // the largest value stays finite
    v = fresh();
    Prog q;
    setv(v, 1, 3e38f, 0, 0, 0);
    setv(v, 2, 3e38f, 0, 0, 0);
    q.add(U(ADD, XYZW, 2, 1, 3), NOPL);
    q.end();
    run(v, q);
    CHECK(v->vf[3][0] == 0x7F7FFFFFu);
    CHECK(v->mac & (1u << 15)); // overflow of x
    CHECK(v->status & 8);
}
static void test_cross_clip() {
    VU1 *v = fresh();
    Prog p;
    setv(v, 1, 1, 0, 0, 0);
    setv(v, 2, 0, 1, 0, 0);
    p.add(U(OPMULA, XYZW, 2, 1, 0), NOPL);
    p.add(U(OPMSUB, XYZW, 1, 2, 3), NOPL); // vf3.xyz = ACC - vf2.yzx * vf1.zxy
    p.end();
    run(v, p);
    CHECK(vf(v, 3, 2) == 1); // x cross y = z
    v = fresh();
    Prog q;
    setv(v, 1, 2, -2, 0.5f, 0);
    setv(v, 2, 0, 0, 0, 1);
    q.add(U(CLIP, XYZW, 2, 1, 0), NOPL);
    q.end();
    run(v, q);
    CHECK((v->clip & 1) && (v->clip & 8) && !(v->clip & 2) && !(v->clip & 4) && !(v->clip & 16) &&
          !(v->clip & 32));
}
static void test_int_branch() {
    VU1 *v = fresh();
    Prog p;
    // vi1 = 3; vi2 = 0; loop: vi2 += 2; vi1 -= 1; ibne vi1, vi0, loop; delay slot: vi3 += 1
    p.add(NOPU, Lw(0x08, 0, 1, 0, 3));            // 0 IADDIU vi1, vi0, 3
    p.add(NOPU, Lw(0x08, 0, 2, 0, 0));            // 1 IADDIU vi2, vi0, 0
    p.add(NOPU, Lw(0x08, 0, 3, 0, 0));            // 2
    p.add(NOPU, Lw(0x08, 0, 2, 2, 2));            // 3 loop: vi2 += 2
    p.add(NOPU, Lw(0x09, 0, 1, 1, 1));            // 4 ISUBIU vi1, vi1, 1
    p.add(NOPU, Lw(0x29, 0, 1, 0, (uint32_t)-3)); // 5 IBNE vi1, vi0 -> pc 5+1-3 = 3
    p.add(NOPU, Lw(0x08, 0, 3, 3, 1));            // 6 delay slot: vi3 += 1
    p.end();
    run(v, p);
    CHECK(v->vi[2] == 6);
    CHECK(v->vi[3] == 3);
    CHECK(v->vi[1] == 0);
    // IADD, ISUB, IAND, IOR, IADDI
    v = fresh();
    Prog q;
    q.add(NOPU, Lw(0x08, 0, 1, 0, 12));
    q.add(NOPU, Lw(0x08, 0, 2, 0, 10));
    q.add(NOPU, (0x40u << 25) | (2u << 16) | (1u << 11) | (3u << 6) | 0x30); // IADD vi3 = vi1 + vi2
    q.add(NOPU, (0x40u << 25) | (2u << 16) | (1u << 11) | (4u << 6) | 0x31); // ISUB vi4
    q.add(NOPU, (0x40u << 25) | (2u << 16) | (1u << 11) | (5u << 6) | 0x34); // IAND vi5
    q.add(NOPU, (0x40u << 25) | (2u << 16) | (1u << 11) | (6u << 6) | 0x35); // IOR vi6
    q.add(NOPU, (0x40u << 25) | (7u << 16) | (1u << 11) | (((uint32_t)-3 & 31) << 6) |
                    0x32); // IADDI vi7 = vi1 - 3
    q.end();
    run(v, q);
    CHECK(v->vi[3] == 22 && v->vi[4] == 2 && v->vi[5] == (12 & 10) && v->vi[6] == (12 | 10) &&
          v->vi[7] == 9);
    // BAL and JR: call a routine, return, set a mark
    v = fresh();
    Prog r;
    r.add(NOPU, Lw(0x21, 0, 15, 0, 3)); // 0 BAL vi15, +3 -> pc 4
    r.add(NOPU, NOPL);                  // 1 delay slot
    r.add(NOPU, Lw(0x08, 0, 1, 0, 7));  // 2 after return: vi1 = 7
    r.end();                            // 3, 4 ... overwritten below
    r.w.resize(4);
    r.add(NOPU, Lw(0x08, 0, 2, 0, 5));  // 4 routine: vi2 = 5
    r.add(NOPU, Lw(0x24, 0, 0, 15, 0)); // 5 JR vi15
    r.add(NOPU, NOPL);                  // 6 delay slot
    r.w[3] =
        (uint64_t)(0x40000000u | NOPU) << 32 | NOPL; // 3: E bit, runs the delay slot at 4 then ends
    run(v, r);
    CHECK(v->vi[15] == 2);
}
static void test_memory() {
    VU1 *v = fresh();
    Prog p;
    setv(v, 1, 1, 2, 3, 4);
    p.add(NOPU, Lw(0x08, 0, 1, 0, 8)); // vi1 = 8
    p.add(NOPU,
          Lw(0x01, XYZW, 1, 1, 2)); // SQ vf1 -> mem[vi1 + 2] (fs = bits 11-15 = vi1 is the vf here)
    p.end();
    run(v, p);
    // SQ stores vf[fs] at it + imm: fs is bits 11-15 and it is bits 16-20; here fs = 1, it = 1 (vi1
    // = 8)
    uint32_t *m = (uint32_t *)(v->data + 10 * 16);
    CHECK(bf(m[0]) == 1 && bf(m[3]) == 4);
    // LQ back into another register
    v = fresh();
    Prog q;
    q.add(NOPU, Lw(0x08, 0, 1, 0, 8));
    q.add(NOPU, Lw(0x00, XYZW, 5, 1, 2)); // LQ vf5, 2(vi1)
    q.end();
    uint32_t *dm = (uint32_t *)(v->data + 10 * 16);
    dm[0] = fb(7);
    dm[1] = fb(8);
    dm[2] = fb(9);
    dm[3] = fb(10);
    run(v, q);
    CHECK(vf(v, 5, 0) == 7 && vf(v, 5, 3) == 10);
    // LQI and SQI step the pointer, ILW and ISW move one lane, a masked LQ keeps the other lanes
    v = fresh();
    Prog r;
    dm = (uint32_t *)(v->data + 4 * 16);
    for (int i = 0; i < 8; ++i)
        dm[i] = fb(100.0f + i);
    setv(v, 6, 1, 1, 1, 1);
    r.add(NOPU, Lw(0x08, 0, 1, 0, 4));
    r.add(NOPU, Ls(LQI, XYZW, 5, 1));      // vf5 = mem[4]; vi1 = 5
    r.add(NOPU, Ls(LQI, X | W, 6, 1));     // vf6.xw = mem[5]; vi1 = 6
    r.add(NOPU, Lw(0x04, W, 2, 0, 4 + 0)); // ILW.w vi2 = mem[4].w
    r.end();
    run(v, r);
    CHECK(vf(v, 5, 2) == 102 && v->vi[1] == 6);
    CHECK(vf(v, 6, 0) == 104 && vf(v, 6, 1) == 1 && vf(v, 6, 3) == 107);
    CHECK(v->vi[2] == (uint16_t)fb(103.0f));
}
static void test_flags() {
    VU1 *v = fresh();
    Prog p;
    setv(v, 1, -1, 0, 1, 1);
    setv(v, 2, 0, 0, 0, 0);
    p.add(U(ADD, XYZW, 2, 1, 3), NOPL);   // vf3 = vf1: x negative, y zero
    p.add(NOPU, Lw(0x1A, 0, 4, 0, 0));    // FMAND vi4 = mac & vi0 (= 0)
    p.add(NOPU, Lw(0x08, 0, 5, 0, 0x80)); // vi5 = 0x80
    p.add(NOPU, Lw(0x1A, 0, 6, 5, 0));    // FMAND vi6 = mac & vi5: the sign bit of x
    p.end();
    run(v, p);
    CHECK(v->vi[6] == 0x80);
    CHECK(v->mac & 0x04); // the zero flag of y
    CHECK((v->status & 1) && (v->status & 2));
    // FSSET and FSAND
    v = fresh();
    Prog q;
    q.add(NOPU, (0x15u << 25) | 0x240);              // FSSET 0x240
    q.add(NOPU, (0x16u << 25) | (3u << 16) | 0x200); // FSAND vi3, 0x200
    q.end();
    run(v, q);
    CHECK(v->vi[3] == 0x200);
}
static void test_efu_div() {
    VU1 *v = fresh();
    Prog p;
    setv(v, 1, 9, 4, 0, 0);
    setv(v, 2, 3, 2, 0, 0);
    p.add(NOPU, Ls(DIV | (0u << 0), 0, 2, 1)); // DIV Q, vf1.x, vf2.x (fsf = 0, ftf = 0)
    p.end();
    run(v, p);
    CHECK(v->q == 3.0f);
    // fsf y, ftf y: the fields are bits 21-22 and 23-24
    v = fresh();
    Prog q;
    setv(v, 1, 9, 4, 0, 0);
    setv(v, 2, 3, 2, 0, 0);
    q.add(NOPU,
          (0x40u << 25) | (1u << 21) | (1u << 23) | (2u << 16) | (1u << 11) | DIV); // fsf y, ftf y
    q.end();
    run(v, q);
    CHECK(v->q == 2.0f);
    // division by zero: the largest value and the D flag
    v = fresh();
    Prog r;
    setv(v, 1, 1, 0, 0, 0);
    setv(v, 2, 0, 0, 0, 0);
    r.add(NOPU, Ls(DIV, 0, 2, 1));
    r.end();
    run(v, r);
    CHECK(bf(fb(v->q)) > 3e38f);
    CHECK(v->status & 0x20);
    // SQRT and ESUM, MFP
    v = fresh();
    Prog s;
    setv(v, 1, 16, 1, 2, 3);
    s.add(NOPU, (0x40u << 25) | (0u << 23) | (1u << 16) | SQRT); // SQRT Q, vf1.x
    s.add(NOPU, Ls(ESUM, 0, 0, 1));
    s.add(NOPU, Ls(MFP, XYZW, 7, 0));
    s.end();
    run(v, s);
    CHECK(v->q == 4.0f);
    CHECK(vf(v, 7, 0) == 22 && vf(v, 7, 3) == 22);
}
static void test_end_and_kick() {
    VU1 *v = fresh();
    Prog p;
    // a GIF packet in data memory at qword 2: a tag with NLOOP 1, EOP, PACKED, NREG 1, REGS = A+D,
    // then one A+D quad
    uint64_t tag = 1ull | (1ull << 15) | (0ull << 58) | (1ull << 60), regs = 0xE;
    std::memcpy(v->data + 2 * 16, &tag, 8);
    std::memcpy(v->data + 2 * 16 + 8, &regs, 8);
    uint64_t val = 0x1234, adr = 0x47;
    std::memcpy(v->data + 3 * 16, &val, 8);
    std::memcpy(v->data + 3 * 16 + 8, &adr, 8);
    p.add(NOPU, Lw(0x08, 0, 1, 0, 2));
    p.add(NOPU, Ls(XGKICK, 0, 0, 1));
    p.add(NOPU, Lw(0x08, 0, 9, 0, 1));               // runs: the pair before the E pair
    p.add(0x40000000u | NOPU, Lw(0x08, 0, 8, 0, 4)); // E bit pair: runs
    p.add(NOPU, Lw(0x08, 0, 10, 0, 5));              // the delay slot: runs
    p.add(NOPU, Lw(0x08, 0, 11, 0, 6));              // after the end: must not run
    g_kicks.clear();
    run(v, p);
    CHECK(g_kicks.size() == 1 && g_kicks[0].size() == 32);
    CHECK(v->vi[9] == 1 && v->vi[8] == 4 && v->vi[10] == 5 && v->vi[11] == 0);
    CHECK(v->tpc == 5);
    // XTOP and XITOP come from the VIF
    v = fresh();
    Prog q;
    q.add(NOPU, Ls(XTOP, 0, 3, 0));
    q.add(NOPU, Ls(XITOP, 0, 4, 0));
    q.end();
    run(v, q);
    CHECK(v->vi[3] == 0 &&
          v->vi[4] == 0); // the interpreter takes top and itop from the fields the VIF sets
    v = fresh();
    v->top = 0x40;
    v->itop = 0x20;
    Prog r;
    r.add(NOPU, Ls(XTOP, 0, 3, 0));
    r.add(NOPU, Ls(XITOP, 0, 4, 0));
    r.end();
    run(v, r);
    CHECK(v->vi[3] == 0x40 && v->vi[4] == 0x20);
}
static void test_mtir_mfir_mr32() {
    VU1 *v = fresh();
    Prog p;
    setv(v, 1, 1, 2, 3, 4);
    uint32_t bits = 0x12340000u | 77;
    v->vf[2][2] = bits;
    p.add(NOPU, (0x40u << 25) | (2u << 21) | (3u << 16) | (2u << 11) | MTIR); // MTIR vi3, vf2.z
    p.add(NOPU, Ls(MFIR, X | Y, 4, 3));                                       // MFIR.xy vf4, vi3
    p.add(NOPU, Ls(MR32, XYZW, 5, 1));                                        // vf5 = (y, z, w, x)
    p.add(NOPU, Ls(MOVE, Z, 6, 1));                                           // vf6.z = vf1.z
    p.end();
    run(v, p);
    CHECK(v->vi[3] == 77);
    CHECK(v->vf[4][0] == 77 && v->vf[4][1] == 77 && v->vf[4][2] == 0);
    CHECK(vf(v, 5, 0) == 2 && vf(v, 5, 3) == 1);
    CHECK(vf(v, 6, 2) == 3 && vf(v, 6, 0) == 0);
}
static void test_pair_reads_old() {
    // the lower half reads the register as it stood before the upper half of the same pair
    VU1 *v = fresh();
    Prog p;
    setv(v, 1, 1, 1, 1, 1);
    setv(v, 2, 5, 5, 5, 5);
    p.add(U(ADD, XYZW, 2, 1, 1),
          Ls(MOVE, XYZW, 3, 1)); // vf1 = vf1 + vf2 in the upper, vf3 = vf1 in the lower
    p.end();
    run(v, p);
    CHECK(vf(v, 1, 0) == 6 && vf(v, 3, 0) == 1);
    // Rewrite each half at the same PC without resetting the machine.
    p.w[0] = (p.w[0] & 0xffffffff00000000ull) | Ls(DIV, 0, 1, 2);
    run(v, p);
    CHECK(v->q == 5.f / 6.f && vf(v, 1, 0) == 11);
    p.w[0] = (uint64_t(U(SUB, XYZW, 2, 1, 1)) << 32) | uint32_t(p.w[0]);
    run(v, p);
    CHECK(v->q == 5.f / 11.f && vf(v, 1, 0) == 6);
    // Denormal flushing, negative zero MAC flags, masked FTOI clamp, and SQ snap hazard.
    v = fresh();
    Prog s;
    v->vf[1][0] = 0x80000000u; // -0.0f
    v->vf[1][1] = 0x00000001u; // denormal -> +0.0f
    v->vf[1][2] = fb(1e38f);
    v->vf[1][3] = fb(-1e38f);
    setv(v, 2, 0.0f, 0.0f, 0.0f, 0.0f);
    v->vf[2][0] = 0x80000000u; // -0.0f + -0.0f == -0.0f
    s.add(U(ADD, X | Y, 2, 1, 3), NOPL);
    s.add(U(FTOI4, Z | W, 4, 1, 0), NOPL);
    s.add(U(ADD, XYZW, 1, 1, 1),
          Lw(0x01, XYZW, 0, 1, 5)); // upper updates vf1, SQ stores pre-upper vf1 to mem[5]
    s.end();
    run(v, s);
    CHECK(v->vf[3][0] == 0x80000000u && v->vf[3][1] == 0x00000000u);
    CHECK(v->vf[4][2] == 0x7FFFFFFFu && v->vf[4][3] == 0x80000000u);
    uint32_t *m5 = reinterpret_cast<uint32_t *>(v->data + 5 * 16);
    CHECK(m5[0] == 0x80000000u && m5[1] == 0x00000001u && bf(m5[2]) == 1e38f);
}
static void test_deferred_flags_and_clean() {
    // Sticky Z+S already set: verify deferred FMAC flags flush identically before FMAND, FSAND,
    // FSSET, DIV, and exit.
    VU1 *v = fresh();
    Prog p;
    setv(v, 1, -2.0f, 0.0f, 3.0f, 4.0f);
    setv(v, 2, 1.0f, 0.0f, -5.0f, 0.0f);
    p.add(U(ADD, XYZW, 2, 1, 3), NOPL); // sets sticky Z+S (x=-1, y=0, z=-2, w=4)
    p.add(U(MUL, XYZW, 2, 1, 4), NOPL); // deferred (x=-2, y=0, z=-15, w=0)
    p.add(U(ADD, XYZW, 1, 2, 5),
          Lw(0x1A, 0, 1, 0, 0)); // lower FMAND reads pre-upper (MUL) mac; upper defers ADD
    p.add(U(SUB, XYZW, 1, 1, 6),
          (0x16u << 25) | (2u << 16) |
              0xFFFu); // lower FSAND reads pre-upper (ADD) status; upper defers SUB (all zeros)
    p.add(NOPU, Lw(0x08, 0, 3, 0, 0xFF)); // vi3 = 0xFF
    p.add(NOPU, Lw(0x1A, 0, 4, 3, 0)); // FMAND vi4 = mac & 0xFF -> 0x0F (all 4 zero bits from SUB)
    p.add(U(ADD, XYZW, 2, 2, 7),
          (0x15u << 25) | 0x000); // upper ADD (+2,0,-10,0), lower FSSET 0 clears sticky bits
    p.add(U(ADD, XYZW, 1, 1, 8),
          Ls(DIV, 0, 2, 1)); // upper ADD (-4,0,6,8), lower DIV vf1.x / vf2.x = -2
    p.end();
    run(v, p);
    CHECK(v->vi[4] == 0x0Fu);
    CHECK((v->vi[2] & 0xC3u) == 0xC3u); // ADD had negative + zero + sticky Z+S
    CHECK(v->q == -2.0f);
    CHECK((v->status & 0xFC0u) == 0xC0u); // sticky Z+S re-latched by ADD after FSSET 0
    CHECK((v->mac & 0xFFu) == 0x84u);     // ADD(-4,0,6,8): x negative (0x80), y zero (0x04)

    // Verify vf_clean invalidation when LQ/FTOI overwrites a clean register with denormals.
    v = fresh();
    Prog q;
    setv(v, 1, 2.0f, 3.0f, 4.0f, 5.0f);
    setv(v, 2, 1.0f, 1.0f, 1.0f, 1.0f);
    uint32_t *dm = reinterpret_cast<uint32_t *>(v->data + 16);
    dm[0] = 0x00000001u;
    dm[1] = 0x80000002u;
    dm[2] = fb(1.0f);
    dm[3] = fb(2.0f);
    q.add(U(ADD, XYZW, 2, 1, 3), NOPL);                    // vf3 clean (3,4,5,6)
    q.add(U(ADD, XYZW, 3, 2, 4), Lw(0x00, XYZW, 3, 0, 1)); // LQ loads denormals into vf3
    q.add(U(ADD, XYZW, 3, 2, 5), NOPL);                    // vf5 = vf2 + vin(vf3) = (1,1,2,3)
    q.add(U(FTOI0, XYZW, 5, 2, 0), NOPL); // vf5 now holds int 1 (denormal bit pattern!)
    q.add(U(ADD, XYZW, 5, 2, 6), NOPL);   // vf6 = vf2 + vin(vf5) = (1,1,1,1)
    q.end();
    run(v, q);
    CHECK(vf(v, 5, 0) != 0.0f); // raw int bits 1 in vf5
    CHECK(v->vf[5][0] == 1u);
    CHECK(vf(v, 6, 0) == 1.0f && vf(v, 6, 1) == 1.0f && vf(v, 6, 2) == 1.0f && vf(v, 6, 3) == 1.0f);
}

static void test_nan_order() {
    // Two NaN operands of opposite sign: the result takes the sign of the first, on every build.
    VU1 *v = fresh();
    Prog p;
    for (int lane = 0; lane < 4; ++lane) {
        v->vf[1][lane] = 0x7FC00000u;
        v->vf[2][lane] = 0xFFC00000u;
        v->acc[lane] = 0xFFC00000u;
    }
    p.add(U(ADD, XYZW, 2, 1, 3), NOPL);  // vf1 + vf2
    p.add(U(ADD, XYZW, 1, 2, 4), NOPL);  // vf2 + vf1
    p.add(U(MUL, XYZW, 2, 1, 5), NOPL);  // vf1 * vf2
    p.add(U(MADD, XYZW, 1, 1, 6), NOPL); // the accumulator comes before both
    p.end();
    run(v, p);
    for (int lane = 0; lane < 4; ++lane) {
        CHECK(v->vf[3][lane] == 0x7F7FFFFFu && v->vf[4][lane] == 0xFF7FFFFFu);
        CHECK(v->vf[5][lane] == 0x7F7FFFFFu && v->vf[6][lane] == 0xFF7FFFFFu);
    }
}
static void test_clip_history_and_masked_store() {
    VU1 *v = fresh();
    Prog p;
    setv(v, 1, 2, -2, 2, 0);
    setv(v, 2, -2, 2, -2, 0);
    setv(v, 3, 9, 9, 9, 1);
    p.add(U(CLIP, XYZW, 3, 1, 0), NOPL);   // +x, -y, +z
    p.add(U(CLIP, XYZW, 3, 2, 0), NOPL);   // -x, +y, -z
    p.add(NOPU, Lw(0x01, X | Z, 0, 1, 7)); // SQ.xz vf1 to qword 7
    p.add(NOPU, Lw(0x00, Y | W, 4, 0, 7)); // LQ.yw vf4 from qword 7
    p.end();
    uint32_t *m = reinterpret_cast<uint32_t *>(v->data + 7 * 16);
    for (int lane = 0; lane < 4; ++lane)
        m[lane] = fb(50.0f + lane);
    setv(v, 4, 1, 1, 1, 1);
    run(v, p);
    CHECK(v->clip == ((0x19u << 6) | 0x26u));
    CHECK(bf(m[0]) == 2 && bf(m[1]) == 51 && bf(m[2]) == 2 && bf(m[3]) == 53);
    CHECK(vf(v, 4, 0) == 1 && vf(v, 4, 1) == 51 && vf(v, 4, 2) == 1 && vf(v, 4, 3) == 53);
}

static int test_main() {
    test_nan_order();
    test_clip_history_and_masked_store();
    test_fmac();
    test_q_i();
    test_acc();
    test_minmax_conv();
    test_cross_clip();
    test_int_branch();
    test_memory();
    test_flags();
    test_efu_div();
    test_end_and_kick();
    test_mtir_mfir_mr32();
    test_pair_reads_old();
    test_deferred_flags_and_clean();
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
