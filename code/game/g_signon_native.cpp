// SPDX-License-Identifier: GPL-3.0-or-later
// The profiles of the players: the list in memory, the list of a save file, who plays as which one,
// and the statistics that the unlocks look at.
#include "g_signon_native.h"
extern "C" {
#include "g_environment.h"
}
#include "g_challenge_native.h"
#include "g_guest_loop.h"
#include "g_mem_native.h"
#include "sys/sys_controls.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <span>
#include <string>
#include <string_view>

namespace {
/** The profiles in memory and in a save file, and the players that can have one. */
constexpr uint32_t kProfiles = 144, kFileProfiles = 16, kPlayers = 4;
constexpr int32_t kNoProfile = -1;
constexpr uint32_t kProfileBytes = sizeof(Signon);
/** The words in front of the profiles of a save file. The second one is its id. */
constexpr uint32_t kFileHeaderBytes = 16;

/** The control options of a profile, and the two bits the host decides. */
constexpr uint16_t kControlInvertLook = 1;
constexpr uint16_t kControlLookAhead = 8;

/** The buttons of a profile that a new one sets. */
constexpr size_t kButtons = 18;
/** The choices of a profile. */
struct Preferences {
    int16_t preset;
    uint16_t controls;
    int32_t buttons[kButtons];
    /** Keeps what it has in a new profile, as in the game. */
    int32_t last_button;
    int32_t team, character, weapon_change, handicap;
};
static_assert(sizeof(Preferences) == SignonPreferenceBytes);

/** What a new profile starts with. */
constexpr uint16_t kNewControls = 0xfd;
constexpr std::array<int32_t, kButtons> kNewButtons = {2,     8, 64, 16, 1, 4096, 16384, 4, 8192,
                                                       32768, 1, 0,  3,  2, 1,    0,     3, 2};
constexpr int32_t kNewWeaponChange = 2, kNewHandicap = 3;

/** The card and the save file that a profile belongs to. */
struct ProfileSource {
    int32_t card;
    uint32_t file;
};
/** The card of a profile that no save holds yet. */
constexpr int32_t kUnsaved = -1;
constexpr uint32_t kSourceWords = kProfiles * 2;
static_assert(static_cast<size_t>(kSourceWords) * kWordBytes == kProfiles * sizeof(ProfileSource));

/** The flag of a match that plays a demo, which has statistics of its own. */
constexpr uint32_t kDemoFlag = 0x2000;
/** How a challenge compares two scores: up to this rule the lower one is better, and from the other
 *  two the higher one. The rule between them keeps the score that stands. */
constexpr uint32_t kLastLowerRule = 1, kFirstHigherRule = 3, kLastHigherRule = 4;
constexpr uint32_t kScoreRuleOffset = 12;

/** The id of a save file: the tick in its second above the low bits of the clock. */
constexpr int32_t kTicksPerId = 60;
constexpr uint32_t kIdClockBits = 26, kIdClockMask = (1u << kIdClockBits) - 1;

constexpr uint32_t kSmallFrameBytes = 16;

/** The profiles in memory. */
std::span<Signon> profiles(const GuestCall &c) {
    return {c.memory<Signon>(c.word(c.globals.signonarray), kProfiles), kProfiles};
}

/** The profiles of a save file, from its first one on. */
std::span<Signon> file_profiles(const GuestCall &c, uint32_t first) {
    return {c.memory<Signon>(first, kFileProfiles), kFileProfiles};
}

/** Where each profile in memory comes from. */
std::span<ProfileSource> sources(const GuestCall &c) {
    return {c.memory<ProfileSource>(c.globals.signoninfo, kProfiles), kProfiles};
}

/** The profile of a player, or a number below zero for none. */
int32_t player_profile(const GuestCall &c, uint32_t player) {
    return c.sword(c.globals.playersignon + player * kWordBytes);
}

/** The guest address of a part of a profile. */
uint32_t profile_part(const GuestCall &c, int32_t profile, size_t offset) {
    return c.word(c.globals.signonarray) + static_cast<uint32_t>(profile) * kProfileBytes +
           static_cast<uint32_t>(offset);
}

/** The statistics at a guest address. */
ProfileStats &stats_at(const GuestCall &c, uint32_t address) {
    return *c.memory<ProfileStats>(address);
}

/** The choices of a profile. */
Preferences &preferences_of(Signon &profile) {
    return reinterpret_cast<Preferences &>(profile.preferences);
}

/** The name of a profile, which ends in its field. */
std::string_view name_of(const Signon &profile) {
    const auto *const end = std::ranges::find(profile.name, uint8_t{0});
    return {reinterpret_cast<const char *>(profile.name), static_cast<size_t>(end - profile.name)};
}

/** The used profiles of a list, which ends at the first one without a name. */
uint32_t count_of(std::span<const Signon> list) {
    const auto end =
        std::ranges::find_if(list, [](const Signon &profile) { return profile.name[0] == 0; });
    return static_cast<uint32_t>(end - list.begin());
}

/** The place for a new profile, or nothing in a full list. */
int32_t free_place(std::span<const Signon> list) {
    const uint32_t count = count_of(list);
    return count < list.size() ? static_cast<int32_t>(count) : kNoProfile;
}

/** Finds a profile of a list by its name. */
int32_t find_name(std::span<const Signon> list, std::string_view name) {
    const auto found = std::ranges::find(list, name, name_of);
    return found != list.end() ? static_cast<int32_t>(found - list.begin()) : kNoProfile;
}

/** Moves the later entries of a list over one of them. The last one stays twice. */
template <class Entry> void close_gap(std::span<Entry> list, uint32_t at) {
    const auto gap = list.begin() + static_cast<std::ptrdiff_t>(at);
    std::copy(std::next(gap), list.end(), gap);
}

/** Gives a player a profile. A sign on also takes the host control choices: the host alone inverts
 *  the look, so the guest bit is cleared, and Auto Lookahead follows its setting. */
void sign_on(GuestCall &c, uint32_t player, int32_t profile) {
    c.slot(c.globals.playersignon + player * kWordBytes) = static_cast<uint32_t>(profile);
    if (profile < 0 || profile >= static_cast<int32_t>(kProfiles)) {
        return;
    }
    Preferences &preferences = preferences_of(profiles(c)[static_cast<size_t>(profile)]);
    dfs_controlFlag(&preferences.controls, kControlInvertLook, 0);
    dfs_controlFlag(&preferences.controls, kControlLookAhead, g_auto_lookahead ? 1 : 0);
}

/** Takes a profile out of the list in memory and moves the players of the later ones along. */
void remove_profile(GuestCall &c, uint32_t at) {
    const auto gone = static_cast<int32_t>(at);
    for (uint32_t player = 0; player < kPlayers; ++player) {
        const int32_t profile = player_profile(c, player);
        if (profile == gone) {
            sign_on(c, player, kNoProfile);
        } else if (profile > gone) {
            sign_on(c, player, profile - 1);
        }
    }
    close_gap(profiles(c), at);
    close_gap(sources(c), at);
    profiles(c).back().name[0] = 0;
}

/** Drops the profiles that came from another file in the same card slot. */
void drop_strangers(GuestCall &c, const ProfileSource &kept) {
    for (uint32_t i = 0; i < count_of(profiles(c));) {
        const ProfileSource &source = sources(c)[i];
        if (source.card == kept.card && source.file != kept.file) {
            remove_profile(c, i);
        } else {
            ++i;
        }
    }
}

/** Ties a profile of a save file to its card, or copies it to a free place when there is one. */
void add_profile(const GuestCall &c, const Signon &profile, const ProfileSource &from) {
    const auto list = profiles(c);
    const auto source = sources(c);
    const uint32_t count = count_of(list);
    for (uint32_t i = 0; i < count; ++i) {
        if (name_of(list[i]) == name_of(profile) && source[i].file == from.file) {
            source[i].card = from.card;
            return;
        }
    }
    if (count < list.size()) {
        list[count] = profile;
        source[count] = from;
    }
}

/** Gives a profile the choices of a new one. */
void reset_preferences(Preferences &p) {
    p.preset = 0;
    p.controls = kNewControls;
    std::ranges::copy(kNewButtons, p.buttons);
    p.team = 0;
    p.character = 0;
    p.weapon_change = kNewWeaponChange;
    p.handicap = kNewHandicap;
}

/** Empties the statistics of a profile. */
void reset_stats(ProfileStats &stats) {
    stats = {};
    for (LifeStats &life : stats.lives) {
        dfs_lifeReset(&life);
    }
}

/** Keeps the shorter time of each difficulty. Zero is no time. */
void take_best(uint32_t (&best)[kDifficulties], const uint32_t (&times)[kDifficulties]) {
    for (size_t i = 0; i < kDifficulties; ++i) {
        const bool better = !best[i] || times[i] < best[i];
        if (times[i] && better) {
            best[i] = times[i];
        }
    }
}

/** Adds a level of one profile to the sum of all. */
void add_level(LevelRecord &sum, const LevelRecord &level) {
    sum.story_count += level.story_count;
    sum.other_count += level.other_count;
    sum.story_time += level.story_time;
    take_best(sum.solo, level.solo);
    take_best(sum.coop, level.coop);
}

/** The better of two scores by the rule of a challenge. */
int32_t better_score(uint32_t rule, int32_t held, int32_t score) {
    if (rule <= kLastLowerRule) {
        return std::min(held, score);
    }
    const bool higher = rule >= kFirstHigherRule && rule <= kLastHigherRule;
    return higher ? std::max(held, score) : held;
}

/** Adds a challenge of one profile to the sum of all. */
void add_challenge(const GuestCall &c, uint32_t challenge, ChallengeRecord &sum,
                   const ChallengeRecord &record) {
    if (!sum.wins) {
        sum.score = record.score;
    } else if (record.wins) {
        const uint32_t condition = ChallengeUnit{c}.scoreCondition(challenge);
        sum.score = better_score(c.word(condition + kScoreRuleOffset), sum.score, record.score);
    }
    sum.wins += record.wins;
}

/** Adds the statistics of one profile to the sum of all. */
void add_stats(const GuestCall &c, ProfileStats &sum, const ProfileStats &stats) {
    for (size_t i = 0; i < std::size(sum.characters); ++i) {
        sum.characters[i] += stats.characters[i];
    }
    for (size_t i = 0; i < kLevelRecords; ++i) {
        add_level(sum.levels[i], stats.levels[i]);
    }
    for (uint32_t i = 0; i < kChallengeRecords; ++i) {
        add_challenge(c, i, sum.challenges[i], stats.challenges[i]);
    }
}

/** The statistics of a player by their guest address, or the shared ones in a demo and for a
 *  player without a profile. */
uint32_t player_stats(const GuestCall &c, uint32_t player) {
    const int32_t profile = player_profile(c, player);
    if ((c.param(kParamFlagsIndex) & kDemoFlag) || profile < 0) {
        return c.globals.multiplayer_gamestatus;
    }
    return profile_part(c, profile, offsetof(Signon, stats));
}
} // namespace

