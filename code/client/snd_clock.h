// SPDX-License-Identifier: GPL-3.0-or-later
// The audio side of the rational tick clock. A tick is one guest field: 60000/1001 Hz NTSC or 50 Hz
// PAL. The frames a tick owes at the mix rate are an exact integer ratio, so the voice positions on
// the tick clock never drift, whatever the host device clock does. The cursor of one SPU2 voice is
// here too, since the tick side and the audio thread move it by the same rules.
#pragma once
#include "client/snd_adpcm.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace dfs::client {
/** The buses of the final sum: the SPU2 voices, the music and the sounds of the engine. */
inline constexpr size_t kBusCount = 3;
/** Keeps an SPU RAM address inside the memory and on a block boundary. */
inline constexpr uint32_t kSpuAddrMask = 0x1ffff0u;
/** The pitch that plays one source sample per output frame. */
inline constexpr uint32_t kPhaseOne = 4096u;
/** The loudest level of an envelope, and the level its registers and its gain count against. */
inline constexpr int32_t kEnvelopeMax = 0x7fff;
inline constexpr float kEnvelopeUnit = 32768.0f;
/** The level above which an exponential attack rises at a quarter of its rate. */
inline constexpr int32_t kAttackKnee = 0x6000;
/** The count of the envelope clock at which the level moves once. */
inline constexpr uint32_t kEnvelopeCount = 0x8000u;
/** The rate shift that moves the level by one plain step in every frame. A lower one takes a larger
 *  step and a higher one waits longer. */
inline constexpr uint32_t kPlainShift = 11;
/** The block flags: the end of the sample, repeat at the end and the loop point. */
inline constexpr uint8_t kBlockEnd = 1u, kBlockRepeat = 2u, kBlockLoopStart = 4u;

/** The four phases of an SPU2 envelope. A key on starts the first and a key off the last. */
enum class EnvelopePhase : uint8_t { kAttack, kDecay, kSustain, kRelease };

/** How the level moves in one phase, as the ADSR registers say it. */
struct EnvelopeRate {
    uint32_t shift = 0;
    int32_t step = 0;
    /** A rising exponential phase slows down near the top, and a falling one follows the level. */
    bool exponential = false;
    /** The level that ends the phase. The sustain phase has none. */
    int32_t target = 0;
    /** The slowest rate of the chip never moves. */
    bool held = false;
};

/** Where one SPU2 voice stands: its block, its place in it, its envelope and its key events. */
struct VoiceCursor {
    bool playing = false;
    bool end_after_block = false;
    uint64_t seen_on_seq = 0;
    uint64_t seen_off_seq = 0;
    /** The address the note started at, which tells it from another note of the same count. */
    uint32_t start = 0;
    uint32_t cur_addr = 0;
    uint32_t next_addr = 0;
    uint32_t lsa = 0;
    uint8_t sample_idx = kAdpcmSamples;
    uint32_t phase = 0;
    EnvelopePhase stage = EnvelopePhase::kAttack;
    uint16_t level = 0;
    uint16_t env_clock = 0;
};

/** A rate of seven bits: a shift, and a step from its two lowest bits. */
inline EnvelopeRate seven_bit_rate(uint32_t field, bool falling, bool exponential, int32_t target) {
    constexpr uint32_t mask = 0x7fu, step_mask = 3u;
    constexpr unsigned step_bits = 2;
    constexpr int32_t fastest_rise = 7, fastest_fall = -8;
    const uint32_t rate = field & mask;
    const auto slower = static_cast<int32_t>(rate & step_mask);
    return {rate >> step_bits, falling ? fastest_fall + slower : fastest_rise - slower, exponential,
            target, rate == mask};
}

/** The rate of a phase from the two ADSR registers of a voice. */
template <class Regs> EnvelopeRate envelope_rate(EnvelopePhase phase, const Regs &regs) {
    constexpr uint32_t exponential = 0x8000u, sustain_falls = 0x4000u, release_exponential = 0x20u;
    constexpr uint32_t level_mask = 0xfu, decay_mask = 0xfu, release_mask = 0x1fu;
    constexpr unsigned attack_at = 8, decay_at = 4, sustain_at = 6;
    constexpr int32_t fall = -8, level_step = 0x800;
    const uint32_t first = regs.adsr1, second = regs.adsr2;
    switch (phase) {
    case EnvelopePhase::kAttack:
        return seven_bit_rate(first >> attack_at, false, (first & exponential) != 0u, kEnvelopeMax);
    case EnvelopePhase::kDecay:
        return {(first >> decay_at) & decay_mask, fall, true,
                (static_cast<int32_t>(first & level_mask) + 1) * level_step, false};
    case EnvelopePhase::kSustain:
        return seven_bit_rate(second >> sustain_at, (second & sustain_falls) != 0u,
                              (second & exponential) != 0u, 0);
    case EnvelopePhase::kRelease:
        break;
    }
    return {second & release_mask, fall, (second & release_exponential) != 0u, 0, false};
}

