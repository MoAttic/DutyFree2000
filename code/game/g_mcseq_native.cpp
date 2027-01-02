// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
// The loads and saves of the menus: which card, the question to format it, the folder and the file,
// and the window that shows it. g_mcard_native.cpp runs the commands that it gives.
#include "g_mcseq_native.h"
extern "C" {
#include "g_joy.h"
#include "g_session.h"
#include "g_system.h"
}
#include "g_guest_text.h"
#include "g_joy_native.h"
#include "g_mcard_native.h"
#include "g_signon_native.h"
#include "g_text_native.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace {
constexpr int32_t kNoCard = -1;
constexpr uint32_t kRows = 12, kRowWords = 5, kFlagPadBytes = 3, kFileNameBytes = 128,
                   kQuestionBytes = 128, kLineBytes = 256;

/** The load or save in work. */
struct CardSequence {
    uint8_t window_open, unused[kFlagPadBytes];
    /** The titles of the window and the two texts of a message, in guest memory. */
    uint32_t title, active_title, line1, line2;
    uint32_t polled;
    int32_t ticks;
    uint32_t extras;
    /** The choice that is no card. The game has room for one and does not check it. */
    uint32_t extra;
    uint32_t controller, user, saves, buffer;
    int32_t length, seek;
    uint32_t file_exists, result, success, failure;
    int32_t poll_card, card, entries, clusters;
};

/** One row of the window. Text and number go to the menu code, which draws the row. */
struct MenuRow {
    uint32_t text = 0, unused = 0;
    uint16_t number = 0, flags = 0;
    uint32_t rest[kRowWords] = {};
};

/** The texts, the slots and the rows of the window. */
struct CardTexts {
    char question[kQuestionBytes], line1[kLineBytes], line2[kLineBytes], file[kFileNameBytes];
    uint32_t poll[kCardSlots], kinds[kCardSlots], frees[kCardSlots], states[kCardSlots];
    MenuRow rows[kRows];
};

/** What the sequence has done, and the buttons that a message takes and got. */
struct SequenceFlags {
    uint32_t done, buttons;
};

/** A page of the menus, as far as the window fills it. */
struct WindowPage {
    uint32_t def;
    uint16_t row, unused;
    uint32_t boxes, count;
};
constexpr size_t kSequenceBytes = 92, kRowBytes = 32, kTextsBytes = 0x500, kPageBytes = 16;
static_assert(sizeof(CardSequence) == kSequenceBytes);
static_assert(sizeof(MenuRow) == kRowBytes);
static_assert(sizeof(CardTexts) == kTextsBytes);
static_assert(sizeof(WindowPage) == kPageBytes);

/** The steps of a load or save. */
enum SequenceState : uint32_t {
    kAwait = 0,
    kSucceeded = 1,
    kEnded = 2,
    kMessage = 3,
    kScan = 4,
    kChoose = 5,
    kStartPoll = 6,
    kPoll = 7,
    kPolled = 8,
    kUseCard = 9,
    kQuestion = 10,
    kAfterFormat = 11,
    kFindFolder = 12,
    kNoFolder = 13,
    kMakeFolder = 14,
    kFolderMade = 15,
    kCheckFolder = 16,
    kTransfer = 17,
    kNewFile = 19,
    kOldFile = 20,
    kWrite = 21,
    kWritten = 22,
    kWatch = 23,
    kWatched = 24,
    kSequenceStates = 25
};

/** What the flags of a sequence say. Nobody sets the one that asks on a load. */
enum DoneFlag : uint32_t {
    kFolderChecked = 2,
    kFolderNew = 4,
    kFormatting = 8,
    kScanning = 16,
    kAskOnLoad = 32,
    kFolderKnown = kFolderChecked | kFolderNew
};

/** The results that the sequence adds to those of the cards. */
enum SequenceResult : uint32_t { kResultCancelled = 8, kResultExtra = 9 };

/** What a tick answers while nothing ended, and after a look at the card in use. */
constexpr int32_t kBusy = -1, kWatchFailed = 3, kWatchBase = 5;
constexpr uint32_t kWatchStates = 4;

/** The buttons of the pad. */
enum Button : uint32_t {
    kTriangle = 0x10,
    kCircle = 0x20,
    kCross = 0x40,
    kSquare = 0x80,
    kUp = 0x1000,
    kDown = 0x4000
};
/** The buttons of a message, from its lowest flag on. A press sets the flag four bits higher. */
constexpr std::array<uint32_t, 4> kMessageButtons = {kCircle, kCross, kTriangle, kSquare};
constexpr uint32_t kPressedShift = 4;

constexpr uint32_t kSoundAccept = 140, kSoundMove = 141;

/** The clusters that a new folder takes, and the bytes of one. The first American release counts
 * one more, and another when the root is full. */
constexpr int32_t kFolderClusters = 3, kEarlyFolderClusters = 4;
constexpr uint32_t kClusterBytes = 1024;

/** The name of a slot: the number of its text, and the room for it. */
constexpr uint32_t kSlotText = 365;
constexpr uint32_t kSlotNameBytes = 32, kEarlySlotNameBytes = 21, kEarlySlotLetters = 17;
constexpr uint32_t kSlotsPerPortShift = 2, kSlotMask = kCardSlotsPerPort - 1;

