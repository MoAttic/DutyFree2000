// SPDX-License-Identifier: GPL-3.0-or-later
// The units util, timer, mem, window and ilink of the guest: what they compute and what they leave
// in guest memory, on made up records.
#include "dfs_check.h"
#include "g_ee_math.h"
#include "guest_symbols.h"
#include "native_vectors.h"
#include <array>
#include <string>

namespace {
/** The calls that the made up guest functions heard, by the first argument of each. */
std::vector<uint32_t> g_heard;
/** What the timer of the console counts. */
uint32_t g_lines;
/** The number of the last kernel call. */
int g_trap;

void hear(uint8_t *, R5900Context *c, PS2Runtime *) {
    g_heard.push_back(getRegU32(c, 4));
    c->pc = getRegU32(c, 31);
}

/** The largest difference between a function of the guest library and the exact value. */
class Worst {
  public:
    Worst(const char *name, double most) : name_(name), most_(most) {}
    void see(float x, EeFloat got, double want) {
        const double off = std::fabs(static_cast<double>(got.host()) - want);
        if (!(off <= off_)) {
            off_ = off;
            at_ = x;
        }
    }
    /** Prints the difference and tells whether the function may be that far off. */
    bool fine() const {
        std::fprintf(stderr, "%s is off by %.3g at %.9g\n", name_, off_, static_cast<double>(at_));
        return off_ <= most_;
    }

  private:
    const char *name_;
    double most_, off_ = 0;
    float at_ = 0;
};

/** The bits of an angle, of its sine and of its cosine, from a line by line copy of the C library
 * on the multiplier of the EE. That multiplier loses a last bit here and there, and the steps that
 * take whole turns from a large angle rest on exact products. So the console is off by up to a
 * third for some of these, and the game has to be off by the same. */
constexpr uint32_t kLargeAngles[][3] = {
    {0x40200000, 0x3f193575, 0xbf4d17c3}, {0x40490fdb, 0xb4aeef4c, 0xbf800000},
    {0x4096cbe4, 0xbf800000, 0x35033379}, {0x40c90fdb, 0x352eef4c, 0x3f800000},
    {0x4114cccd, 0x3dfee15e, 0xbf7e027e}, {0x41fb3333, 0xbc8273c1, 0x3f7ff7b1},
    {0x42493333, 0x3d0d5e47, 0x3f7fd8f5}, {0x429b6666, 0x3f3e98b3, 0xbf2ae808},
    {0x4300efd2, 0xbe064875, 0xbf7dca0f}, {0x43490fdb, 0x36bbbd2e, 0x3f800000},
    {0x434a0000, 0x3f4e7171, 0x3f176269}, {0x43800000, 0xbf7fcc1a, 0xbd22fba3},
    {0x44426ccd, 0xbf7ce5e7, 0x3e1eece4}, {0x46426ccd, 0x3e81733a, 0xbf77aebf},
    {0x47800000, 0x3f312b34, 0xbf38ca2a}, {0x49c35000, 0xbebbe3ea, 0x3f6e23a7},
    {0x4e034702, 0xbf7f88c4, 0xbd76f876}, {0x4e0aee2a, 0xbe254d51, 0x3f7ca477},
    {0x50df8476, 0xbf7e46cc, 0xbded3e34}, {0x71fc6f7c, 0x3c229feb, 0xbf7ffcc6},
};

/** A small angle and an arc come out close to the exact value, a large one as on the console. */
void library_functions() {
    Worst small{"a small angle", 1e-6}, arcs{"an arc", 1e-6};
    for (int i = -500; i <= 500; ++i) {
        const auto step = static_cast<float>(i);
        const float x = step * 0.0047f, part = step / 500;
        small.see(x, ee_sin(x), std::sin(static_cast<double>(x)));
        small.see(x, ee_cos(x), std::cos(static_cast<double>(x)));
        arcs.see(part, ee_asin(part), std::asin(static_cast<double>(part)));
        arcs.see(part, ee_acos(part), std::acos(static_cast<double>(part)));
        assert(ee_floor(step * 0.37f).host() == std::floor(step * 0.37f));
    }
    const bool close_arcs = arcs.fine();
    assert(small.fine() && close_arcs);
    bool same = true;
    for (const auto &[angle, sine, cosine] : kLargeAngles) {
        const EeFloat x = EeFloat::raw(angle);
        if (ee_sin(x).bits != sine || ee_cos(x).bits != cosine) {
            std::fprintf(stderr, "angle %08x: sine %08x for %08x, cosine %08x for %08x\n", angle,
                         ee_sin(x).bits, sine, ee_cos(x).bits, cosine);
            same = false;
        }
        assert(ee_sin(-x).bits == (-ee_sin(x)).bits && ee_cos(-x).bits == ee_cos(x).bits);
    }
    assert(same);
    assert(ee_sin(0.0f).host() == 0 && ee_cos(0.0f).host() == 1);
    assert(ee_asin(1.5f).host() == 0 && ee_acos(-2.0f).host() == 0);
    assert(ee_sqrt(2.0f).host() == std::sqrt(2.0f));
}

struct Common : NativeVectors {
    const GuestSymbols &at = kGuestSymbols[index];
    static constexpr uint32_t a = 0x600000, b = 0x600100, c = 0x600200, text = 0x601000;
    using NativeVectors::NativeVectors;

