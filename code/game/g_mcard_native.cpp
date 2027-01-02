// SPDX-License-Identifier: GPL-3.0-or-later
// The commands on the memory cards. A command goes one step in a tick, as it did when the card
// library of the console answered a tick later. Everything it keeps between two ticks stands in
// the records of the game, so a saved state holds it. sys_save.cpp holds the cards themselves.
#include "g_mcard_native.h"
extern "C" {
#include "g_session.h"
#include "g_util.h"
}
#include "g_crc_native.h"
#include "g_file_native.h"
#include "g_guest_text.h"
#include "g_mem_native.h"
#include "sys/sys_save.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>

namespace {
namespace mc = dfs::sys::mc;
namespace save = dfs::sys::save;

constexpr uint32_t kNameBytes = 128, kTitleBytes = 68, kIconNameBytes = 64;
/** The corners of the picture behind an icon, its lights, the parts of a colour or a direction, and
 *  the names of its files. */
constexpr uint32_t kCornerCount = 4, kLightCount = 3, kPartCount = 4, kIconFileCount = 3;
/** The bytes that begin and end icon.sys, and the room of the card library between the names. */
constexpr uint32_t kMagicBytes = 4, kIconRestBytes = 512, kLibraryBytes = 572;
/** The words that a look at a slot filled. */
constexpr uint32_t kScanWords = 3;

/** The command in work and the words that it keeps from step to step. */
struct CardStatus {
    uint32_t result, state, port, slot, scan_port, scan_slot;
    /** The type, the free space and the format of the slot in view. The host asks its card. */
    uint32_t scan_answer[kScanWords];
    uint32_t reuse, protect;
    int32_t icon_file;
    uint32_t read_buffer;
    int32_t read_length, read_file;
    uint32_t write_buffer;
    int32_t write_length;
    uint32_t write_exists;
    int32_t write_file;
};

/** What the start of a command asked for. */
struct CardRequest {
    uint32_t kinds, frees, states, count_path, count, kind;
    /** The names of the icon files in guest memory. The host has them from kSaves. */
    uint32_t icon_names[kSaveKinds];
    uint32_t icon_data[kSaveKinds];
    int32_t icon_sizes[kSaveKinds];
    uint32_t found;
    int32_t bytes_read, read_seek, write_seek;
};

/** The file icon.sys, which tells the browser of the console how to show a save. */
struct IconSystem {
    char magic[kMagicBytes] = {};
    uint16_t unused = 0, line_break = 0;
    uint32_t unused_word = 0, transparency = 0;
    int32_t background[kCornerCount][kPartCount];
    float directions[kLightCount][kPartCount], colours[kLightCount][kPartCount],
        ambient[kPartCount];
    char title[kTitleBytes] = {};
    char icon[kIconFileCount][kIconNameBytes] = {};
    uint8_t rest[kIconRestBytes] = {};
};

/** The names of the command in work and the icon file that it writes. */
struct CardNames {
    char folder[kNameBytes];
    IconSystem icon;
    /** The room of the library for answers that the host keeps to itself. */
    uint8_t unused[kLibraryBytes];
    char read[kNameBytes], write[kNameBytes], remove[kNameBytes], find[kNameBytes];
};
constexpr size_t kStatusBytes = 76, kRequestBytes = 64, kIconSystemBytes = 964, kNamesBytes = 2176,
                 kReadNameOffset = 0x680;
static_assert(sizeof(CardStatus) == kStatusBytes);
static_assert(sizeof(CardRequest) == kRequestBytes);
static_assert(sizeof(IconSystem) == kIconSystemBytes);
static_assert(sizeof(CardNames) == kNamesBytes);
static_assert(offsetof(CardNames, read) == kReadNameOffset);

/** The names of a save: its folder in each region, its title, its icon on the card and the icon on
 *  the disc. */
struct Save {
    std::string_view american, european, title, icon, disc_icon;
};
constexpr std::array<Save, kSaveKinds> kSaves = {
    {{"/BASLUS-20090-TS1-OPT", "/BESLES-50078-TS1-OPT", "TimeSplitters(Game Settings)",
      "tssave.ico", "host0:mcard/tssave.ico"},
     {"/BASLUS-20090-TS1-MAP", "/BESLES-50078-TS1-MAP", "TimeSplitters(Saved Maps)", "tsmaps.ico",
      "host0:mcard/tsmaps.ico"}}};
constexpr std::string_view kIconSystemName = "icon.sys", kIconMagic = "PS2D";

/** How icon.sys breaks the title, and the picture behind the icon with its lights. */
constexpr uint16_t kTitleBreak = 26;
constexpr uint32_t kTransparency = 48;
constexpr IconSystem kIconLook = {
    .background = {{0, 0, 0, 0}, {0, 0, 0x20, 0}, {0x40, 0x40, 0x60, 0}, {0x40, 0x40, 0x80, 0}},
    .directions = {{0.5f, 0.5f, 0.5f, 0.0f},
                   {0.0f, -0.4f, -0.1f, 0.0f},
                   {-0.5f, -0.5f, 0.5f, 0.0f}},
    .colours = {{0.03f, 0.48f, 0.48f, 0.0f},
                {0.33f, 0.5f, 0.33f, 0.0f},
                {0.14f, 0.14f, 0.38f, 0.0f}},
    .ambient = {0.2f, 0.1f, 0.1f, 0.0f}};

/** The wide letters of Shift JIS, which the browser of the console shows a title in. */
constexpr unsigned kWideSpace = 0x8140, kWideOpen = 0x8169, kWideClose = 0x816a,
                   kWideUpper = 0x8260, kWideLower = 0x8281, kByteBits = 8;

/** The steps that a command names as its next one. The step after a start is the next number. */
enum CardState : uint32_t {
    kIdle = 0,
    kScan = 1,
    kLook = 3,
    kScanNext = 5,
    kFormat = 6,
    kCount = 8,
    kFind = 10,
    kFindClose = 12,
    kMakeFolder = 14,
    kListFolder = 16,
    kIconSystem = 18,
    kIconSystemWrite = 20,
    kIconSystemClose = 22,
    kIcon = 24,
    kIconWrite = 26,
    kIconClose = 28,
    kProtect = 30,
    kReadOpen = 32,
    kReadSeek = 34,
    kRead = 36,
    kReadClose = 38,
    kWriteOpen = 40,
    kWriteSeek = 42,
    kWrite = 44,
    kWriteClose = 46,
    kCardStates = 48
};

/** What a look at the folder of a save found. */
enum Found : uint32_t {
    kHasIconSystem = 0x1,
    kHasIcon = 0x2,
    kWrongIconSystem = 0x10,
    kWrongIcon = 0x20,
    kNewFolder = 0x100
};

/** The flags of open. */
constexpr unsigned kOpenRead = 1, kOpenWrite = 2, kOpenCreate = 0x200;
/** The most entries of a folder that the game looks at, and the places in an entry. */
constexpr unsigned kEntryLimit = 7;
constexpr size_t kEntrySizeOffset = 16, kEntryNameOffset = 32;
/** What the game asks setinfo to change on a new folder, and the block that it hands over. */
constexpr unsigned kFolderFields = 4, kProtected = 0x2f;
constexpr size_t kInfoBytes = 64, kInfoAttributesOffset = 20;
/** The state of a slot for the card poll of the menus. */
constexpr uint32_t kStateReady = 0, kStateFailed = 3;

/** The blocks that memory for a save file comes in. */
constexpr uint32_t kAllocationAlign = 16;
/** The pool of a level, where the icons lie, and the bytes of an icon name below the stack. */
constexpr uint32_t kLevelPool = 1, kIconFrameBytes = 32;

/** The command in work. */
CardStatus &status_of(const GuestCall &c) {
    return *c.memory<CardStatus>(c.globals.mcard_status);
}
/** What the command in work asked for. */
CardRequest &request_of(const GuestCall &c) {
    return *c.memory<CardRequest>(c.globals.mcard_request);
}
CardNames &names_of(const GuestCall &c) {
    return *c.memory<CardNames>(c.globals.mcard_names);
}

/** The name of one of the two saves, which the game does not check. */
const Save &save_of(uint32_t kind) {
    return kSaves[kind == kOptionsSave ? kOptionsSave : kMapsSave];
}

/** Writes a name with its end. A longer one is cut. */
template <size_t Bytes> void set_name(char (&out)[Bytes], std::string_view name) {
    const size_t letters = std::min(name.size(), Bytes - 1);
    std::copy_n(name.data(), letters, out);
    out[letters] = 0;
}

/** Makes a command the one in work. */
void start(GuestCall &c, uint32_t state) {
    CardStatus &s = status_of(c);
    s.state = state;
    s.result = kResultNone;
}

/** The wide form of a letter of a title. */
unsigned wide(char letter) {
    if (letter >= 'a') {
        return kWideLower + static_cast<unsigned>(letter - 'a');
    }
    if (letter >= 'A') {
        return kWideUpper + static_cast<unsigned>(letter - 'A');
    }
    if (letter == '(') {
        return kWideOpen;
    }
    return letter == ')' ? kWideClose : kWideSpace;
}

/** The file icon.sys of a save. */
IconSystem icon_system(const Save &names) {
    IconSystem icon = kIconLook;
    std::ranges::copy(kIconMagic, icon.magic);
    icon.line_break = kTitleBreak;
    icon.transparency = kTransparency;
    std::string title;
    for (const char letter : names.title) {
        title.push_back(static_cast<char>(wide(letter) >> kByteBits));
        title.push_back(static_cast<char>(wide(letter)));
    }
    set_name(icon.title, title);
    for (auto &name : icon.icon) {
        set_name(name, names.icon);
    }
    return icon;
}

/** Starts a command on the folder of a save. */
void start_folder(GuestCall &c, uint32_t kind, uint32_t state) {
    CardNames &names = names_of(c);
    names.icon = icon_system(save_of(kind));
    set_name(names.folder, save_folder(c, kind));
    CardRequest &request = request_of(c);
    request.kind = kind;
    request.found = 0;
    start(c, state);
}

/** Loads the icon of a save from the disc. Its name lies below the stack for the file unit. */
void load_icon(GuestCall &c, uint32_t kind) {
    const uint32_t name = getRegU32(c.ctx, kStackPointerRegister) - kIconFrameBytes;
    put_text(c, name, kSaves[kind].disc_icon, kIconFrameBytes);
    const uint32_t size = c.globals.mcard_request +
                          static_cast<uint32_t>(offsetof(CardRequest, icon_sizes)) +
                          kind * kWordBytes;
    const uint32_t data = file_load(c, name, kLevelPool, size);
    request_of(c).icon_data[kind] = data;
}

/** An error and the answer that the game gives for it. */
struct Answer {
    int error;
    uint32_t result;
};
/** The errors that a step tells apart. Every other error is a failure. */
constexpr Answer kGone = {save::kNoCard, kResultNoCard};
constexpr Answer kNoEntry = {save::kMissing, kResultMissing};
constexpr Answer kNoSpace = {save::kFull, kResultFull};

/** One step of the command in work. */
class CardStep {
  public:
    explicit CardStep(GuestCall &call)
        : c_(call), s_(status_of(call)), r_(request_of(call)), n_(names_of(call)) {}
    /** Runs the step that the state names. */
    void run();