/** The bytes that vafmt formats into, which every user of a formatted text reads. */
constexpr uint32_t kFormatBytes = 1024;

/** The place of the page count in the state of the front end. */
constexpr uint32_t kPageCountOffset = 20;
constexpr uint32_t kSmallFrameBytes = 16;

/** The window: its fill, its margins and the places of its rows. */
constexpr int kWindowFill = 10368;
constexpr int kMarginXPart = 8, kMarginYPart = 4;
constexpr uint32_t kScreenRight = 639;
constexpr int kTextGap = 8, kWidthGap = 8;
constexpr int kRowTop = 10, kRowStep = 10, kTitleStep = 15, kPromptStep = 20, kWaitTop = 45,
              kLegendBottom = 30, kEmptyStep = 20;
constexpr uint32_t kRowsThatFit = 3;
constexpr uint32_t kBarColour = 0x8000;
constexpr int kBarInset = 2;
/** The flags of a row: in the middle, and in the big font. */
constexpr uint16_t kCentred = 0x10, kBigFont = 0x100;
/** The row of a window without a choice, which no box has. */
constexpr uint16_t kNoRow = 666;

/** A text of the window: its number in the languages, and its address in the first American
 *  release, which has English alone. */
struct Label {
    uint32_t key;
    uint32_t GuestSymbols::*early;
};
constexpr Label kLegendAccept = {370, &GuestSymbols::acceptCard};
constexpr Label kLegendCancel = {371, &GuestSymbols::cancelCard};
constexpr Label kCancelled = {372, &GuestSymbols::cardCancelled};
constexpr Label kWaiting = {373, &GuestSymbols::cardWaiting};
constexpr Label kNoCardYet = {470, &GuestSymbols::mcseqNoCard};
constexpr Label kSelectCard = {471, &GuestSymbols::selectCard};
constexpr Label kFormattingNow = {476, &GuestSymbols::cardFormatting};
constexpr Label kInsertCard = {477, &GuestSymbols::insertCard};
constexpr Label kWarning = {478, &GuestSymbols::cardWarning};
constexpr Label kQuestionLegend = {369, &GuestSymbols::formatChoice};

/** A message made of texts: # is the next text of the language, @ the card and $ the space that it
 *  needs. A message without a layout is the one text. */
struct Message {
    uint32_t key;
    std::string_view layout = {};
};
constexpr Message kFormatQuestion = {366, "#\n@ #\n#"};
constexpr std::array<Message, 14> kMessages = {{{374},
                                                {375, "#\n# @."},
                                                {377, "#\n@\n#\n"},
                                                {379},
                                                {380},
                                                {381},
                                                {382, "#\n\n#"},
                                                {384},
                                                {385},
                                                {386},
                                                {387, "#\n#\n@\n#\n#"},
                                                {391, "#\n#\n@.\n# $ #\n#"},
                                                {396, "#\n#\n@.\n# $ #\n#\n#"},
                                                {402}}};
constexpr uint32_t kGeneralMessage = kMessages.size() - 1;

/** Tells whether a kind is a memory card. The game counts its kinds with a sign. */
bool is_card(uint32_t kind) {
    return static_cast<int32_t>(kind) >= static_cast<int32_t>(kCardFormatted);
}

/** The load or save in work. */
CardSequence &sequence_of(const GuestCall &c) {
    return *c.memory<CardSequence>(c.globals.mcseq_sequence);
}
/** The texts, the slots and the rows of the window. */
CardTexts &texts_of(const GuestCall &c) {
    return *c.memory<CardTexts>(c.globals.mcseq_texts);
}
/** What the sequence has done. */
SequenceFlags &flags_of(const GuestCall &c) {
    return *c.memory<SequenceFlags>(c.globals.mcseq_flags);
}
/** The guest address of something in the texts. */
uint32_t texts_address(const GuestCall &c, size_t offset) {
    return c.globals.mcseq_texts + static_cast<uint32_t>(offset);
}
/** The box of the window. */
ZoomBox &window_box(const GuestCall &c) {
    return *c.memory<ZoomBox>(c.globals.zoomboxes);
}
/** The window of the game that is drawn to. */
const GameWindow &screen(const GuestCall &c) {
    return *c.memory<GameWindow>(c.globals.window);
}

/** The guest address of a text of the window. */
uint32_t label_of(const GuestCall &c, const Label &label) {
    return c.globals.languages ? language_text(c, label.key) : c.globals.*label.early;
}

/** Plays a sound of the menus. */
void play(GuestCall &c, uint32_t sound) {
    c.nestedCall(c.globals.soundStart, kSmallFrameBytes, {sound, 0});
}

/** The slots that a port has, which a multitap makes more of. */
uint32_t slots_of(const GuestCall &c, uint32_t port) {
    return c.word(c.globals.max_slots + port * kWordBytes);
}

/** The name of a card as the player knows it: the port, and a letter with a multitap. */
std::string card_name(const GuestCall &c, int32_t card) {
    const int32_t port = card >> kSlotsPerPortShift;
    std::string name = c.globals.languages
                           ? c.text(language_text(c, kSlotText), kSlotNameBytes) + " "
                           : c.text(c.globals.mcseq_slotname, kEarlySlotLetters);
    name.push_back(static_cast<char>('1' + port));
    if (static_cast<int32_t>(slots_of(c, static_cast<uint32_t>(port))) >= 2) {
        name.push_back('-');
        name.push_back(static_cast<char>('A' + (static_cast<uint32_t>(card) & kSlotMask)));
    }
    return name;
}

