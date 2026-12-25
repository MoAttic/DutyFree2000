// SPDX-License-Identifier: GPL-3.0-or-later
// The audio side of the rational tick clock. A tick is one guest field: 60000/1001 Hz NTSC or 50 Hz
// PAL. The frames a tick owes at the mix rate are an exact integer ratio, so the voice positions on
// the tick clock never drift, whatever the host device clock does. The cursor of one SPU2 voice is
// here too, since the tick side and the audio thread move it by the same rules.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace dfs::client {
/** The buses of the final sum: the SPU2 voices, the music and the sounds of the engine. */
inline constexpr size_t kBusCount = 3;
/** The source samples one 16 byte SPU2 ADPCM block decodes to. */
inline constexpr uint8_t kAdpcmSamples = 28;
/** The bytes of one SPU2 ADPCM block. */
inline constexpr uint32_t kAdpcmBlockBytes = 16;
/** Keeps an SPU RAM address inside the memory and on a block boundary. */
inline constexpr uint32_t kSpuAddrMask = 0x1ffff0u;
/** The pitch that plays one source sample per output frame. */
inline constexpr uint32_t kPhaseOne = 4096u;
/** The mask of the attack rate field of the first ADSR register. */
inline constexpr uint16_t kAttackMask = 0x7fu;
/** The mask of the release rate field of the second ADSR register. */
inline constexpr uint16_t kReleaseRateMask = 0x1fu;
/** The shift of the attack rate field in the first ADSR register. */
inline constexpr unsigned kAttackShift = 8;
/** The frames of the shortest release and the frames each rate step adds. */
inline constexpr float kReleaseBaseFrames = 64.0f, kReleaseStepFrames = 256.0f;
/** The frames each attack rate step adds. */
inline constexpr float kAttackStepFrames = 4.0f;
/** The block flags: the end of the sample, repeat at the end and the loop point. */
inline constexpr uint8_t kBlockEnd = 1u, kBlockRepeat = 2u, kBlockLoopStart = 4u;

/** Where one SPU2 voice stands: its block, its place in it, its envelope and its key events. */
struct VoiceCursor {
    bool playing = false;
    bool releasing = false;
    bool end_after_block = false;
    uint64_t seen_on_seq = 0;
    uint64_t seen_off_seq = 0;
    uint32_t cur_addr = 0;
    uint32_t next_addr = 0;
    uint32_t lsa = 0;
    uint8_t sample_idx = kAdpcmSamples;
    uint32_t phase = 0;
    float env = 0.0f;
};

/** The attack rate of a voice, zero for an instant attack. */
template <class Regs> uint16_t attack_rate(const Regs &regs) {
    return static_cast<uint16_t>((regs.adsr1 >> kAttackShift) & kAttackMask);
}

/** Starts a voice over on a key on: the address and the envelope reset. */
template <class Regs> void key_on_cursor(VoiceCursor &at, const Regs &regs) {
    at = VoiceCursor{};
    at.seen_on_seq = regs.key_on_seq;
    at.seen_off_seq = regs.key_off_seq;
    at.cur_addr = regs.ssa & kSpuAddrMask;
    at.lsa = regs.lsa_set ? (regs.lsa & kSpuAddrMask) : at.cur_addr;
    at.playing = true;
    at.env = attack_rate(regs) == 0u ? 1.0f : 0.0f;
}

/** Takes up the key events of a voice. True when the voice started over. */
template <class Regs> bool sync_cursor_keys(VoiceCursor &at, const Regs &regs) {
    if (regs.key_on_seq != at.seen_on_seq) {
        key_on_cursor(at, regs);
        return true;
    }
    if (regs.key_off_seq != at.seen_off_seq) {
        at.seen_off_seq = regs.key_off_seq;
        at.releasing = at.releasing || at.playing;
    }
    return false;
}

/** Moves the envelope one frame. False when the release finished and the voice stopped. */
template <class Regs> bool step_envelope(VoiceCursor &at, const Regs &regs) {
    if (at.releasing) {
        const auto rate = static_cast<float>(regs.adsr2 & kReleaseRateMask);
        at.env -= 1.0f / (kReleaseBaseFrames + rate * kReleaseStepFrames);
        if (at.env <= 0.0f) {
            at.env = 0.0f;
            at.playing = false;
            at.releasing = false;
            return false;
        }
    } else if (at.env < 1.0f) {
        const float attack =
            std::max(1.0f, static_cast<float>(attack_rate(regs)) * kAttackStepFrames);
        at.env = std::min(1.0f, at.env + 1.0f / attack);
    }
    return true;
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
            at.releasing = false;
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
