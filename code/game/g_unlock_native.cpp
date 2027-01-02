// SPDX-License-Identifier: GPL-3.0-or-later
// What the players have unlocked: the characters, the levels, the bot sets and the challenges. Each
// one has a rule in the table of the game, and the rules look at the current statistics.
#include "g_unlock_native.h"
#include "g_signon_native.h"
#include <algorithm>
#include <array>
#include <span>

namespace {
/** What a rule asks for. */
enum RuleKind : uint32_t {
    kNever,
    kAlways,
    kLevelTime,
    kFirstStories,
    kSecondStories,
    kThirdStories,
    kChallengeScore
};
/** How a rule compares a time or a score with its limit. */
enum Comparison : uint32_t { kAtMost, kAtLeast, kAny };

/** One rule of the table. A level stands above its difficulty in the subject. */
struct UnlockRule {
    uint32_t kind, subject, comparison;
    int32_t limit;
};
constexpr uint32_t kLevelShift = 16, kDifficultyMask = 0xffff;

/** The characters that the table has a rule for. */
constexpr uint32_t kCharacters = 80;
/** The table: a rule for each character, and behind them the others in this order. */
enum Rule : uint32_t {
    kDuckman = kCharacters,
    kRobofish,
    kImpersonator,
    kGingerbread,
    kFunBunny,
    kStory123,
    kStory456,
    kStory789,
    kGraveyard,
    kSite,
    kStreets,
    kLab,
    kBank,
    kSpaceship,
    kMall,
    kCompound,
    kFuture,
    kBotSet1,
    kBotSet2,
    kBotSet3,
    kBotSet4,
    kBotSet5,
    kBotSet6,
    kBotSet7,
    kChallengeMode
};

/** The cheats of the developers, each of which opens one group. */
enum OpenAll : uint32_t { kOpenStory, kOpenPlayable, kOpenCharacters };

/** A thing of the game by its number, and its rule. */
struct Lock {
    uint32_t number, rule;
};
/** The characters that only the computer plays, until their own rule is met. */
constexpr std::array<Lock, 5> kBotCharacters = {
    {{20, kDuckman}, {24, kRobofish}, {21, kImpersonator}, {22, kGingerbread}, {23, kFunBunny}}};
/** The levels of the story that wait for a group of stories. */
constexpr std::array<Lock, 6> kLateStories = {{{2, kStory123},
                                               {5, kStory123},
                                               {9, kStory123},
                                               {8, kStory456},
                                               {24, kStory456},
                                               {27, kStory456}}};
/** The levels of the story. The late ones wait as above. */
constexpr std::array<uint32_t, 9> kStoryLevels = {2, 5, 8, 9, 14, 21, 23, 24, 27};
/** The levels that are always open. */
constexpr std::array<uint32_t, 3> kOpenLevels = {26, 100, 103};
/** The other levels. */
constexpr std::array<Lock, 10> kLockedLevels = {{{105, kStory789},
                                                 {16, kGraveyard},
                                                 {13, kSite},
                                                 {11, kStreets},
                                                 {22, kLab},
                                                 {15, kBank},
                                                 {17, kSpaceship},
                                                 {18, kMall},
                                                 {10, kCompound},
                                                 {12, kFuture}}};

/** The bot sets of the game: where their table starts in the presets, and the places of one. */
constexpr uint32_t kBotSets = 8, kBotSetOffset = 396, kBotSetWords = 11, kBotSetBots = 10;

/** A group of stories, and the table that gives each one its level. */
constexpr uint32_t kStoriesInGroup = 3;
constexpr uint32_t kStoryBytes = 8, kStoryLevelOffset = 2;
constexpr uint32_t kEarlyStoryBytes = 12, kEarlyStoryLevelOffset = 4;

/** The challenges come in sets of three, and the first sets are open. */
constexpr uint32_t kChallengesInSet = 3, kOpenSets = 3, kSetsBehind = 2;

/** The rules of a set that all have to be met stand behind their count. */
constexpr uint32_t kSetRulesOffset = 4;

/** Finds the rule of a thing by its number, or null for a thing without one. */
const Lock *lock_of(std::span<const Lock> locks, uint32_t number) {
    const auto found = std::ranges::find(locks, number, &Lock::number);
    return found != locks.end() ? &*found : nullptr;
}

/** Tells whether a value is there and passes the limit of a rule. */
bool passes(const UnlockRule &rule, int32_t value) {
    if (!value) {
        return false;
    }
    switch (rule.comparison) {
    case kAtMost:
        return value <= rule.limit;
    case kAtLeast:
        return value >= rule.limit;
    default:
        return rule.comparison == kAny;
    }
}

/** The rules over the statistics of whoever plays. */
class Unlocks {
  public:
    explicit Unlocks(const GuestCall &call) : c_(call) {}