/** Writes the name of a card where the menus read it and returns that address. */
uint32_t show_card_name(const GuestCall &c, int32_t card) {
    put_text(c, c.globals.mcseq_slotname, card_name(c, card),
             c.globals.languages ? kSlotNameBytes : kEarlySlotNameBytes);
    return c.globals.mcseq_slotname;
}

/** The name of the card in use for a message, or what the guest library prints for no text. */
std::string used_card_name(const GuestCall &c) {
    const int32_t card = sequence_of(c).card;
    return card == kNoCard ? "(null)" : card_name(c, card);
}

/** Fills a message with the texts of the language in play. */
std::string localized(const GuestCall &c, const Message &message) {
    std::string out;
    uint32_t key = message.key;
    for (const char letter : message.layout) {
        switch (letter) {
        case '#':
            out += c.text(language_text(c, key++), kFormatBytes);
            break;
        case '@':
            out += used_card_name(c);
            break;
        case '$':
            out += std::to_string(sequence_of(c).clusters);
            break;
        default:
            out.push_back(letter);
        }
    }
    return out;
}

/** Fills an English text of the first American release, where %s is the card and %d the space. */
std::string english(const GuestCall &c, uint32_t address) {
    std::string out = c.text(address, kFormatBytes);
    const auto fill = [&](std::string_view place, const std::string &value) {
        if (const size_t at = out.find(place); at != std::string::npos) {
            out.replace(at, place.size(), value);
        }
    };
    fill("%s", used_card_name(c));
    fill("%d", std::to_string(sequence_of(c).clusters));
    return out;
}

/** The guest address of a message about a card. One with a card in it lies where vafmt writes. */
uint32_t message_address(const GuestCall &c, uint32_t number) {
    const uint32_t at = std::min(number, kGeneralMessage);
    const Message &message = kMessages[at];
    const bool early = !c.globals.languages;
    const uint32_t plain = early ? c.globals.mcseqMessages[at] : language_text(c, message.key);
    const bool made = early ? c.text(plain, kFormatBytes).find('%') != std::string::npos
                            : !message.layout.empty();
    if (!made) {
        return plain;
    }
    put_text(c, c.globals.vafmtText, early ? english(c, plain) : localized(c, message),
             kFormatBytes);
    return c.globals.vafmtText;
}

/** The load or save in work, which goes one step further in a tick. */
class Sequence {
  public:
    explicit Sequence(GuestCall &call)
        : c_(call), q_(sequence_of(call)), t_(texts_of(call)), f_(flags_of(call)),
          state_(call.slot(call.globals.mcseq_state)) {}

    /** Runs a step and returns what the menus get for it. */
    int32_t tick() {
        answer_ = kBusy;
        const Step step = state_ < kSteps.size() ? kSteps[state_] : nullptr;
        if (step) {
            (this->*step)();
        }
        return answer_;
    }

  private:
    using Step = void (Sequence::*)();
    static const std::array<Step, kSequenceStates> kSteps;

    uint32_t &kind() {
        return t_.kinds[static_cast<uint32_t>(q_.card) % kCardSlots];
    }
    /** Waits for the command that was just given, and then goes on with one of two states. */
    void await(uint32_t success, uint32_t failure) {
        q_.success = success;
        q_.failure = failure;
        state_ = kAwait;
    }
    void end(uint32_t result) {
        state_ = kEnded;
        q_.result = result;
    }
    /** Looks at the slots that a list of kinds leaves open. */
    void look(size_t kinds) {
        mcard_check_cards(c_, texts_address(c_, kinds),
                          texts_address(c_, offsetof(CardTexts, frees)),
                          texts_address(c_, offsetof(CardTexts, states)));
    }
    /** Takes the slots out of a list that no multitap offers. */
    void drop_missing_slots(std::span<uint32_t, kCardSlots> kinds) const {
        for (uint32_t at = 0; at < kCardSlots; ++at) {
            if ((at & kSlotMask) >= slots_of(c_, at >> kSlotsPerPortShift)) {
                kinds[at] = kCardAbsent;
            }
        }
    }
    /** The folder in the path of the file. */
    std::string_view folder() const {
        const std::string_view file(t_.file);
        return file.substr(0, save_folder(c_, kOptionsSave).size());
    }
    uint32_t save_kind() const {
        return folder() == save_folder(c_, kOptionsSave) ? kOptionsSave : kMapsSave;
    }
    /** The clusters that the file of a save takes. */
    int32_t file_clusters(uint32_t kind) const {
        const uint32_t bytes = kind == kOptionsSave
                                   ? kProfileFileBytes
                                   : c_.nestedCall(c_.globals.mmfileMaxSize, kSmallFrameBytes, {});
        return static_cast<int32_t>((bytes + kClusterBytes - 1) / kClusterBytes);
    }
    CardTransfer transfer_order() const {
        return {t_.file, q_.buffer, q_.length, q_.seek};
    }

    void wait();
    void succeeded();
    void ended();
    void message();
    void scan();
    void choose();
    void start_poll();
    void poll();
    void polled();
    void use_card();
    void ask();
    void after_format();
    void find_folder();
    void no_folder();
    void make_folder();
    void folder_made();
    void check_folder();
    void transfer();
    void new_file();
    void old_file();
    void write();
    void written();
    void watch();
    void watched();