  private:
    using Step = void (CardStep::*)();
    static const std::array<Step, kCardStates> kSteps;

    /** The card had its tick to take the command. The next step has the answer. */
    void begin() {
        ++s_.state;
    }
    void finish(uint32_t result) {
        s_.state = kIdle;
        s_.result = result;
    }
    /** Ends the command with an error, or with a failure for one that the step does not name. */
    void fail(int error, std::initializer_list<Answer> answers = {}) {
        const auto *const found = std::ranges::find(answers, error, &Answer::error);
        finish(found != answers.end() ? found->result : uint32_t{kResultFailed});
    }
    /** Goes on when the answer is the one that was wanted, and else ends the command. */
    void expect(int answer, int wanted, uint32_t next, std::initializer_list<Answer> answers = {}) {
        if (answer == wanted) {
            s_.state = next;
        } else {
            fail(answer, answers);
        }
    }
    /** Keeps the handle of a file and goes on, or ends the command. */
    void opened(int file, int32_t &place, uint32_t next, std::initializer_list<Answer> answers) {
        if (file < 0) {
            return fail(file, answers);
        }
        place = file;
        s_.state = next;
    }
    int open(const std::string &path, unsigned flags) const {
        return save::open(s_.port, s_.slot, path, flags);
    }
    mc::Card *card() const {
        return save::card(s_.port, s_.slot);
    }
    /** The path of a file in the folder in work. */
    std::string inside(std::string_view name) const {
        return std::string(n_.folder).append("/").append(name);
    }
    int write_icon_file(const uint8_t *bytes, size_t size) const {
        return save::card_of(s_.icon_file).write(s_.icon_file, {}, {bytes, size});
    }
    int close(int file) const {
        return save::card_of(file).close(file);
    }

