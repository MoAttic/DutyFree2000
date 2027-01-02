// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"
#include <cstddef>
#include <optional>
#include <span>

/** The most letters of a name in a pack of the disc. */
constexpr uint32_t kPackNameLetters = 48;

/** One registered pack of the disc as it lies in guest memory. */
struct PackFile {
    int32_t handle; /**< -1 for a pack held in memory. */
    int32_t sector; /**< Where it starts on the disc. */
    int32_t size;   /**< Bytes of the whole pack. */
    int32_t count;  /**< Entries of its directory. */
    uint32_t mem;   /**< The whole pack in guest memory, or zero for one read from the disc. */
    uint32_t entries;
};

/** One file in the directory of a pack. */
struct PackEntry {
    char name[kPackNameLetters];
    int32_t off;      /**< From the start of the pack. */
    int32_t size;     /**< Of the file once unpacked. */
    int32_t inflated; /**< The compressed size, or zero for a stored file. */
};

/** The bytes of the two records as the disc and the guest lay them out. */
constexpr size_t kPackFileBytes = 24;
constexpr size_t kPackEntryBytes = 60;
static_assert(sizeof(PackFile) == kPackFileBytes, "pack layout");
static_assert(sizeof(PackEntry) == kPackEntryBytes, "entry layout");

/** The native functions of file/file.c. */
struct FileUnit : GuestCall {
    void fileLoadCD();
    void packfileLoad();
    void packfileSeek();
    void fileGetMem();
    void pause();
    void fileGetSector();
    void fileSize();
    void fileLoad();
    void fileLoadTo();
    void fileSave();
    void fileCopy();
    void packfileMake();
    void packfileRestart();
    void packfileReset();
    void packfileEnd();
};

/** The file of the host for a name in guest memory, or nothing when the host brings none. */
std::optional<std::span<const uint8_t>> host_file(const GuestCall &call, uint32_t name);

/** The sector of the disc where a packed file starts, or zero when no pack holds it. */
int32_t file_sector(GuestCall &call, uint32_t name);
/** Bytes that a file needs, or -1 when neither the host nor a pack has it. A compressed file needs
 *  room to inflate in besides its own size. */
int32_t file_size(GuestCall &call, uint32_t name);
/** Takes a buffer for a file, fills it and writes the size to a guest word unless that is zero.
 *  Returns the buffer, or zero for a file of no bytes. */
uint32_t file_load(GuestCall &call, uint32_t name, uint32_t pool, uint32_t size_word);
/** Fills a buffer of some room with a file and returns how many bytes it has. */
int32_t file_load_to(GuestCall &call, uint32_t name, uint32_t to, uint32_t room);