/** Starts the release of a voice, unless it runs. */
inline void release_cursor(VoiceCursor &at) {
    if (at.stage != EnvelopePhase::kRelease) {
        at.stage = EnvelopePhase::kRelease;
        at.env_clock = 0;
    }
}

/** Starts a voice over on a key on: the address and the envelope reset. */
template <class Regs> void key_on_cursor(VoiceCursor &at, const Regs &regs) {
    at = VoiceCursor{};
    at.seen_on_seq = regs.key_on_seq;
    at.seen_off_seq = regs.key_off_seq;
    at.start = at.cur_addr = regs.ssa & kSpuAddrMask;
    at.lsa = regs.lsa_set ? (regs.lsa & kSpuAddrMask) : at.cur_addr;
    at.playing = true;
}

/** Takes up the key events of a voice. True when the voice started over. A note that got its key
 *  off after its key on in the same tick starts and releases at once. */
template <class Regs> bool sync_cursor_keys(VoiceCursor &at, const Regs &regs) {
    const bool started = regs.key_on_seq != at.seen_on_seq;
    if (started) {
        key_on_cursor(at, regs);
    }
    if (started ? regs.released : regs.key_off_seq != at.seen_off_seq) {
        at.seen_off_seq = regs.key_off_seq;
        release_cursor(at);
    }
    return started;
}

/** Moves the level by the rate of its phase once the envelope clock is full. */
inline void move_level(VoiceCursor &at, const EnvelopeRate &rate) {
    if (rate.held) {
        return;
    }
    constexpr uint32_t slow_shift = 2;
    constexpr unsigned level_bits = 15;
    const bool slowed = rate.exponential && rate.step > 0 && at.level > kAttackKnee;
    const uint32_t wait =
        std::max(rate.shift, kPlainShift) - kPlainShift + (slowed ? slow_shift : 0u);
    const uint32_t clock = at.env_clock + std::max(kEnvelopeCount >> wait, 1u);
    if (clock < kEnvelopeCount) {
        at.env_clock = static_cast<uint16_t>(clock);
        return;
    }
    at.env_clock = 0;
    int32_t move = rate.step * (1 << (kPlainShift - std::min(rate.shift, kPlainShift)));
    if (rate.exponential && move < 0) {
        move = (move * at.level) >> level_bits;
    }
    at.level = static_cast<uint16_t>(std::clamp(at.level + move, 0, kEnvelopeMax));
}

/** Moves the envelope one frame. False when the release finished and the voice stopped. */
template <class Regs> bool step_envelope(VoiceCursor &at, const Regs &regs) {
    const EnvelopeRate rate = envelope_rate(at.stage, regs);
    move_level(at, rate);
    switch (at.stage) {
    case EnvelopePhase::kAttack:
        at.stage = at.level >= rate.target ? EnvelopePhase::kDecay : at.stage;
        break;
    case EnvelopePhase::kDecay:
        at.stage = at.level <= rate.target ? EnvelopePhase::kSustain : at.stage;
        break;
    case EnvelopePhase::kSustain:
        break;
    case EnvelopePhase::kRelease:
        at.playing = at.level > rate.target;
        break;
    }
    return at.playing;
}

/** Enters the block the cursor points at: its flags say where the voice goes after it. */
inline void enter_block(VoiceCursor &at, const uint8_t *spu_ram) {
    const uint32_t addr = at.cur_addr & kSpuAddrMask;
    const uint8_t flags = spu_ram[addr + 1];
    if ((flags & kBlockLoopStart) != 0u) {
        at.lsa = addr;
    }
    at.next_addr = (addr + kAdpcmBlockBytes) & kSpuAddrMask;
    at.end_after_block = false;
    if ((flags & kBlockEnd) != 0u) {
        if ((flags & kBlockRepeat) != 0u) {
            at.next_addr = at.lsa & kSpuAddrMask;
        } else {
            at.end_after_block = true;
        }
    }
    at.sample_idx = 0;
}

/**
 * Moves the cursor by a pitch for one output frame. passed(index) runs for every source sample the
 * cursor leaves, and load() enters the next block when the cursor already stands inside it. True
 * when the voice ran off the end of its sample and stopped.
 */