    GuestCall &c_;
    CardSequence &q_;
    CardTexts &t_;
    SequenceFlags &f_;
    uint32_t &state_;
    int32_t answer_ = kBusy;
};

/** The step of each state. */
const std::array<Sequence::Step, kSequenceStates> Sequence::kSteps = {&Sequence::wait,
                                                                      &Sequence::succeeded,
                                                                      &Sequence::ended,
                                                                      &Sequence::message,
                                                                      &Sequence::scan,
                                                                      &Sequence::choose,
                                                                      &Sequence::start_poll,
                                                                      &Sequence::poll,
                                                                      &Sequence::polled,
                                                                      &Sequence::use_card,
                                                                      &Sequence::ask,
                                                                      &Sequence::after_format,
                                                                      &Sequence::find_folder,
                                                                      &Sequence::no_folder,
                                                                      &Sequence::make_folder,
                                                                      &Sequence::folder_made,
                                                                      &Sequence::check_folder,
                                                                      &Sequence::transfer,
                                                                      nullptr,
                                                                      &Sequence::new_file,
                                                                      &Sequence::old_file,
                                                                      &Sequence::write,
                                                                      &Sequence::written,
                                                                      &Sequence::watch,
                                                                      &Sequence::watched};

void Sequence::wait() {
    q_.result = mcard_result(c_);
    if (q_.result != kResultNone) {
        state_ = q_.result == kResultDone ? q_.success : q_.failure;
    }
}

/** Tells the menus that the load or save is done. */
void Sequence::succeeded() {
    answer_ = static_cast<int32_t>(q_.user);
}

/** Tells the menus that the load or save ended without one. */
void Sequence::ended() {
    f_.done &= ~(kFormatting | kScanning);
    answer_ = static_cast<int32_t>(q_.user);
}

/** Waits for the button of a message. */
void Sequence::message() {
    answer_ = 0;
}

/** Looks at every slot, unless the card in use is known. */
void Sequence::scan() {
    const bool chosen = q_.card != kNoCard;
    if (chosen && kind() != kCardUnknown) {
        state_ = kUseCard;
        return;
    }
    drop_missing_slots(t_.kinds);
    look(offsetof(CardTexts, kinds));
    f_.done |= kScanning;
    await(chosen ? kUseCard : kChoose, kEnded);
}

/** Takes the only card when there is no other choice, and else lets the player choose. */
void Sequence::choose() {
    if (q_.extras == 0 && std::ranges::count_if(t_.kinds, is_card) == 1) {
        q_.card = static_cast<int32_t>(std::ranges::find_if(t_.kinds, is_card) - t_.kinds);
        state_ = kUseCard;
    } else {
        state_ = kStartPoll;
    }
}

/** Opens the choice of a card. */
void Sequence::start_poll() {
    f_.done &= ~kScanning;
    q_.poll_card = -1;
    q_.ticks = 0;
    state_ = kPoll;
    poll();
}

/** Looks at one slot after the other while the player chooses, so a new card shows up. */
void Sequence::poll() {
    std::ranges::fill(t_.poll, uint32_t{kCardInLine});
    drop_missing_slots(t_.poll);
    for (uint32_t i = 0; i < kCardSlots; ++i) {
        q_.poll_card = (q_.poll_card + 1) % static_cast<int32_t>(kCardSlots);
        if (t_.poll[q_.poll_card] != kCardAbsent) {
            t_.poll[q_.poll_card] = kCardUnknown;
            look(offsetof(CardTexts, poll));
            q_.success = kPoll;
            state_ = kPolled;
            return;
        }
    }
}

/** Takes what the look at one slot found. */
void Sequence::polled() {
    const uint32_t answer = mcard_result(c_);
    if (answer == kResultNone) {
        return;
    }
    if (answer == kResultDone) {
        t_.kinds[q_.poll_card] = t_.poll[q_.poll_card];
    }
    ++q_.ticks;
    state_ = q_.success;
}

/** Goes on with the card in use, by what is known about it. */
void Sequence::use_card() {
    const auto card = static_cast<uint32_t>(q_.card);
    mcard_select(c_, card >> kSlotsPerPortShift, card & kSlotMask);
    if (kind() != kCardUnformatted) {
        f_.done &= ~kScanning;
        state_ = f_.done & kFolderKnown ? kCheckFolder : kFindFolder;
    } else if (q_.saves || (f_.done & kAskOnLoad)) {
        state_ = kQuestion;
    } else {
        end(kResultUnformatted);
    }
}

/** Asks whether to format the card. Circle does and triangle goes back to the choice. */
void Sequence::ask() {
    const std::string question =
        c_.globals.languages ? localized(c_, kFormatQuestion) : english(c_, c_.globals.cardText);
    q_.line1 = texts_address(c_, offsetof(CardTexts, question));
    put_text(c_, q_.line1, question, kQuestionBytes);
    q_.line2 = label_of(c_, kQuestionLegend);
    const uint32_t pressed = player_controller(c_, q_.controller, false)->pressed;
    if (pressed & kCircle) {
        play(c_, kSoundAccept);
        f_.done |= kFormatting;
        mcard_format(c_);
        kind() = kCardUnknown;
        await(kAfterFormat, kEnded);
    } else if (pressed & kTriangle) {
        state_ = kStartPoll;
    }
}