    void scan();
    void scan_next();
    void find_unknown();
    void look();
    void format();
    void count();
    void find();
    void find_close();
    void make_folder();
    void list_folder();
    void note_entry(const mc::TableEntry &entry);
    void check_icon_system();
    void open_icon_system();
    void write_icon_system();
    void close_icon_system();
    void check_icon();
    void open_icon();
    void write_icon();
    void close_icon();
    void check_protect();
    void protect();
    void read_open();
    void read_seek();
    void read();
    void read_close();
    void write_open();
    void write_seek();
    void write();
    void write_close();

    GuestCall &c_;
    CardStatus &s_;
    CardRequest &r_;
    CardNames &n_;
};

/** The step of each state. */
const std::array<CardStep::Step, kCardStates> CardStep::kSteps = {nullptr,
                                                                  &CardStep::scan,
                                                                  nullptr,
                                                                  &CardStep::begin,
                                                                  &CardStep::look,
                                                                  &CardStep::scan_next,
                                                                  &CardStep::begin,
                                                                  &CardStep::format,
                                                                  &CardStep::begin,
                                                                  &CardStep::count,
                                                                  &CardStep::begin,
                                                                  &CardStep::find,
                                                                  &CardStep::begin,
                                                                  &CardStep::find_close,
                                                                  &CardStep::begin,
                                                                  &CardStep::make_folder,
                                                                  &CardStep::begin,
                                                                  &CardStep::list_folder,
                                                                  &CardStep::check_icon_system,
                                                                  &CardStep::open_icon_system,
                                                                  &CardStep::begin,
                                                                  &CardStep::write_icon_system,
                                                                  &CardStep::begin,
                                                                  &CardStep::close_icon_system,
                                                                  &CardStep::check_icon,
                                                                  &CardStep::open_icon,
                                                                  &CardStep::begin,
                                                                  &CardStep::write_icon,
                                                                  &CardStep::begin,
                                                                  &CardStep::close_icon,
                                                                  &CardStep::check_protect,
                                                                  &CardStep::protect,
                                                                  &CardStep::begin,
                                                                  &CardStep::read_open,
                                                                  &CardStep::begin,
                                                                  &CardStep::read_seek,
                                                                  &CardStep::begin,
                                                                  &CardStep::read,
                                                                  &CardStep::begin,
                                                                  &CardStep::read_close,
                                                                  &CardStep::begin,
                                                                  &CardStep::write_open,
                                                                  &CardStep::begin,
                                                                  &CardStep::write_seek,
                                                                  &CardStep::begin,
                                                                  &CardStep::write,
                                                                  &CardStep::begin,
                                                                  &CardStep::write_close};

void CardStep::run() {
    const Step step = s_.state < kSteps.size() ? kSteps[s_.state] : nullptr;
    if (step) {
        (this->*step)();
    }
}

/** Goes to the next slot to look at, from the one in view on, or ends the scan. */
void CardStep::find_unknown() {
    const uint32_t *const kinds = c_.memory<uint32_t>(r_.kinds, kCardSlots);
    uint32_t at = s_.scan_port * kCardSlotsPerPort + s_.scan_slot;
    while (at < kCardSlots && kinds[at] != kCardUnknown) {
        ++at;
    }
    s_.scan_port = at / kCardSlotsPerPort;
    s_.scan_slot = at % kCardSlotsPerPort;
    if (at < kCardSlots) {
        s_.state = kLook;
    } else {
        finish(kResultDone);
    }
}

/** Starts the look at every slot. */
void CardStep::scan() {
    s_.scan_port = s_.scan_slot = 0;
    find_unknown();
}

/** Goes on behind the slot in view. */
void CardStep::scan_next() {
    ++s_.scan_slot;
    find_unknown();
}

/** Writes what is in the slot in view. An empty slot stays unknown. */
void CardStep::look() {
    const uint32_t at = s_.scan_port * kCardSlotsPerPort + s_.scan_slot;
    const mc::Card *const card = save::card(s_.scan_port, s_.scan_slot);
    if (r_.states) {
        c_.slot(r_.states + at * kWordBytes) = card ? kStateReady : kStateFailed;
    }
    if (card) {
        const bool formatted = card->formatted();
        c_.slot(r_.kinds + at * kWordBytes) = formatted ? kCardFormatted : kCardUnformatted;
        if (formatted && r_.frees) {
            c_.slot(r_.frees + at * kWordBytes) = static_cast<uint32_t>(card->free_clusters());
        }
    }
    s_.state = kScanNext;
}

void CardStep::format() {
    mc::Card *const held = card();
    finish(held && held->format(true) == 0 ? kResultDone : kResultFailed);
}

void CardStep::count() {
    mc::Card *const held = card();
    const int entries =
        held ? held->free_entries(c_.text(r_.count_path, kNameBytes)) : int{save::kNoCard};
    if (entries < 0) {
        return fail(entries);
    }
    c_.slot(r_.count) = static_cast<uint32_t>(entries);
    finish(kResultDone);
}

void CardStep::find() {
    opened(open(n_.find, kOpenRead), s_.icon_file, kFindClose, {kNoEntry, kGone});
}

/** Ends the test for a file, which was there. */
void CardStep::find_close() {
    finish(close(s_.icon_file) == 0 ? kResultDone : kResultFailed);
}

void CardStep::make_folder() {
    const int made = open(n_.folder, save::kMakeFolder);
    if (made == save::kMissing && s_.reuse) {
        s_.state = kListFolder;
        return;
    }
    if (made == 0) {
        r_.found |= kNewFolder;
    }
    expect(made, 0, kIconSystem, {kNoSpace});
}

/** Notes an icon file of the folder and whether its size is wrong. */
void CardStep::note_entry(const mc::TableEntry &entry) {
    const std::string_view name = reinterpret_cast<const char *>(entry.data() + kEntryNameOffset);
    uint32_t size = 0;
    std::memcpy(&size, entry.data() + kEntrySizeOffset, sizeof size);
    if (name == kIconSystemName) {
        r_.found |= kHasIconSystem | (size != sizeof n_.icon ? uint32_t{kWrongIconSystem} : 0);
    } else if (name == save_of(r_.kind).icon) {
        const auto wanted = static_cast<uint32_t>(r_.icon_sizes[r_.kind]);
        r_.found |= kHasIcon | (size != wanted ? uint32_t{kWrongIcon} : 0);
    }
}

/** Looks which icon files the folder has. */
void CardStep::list_folder() {
    mc::Card *const held = card();
    std::vector<mc::TableEntry> entries;
    const int found =
        held ? held->getdir(inside("*"), false, entries, kEntryLimit) : int{save::kNoCard};
    if (found < 0) {
        return fail(found);
    }
    for (const auto &entry : entries) {
        note_entry(entry);
    }
    s_.state = kIconSystem;
}

/** Passes over icon.sys when it is there in its right size. */
void CardStep::check_icon_system() {
    if ((r_.found & (kHasIconSystem | kWrongIconSystem)) == kHasIconSystem) {
        s_.state = kIcon;
    } else {
        begin();
    }
}

/** Opens icon.sys, or makes it. */
void CardStep::open_icon_system() {
    const unsigned flags = r_.found & kHasIconSystem ? kOpenWrite : kOpenWrite | kOpenCreate;
    opened(open(inside(kIconSystemName), flags), s_.icon_file, kIconSystemWrite, {kNoSpace});
}

/** Writes icon.sys as the start of the command laid it out. */
void CardStep::write_icon_system() {
    const auto *const bytes = reinterpret_cast<const uint8_t *>(&n_.icon);
    expect(write_icon_file(bytes, sizeof n_.icon), int{sizeof n_.icon}, kIconSystemClose,
           {kNoSpace});
}

/** Closes icon.sys and goes on with the icon. */
void CardStep::close_icon_system() {
    expect(close(s_.icon_file), 0, kIcon);
}

/** Passes over the icon when it is there in its right size. */
void CardStep::check_icon() {
    if ((r_.found & (kHasIcon | kWrongIcon)) == kHasIcon) {
        s_.state = kProtect;
    } else {
        begin();
    }
}

/** Opens the icon, or makes it. */
void CardStep::open_icon() {
    const unsigned flags = r_.found & kHasIcon ? kOpenWrite : kOpenWrite | kOpenCreate;
    opened(open(inside(n_.icon.icon[0]), flags), s_.icon_file, kIconWrite, {kNoSpace});
}

/** Writes the icon. */
void CardStep::write_icon() {
    const int32_t size = r_.icon_sizes[r_.kind];
    const auto bytes = static_cast<uint32_t>(std::max(size, 0));
    expect(write_icon_file(c_.memory<uint8_t>(r_.icon_data[r_.kind], bytes), bytes), size,
           kIconClose, {kNoSpace});
}

/** Closes the icon. */
void CardStep::close_icon() {
    expect(close(s_.icon_file), 0, kProtect);
}

/** Ends the command unless a new folder is to be protected. */
void CardStep::check_protect() {
    if ((r_.found & kNewFolder) && s_.protect) {
        begin();
    } else {
        finish(kResultDone);
    }
}

/** Protects the new folder. */
void CardStep::protect() {
    std::array<uint8_t, kInfoBytes> info{};
    info[kInfoAttributesOffset] = kProtected;
    mc::Card *const held = card();
    const bool done = held && held->setinfo(n_.folder, kFolderFields, info.data()) == 0;
    finish(done ? kResultDone : kResultFailed);
}

/** Opens the file to read. */
void CardStep::read_open() {
    opened(open(n_.read, kOpenRead), s_.read_file, r_.read_seek > 0 ? kReadSeek : kRead,
           {kNoEntry, kGone});
}

/** Goes to the piece to read. */
void CardStep::read_seek() {
    expect(save::card_of(s_.read_file).seek(s_.read_file, r_.read_seek, 0), r_.read_seek, kRead);
}

void CardStep::read() {
    const auto bytes = static_cast<uint32_t>(std::max(s_.read_length, 0));
    const int got = save::card_of(s_.read_file)
                        .read(s_.read_file, {c_.memory<uint8_t>(s_.read_buffer, bytes), bytes});
    if (got < 0) {
        return fail(got);
    }
    r_.bytes_read = got;
    s_.state = kReadClose;
}

/** Closes the file, and tells whether the whole piece was there. */
void CardStep::read_close() {
    if (const int closed = close(s_.read_file); closed != 0) {
        return fail(closed);
    }
    finish(r_.bytes_read == s_.read_length ? kResultDone : kResultShort);
}

/** Opens the file to write, or makes it. */
void CardStep::write_open() {
    const unsigned flags = s_.write_exists ? kOpenWrite : kOpenWrite | kOpenCreate;
    opened(open(n_.write, flags), s_.write_file, r_.write_seek > 0 ? kWriteSeek : kWrite,
           {kNoSpace, kGone});
}

/** Goes to the piece to write. */
void CardStep::write_seek() {
    expect(save::card_of(s_.write_file).seek(s_.write_file, r_.write_seek, 0), r_.write_seek,
           kWrite);
}

void CardStep::write() {
    const auto bytes = static_cast<uint32_t>(std::max(s_.write_length, 0));
    const int put =
        save::card_of(s_.write_file)
            .write(s_.write_file, {}, {c_.memory<uint8_t>(s_.write_buffer, bytes), bytes});
    expect(put, s_.write_length, kWriteClose, {kNoSpace});
}

/** Closes the file that was written. */
void CardStep::write_close() {
    finish(close(s_.write_file) == 0 ? kResultDone : kResultFailed);
}
} // namespace

