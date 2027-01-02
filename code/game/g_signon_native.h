// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"
extern "C" {
#include "g_session.h"
#include "g_stats.h"
}
#include "g_mcard_native.h"

/** The levels of difficulty, which each have a best time. */
constexpr uint32_t kDifficulties = 3;
/** The file with the profiles of a card: a header of four words and sixteen profiles, and what
 *  every save file adds. */
constexpr uint32_t kProfilePayloadBytes = 0xb790;
constexpr uint32_t kProfileFileBytes = kProfilePayloadBytes + kSaveExtraBytes;

/** What a profile did in a level. A time of zero means that it never cleared it. */
struct LevelRecord {
    int32_t story_count, story_time;
    /** The best times of each difficulty, alone and with a second player. */
    uint32_t solo[kDifficulties], coop[kDifficulties];
    int32_t other_count;
};
/** How often a profile won a challenge, and its best score. Zero stands for none. */
struct ChallengeRecord {
    int32_t wins, score;
};
constexpr uint32_t kCharacterCounts = 80, kLevelRecords = 30, kChallengeRecords = 27,
                   kLifeRecords = 3;
/** The statistics of a profile, as Signon holds them. */
struct ProfileStats {
    int32_t characters[kCharacterCounts];
    LevelRecord levels[kLevelRecords];
    ChallengeRecord challenges[kChallengeRecords];
    /** The story, the arcade and the challenges. */
    LifeStats lives[kLifeRecords];
};
static_assert(sizeof(ProfileStats) == sizeof(Signon::stats));

/** The native functions of game/signon.c, which are all that the game calls. */
struct SignonUnit : GuestCall {
    void playerprefsNew();
    void statsCombine();
    void statsGet();
    void statsGetPlayer();
    void statsNew();
    void settingsGet();
    void settingsNew();
    void signonFileGetFree();
    void signonGetFree();
    void signonMakeFileId();
    void signonNew();
    void signonFileGetName();
    void signonGetName();
    void signonCheckSlot();
    void signonAddFile();
    void signonFileCount();
    void signonFileDelete();
    void signonFileSize();
    void signonDelete();
    void signonCount();
    void signonMemCount();
    void signonSet();
    void signonMake();
    void signonGet();
};

/** The statistics that the unlocks look at. */
const ProfileStats &current_stats(const GuestCall &call);