/** Looks at the card that was formatted. */
void Sequence::after_format() {
    f_.done &= ~(kFormatting | kScanning);
    look(offsetof(CardTexts, kinds));
    await(kUseCard, kEnded);
}

/** The file of a save has the name of its folder, so this finds a complete save. */
void Sequence::find_folder() {
    mcard_find_file(c_, std::string(folder()).append(folder()));
    await(kCheckFolder, kNoFolder);
}

/** Asks for the room in the root before a save makes its folder. */
void Sequence::no_folder() {
    if (q_.result == kResultMissing && q_.saves) {
        mcard_count_entries(c_, c_.globals.cardRoot,
                            c_.globals.mcseq_sequence +
                                static_cast<uint32_t>(offsetof(CardSequence, entries)));
        await(kMakeFolder, kEnded);
    } else {
        state_ = kEnded;
    }
}

void Sequence::make_folder() {
    const uint32_t save = save_kind();
    q_.clusters = c_.globals.earlyUS ? kEarlyFolderClusters + (q_.entries == 0) : kFolderClusters;
    q_.clusters += mcard_icon_clusters(c_, save) + file_clusters(save);
    if (static_cast<int32_t>(t_.frees[static_cast<uint32_t>(q_.card) % kCardSlots]) < q_.clusters) {
        return end(kResultFull);
    }
    mcard_make_folder(c_, save, true, save == kOptionsSave);
    await(kFolderMade, kEnded);
}

/** Looks at the card again with its new folder. */
void Sequence::folder_made() {
    f_.done |= kFolderNew;
    state_ = kScan;
    kind() = kCardUnknown;
}

/** Writes the icon files that the folder lacks before a save. */
void Sequence::check_folder() {
    if (!q_.saves) {
        state_ = kTransfer;
        return;
    }
    const uint32_t save = save_kind();
    q_.clusters = file_clusters(save);
    mcard_check_folder(c_, save);
    await(kTransfer, kEnded);
}

/** Reads the file, or looks whether it is there before a save. */
void Sequence::transfer() {
    f_.done |= kFolderChecked;
    if (q_.saves) {
        mcard_find_file(c_, t_.file);
        await(kOldFile, kNewFile);
    } else {
        mcard_read_file(c_, transfer_order());
        await(kSucceeded, kEnded);
    }
}

/** Notes that the save makes its file. */
void Sequence::new_file() {
    q_.file_exists = 0;
    state_ = kWrite;
}

/** Notes that the save writes over its file. */
void Sequence::old_file() {
    q_.file_exists = 1;
    state_ = kWrite;
}

void Sequence::write() {
    mcard_write_file(c_, transfer_order(), q_.file_exists != 0);
    await(kWritten, kEnded);
}

void Sequence::written() {
    state_ = kSucceeded;
    kind() = kCardUnknown;
}

/** Looks at the card in use once a second. */
void Sequence::watch() {
    if (q_.ticks == static_cast<int32_t>(c_.globals.frameRate)) {
        kind() = kCardUnknown;
        mcard_check_cards(c_, texts_address(c_, offsetof(CardTexts, kinds)), 0,
                          texts_address(c_, offsetof(CardTexts, states)));
        q_.ticks = 0;
        state_ = kWatched;
    }
    ++q_.ticks;
}

/** Tells the menus what became of the card in use. */
void Sequence::watched() {
    q_.result = mcard_result(c_);
    if (q_.result == kResultNone) {
        return;
    }
    q_.polled = 1;
    state_ = kWatch;
    const uint32_t seen = t_.states[static_cast<uint32_t>(q_.card) % kCardSlots];
    const bool known = q_.result == kResultDone && seen < kWatchStates;
    answer_ = known ? kWatchBase + static_cast<int32_t>(seen) : kWatchFailed;
}

/** Gives the window its size, without the growing of a new box. */
void place_window(GuestCall &c) {
    const GameWindow &w = screen(c);
    const int dx = w.x.size / kMarginXPart, dy = w.y.size / kMarginYPart;
    const BoxRect rect = {dx, dy, w.x.hi - dx, w.y.hi - dy};
    dfs_zoomboxSet(&window_box(c), &rect, kWindowFill);
}

/** Starts a load or a save, whose arguments are the same, and opens the window for one with a
 *  title. */
void start_sequence(GuestCall &c, bool saves) {
    enum Argument { kUser, kTitle, kActiveTitle, kFile, kBuffer, kLength, kSeek };
    CardSequence &q = sequence_of(c);
    q.user = c.arg(kUser);
    q.saves = saves;
    q.extras = 0;
    q.controller = 0;
    put_text(c, texts_address(c, offsetof(CardTexts, file)), c.text(c.arg(kFile), kFileNameBytes),
             kFileNameBytes);
    q.buffer = c.arg(kBuffer);
    q.length = c.sarg(kLength);
    q.seek = c.sarg(kSeek);
    flags_of(c).done &= kFolderKnown;
    c.slot(c.globals.mcseq_state) = kScan;
    const uint32_t title = c.arg(kTitle), active = c.arg(kActiveTitle);
    if (!title) {
        return;
    }
    q.title = title;
    q.active_title = active ? active : title;
    if (!q.window_open) {
        place_window(c);
        q.window_open = 1;
        const uint32_t pages = c.word(c.word(c.globals.front) + kPageCountOffset);
        c.nestedCall(c.globals.frontPageSet, kSmallFrameBytes, {pages, c.globals.mcseq_page});
    }
}