template <class Passed, class Load>
bool advance_cursor(VoiceCursor &at, uint32_t pitch, Passed &&passed, Load &&load) {
    at.phase += pitch;
    while (at.phase >= kPhaseOne) {
        at.phase -= kPhaseOne;
        passed(at.sample_idx);
        ++at.sample_idx;
        if (at.sample_idx < kAdpcmSamples) {
            continue;
        }
        if (at.end_after_block) {
            at.playing = false;
            return true;
        }
        at.cur_addr = at.next_addr;
        if (at.phase >= kPhaseOne) {
            load();
        }
    }
    return false;
}

/**
 * Says when the next queued tick may apply on the audio clock. A tick holds the next one back for
 * its own frames. A queue that holds more than the backlog limit, or a tick that does not follow
 * the last one, applies at once, so the sound never falls further behind the guest.
 */
class TickTimeline {
  public:
    /** Takes the most frames that may wait in the queue. */
    explicit TickTimeline(size_t backlog_frames) : limit_(backlog_frames) {}

    /** True when a queued tick with this stamp may apply while queued frames wait behind it. */
    bool ready(uint64_t stamp, size_t queued) const {
        return remaining_ == 0 || queued > limit_ || stamp != last_ + 1;
    }
    /** Applies a tick that stands for frames of sound. */
    void apply(uint64_t stamp, size_t frames) {
        last_ = stamp;
        remaining_ = frames;
    }
    /** Counts rendered frames against the applied tick. */
    void rendered(size_t frames) {
        remaining_ -= std::min(frames, remaining_);
    }
    /** The frames the applied tick still stands for. */
    size_t remaining() const {
        return remaining_;
    }

  private:
    size_t limit_;
    size_t remaining_ = 0;
    uint64_t last_ = 0;
};

/** Counts the whole mix frames each guest tick owes, carrying the remainder so none is lost. */
class TickCadence {
  public:
    /** The NTSC tick rate as a fraction of hertz. */
    static constexpr uint64_t kNtscNum = 60000, kNtscDen = 1001;
    /** The PAL tick rate as a fraction of hertz. */
    static constexpr uint64_t kPalNum = 50, kPalDen = 1;
    /** The two field periods the guest reports, in whole nanoseconds. */
    static constexpr uint64_t kNtscFieldNs = 16683333, kPalFieldNs = 20000000;
    /** Nanoseconds in a second, for a period that is neither guest field. */
    static constexpr uint64_t kNsPerSecond = 1000000000ull;
    /** The mix rate when none is named. */
    static constexpr uint64_t kDefaultRateHz = 48000;

    /** A tick rate of num/den hertz at a mix rate. NTSC is 60000/1001 and PAL is 50/1. */
    constexpr TickCadence(uint64_t rate_hz = kDefaultRateHz, uint64_t num = kNtscNum,
                          uint64_t den = kNtscDen)
        : rate_(rate_hz), num_(num != 0 ? num : 1), den_(den) {}

    /**
     * Builds the cadence for a field period in nanoseconds. The two guest periods map to their
     * exact rational rates. Any other period is a rate of 1e9 over the period.
     */
    static constexpr TickCadence for_period_ns(uint64_t rate_hz, uint64_t period_ns) {
        if (period_ns == kPalFieldNs) {
            return TickCadence(rate_hz, kPalNum, kPalDen);
        }
        if (period_ns == kNtscFieldNs) {
            return TickCadence(rate_hz, kNtscNum, kNtscDen);
        }
        return TickCadence(rate_hz, kNsPerSecond, period_ns);
    }

    /** Returns the frames the next tick owes. The remainder carries to the following tick. */
    size_t next() {
        acc_ += rate_ * den_;
        const auto frames = static_cast<size_t>(acc_ / num_);
        acc_ %= num_;
        ++ticks_;
        frames_ += frames;
        return frames;
    }
    /** Forgets the ticks, the frames and the remainder. */
    void reset() {
        acc_ = ticks_ = frames_ = 0;
    }

    /** The ticks counted. */
    uint64_t ticks() const {
        return ticks_;
    }
    /** The frames handed out. */
    uint64_t frames() const {
        return frames_;
    }
    /** The carried remainder in units of 1/num frame, always under num. */
    uint64_t remainder() const {
        return acc_;
    }
    /** Goes on from a saved remainder. It is under num, as every remainder is. */
    void resume_at(uint64_t remainder) {
        acc_ = remainder % num_;
    }
    /** The numerator of the tick rate. */
    uint64_t num() const {
        return num_;
    }
    /** The denominator of the tick rate. */
    uint64_t den() const {
        return den_;
    }

  private:
    uint64_t rate_, num_, den_;
    uint64_t acc_ = 0, ticks_ = 0, frames_ = 0;
};
} // namespace dfs::client