std::string_view save_folder(const GuestCall &call, uint32_t kind) {
    const Save &names = save_of(kind);
    return call.globals.european ? names.european : names.american;
}

int32_t mcard_icon_clusters(const GuestCall &call, uint32_t kind) {
    const auto size = static_cast<uint32_t>(request_of(call).icon_sizes[kind]);
    return dfs_iconClusters(size, call.globals.earlyUS != 0);
}

uint32_t mcard_result(const GuestCall &call) {
    return status_of(call).result;
}

void mcard_select(GuestCall &call, uint32_t port, uint32_t slot) {
    CardStatus &s = status_of(call);
    s.port = port;
    s.slot = slot;
}

void mcard_check_cards(GuestCall &call, uint32_t kinds, uint32_t frees, uint32_t states) {
    CardRequest &request = request_of(call);
    request.kinds = kinds;
    request.frees = frees;
    request.states = states;
    start(call, kScan);
}

void mcard_format(GuestCall &call) {
    start(call, kFormat);
}

void mcard_count_entries(GuestCall &call, uint32_t path, uint32_t count) {
    CardRequest &request = request_of(call);
    request.count_path = path;
    request.count = count;
    start(call, kCount);
}

void mcard_make_folder(GuestCall &call, uint32_t kind, bool reuse, bool protect) {
    CardStatus &s = status_of(call);
    s.reuse = reuse;
    s.protect = protect;
    start_folder(call, kind, kMakeFolder);
}