/** The window for a tick: it answers the pad and lays out its rows. */
class Window {
  public:
    Window(GuestCall &call, WindowPage &page)
        : c_(call), q_(sequence_of(call)), t_(texts_of(call)), f_(flags_of(call)),
          state_(call.slot(call.globals.mcseq_state)), page_(page), box_(window_box(call)) {}

    void tick() {
        switch (state_) {
        case kStartPoll:
            page_.row = 1;
            break;
        case kPoll:
        case kPolled:
            choose();
            break;
        case kMessage:
        case kQuestion:
            take_buttons();
            widen();
            break;
        default:
            show_progress();
        }
        page_.count = rows_;
    }

  private:
    uint32_t pressed() const {
        return player_controller(c_, q_.controller, false)->pressed;
    }

    /** Adds a row at a height. The menu code centres its text. The height goes to it on the stack,
     *  as the second of two halfwords. */
    void add(int y, uint32_t text, uint16_t flags = 0, uint16_t number = 0) {
        const uint32_t at = getRegU32(c_.ctx, kStackPointerRegister) - kSmallFrameBytes;
        const std::span place(c_.memory<int16_t>(at, 2), 2);
        place[0] = 0;
        place[1] = static_cast<int16_t>(y);
        t_.rows[rows_] = {
            .text = text, .number = number, .flags = static_cast<uint16_t>(kCentred | flags)};
        c_.nestedCall(c_.globals.stdMenuitemmake, kSmallFrameBytes,
                      {page_.boxes + rows_ * uint32_t{sizeof(PageBox)}, at,
                       texts_address(c_, offsetof(CardTexts, rows) + rows_ * sizeof(MenuRow))});
        ++rows_;
    }

    /** The cards to choose from. */
    uint32_t list_cards() {
        uint32_t count = 0;
        for (uint32_t at = 0; at < kCardSlots; ++at) {
            if (is_card(t_.kinds[at])) {
                cards_[count++] = static_cast<int32_t>(at);
            }
        }
        return count;
    }
    const Label &prompt(uint32_t count) const {
        if (count) {
            return kSelectCard;
        }
        return q_.extras ? kNoCardYet : kInsertCard;
    }
    /** Writes the name of a card that is in the list and returns its address. */
    uint32_t listed_name(uint32_t row) const {
        const uint32_t bytes = c_.globals.languages ? kSlotNameBytes : kEarlySlotNameBytes;
        const uint32_t at = texts_address(c_, sizeof(CardTexts)) + row * bytes;
        put_text(c_, at, card_name(c_, cards_[row]), bytes);
        return at;
    }
    uint32_t extra_text(uint32_t index) const {
        return c_.word(c_.globals.mcseq_sequence +
                       static_cast<uint32_t>(offsetof(CardSequence, extra)) + index * kWordBytes);
    }

    /** Lays out the cards and the other choices, and takes the pad. */
    void choose() {
        const uint32_t count = list_cards();
        const uint32_t total = count + q_.extras;
        if (page_.row == 0 || page_.row > total) {
            page_.row = 1;
        }
        if (total > kRowsThatFit) {
            const int height = static_cast<int>(total - kRowsThatFit) * kRowStep;
            box_.y -= height / 2;
            box_.h += height;
        }
        int y = box_.y + kRowTop;
        add(y, q_.title, kBigFont);
        y += kTitleStep + (total ? 0 : kEmptyStep);
        add(y, label_of(c_, prompt(count)));
        y += kPromptStep;
        for (uint32_t i = 0; i < total; ++i, y += kRowStep) {
            add(y, i < count ? listed_name(i) : extra_text(i - count), 0,
                static_cast<uint16_t>(i + 1));
        }
        add(box_.y + box_.h - kLegendBottom, label_of(c_, total ? kLegendAccept : kLegendCancel));
        steer(count, total);
    }

    void steer(uint32_t count, uint32_t total) {
        const uint32_t buttons = pressed();
        if ((buttons & kUp) && page_.row > 1) {
            --page_.row;
            play(c_, kSoundMove);
        } else if ((buttons & kDown) && page_.row < total) {
            ++page_.row;
            play(c_, kSoundMove);
        } else if (buttons & kCross) {
            accept(count, total);
        } else if (buttons & kTriangle) {
            state_ = kEnded;
            q_.line1 = label_of(c_, kCancelled);
            q_.result = kResultCancelled;
        }
    }

    /** Takes the row in focus: a card, which the look in work still has to end for, or a choice
     *  that is no card, which ends the sequence. */
    void accept(uint32_t count, uint32_t total) {
        if (page_.row == 0 || page_.row > total) {
            return;
        }
        play(c_, kSoundAccept);
        if (page_.row <= count) {
            q_.success = kUseCard;
            state_ = kPolled;
            q_.card = cards_[page_.row - 1];
        } else {
            q_.card = kNoCard;
            state_ = kSucceeded;
            q_.result = kResultExtra;
        }
    }