const ProfileStats &current_stats(const GuestCall &call) {
    return stats_at(call, call.word(call.globals.curgamestatus));
}

/** Fills the choices of a new profile. */
void SignonUnit::playerprefsNew() {
    reset_preferences(*memory<Preferences>(arg(0)));
}

/** Makes the statistics of whoever plays the current ones, and the sum of them for a team. */
void SignonUnit::statsCombine() {
    const uint32_t shared = globals.multiplayer_gamestatus;
    uint32_t &current = slot(globals.curgamestatus);
    if (param(kParamFlagsIndex) & kDemoFlag) {
        reset_stats(stats_at(*this, shared));
        current = shared;
        return;
    }
    if (sarg(0) < 2) {
        current = player_stats(*this, 0);
        if (current == shared) {
            return;
        }
    } else {
        ProfileStats &sum = stats_at(*this, shared);
        sum = {};
        for (uint32_t player = 0; player < arg(0); ++player) {
            const uint32_t stats =
                profile_part(*this, player_profile(*this, player), offsetof(Signon, stats));
            add_stats(*this, sum, stats_at(*this, stats));
        }
        current = shared;
    }
    nestedCall(globals.cheatsUpdate, kSmallFrameBytes, {});
}

/** Returns the current game status word. */
void SignonUnit::statsGet() {
    result(word(globals.curgamestatus));
}