void mcard_check_folder(GuestCall &call, uint32_t kind) {
    start_folder(call, kind, kListFolder);
}

void mcard_find_file(GuestCall &call, std::string_view name) {
    set_name(names_of(call).find, name);
    start(call, kFind);
}

void mcard_read_file(GuestCall &call, const CardTransfer &transfer) {
    set_name(names_of(call).read, transfer.name);
    CardStatus &s = status_of(call);
    s.read_buffer = transfer.buffer;
    s.read_length = transfer.length;
    request_of(call).read_seek = transfer.seek;
    start(call, kReadOpen);
}

void mcard_write_file(GuestCall &call, const CardTransfer &transfer, bool exists) {
    set_name(names_of(call).write, transfer.name);
    CardStatus &s = status_of(call);
    s.write_buffer = transfer.buffer;
    s.write_length = transfer.length;
    s.write_exists = exists;
    request_of(call).write_seek = transfer.seek;
    start(call, kWriteOpen);
}

/** Returns the clusters the icon files need. */
void McardUnit::mcardIconClusters() {
    result(mcard_icon_clusters(*this, arg(0)));
}

/** Has nothing to start. The host opens the cards before the game runs. */
void McardUnit::mcardMake() {}

/** Loads the icons of the saves and drops the command in work. */
void McardUnit::mcardReset() {
    for (uint32_t kind = 0; kind < kSaveKinds; ++kind) {
        load_icon(*this, kind);
    }
    status_of(*this).state = kIdle;
}