    /** Tells whether the players meet a rule. Levels count alone or with a second player. */
    bool met(const UnlockRule &rule, bool coop) const {
        if (rule.kind != kNever && c_.word(c_.globals.val1)) {
            return true;
        }
        switch (rule.kind) {
        case kAlways:
            return true;
        case kLevelTime:
            return level_met(rule, coop);
        case kFirstStories:
        case kSecondStories:
        case kThirdStories:
            return stories_met(rule.kind - kFirstStories, coop);
        case kChallengeScore:
            return passes(rule, score(rule.subject));
        default:
            return false;
        }
    }
    bool met(uint32_t rule, bool coop = false) const {
        return met(rule_at(rule), coop);
    }
    /** Tells whether a cheat opens a rule that is not closed for good. */
    bool opened(uint32_t rule, OpenAll cheat) const {
        return rule_at(rule).kind != kNever && cheat_on(cheat);
    }
    bool playable(uint32_t character) const {
        return opened(character, kOpenPlayable) || met(character);
    }
    bool character(uint32_t number) const {
        if (opened(number, kOpenCharacters)) {
            return true;
        }
        if (const Lock *const lock = lock_of(kBotCharacters, number)) {
            return met(lock->rule);
        }
        return in_open_bot_set(number) || playable(number);
    }
    bool story(uint32_t level, bool coop) const {
        const Lock *const lock = lock_of(kLateStories, level);
        return cheat_on(kOpenStory) || !lock || met(lock->rule, coop);
    }
    bool level(uint32_t number) const {
        if (std::ranges::find(kStoryLevels, number) != kStoryLevels.end()) {
            return story(number, false);
        }
        if (std::ranges::find(kOpenLevels, number) != kOpenLevels.end()) {
            return true;
        }
        const Lock *const lock = lock_of(kLockedLevels, number);
        return lock && met(lock->rule);
    }
    bool bot_set(uint32_t set) const {
        const bool locked = set > 0 && set < kBotSets;
        return locked ? met(kBotSet1 + set - 1) : set == 0;
    }
    bool challenge(uint32_t number) const {
        if (number % kChallengesInSet != 0) {
            return score(number - 1) != 0;
        }
        const uint32_t set = number / kChallengesInSet;
        uint32_t finished = 0;
        for (uint32_t i = 0; i < set; ++i) {
            finished += score(i * kChallengesInSet + kChallengesInSet - 1) != 0;
        }
        return set < kOpenSets || finished >= set - kSetsBehind;
    }

