// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"
#include <string>
#include <string_view>

/** The cards that the game looks for: four slots on each of two ports. */
constexpr uint32_t kCardSlots = 8, kCardSlotsPerPort = 4,
                   kCardPorts = kCardSlots / kCardSlotsPerPort;

/** What the game knows about a slot. */
enum CardKind : uint32_t {
    kCardAbsent = 0,
    /** To be looked at, and still this when nothing is in the slot. */
    kCardUnknown = 1,
    /** In line for a look of the card chooser. */
    kCardInLine = 2,
    kCardFormatted = 4,
    kCardUnformatted = 5
};

/** The answer of a card command, and zero while it runs. */
enum CardResult : uint32_t {
    kResultNone = 0,
    kResultDone = 1,
    kResultShort = 2,
    kResultFailed = 3,
    kResultNoCard = 4,
    kResultMissing = 5,
    kResultUnformatted = 6,
    kResultFull = 7
};

/** The two saves of the game. Each one has a folder and an icon of its own. */
enum SaveKind : uint32_t { kOptionsSave = 0, kMapsSave = 1, kSaveKinds = 2 };

/** The bytes that a save file has besides its payload: a version in front and a checksum behind. */
constexpr uint32_t kSaveExtraBytes = 8;

/** One piece of a file on a card and the guest memory on the other side. */
struct CardTransfer {
    std::string_view name;
    uint32_t buffer;
    int32_t length, seek;
};

/** The native functions of mcard/mcard.c, which are all that the game calls. */
struct McardUnit : GuestCall {
    void mcardIconClusters();
    void mcardMake();
    void mcardReset();
    void mcardEnd();
    void mcardTick();
    void mcardCheckCards();
    void mcardSelectCard();
    void mcardFormat();
    void mcardGetEntSpace();
    void mcardMkdir();
    void mcardCheckDir();
    void mcardFileExists();
    void mcardFileRead();
    void mcardFileWrite();
    void mcardGetResult();
    void memcardFileSize();
    void memcardFileAlloc();
    void memcardFileMakeCRC();
    void memcardFileCheck();
};

/** The folder of a save on a card, with the slash in front. */
std::string_view save_folder(const GuestCall &call, uint32_t kind);
/** Clusters that the icon files of a save take. */
int32_t mcard_icon_clusters(const GuestCall &call, uint32_t kind);
/** The answer of the last command. */
uint32_t mcard_result(const GuestCall &call);

/** Names the slot that the commands after this one act on. */
void mcard_select(GuestCall &call, uint32_t port, uint32_t slot);
/** Starts a look at every slot that the kinds call unknown. The kinds, the free clusters and the
 *  states are guest arrays of one word for each slot, and zero leaves out the last two. */
void mcard_check_cards(GuestCall &call, uint32_t kinds, uint32_t frees, uint32_t states);
/** Starts a format of the card. */
void mcard_format(GuestCall &call);
/** Starts a count of the free entries of a folder into a guest word. */
void mcard_count_entries(GuestCall &call, uint32_t path, uint32_t count);
/** Starts to make the folder of a save with its icon files. */
void mcard_make_folder(GuestCall &call, uint32_t kind, bool reuse, bool protect);
/** Starts a look at the folder of a save, which writes the icon files it lacks. */
void mcard_check_folder(GuestCall &call, uint32_t kind);
/** Starts a test whether a file is on the card. */
void mcard_find_file(GuestCall &call, std::string_view name);
/** Starts to read a piece of a file. */
void mcard_read_file(GuestCall &call, const CardTransfer &transfer);
/** Starts to write a piece of a file, which has to be there already or is made. */
void mcard_write_file(GuestCall &call, const CardTransfer &transfer, bool exists);