/** Returns the statistics of a player. */
void SignonUnit::statsGetPlayer() {
    result(player_stats(*this, arg(0)));
}

/** Empties a block of statistics. */
void SignonUnit::statsNew() {
    reset_stats(stats_at(*this, arg(0)));
}

/** Returns the settings record of the current signon. */
void SignonUnit::settingsGet() {
    result(profile_part(*this, player_profile(*this, 0), offsetof(Signon, settings)));
}

/** Clears a new settings pointer. */
void SignonUnit::settingsNew() {
    slot(arg(0)) = 0;
}

/** Finds the first free signon slot of a file. */
void SignonUnit::signonFileGetFree() {
    result(free_place(file_profiles(*this, arg(0))));
}

/** Finds the first free signon slot of the live table. */
void SignonUnit::signonGetFree() {
    result(free_place(profiles(*this)));
}

/** Makes an id for a new save file from the clock and the tick. */
void SignonUnit::signonMakeFileId() {
    const auto tick = static_cast<uint32_t>(sword(globals.tickframenum) % kTicksPerId);
    const uint32_t clock = nestedCall(globals.rtcGetTime, kSmallFrameBytes, {});
    result((clock & kIdClockMask) | tick << kIdClockBits);
}

/** Makes a new profile and returns its place, or minus one in a full list. */
void SignonUnit::signonNew() {
    const int32_t at = free_place(profiles(*this));
    if (at >= 0) {
        const auto place = static_cast<size_t>(at);
        Signon &profile = profiles(*this)[place];
        const std::string name = text(arg(0), SignonNameBytes - 1);
        std::ranges::copy(name, profile.name);
        profile.name[name.size()] = 0;
        reset_preferences(preferences_of(profile));
        profile.settings = 0;
        reset_stats(stats_at(*this, profile_part(*this, at, offsetof(Signon, stats))));
        sources(*this)[place] = {kUnsaved, 0};
    }
    result(at);
}