    int64_t call(uint32_t target, std::initializer_list<uint32_t> args = {},
                 std::initializer_list<float> floats = {}, Return kind = Integer) {
        const std::array<uint32_t, 3> targets = {target, target, target};
        return run(targets.data(), kind, args, floats);
    }
    void attach(uint32_t address, game_native_fn fn) {
        g_ps2RecompiledFunctionTable[(address - 0x200000) / 4] = fn;
    }
    float number(uint32_t p) {
        return std::bit_cast<float>(word_at(p));
    }
    void close(uint32_t p, std::initializer_list<float> values) {
        for (const float want : values) {
            assert(std::fabs(number(p) - want) < 2e-6f * (1 + std::fabs(want)));
            p += 4;
        }
    }
    std::string letters(uint32_t p) {
        return reinterpret_cast<const char *>(&ram[p]);
    }
    void say(uint32_t p, const char *what) {
        std::memcpy(&ram[p], what, std::strlen(what) + 1);
    }
    /** Writes the matrix that turns by a quarter about z and moves by 1, 2, 3. */
    void quarter_turn(uint32_t p) {
        put(p, {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1});
    }

    void turns() {
        const float quarter = 1.5707963f;
        call(at.matrixRotX, {a}, {quarter});
        close(a, {1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1});
        call(at.matrixRotY, {a}, {quarter});
        close(a, {0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1});
        call(at.matrixRotZ, {a}, {quarter});
        close(a, {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
        call(at.matrixRotZXY, {a}, {0, 0, quarter});
        close(a, {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
        call(at.matrixTransRotY, {a}, {1, 2, 3, quarter});
        close(a, {0, 0, -1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 1, 2, 3, 1});
        call(at.matrixTransRotZXY, {a}, {1, 2, 3, quarter, 0, 0});
        close(a, {1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 1, 2, 3, 1});
        // About z first, then x, then y, as the three matrices do one after the other.
        call(at.matrixRotZXY, {a}, {0.3f, -0.7f, 1.1f});
        const float sx = std::sin(0.3f), cx = std::cos(0.3f), sy = std::sin(-0.7f),
                    cy = std::cos(-0.7f), sz = std::sin(1.1f), cz = std::cos(1.1f);
        close(a, {cz * cy + sz * sx * sy, sz * cx, -cz * sy + sz * sx * cy, 0});
        close(a + 16, {-sz * cy + cz * sx * sy, cz * cx, sz * sy + cz * sx * cy, 0});
        close(a + 32, {cx * sy, -sx, cx * cy, 0, 0, 0, 0, 1});
        put(b, {0, 0, 1});
        call(at.matrixroll, {a, b}, {90});
        close(a, {0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
    }

    void shapes() {
        call(at.matrixTrans, {a}, {1, 2, 3});
        expect(a, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1});
        call(at.matrixDoScaleX, {a}, {4});
        expect(a, {4, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 4, 2, 3, 1});
        call(at.matrixScale, {a}, {2});
        expect(a, {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1});
        call(at.matrixScaleSet, {b}, {4, 6, 8});
        expect(b, {4, 0, 0, 0, 0, 6, 0, 0, 0, 0, 8, 0, 0, 0, 0, 1});
        call(at.matrixLerp, {a, b, c}, {0.5f});
        expect(c, {3, 0, 0, 0, 0, 4, 0, 0, 0, 0, 5, 0, 0, 0, 0, 1});
        call(at.matrixOrtho, {a}, {0, 0, 4, 2, 1, 3});
        expect(a, {0.5f, 0, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, -1, -1, -2, 1});
        put(a, {1, 2, 3});
        put(b, {1, 2, 0});
        put(c, {0, 1, 0});
        call(at.matrixLookAt, {0x600300, a, b, c});
        close(0x600300, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -1, -2, -3, 1});
        // The last part of the up vector has no register left and comes on the stack.
        put(sp, {0});
        call(at.matrixLook, {0x600400}, {1, 2, 3, 0, 0, -5, 0, 7});
        close(0x600400, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -1, -2, -3, 1});
        put(a, {1, 0, 0, 0, 0, 1, 0, -0.5f, 0, 0, 1, 0, 0, 0, 0.25f, 1});
        call(at.matrix2Euler, {a, b});
        close(b, {std::asin(0.5f), std::asin(-0.25f), 0});
    }

    void points() {
        quarter_turn(a);
        for (const uint32_t move : {at.matrixVecMul, at.matrixVecMulAligned}) {
            put(b, {5, 6, 7, 9});
            call(move, {a, b});
            expect(b, {-5, 7, 10, 9});
        }
        for (const uint32_t move : {at.matrixVec3Mul4, at.matrixVec3Mul4Aligned}) {
            put(b, {5, 6, 7, 9});
            call(move, {a, b, c});
            expect(c, {-5, 7, 10, 1});
        }
        for (const uint32_t move : {at.matrixVecRot, at.matrixVecRotAligned}) {
            put(b, {5, 6, 7, 9});
            call(move, {a, b});
            expect(b, {-6, 5, 7, 9});
        }
        call(at.matrixVecTrans, {a, b});
        expect(b, {-5, 7, 10, 9});
    }

    void quaternions() {
        const float half = std::sqrt(0.5f), quarter = 1.5707963f;
        call(at.rotx2fquat, {a}, {quarter});
        close(a, {half, half, 0, 0});
        call(at.roty2fquat, {a}, {quarter});
        close(a, {half, 0, half, 0});
        call(at.rotz2fquat, {a}, {quarter});
        close(a, {half, 0, 0, half});
        put(b, {0, 0, quarter});
        call(at.rot2fquat, {b, a});
        close(a, {half, 0, 0, half});
        // Twice as long, it still stands for the same turn.
        put(a, {0, 0, 2 * half, 2 * half});
        call(at.quaternionToMatrix, {b, a});
        close(b, {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
        for (const uint32_t back : {at.matrixToQuaternion, at.matrixToQuaternionNew}) {
            call(back, {c, b});
            close(c, {0, 0, half, half});
        }
        call(at.quaternionNormalise, {a});
        close(a, {0, 0, half, half});
        // Half a turn about y has no trace to start from.
        put(b, {-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1});
        call(at.matrixToQuaternion, {c, b});
        close(c, {0, 1, 0, 0});
        call(at.quaternionMul, {c, a, a});
        close(c, {0, 0, 1, 0});
        put(b, {0, 0, 0, 1});
        call(at.quaternionLerp, {b, a, c}, {0.5f});
        close(c, {0, 0, half / 2, 0.5f + half / 2});
    }

    void blends() {
        const float half = std::sqrt(0.5f);
        put(a, {0, 0, 0, 1});
        put(b, {0, 0, half, half});
        for (const uint32_t blend : {at.quaternionSlerp, at.quaternionSlerp2}) {
            call(blend, {a, b, c}, {0});
            expect(c, {0, 0, 0, 1});
            call(blend, {a, b, c}, {1});
            expect(c, {0, 0, half, half});
        }
        // The game divides by the sine of the angle inside the first sine.
        const float angle = 0.78539816f, sine = std::sin(angle);
        const float first = std::sin(0.75f * angle / sine), second = std::sin(0.25f * angle) / sine;
        call(at.quaternionSlerp, {a, b, c}, {0.25f});
        close(c, {0, 0, second * half, first + second * half});
        // The opposite quaternion is the same turn, so the blend is the same too.
        put(b, {0, 0, -half, -half});
        call(at.quaternionSlerp, {a, b, c}, {0.25f});
        close(c, {0, 0, second * half, first + second * half});
        call(at.quaternionSlerp2, {a, b, c}, {0.25f});
        const float wide = 2.3561945f, far_sine = std::sin(wide);
        const float long_first = std::sin(0.75f * wide / far_sine);
        const float long_second = std::sin(0.25f * wide) / far_sine;
        close(c, {0, 0, -long_second * half, long_first - long_second * half});
        put(b, {0, 0, 0, 1});
        call(at.quaternionSlerp, {a, b, c}, {0.25f});
        expect(c, {0, 0, 0, 1});
    }

    std::string format(const char *shape, std::initializer_list<uint32_t> values) {
        say(text, shape);
        std::array<uint32_t, 8> args = {text};
        std::copy(values.begin(), values.end(), args.begin() + 1);
        const auto made = static_cast<uint32_t>(call(
            at.vafmt, {args[0], args[1], args[2], args[3], args[4], args[5], args[6], args[7]}));
        assert(made == at.vafmtText);
        return letters(made);
    }

    void texts() {
        say(a, "Blue");
        assert(format("%s Team\n%d%%", {a, 42}) == "Blue Team\n42%");
        assert(format("%02d:%02d|%4d|%-4d|%+d", {7, 5, 12, 12, 3}) == "07:05|  12|12  |+3");
        assert(format("%d %u %x %08X %#x", {UINT32_MAX, UINT32_MAX, 255, 0xbeef, 16}) ==
               "-1 4294967295 ff 0000BEEF 0x10");
        assert(format("%.2s|%6s|%c|%*d", {a, a, 'x', 3, 9}) == "Bl|  Blue|x|  9");
        assert(format("%.3d|%s|%05d", {7, 0, UINT32_MAX - 41}) == "007|(null)|-0042");
        // The eighth value has no register left, and lies on the stack of the caller.
        word(sp, 88);
        word(sp + 4, 0);
        assert(format("%d%d%d%d%d%d%d %d", {1, 2, 3, 4, 5, 6, 7}) == "1234567 88");
        // A float comes as a double in one register of 64 bits, so here it comes on the stack.
        const auto half = std::bit_cast<uint64_t>(-2.5);
        std::memcpy(&ram[sp], &half, sizeof half);
        assert(format("%d%d%d%d%d%d%d %.2f", {1, 2, 3, 4, 5, 6, 7}) == "1234567 -2.50");
    }

    void clock() {
        call(at.getHoursMinutesSeconds, {a, b, c});
        assert(word_at(a) == 12 && word_at(b) == 15 && word_at(c) == 30);
        word(at.rtcBuffer, text);
        const auto now = static_cast<uint32_t>(call(at.rtcGetTime));
        assert(call(at.rtcFormatTime, {now}) == text);
        assert(letters(text) == (at.earlyUS ? "01/03/04 12:15:30" : "01/03/04 03:15:30"));
    }

    void sine_table() {
        call(at.trigMake);
        assert(number(at.g_SinTable) == 0);
        close(at.g_SinTable + 4 * 512, {1});
        close(at.g_SinTable + 4 * 1536, {-1});
        close(at.g_SinTable + 4 * 256, {std::sqrt(0.5f)});
    }

    void ticks() {
        imports.mmio_write = [](uint32_t, int, uint64_t, R5900Context *) {};
        imports.mmio_read = [](uint32_t address, int, R5900Context *) -> uint64_t {
            assert(address == 0x10000800);
            return g_lines;
        };
        const bool pal = at.frameRate == 50;
        g_lines = pal ? 625 : 525;
        assert(call(at.timeGet, {}, {}, Float) == bits(2));
        put(at.cpustarttime, {0.1f});
        word(at.paused, 0);
        word(at.tickframenum, 10);
        call(at.timeTickStart);
        assert(number(at.lastcpustarttime) == 0.1f && number(at.cpustarttime) == 2);
        assert(word_at(at.tickframesi) == 2 && word_at(at.updateframesi) == 2);
        assert(number(at.tickframesf) == 2 && number(at.updateframesf) == 2);
        assert(word_at(at.tickframenum) == 12);
        // The timer started again meanwhile, and a slow tick makes up for five frames at most.
        put(at.cpustarttime, {127});
        call(at.timeTickStart);
        assert(word_at(at.tickframesi) == 3);
        put(at.cpustarttime, {100});
        call(at.timeTickStart);
        assert(word_at(at.tickframesi) == 5);
        // Two ticks in one frame count as one, a paused game plays none and then goes on with one.
        call(at.timeTickStart);
        assert(word_at(at.tickframesi) == 1);
        word(at.paused, 1);
        call(at.timeTickStart);
        assert(word_at(at.tickframesi) == 1 && word_at(at.updateframesi) == 0);
        put(at.cpustarttime, {100});
        word(at.paused, UINT32_MAX);
        call(at.timeTickStart);
        assert(word_at(at.updateframesi) == 1 && word_at(at.tickframesi) == 1);
        assert(word_at(at.paused) == 0);
        call(at.timeTickEnd);
        assert(number(at.cpuendtime) == 2);
    }

    void timers() {
        constexpr uint32_t kCallback = 0x2ff000, kRecord = 24;
        attach(kCallback, hear);
        g_heard.clear();
        word(at.numtimers, 0);
        word(at.gameframe, 100);
        assert(call(at.timerNew, {0, 11, kCallback}, {0.1f}) == 0);
        assert(call(at.timerNew, {1, 22, kCallback}, {0.1f}) == 1);
        const uint32_t frames = at.frameRate / 10;
        assert(word_at(at.timers + 4) == frames - 1 || word_at(at.timers + 4) == frames);
        word(at.timers + 4, frames);
        put(at.timers + kRecord + 12, {static_cast<float>(frames)});
        word(at.gameframe, 100 + frames - 1);
        call(at.timerTick);
        assert(g_heard.empty() && word_at(at.numtimers) == 2);
        word(at.gameframe, 100 + frames + 1);
        call(at.timerTick);
        assert((g_heard == std::vector<uint32_t>{11, 22}));
        // The one that fired for good is gone, and the other one keeps what it ran over.
        assert(word_at(at.numtimers) == 1 && word_at(at.timers + 16) == 22);
        assert(word_at(at.timers + 4) == 1);
        word(at.numtimers, 75);
        assert(call(at.timerNew, {0, 1, kCallback}, {1}) == -1);
        call(at.timerEnd);
        attach(kCallback, nullptr);
    }

    void windows() {
        call(at.windowMake);
        call(at.windowReset);
        const uint32_t w = at.window, height = at.screenHeight;
        assert(word_at(w + 12) == 640 && word_at(w + 32) == height && number(w + 80) == 1);
        assert(number(w + 84) == 1 && !word_at(w + 88) && !word_at(w + 92));
        word(at.local_count, 2);
        call(at.windowSet, {320, 0, 639, height / 2 - 1});
        assert(word_at(w) == 320 && word_at(w + 8) == 480 && word_at(w + 16) == 160);
        assert(number(w + 80) == 0.5f && number(w + 84) == 0.5f && word_at(w + 88) == 1);
        word(at.gfxtag, b);
        word(at.curbufat, c);
        call(at.windowGfx);
        assert(word_at(b) == (48u << 24 | 5) && word_at(b + 4) == c);
        assert(word_at(at.gfxtag) == b + 16 && word_at(at.curbufat) == c + 80);
        assert(word_at(c) == 0x6c048010 && word_at(c + 68) == 0x1400078b);
        const float half = static_cast<float>(height) / 4;
        expect(c + 4, {160, -half, -32767, 1, 2208, 2048 - half, 32768, 0, 1, 1, 1, 1, 1, 1, 1, 1});
        expect(c + 72, {0, 0});
        call(at.windowRestart);
        assert(word_at(w) == 0 && word_at(w + 12) == 640 && word_at(w + 88) == 0);
        call(at.windowTick);
        call(at.windowEnd);
    }

    using Corners = std::array<uint32_t, 4>;
    /** The corners of a player in a split screen, as the guest reads them from its record. */
    Corners part(uint32_t players, uint32_t player) {
        word(at.local_count, players);
        word(a, player);
        call(at.playerSetWindow, {a});
        return {word_at(a + 4), word_at(a + 8), word_at(a + 12), word_at(a + 16)};
    }
    /** Draws the frame of a player as the main loop does and counts the sides that are drawn. */
    unsigned frame_sides(uint32_t players, uint32_t player, uint32_t colour) {
        static unsigned drawn;
        game_set_body_runner([](uint8_t *, R5900Context *ctx, PS2Runtime *) {
            ++drawn;
            ctx->pc = getRegU32(ctx, 31);
        });
        const auto [left, top, right, bottom] = part(players, player);
        word(at.currentplayer, a);
        drawn = 0;
        call(at.dlFillRectangle, {left - 2, top - 1, right + 1, top, colour});
        call(at.dlFillRectangle, {left - 2, bottom, right + 1, bottom + 1, colour});
        call(at.dlFillRectangle, {left - 2, top - 1, left + 1, bottom + 1, colour});
        call(at.dlFillRectangle, {right - 1, top - 1, right + 2, bottom + 1, colour});
        word(at.currentplayer, 0);
        return drawn;
    }
    /** Only the sides of a frame along the edges of the screen are drawn. */
    void frames() {
        call(at.windowMake);
        constexpr uint32_t black = 128;
        assert(frame_sides(1, 0, black) == 4);
        assert(frame_sides(2, 0, black) == 3 && frame_sides(2, 1, black) == 3);
        for (uint32_t player = 0; player < 4; ++player) {
            assert(frame_sides(4, player, black) == 2);
            assert(frame_sides(4, player, black + 1) == 4);
        }
        assert(frame_sides(9, 4, black) == 0);
        word(at.local_count, 2);
    }
    void split_screens() {
        call(at.windowMake);
        const uint32_t end = at.screenHeight - 1, middle = at.screenHeight / 2;
        assert((part(1, 0) == Corners{0, 0, 639, end}));
        assert((part(2, 0) == Corners{0, 0, 639, middle - 1}));
        assert((part(2, 1) == Corners{0, middle, 639, end}));
        for (const uint32_t players : {3u, 4u}) {
            assert((part(players, 0) == Corners{0, 0, 319, middle - 1}));
            assert((part(players, 1) == Corners{320, 0, 639, middle - 1}));
            assert((part(players, 2) == Corners{0, middle, 319, end}));
        }
        assert((part(4, 3) == Corners{320, middle, 639, end}));
        // The guest blackens the place of a missing fourth player from two pixels to the left of it
        // and one above, which must not reach the other views.
        assert((part(3, 3) == Corners{322, middle + 1, 639, end}));
        // Each part starts where the one before it ended, and the last one ends at the bottom.
        for (uint32_t players = 5; players <= 12; ++players) {
            Corners before = part(players, 0);
            for (uint32_t player = 1; player < players; ++player) {
                const Corners now = part(players, player);
                const bool beside = now[0] == before[2] + 1 && now[1] == before[1];
                const bool below = !now[0] && before[2] == 639 && now[1] == before[3] + 1;
                assert(beside || below);
                before = now;
            }
            assert(before[3] == end);
        }
    }

    void draw_memory() {
        const uint32_t pool = 0x700000;
        // Two buffers of a level come from its arena. Mode zero uses the ones of the program.
        word(at.mem_eternal_at + 12, pool);
        word(at.mem_eternal_at + 20, 0x80000);
        call(at.memdbReset, {1});
        assert(word_at(at.curbuf) == pool && word_at(at.lastbuf) == pool + 0x40000);
        assert(word_at(at.mem_eternal_at + 12) == pool + 0x80000);
        assert(word_at(at.mem_eternal_at + 20) == 0);
        call(at.memdbReset, {0});
        assert(word_at(at.curbuf) == at.dbuf && word_at(at.lastbuf) == at.dbuf + 10240);
        // The game ends when an arena is full, and so does the run.
        imports.kernel_trap = [](int number, R5900Context *) { g_trap = number; };
        g_trap = 0;
        call(at.memAlloc, {1, 1});
        assert(g_trap == 4 && word_at(at.mem_eternal_at + 20) == 0);
        call(at.memRestart);
        call(at.memPrintFree);
    }

    void links() {
        // The tick polls the controllers, and starts with the first port. In a program without
        // button codes the scan for them finds one that asks for no button, and plays its sound.
        fake(at.soundStart, hear);
        word(at.joy_justdisconnected, 1);
        word(at.mtappollcount, 0);
        call(at.ilinkTick);
        assert(!word_at(at.joy_justdisconnected) && word_at(at.mtappollcount) == 1);
        call(at.ilinkMake);
        call(at.ilinkConnect);
        call(at.ilinkSetNumLocalPlayers, {3});
        assert(call(at.ilinkGetNumLocalPlayers) == 2);
    }

    void profiles() {
        word(at.profdata, 1);
        put(at.profdata + 8, {3});
        put(at.profdata + 28 + 8, {4});
        word(at.profdata + 20, a);
        call(at.profileTick);
        assert(number(at.profdata + 8) == 0 && number(at.profdata + 28 + 8) == 4);
        call(at.profileReset);
        assert(!word_at(at.profdata) && !word_at(at.profdata + 20));
        call(at.profileMake);
        call(at.profileGfx);
        call(at.profileEnd);
    }

    void vectors() {
        library_functions();
        turns();
        shapes();
        points();
        quaternions();
        blends();
        texts();
        clock();
        sine_table();
        ticks();
        timers();
        windows();
        split_screens();
        frames();
        draw_memory();
        links();
        profiles();
        std::printf("%s common vectors=%u\n", v.name, calls);
    }
};
} // namespace

int main(int argc, char **argv) {
    test_begin();
    const int status = runVectors<Common>(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