    /** Notes the button that answers a message and keeps every button from the page below. */
    void take_buttons() {
        const uint32_t buttons = pressed();
        for (uint32_t i = 0; i < kMessageButtons.size(); ++i) {
            if ((f_.buttons & (1u << i)) && (buttons & kMessageButtons[i])) {
                f_.buttons |= 1u << (i + kPressedShift);
            }
        }
        c_.nestedCall(c_.globals.joyClearAll, kSmallFrameBytes, {q_.controller});
    }

    /** Makes the box fit a long text. The first American release has none. */
    void widen() {
        if (c_.globals.earlyUS || !q_.line1) {
            return;
        }
        const int width = kWidthGap + static_cast<int>(c_.nestedCall(c_.globals.textWidth,
                                                                     kSmallFrameBytes, {q_.line1}));
        if (width > box_.w && width < screen(c_).x.size) {
            box_.x -= (width - box_.w) / 2;
            box_.w = width;
        }
    }

    uint32_t progress_title() const {
        if (f_.done & kScanning) {
            return q_.title;
        }
        return f_.done & kFormatting ? label_of(c_, kFormattingNow) : q_.active_title;
    }

    /** Says what goes on and that the card has to stay in. */
    void show_progress() {
        add(box_.y + kRowTop, progress_title(), kBigFont);
        add(box_.y + kWaitTop, label_of(c_, kWaiting));
        add(box_.y + box_.h - kLegendBottom, label_of(c_, kWarning));
        page_.row = kNoRow;
    }

    GuestCall &c_;
    CardSequence &q_;
    CardTexts &t_;
    SequenceFlags &f_;
    uint32_t &state_;
    WindowPage &page_;
    ZoomBox &box_;
    std::array<int32_t, kCardSlots> cards_{};
    uint32_t rows_ = 0;
};

/** The height of a text, and nothing for none. */
int text_height(GuestCall &c, uint32_t text) {
    return text ? static_cast<int>(c.nestedCall(c.globals.textHeight, kSmallFrameBytes, {text}))
                : 0;
}

/** Draws a text of a message in the middle of the screen. */
void draw_text(GuestCall &c, uint32_t text, int y) {
    c.nestedCall(c.globals.guiDrawFormattedText, kSmallFrameBytes,
                 {text, 0, static_cast<uint32_t>(y), 1, c.word(c.globals.menuitem_fgcol),
                  c.word(c.globals.menuitem_bgcol)});
}

/** Draws the two texts of a message in the middle of the box. */
void draw_message(GuestCall &c) {
    const CardSequence &q = sequence_of(c);
    const ZoomBox &box = window_box(c);
    const int first = text_height(c, q.line1), second = text_height(c, q.line2);
    const int y = box.y + (box.h - (first + second + kTextGap)) / 2;
    if (q.line1) {
        draw_text(c, q.line1, y);
    }
    if (q.line2) {
        draw_text(c, q.line2, q.line1 ? y + first + kTextGap : y);
    }
}

/** Draws the flashing bar behind the row in focus. */
void draw_bar(GuestCall &c, uint32_t page) {
    const uint16_t row = c.memory<WindowPage>(page)->row;
    const uint32_t found =
        row ? c.nestedCall(c.globals.frontGetBox, kSmallFrameBytes, {page, row}) : 0;
    if (found) {
        const PageBox &at = *c.memory<PageBox>(found);
        const ZoomBox &box = window_box(c);
        const int left = box.x + kBarInset, top = screen(c).y.lo + at.y;
        const auto corner = [](int value) { return static_cast<uint32_t>(value); };
        c.nestedCall(c.globals.dlFillRectangle, kSmallFrameBytes,
                     {corner(left), corner(top + 1), corner(left + box.w - 2 * kBarInset),
                      corner(top + at.h - 1),
                      *c.memory<uint8_t>(c.globals.flashalpha) | kBarColour});
    }
    c.nestedCall(c.globals.menuitemHighlight, kSmallFrameBytes, {page});
}
} // namespace

/** Writes the name of a card and returns its address. */
void McseqUnit::mcseqSlotMakeName() {
    result(show_card_name(*this, sarg(0)));
}

/** Returns the name of the card in use, or nothing without one. */
void McseqUnit::mcseqSlotGetLongName() {
    const int32_t card = sequence_of(*this).card;
    result(card == kNoCard ? 0 : show_card_name(*this, card));
}

/** Returns the name of the card in use without the word in front. */
void McseqUnit::mcseqSlotGetShortName() {
    const uint32_t name = show_card_name(*this, sequence_of(*this).card);
    const size_t word_letters =
        globals.languages ? text(language_text(*this, kSlotText), kSlotNameBytes).size() + 1 : 0;
    result(name + static_cast<uint32_t>(word_letters));
}

/** Takes the load or save in work one step further. */
void McseqUnit::mcseqTick() {
    result(Sequence(*this).tick());
}

/** Gives the window its size. */
void McseqUnit::mcseqWindowSet() {
    place_window(*this);
}

/** Draws the window under its rows. */
void McseqUnit::mcseqPageDraw() {
    const uint32_t page = arg(0);
    const uint32_t state = word(globals.mcseq_state);
    nestedCall(globals.windowSet, kSmallFrameBytes, {0, 0, kScreenRight, globals.screenHeight - 1});
    const GameWindow &w = screen(*this);
    nestedCall(globals.dlSetClip, kSmallFrameBytes,
               {static_cast<uint32_t>(w.x.lo), static_cast<uint32_t>(w.y.lo),
                static_cast<uint32_t>(w.x.hi), static_cast<uint32_t>(w.y.hi)});
    nestedCall(globals.windowGfx, kSmallFrameBytes, {});
    nestedCall(globals.zoomboxGfx, kSmallFrameBytes, {0});
    if (state == kMessage || state == kQuestion) {
        draw_message(*this);
    } else {
        draw_bar(*this, page);
    }
}

