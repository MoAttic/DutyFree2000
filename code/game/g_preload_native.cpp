// SPDX-License-Identifier: GPL-3.0-or-later
// file/preload.c: the loads of a level, queued and then run in the order of their sectors on the
// disc. The queues lie in guest memory.
#include "g_preload_native.h"
#include "g_file_native.h"
#include <cstddef>

namespace {
constexpr uint32_t kSlots = 500;
constexpr uint32_t kTextLetters = 256;
constexpr uint32_t kLevelPool = 1;
/** The room that a buffer of the caller is taken to have. */
constexpr uint32_t kCallerRoom = 0x02000000;

/** The kinds of a queued load. */
enum Kind : uint32_t { kFile, kObject, kTextureName, kTextureNumber };

/** One queued load as it lies in guest memory. */
struct Preload {
    uint32_t type, next;
    int32_t sector;
    uint32_t name; /**< The texture number for a load by number. */
    uint32_t arg;  /**< The buffer, or the option words of a texture. */
    uint32_t loaded;
};

/** One load of the second pass. */
struct Pass2 {
    int32_t texnum;
    uint32_t options, slot, next;
};

constexpr size_t kPreloadBytes = 24;
constexpr size_t kPass2Bytes = 16;
static_assert(sizeof(Preload) == kPreloadBytes, "preload layout");
static_assert(sizeof(Pass2) == kPass2Bytes, "second pass layout");

/** The queued load at a guest address. */
Preload &entry(const GuestCall &c, uint32_t at) {
    return *c.memory<Preload>(at);
}

/** The second pass load at a guest address. */
Pass2 &pass2(const GuestCall &c, uint32_t at) {
    return *c.memory<Pass2>(at);
}

/** Links an entry into the list in ascending sector order, before others of its sector. */
void insert(GuestCall &c, uint32_t at) {
    uint32_t &head = c.slot(c.globals.preloadhead);
    if (!head) {
        head = at;
        return;
    }
    Preload &added = entry(c, at);
    if (added.sector <= entry(c, head).sector) {
        added.next = head;
        head = at;
        return;
    }
    uint32_t previous = head;
    uint32_t next = entry(c, previous).next;
    while (next && added.sector > entry(c, next).sector) {
        previous = next;
        next = entry(c, previous).next;
    }
    added.next = next;
    entry(c, previous).next = at;
}

/** Links a load of the second pass in ascending texture number order. */
void insert_pass2(GuestCall &c, uint32_t at) {
    uint32_t &head = c.slot(c.globals.preloadpass2head);
    if (!head) {
        head = at;
        return;
    }
    Pass2 &added = pass2(c, at);
    if (added.texnum <= pass2(c, head).texnum) {
        added.next = head;
        head = at;
        return;
    }
    uint32_t previous = head;
    uint32_t next = pass2(c, previous).next;
    while (next && added.texnum > pass2(c, next).texnum) {
        previous = next;
        next = pass2(c, previous).next;
    }
    added.next = next;
    pass2(c, previous).next = at;
}

/** The guest address of the queued load of a kind and a name or number, or zero. */
uint32_t find(const GuestCall &c, Kind kind, uint32_t sought) {
    const uint32_t used = c.word(c.globals.numpreload);
    const std::string name = kind == kTextureNumber ? std::string() : c.text(sought, kTextLetters);
    for (uint32_t i = 0; i < used && i < kSlots; ++i) {
        const auto at = static_cast<uint32_t>(c.globals.preload + i * sizeof(Preload));
        const Preload &load = entry(c, at);
        if (load.type != kind) {
            continue;
        }
        if (kind == kTextureNumber ? load.name == sought
                                   : c.text(load.name, kTextLetters) == name) {
            return at;
        }
    }
    return 0;
}

/** Queues a load unless one of its kind has the name or number. A file keeps the sector that its
 *  slot held before. */
void add(GuestCall &c, Kind kind, uint32_t name, uint32_t arg) {
    if (find(c, kind, name)) {
        return;
    }
    const uint32_t slot = c.slot(c.globals.numpreload)++;
    const auto at = static_cast<uint32_t>(c.globals.preload + slot * sizeof(Preload));
    Preload &load = entry(c, at);
    load.type = kind;
    if (kind == kObject || kind == kTextureName) {
        load.sector = file_sector(c, name);
    } else if (kind == kTextureNumber) {
        load.sector = 0;
    }
    load.name = name;
    load.arg = arg;
    load.next = 0;
    insert(c, at);
}

/** Runs one queued file or object load. */
void load_file(GuestCall &c, uint32_t at) {
    Preload &load = entry(c, at);
    if (load.arg) {
        load.loaded = static_cast<uint32_t>(file_load_to(c, load.name, load.arg, kCallerRoom));
    } else {
        const auto size_word = static_cast<uint32_t>(at + offsetof(Preload, loaded));
        load.arg = file_load(c, load.name, kLevelPool, size_word);
    }
}
} // namespace