  private:
    const UnlockRule &rule_at(uint32_t rule) const {
        return *c_.memory<UnlockRule>(c_.globals.unlock_playable_chrs +
                                      rule * uint32_t{sizeof(UnlockRule)});
    }
    bool cheat_on(OpenAll cheat) const {
        return *c_.memory<uint8_t>(c_.globals.pcarray + cheat) != 0;
    }
    /** The score of a challenge, whose number the game does not check. */
    int32_t score(uint32_t challenge) const {
        return challenge < kChallengeRecords ? current_stats(c_).challenges[challenge].score : 0;
    }
    /** The times of a level in each difficulty. */
    std::span<const uint32_t, kDifficulties> times(uint32_t level, bool coop) const {
        const LevelRecord &record = current_stats(c_).levels[std::min(level, kLevelRecords - 1)];
        return coop ? record.coop : record.solo;
    }
    bool level_met(const UnlockRule &rule, bool coop) const {
        const uint32_t difficulty = rule.subject & kDifficultyMask;
        const auto cleared = times(rule.subject >> kLevelShift, coop);
        if (rule.comparison != kAny) {
            return difficulty < kDifficulties &&
                   passes(rule, static_cast<int32_t>(cleared[difficulty]));
        }
        // A harder difficulty counts for the easier ones.
        return std::ranges::any_of(cleared.subspan(std::min(difficulty, kDifficulties)),
                                   [](uint32_t time) { return time != 0; });
    }
    /** The level of a story. The first American release lays the table out in words. */
    uint32_t story_level(uint32_t story) const {
        const uint32_t table = c_.globals.storydata;
        if (c_.globals.earlyUS) {
            return c_.word(table + story * kEarlyStoryBytes + kEarlyStoryLevelOffset);
        }
        return *c_.memory<uint16_t>(table + story * kStoryBytes + kStoryLevelOffset);
    }
    /** Tells whether every story of a group is cleared in any difficulty. */
    bool stories_met(uint32_t group, bool coop) const {
        for (uint32_t i = 0; i < kStoriesInGroup; ++i) {
            const auto cleared = times(story_level(group * kStoriesInGroup + i), coop);
            if (std::ranges::all_of(cleared, [](uint32_t time) { return time == 0; })) {
                return false;
            }
        }
        return true;
    }
    bool in_open_bot_set(uint32_t character) const {
        for (uint32_t set = 0; set < kBotSets; ++set) {
            const std::span bots(c_.memory<uint32_t>(c_.globals.chrpresets + kBotSetOffset +
                                                         set * kBotSetWords * kWordBytes,
                                                     kBotSetBots),
                                 kBotSetBots);
            if (std::ranges::find(bots, character) != bots.end() && bot_set(set)) {
                return true;
            }
        }
        return false;
    }

    const GuestCall &c_;
};
} // namespace

/** Tells whether a character is playable or unlocked. */
void UnlockUnit::chrPlayable() {
    result(int32_t{Unlocks(*this).playable(arg(0))});
}

/** Tells whether a character is in the lists of characters. */
void UnlockUnit::chrAvail() {
    result(int32_t{Unlocks(*this).character(arg(0))});
}

/** Tells whether a level of the story is open. */
void UnlockUnit::levelAvailSTORY() {
    result(int32_t{Unlocks(*this).story(arg(0), arg(1) != 0)});
}

/** Tells whether a level is open. */
void UnlockUnit::levelAvail() {
    result(int32_t{Unlocks(*this).level(arg(0))});
}

/** Tells whether a bot set is open. */
void UnlockUnit::botsetAvail() {
    result(int32_t{Unlocks(*this).bot_set(arg(0))});
}

/** Tells whether challenge mode is unlocked. */
void UnlockUnit::challengeModeAvail() {
    result(int32_t{Unlocks(*this).met(kChallengeMode)});
}

/** Tells whether a challenge is open. */
void UnlockUnit::challengeAvail() {
    result(int32_t{Unlocks(*this).challenge(arg(0))});
}

/** Tells whether the players meet every rule of a set. */
void UnlockUnit::unlockedset() {
    const auto count = static_cast<uint32_t>(std::max(sword(arg(0)), 0));
    const std::span rules(memory<UnlockRule>(arg(0) + kSetRulesOffset, count), count);
    const Unlocks unlocks(*this);
    result(int32_t{std::ranges::all_of(
        rules, [&](const UnlockRule &rule) { return unlocks.met(rule, false); })});
}

/** Tells whether the players meet a rule. */
void UnlockUnit::unlockedEx() {
    result(int32_t{Unlocks(*this).met(*memory<UnlockRule>(arg(0)), arg(1) != 0)});
}