/** Advances the load or save in work and lays out the window for it. */
void McseqUnit::mcseqPageTick() {
    Sequence(*this).tick();
    place_window(*this);
    Window(*this, *memory<WindowPage>(arg(0))).tick();
}

/** Opens the window. The caller adds its page. */
void McseqUnit::mcseqWindowOpen() {
    place_window(*this);
    sequence_of(*this).window_open = 1;
}

/** Closes the memory card window if it is open. */
void McseqUnit::mcseqWindowClose() {
    uint8_t &opened = sequence_of(*this).window_open;
    if (opened) {
        --slot(word(globals.front) + kPageCountOffset);
    }
    opened = 0;
}

/** Returns the clusters a save needs. */
void McseqUnit::mcseqGetRequiredSpace() {
    result(sequence_of(*this).clusters);
}

/** Returns the result of the memory card sequence. */
void McseqUnit::mcseqGetResult() {
    result(sequence_of(*this).result);
}

/** Tells the menus whether the load or save ended, which button answered a message, or what
 *  became of the card in use. */
void McseqUnit::mcseqGetState() {
    const uint32_t state = word(globals.mcseq_state);
    if (state == kSucceeded || state == kEnded) {
        return result(sequence_of(*this).user);
    }
    if (state == kWatch || state == kWatched) {
        return result(Sequence(*this).tick());
    }
    if (state != kMessage) {
        return result(kBusy);
    }
    const uint32_t pressed = flags_of(*this).buttons >> kPressedShift;
    uint32_t button = 0;
    while (button < kMessageButtons.size() && !(pressed & (1u << button))) {
        ++button;
    }
    result(button < kMessageButtons.size() ? button + 1 : 0);
}

/** Starts to load a file from a card. */
void McseqUnit::mcseqLoad() {
    start_sequence(*this, false);
}

/** Starts to save a file on a card. */
void McseqUnit::mcseqSave() {
    start_sequence(*this, true);
}

/** Stores the controller the memory card sequence listens to. */
void McseqUnit::mcseqController() {
    sequence_of(*this).controller = arg(0);
}

/** Appends an extra option to the memory card sequence. */
void McseqUnit::mcseqAddOption() {
    const uint32_t at = sequence_of(*this).extras++;
    slot(globals.mcseq_sequence + static_cast<uint32_t>(offsetof(CardSequence, extra)) +
         kWordBytes * at) = arg(0);
}

/** Starts to watch the card in use, or notes at once that there is none. */
void McseqUnit::mcseqPollLoop() {
    CardSequence &q = sequence_of(*this);
    const bool selected = q.card != kNoCard;
    q.polled = !selected;
    if (selected) {
        slot(globals.mcseq_state) = kWatch;
        q.ticks = static_cast<int32_t>(globals.frameRate);
    }
}

/** Returns the memory card poll count. */
void McseqUnit::mcseqPollCount() {
    result(sequence_of(*this).polled);
}

/** Marks every memory card as unchecked and clears the current card. */
void McseqUnit::mcseqUnvalidateCards() {
    std::ranges::fill(texts_of(*this).kinds, uint32_t{kCardUnknown});
    sequence_of(*this).card = kNoCard;
    flags_of(*this).done &= ~kFolderKnown;
}

/** Returns the current memory card. */
void McseqUnit::mcseqGetCurCard() {
    result(sequence_of(*this).card);
}

/** Selects a memory card and marks it as unchecked. */
void McseqUnit::mcseqSetCurCard() {
    texts_of(*this).kinds[arg(0) % kCardSlots] = kCardUnknown;
    flags_of(*this).done &= ~kFolderKnown;
    sequence_of(*this).card = sarg(0);
}

/** Counts the memory cards that are present. */
void McseqUnit::mcseqGetNumCards() {
    result(static_cast<uint32_t>(std::ranges::count_if(texts_of(*this).kinds, is_card)));
}

/** Resets the memory card sequence. */
void McseqUnit::mcseqMake() {
    mcseqUnvalidateCards();
    CardSequence &q = sequence_of(*this);
    q.window_open = 0;
    q.controller = 0;
    q.extras = 0;
}

/** Shows a message in the window until one of its buttons is pressed. */
void McseqUnit::mcseqMessage() {
    CardSequence &q = sequence_of(*this);
    const uint32_t line1 = texts_address(*this, offsetof(CardTexts, line1));
    const uint32_t line2 = texts_address(*this, offsetof(CardTexts, line2));
    if (arg(1)) {
        put_text(*this, line1, text(arg(1), kLineBytes), kLineBytes);
    }
    if (arg(2)) {
        put_text(*this, line2, text(arg(2), kLineBytes), kLineBytes);
    }
    q.line1 = line1;
    q.line2 = line2;
    flags_of(*this).buttons = arg(0);
    slot(globals.mcseq_state) = kMessage;
}

/** Returns the message about what became of a card. */
void McseqUnit::mcseqGetMsg() {
    result(message_address(*this, arg(0)));
}