/** Empties the queues. The sectors and links stay. */
void PreloadUnit::preloadReset() {
    auto *slots = memory<Preload>(globals.preload, kSlots);
    for (uint32_t i = 0; i < kSlots; ++i) {
        slots[i].type = 0;
        slots[i].name = 0;
        slots[i].arg = 0;
        slots[i].loaded = 0;
    }
    slot(globals.numpreload) = 0;
    slot(globals.numpreloadpass2) = 0;
    slot(globals.preloadhead) = 0;
    slot(globals.preloadpass2head) = 0;
}

/** Links an entry into the load list. */
void PreloadUnit::preloadInsert() {
    insert(*this, arg(0));
}

/** Queues a file load. */
void PreloadUnit::preloadAddFile() {
    add(*this, kFile, arg(0), arg(1));
}

/** Queues an object file load. */
void PreloadUnit::preloadAddOb() {
    add(*this, kObject, arg(0), arg(1));
}

/** Queues a texture load by file name. */
void PreloadUnit::preloadAddTexName() {
    add(*this, kTextureName, arg(0), arg(1));
}

/** Queues a texture load by number. */
void PreloadUnit::preloadAddTexNum() {
    add(*this, kTextureNumber, arg(0), arg(1));
}

/** Finds a queued file load by name. */
void PreloadUnit::preloadGetFile() {
    result(find(*this, kFile, arg(0)));
}

/** Finds a queued object load by name. */
void PreloadUnit::preloadGetOb() {
    result(find(*this, kObject, arg(0)));
}

/** Finds a queued texture load by name. */
void PreloadUnit::preloadGetTexName() {
    result(find(*this, kTextureName, arg(0)));
}

/** Finds a queued texture load by number. */
void PreloadUnit::preloadGetTexNum() {
    result(find(*this, kTextureNumber, arg(0)));
}

/** Runs every queued load in sector order. Objects then queue their textures for the second
 *  pass. */
void PreloadUnit::preloadExec() {
    for (uint32_t at = word(globals.preloadhead); at; at = entry(*this, at).next) {
        const Preload &load = entry(*this, at);
        const auto loaded = static_cast<uint32_t>(at + offsetof(Preload, loaded));
        switch (load.type) {
        case kFile:
            load_file(*this, at);
            break;
        case kObject:
            load_file(*this, at);
            nestedCall(globals.obPreloadTextures, 0, {load.name});
            break;
        case kTextureName:
            nestedCall(globals.emLoadTextureName, 0, {load.name, load.arg, loaded});
            break;
        case kTextureNumber:
            nestedCall(globals.emLoadTextureNum, 0, {load.name, load.arg, loaded});
            break;
        default:
            break;
        }
    }
}

/** Links a load into the list of the second pass. */
void PreloadUnit::preloadPass2Insert() {
    insert_pass2(*this, arg(0));
}

/** Queues a texture for the second pass. */
void PreloadUnit::preloadPass2AddTexNum() {
    const uint32_t used = slot(globals.numpreloadpass2)++;
    const auto at = static_cast<uint32_t>(globals.preloadpass2 + used * sizeof(Pass2));
    Pass2 &load = pass2(*this, at);
    load.texnum = sarg(0);
    load.options = arg(1);
    load.slot = arg(2);
    load.next = 0;
    insert_pass2(*this, at);
}

/** Runs the second pass, and leaves the list in place. */
void PreloadUnit::preloadPass2Exec() {
    for (uint32_t at = word(globals.preloadpass2head); at; at = pass2(*this, at).next) {
        const Pass2 &load = pass2(*this, at);
        nestedCall(globals.emLoadTextureNum, 0,
                   {static_cast<uint32_t>(load.texnum), load.options, load.slot});
    }
}