/** Has nothing to end. */
void McardUnit::mcardEnd() {}

/** Takes the command in work one step further. */
void McardUnit::mcardTick() {
    CardStep(*this).run();
}

/** Starts a check of the memory cards. */
void McardUnit::mcardCheckCards() {
    mcard_check_cards(*this, arg(0), arg(1), arg(2));
}

/** Selects the port and slot of a memory card. */
void McardUnit::mcardSelectCard() {
    mcard_select(*this, arg(0), arg(1));
}

/** Starts a format of the memory card. */
void McardUnit::mcardFormat() {
    mcard_format(*this);
}

/** Starts a query of the free entries and space of a memory card. */
void McardUnit::mcardGetEntSpace() {
    mcard_count_entries(*this, arg(0), arg(1));
}

/** Starts to make the folder of a save. */
void McardUnit::mcardMkdir() {
    mcard_make_folder(*this, arg(0), arg(1) != 0, arg(2) != 0);
}

/** Starts a check of the folder of a save. */
void McardUnit::mcardCheckDir() {
    mcard_check_folder(*this, arg(0));
}

/** Starts a test whether a file is on the memory card. */
void McardUnit::mcardFileExists() {
    mcard_find_file(*this, text(arg(0), kNameBytes));
}

/** Starts to read a part of a file. */
void McardUnit::mcardFileRead() {
    const std::string name = text(arg(0), kNameBytes);
    mcard_read_file(*this, {name, arg(1), sarg(2), sarg(kArg3)});
}