/** Finds a profile of a save file by its name. */
void SignonUnit::signonFileGetName() {
    result(find_name(file_profiles(*this, arg(0)), text(arg(1), SignonNameBytes)));
}

/** Finds a profile in memory by its name. */
void SignonUnit::signonGetName() {
    const auto list = profiles(*this);
    result(find_name(list.first(count_of(list)), text(arg(0), SignonNameBytes)));
}

/** Drops the profiles of another file in the card slot of a save file. */
void SignonUnit::signonCheckSlot() {
    drop_strangers(*this, {sarg(1), word(arg(0) + kWordBytes)});
}

/** Takes the profiles of a loaded save file into memory. */
void SignonUnit::signonAddFile() {
    const ProfileSource from{sarg(1), word(arg(0) + kWordBytes)};
    drop_strangers(*this, from);
    const auto file = file_profiles(*this, arg(0) + kFileHeaderBytes);
    for (const Signon &profile : file.first(count_of(file))) {
        add_profile(*this, profile, from);
    }
}

/** Counts the used signon slots of a file. */
void SignonUnit::signonFileCount() {
    result(count_of(file_profiles(*this, arg(0))));
}

/** Takes a profile out of a save file. */
void SignonUnit::signonFileDelete() {
    const auto list = file_profiles(*this, arg(0));
    close_gap(list, std::min(arg(1), kFileProfiles - 1));
    list.back().name[0] = 0;
}

/** Returns the size of a signon file on the memory card. */
void SignonUnit::signonFileSize() {
    result(kProfileFileBytes);
}

/** Takes a profile out of memory. */
void SignonUnit::signonDelete() {
    remove_profile(*this, arg(0));
}

/** Counts the used signon slots of the live table. */
void SignonUnit::signonCount() {
    result(count_of(profiles(*this)));
}

/** Counts the memory profiles of the live signon table. */
void SignonUnit::signonMemCount() {
    result(dfs_memoryProfiles(guest_loop(*this), profiles(*this).data(),
                              memory<uint32_t>(globals.signoninfo, kSourceWords)));
}

/** Stores the signon slot of a player. */
void SignonUnit::signonSet() {
    sign_on(*this, arg(0), sarg(1));
}

/** Makes an empty list of profiles at boot. Nobody plays as one yet. */
void SignonUnit::signonMake() {
    constexpr uint32_t bytes = kProfiles * kProfileBytes;
    const uint32_t list = take_memory(*this, bytes, Arenas::Eternal);
    slot(globals.signonarray) = list;
    std::ranges::fill_n(memory<uint8_t>(list, bytes), bytes, uint8_t{0});
    for (uint32_t player = 0; player < kPlayers; ++player) {
        sign_on(*this, player, kNoProfile);
    }
    slot(globals.curgamestatus) = 0;
}

/** Returns the signon slot of a player. */
void SignonUnit::signonGet() {
    result(player_profile(*this, arg(0)));
}