/** Starts to write a part of a file. */
void McardUnit::mcardFileWrite() {
    const std::string name = text(arg(0), kNameBytes);
    mcard_write_file(*this, {name, arg(1), sarg(2), sarg(kArg4)}, arg(kArg3) != 0);
}

/** Returns the result of the last memory card request. */
void McardUnit::mcardGetResult() {
    result(mcard_result(*this));
}

/** Returns the size of a memory card file with its header. */
void McardUnit::memcardFileSize() {
    result(arg(0) + kSaveExtraBytes);
}

/** Takes memory for a save file from the pool that the caller names. */
void McardUnit::memcardFileAlloc() {
    const uint32_t bytes =
        (arg(0) + kSaveExtraBytes + kAllocationAlign - 1) & ~(kAllocationAlign - 1);
    result(take_memory(*this, bytes, static_cast<Arenas>(arg(1))));
}

/** Writes the version and the checksum of a save file. */
void McardUnit::memcardFileMakeCRC() {
    const uint32_t payload = arg(0) + kWordBytes, bytes = arg(2);
    slot(arg(0)) = arg(1);
    slot(payload + bytes) =
        util_crcCalc(memory<uint8_t>(payload, bytes), bytes, CrcUnit{*this}.table());
}

/** Tells whether a save file has a version and the checksum of its payload. */
void McardUnit::memcardFileCheck() {
    const uint32_t payload = arg(0) + kWordBytes, bytes = arg(2);
    if (word(arg(0)) != arg(1)) {
        return result(0);
    }
    result(util_crcCheck(memory<uint8_t>(payload, bytes), bytes, CrcUnit{*this}.table(),
                         word(payload + bytes)));
}
