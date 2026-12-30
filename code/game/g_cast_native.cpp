// SPDX-License-Identifier: GPL-3.0-or-later
// The characters that the host adds to the guest. Its character table has rows that no character of
// the disc fills. They get a name, a body and a voice before the boot. The hooks then let the
// players walk through them on Character Select and offer them for the bots.
#include "g_native.h"
#include "g_public.h"
#include "sys/sys_time.h"
extern "C" {
#include "g_session.h"
}
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
/** The tables of one edition, from the symbol maps of the Decomp. */
struct CastSymbols {
    std::string_view version;
    uint32_t chrs, chr_bytes, props, unlocks, performances, order, sounds, languages, list,
        list_count, page_states;
};
constexpr std::array kEditions = {
    CastSymbols{"us-2.0", 0x003650e0, 44, 0x003590c0, 0x003331d8, 0x00352fe0, 0x003536b0,
                0x0031e180, 0x002f2c18, 0x01fc2b48, 0x003aff50, 0x003aff28},
    CastSymbols{"us-1.1", 0x00359f20, 48, 0x0034def0, 0x00327fb0, 0x00347dd8, 0x003484a8,
                0x00312ec0, 0, 0x01fbb218, 0x003a4648, 0x003a4620},
    CastSymbols{"eu", 0x00365470, 44, 0x00359450, 0x00333558, 0x00353378, 0x00353a48, 0x0031e500,
                0x002f2f98, 0x01fbf5c8, 0x003ca158, 0x003ca130}};

/** The room for names, right below the first byte of the program. The guest builds one of its two
 *  drawing lists from 0x100000 on, and the other one has room for 240000 words (dmalists of
 * boss.c), so no list gets past 0x1ea600. */
constexpr uint32_t kRoomStart = 0x001ec000, kRoomEnd = 0x001f8000;
/** The memory that holds the one voice which Character Select sends to the sound chip. */
constexpr uint32_t kVoiceMemory = kRoomEnd, kVoiceMemoryBytes = 0x8000;
/** From the prop of a row in a match to the one that Character Select shows. */
constexpr uint32_t kSelectProps = 80;
constexpr uint32_t kPropBytes = 28, kPropSkeletonOffset = 16;
constexpr uint32_t kUnlockBytes = 16, kUnlockOpen = 1;
constexpr uint32_t kNamesBytes = 4, kGenderOffset = 12;
/** The rows that the order of Character Select holds. */
constexpr uint32_t kOrderRows = 64;
/** The numbers of a voice: up to 18 lines of pain, up to 6 of death and the one of the stage. */
constexpr size_t kPainLines = 18, kDeathLines = 6, kVoiceNumbers = 25;
/** The sound table, and the first of its rows that only the blank characters use. */
constexpr uint32_t kSoundBytes = 36, kSoundFileOffset = 4, kSoundPitchOffset = 18,
                   kSoundVolumeOffset = 20, kSoundDataOffset = 28, kFirstVoiceRow = 785;
/** The languages of a program, and the texts of each. */
constexpr uint32_t kLanguages = 5, kTexts = 0x1378 / kWordBytes;
/** Standing, the turn to the player and standing again. No weapon and no prop come with it. */
constexpr std::array<uint32_t, 5> kPerformance = {654, 634, 654, 0, 0};
/** The most rows of the list that the players pick bots from. */
constexpr uint32_t kListRows = 80;
constexpr uint32_t kProfileCharacterOffset = offsetof(Signon, preferences) + 84;

/** The players of Character Select, and the state of a page whose player has not confirmed. */
constexpr uint32_t kPagePlayers = 4;
constexpr uint8_t kPageChoosing = 2;
/** From a prop: its object and the record of its character, and from that the row of it. */
constexpr uint32_t kPropObjectAt = 32, kPropCharacterAt = 352, kCharacterRow = 4;
/** From an object: the step that its root took in this tick, which the page adds to its place. */
constexpr uint32_t kRootStep = 128, kStepFloats = 3;
/** How long a field of a console lasts in seconds. */
constexpr float field_seconds(uint64_t nanoseconds) {
    return static_cast<float>(static_cast<double>(nanoseconds) /
                              static_cast<double>(dfs::sys::kNsPerSecond));
}

/** What shows the characters of the host after a player confirmed one. */
GameStageShow g_stage_show;
/** The stage of each player as it was last drawn, and the time of its next draw. A stage that was
 *  not drawn since its last pose takes no other one, so none reaches into a match. */
struct Shown {
    GameStage stage;
    bool drawn = false;
};
std::array<Shown, kPagePlayers> g_shown;

/** The rows that a character of the host fills, in the order the players see. */
std::vector<uint32_t> g_rows;

/** The tables of the edition in play. */
const CastSymbols &symbols() {
    const auto at =
        std::ranges::find(kEditions, std::string_view(game_version()), &CastSymbols::version);
    if (at == kEditions.end()) {
        throw std::runtime_error("No edition is chosen for the characters of the packs");
    }
    return *at;
}

/** Writes into the memory of a guest that has not started. */
class Tables {
  public:
    Tables(uint8_t *ram, const CastSymbols &at) : ram_(ram), at_(at) {}

    /** Gives every row a character that the guest can load. A profile may name one of a pack that
     *  is gone, and it then gets the first of the disc under the name of a blank row. */
    void clear(uint32_t row) {
        const uint32_t models = chr(row) + voice_offset() + kWordBytes;
        const uint32_t first = chr(0) + voice_offset() + kWordBytes;
        std::memcpy(ram_ + models, ram_ + first, at_.chr_bytes - voice_offset() - kWordBytes);
    }

    /** Fills one row. */
    void fill(const GameCastRow &entry) {
        const uint32_t row = entry.row, body = chr(row) + voice_offset();
        put(body + kWordBytes, row);
        put(body + 2 * kWordBytes, row + kSelectProps);
        put(body + kGenderOffset, 0);
        put(body, voice(entry));
        for (const uint32_t prop : {row, row + kSelectProps}) {
            put(at_.props + prop * kPropBytes + kPropSkeletonOffset, 0);
        }
        put(at_.unlocks + row * kUnlockBytes, kUnlockOpen);
        std::memcpy(ram_ + at_.performances + row * sizeof kPerformance, kPerformance.data(),
                    sizeof kPerformance);
        name(row, text(entry.title));
    }

    /** Points the guest at the names, which every language shares. */
    void publish_names() {
        for (uint32_t i = 0; at_.languages != 0 && i < kLanguages; ++i) {
            const uint32_t table = at_.languages + i * kWordBytes, old = get(table);
            if (old == 0) {
                continue;
            }
            const uint32_t longer =
                take(static_cast<uint32_t>((kTexts + names_.size()) * kWordBytes));
            std::memcpy(ram_ + longer, ram_ + old, size_t{kTexts} * kWordBytes);
            std::memcpy(ram_ + longer + size_t{kTexts} * kWordBytes, names_.data(),
                        names_.size() * kWordBytes);
            put(table, longer);
        }
    }

  private:
    uint32_t chr(uint32_t row) const {
        return at_.chrs + row * at_.chr_bytes;
    }
    /** Where the voice stands in a row: behind two text numbers, or behind two pointers in the
     *  edition that has one language. */
    uint32_t voice_offset() const {
        return at_.languages != 0 ? kNamesBytes : 2 * kNamesBytes;
    }
    uint32_t get(uint32_t address) const {
        uint32_t value = 0;
        std::memcpy(&value, ram_ + address, sizeof value);
        return value;
    }
    template <class T> void put(uint32_t address, T value) {
        std::memcpy(ram_ + address, &value, sizeof value);
    }
    /** Takes room that no part of the program uses. */
    uint32_t take(uint32_t bytes) {
        const uint32_t at = next_;
        next_ += (bytes + kWordAlignMask) & ~uint32_t{kWordAlignMask};
        if (next_ > kRoomEnd) {
            throw std::runtime_error("The characters of the packs need more memory than is free");
        }
        return at;
    }
    /** Puts a text into the free room. */
    uint32_t text(const std::string &value) {
        const uint32_t at = take(static_cast<uint32_t>(value.size() + 1));
        std::memcpy(ram_ + at, value.c_str(), value.size() + 1);
        return at;
    }
    /** Names a row, on Character Select and in a match. */
    void name(uint32_t row, uint32_t title) {
        if (at_.languages == 0) {
            put(chr(row), title);
            put(chr(row) + kWordBytes, title);
            return;
        }
        const auto number = static_cast<uint16_t>(kTexts + names_.size());
        names_.push_back(title);
        put(chr(row), number);
        put(chr(row) + static_cast<uint32_t>(sizeof number), number);
    }
    /** Gives a sound a row of the sound table and returns its number. */
    uint16_t sound(const GameCastSound &line) {
        if (voices_ == kGameCastSounds) {
            throw std::runtime_error("The characters of the packs have more sounds than fit");
        }
        const auto number = static_cast<uint16_t>(kFirstVoiceRow + voices_++);
        const uint32_t entry = at_.sounds + number * kSoundBytes;
        put(entry + kSoundFileOffset, text("host0:" + line.file));
        put(entry + kSoundPitchOffset, line.pitch);
        put(entry + kSoundVolumeOffset, line.volume);
        return number;
    }
    /** Makes the voice of a character. A zero ends its pain and its death. */
    uint32_t voice(const GameCastRow &entry) {
        if (entry.pain.size() > kPainLines || entry.death.size() > kDeathLines) {
            throw std::runtime_error(entry.title + " has more lines than a voice of the game");
        }
        std::array<uint16_t, kVoiceNumbers> numbers{};
        std::ranges::transform(entry.pain, numbers.begin(),
                               [this](const GameCastSound &line) { return sound(line); });
        std::ranges::transform(entry.death, numbers.begin() + kPainLines,
                               [this](const GameCastSound &line) { return sound(line); });
        if (entry.select) {
            numbers.back() = sound(*entry.select);
        }
        const uint32_t at = take(sizeof numbers);
        std::memcpy(ram_ + at, numbers.data(), sizeof numbers);
        return at;
    }

    uint8_t *ram_;
    const CastSymbols &at_;
    uint32_t next_ = kRoomStart, voices_ = 0;
    std::vector<uint32_t> names_;
};

/** The place of a row in the order of Character Select, or the end for one of a pack. */
uint32_t place_of(const Call &call, uint32_t row) {
    const uint8_t *order = call.memory<uint8_t>(symbols().order, kOrderRows);
    return static_cast<uint32_t>(std::find(order, order + kOrderRows, row) - order);
}

/** The character in the profile of the player whose page runs. */
uint32_t &chosen(Call &call) {
    const uint32_t player = call.word(call.word(call.globals.front));
    const uint32_t profile = call.word(call.session().playersignon + player * kWordBytes);
    return call.slot(call.word(call.session().signonarray) +
                     profile * static_cast<uint32_t>(sizeof(Signon)) + kProfileCharacterOffset);
}
} // namespace

void game_set_cast(uint8_t *ram, std::span<const GameCastRow> rows) {
    g_rows.clear();
    Tables tables(ram, symbols());
    for (const uint32_t row : kGameBlankRows) {
        tables.clear(row);
    }
    for (const GameCastRow &entry : rows) {
        if (std::ranges::find(kGameBlankRows, entry.row) == kGameBlankRows.end()) {
            throw std::invalid_argument("A character of the disc stands in row " +
                                        std::to_string(entry.row));
        }
        tables.fill(entry);
        g_rows.push_back(entry.row);
    }
    if (!rows.empty()) {
        tables.publish_names();
    }
}

/** Goes one character on from the one in the profile. The packs stand behind the last character of
 *  the disc. The guest knows its own, and for one it does not know it starts at the end. */
void Call::browseCast(bool forward) {
    const uint32_t before = g_rows.empty() ? uint32_t{0} : chosen(*this);
    const bool of_story = arg(0) != 0;
    if (g_rows.empty() || of_story) {
        return runBody();
    }
    const auto at = std::ranges::find(g_rows, before);
    const auto edge = forward ? g_rows.end() - 1 : g_rows.begin();
    if (at != g_rows.end() && at != edge) {
        chosen(*this) = forward ? *std::next(at) : *std::prev(at);
        return;
    }
    runBody();
    if (at != g_rows.end()) {
        return;
    }
    const uint32_t from = place_of(*this, before), to = place_of(*this, chosen(*this));
    if (forward ? to <= from : to >= from) {
        chosen(*this) = forward ? g_rows.front() : g_rows.back();
    }
}

/** Goes to the character before the chosen one. */
void Call::fxSelectCharLeft() {
    browseCast(false);
}

/** Goes to the character behind the chosen one. */
void Call::fxSelectCharRight() {
    browseCast(true);
}

/** The guest calls this right after it listed who may be a bot. */
void Call::botsetInit() {
    uint32_t &count = slot(symbols().list_count);
    for (const uint32_t row : g_rows) {
        const uint32_t *list = memory<uint32_t>(symbols().list, kListRows);
        if (count < kListRows && std::find(list, list + count, row) == list + count) {
            slot(symbols().list + count * kWordBytes) = row;
            ++count;
        }
    }
    runBody();
}

void game_set_stage_show(GameStageShow show) {
    g_stage_show = std::move(show);
    g_shown = {};
}

/** Poses the character of a stage after the guest animated the object of it. */
void Call::poseStage(uint32_t object) {
    for (Shown &shown : g_shown) {
        if (shown.drawn && shown.stage.object == object) {
            shown.drawn = false;
            g_stage_show.pose(shown.stage);
        }
    }
}

/** Draws the character of a player on Character Select. From the confirm on the host shows one of
 *  its own. The page would add the step of the root to the place of the character, so there is none
 *  while the host poses it. */
void Call::drawChar() {
    const uint32_t prop = arg(0), player = word(word(globals.front)) % kPagePlayers;
    const auto row =
        static_cast<uint32_t>(*memory<uint16_t>(word(prop + kPropCharacterAt) + kCharacterRow));
    const bool ours = g_stage_show.pose && std::ranges::find(g_rows, row) != g_rows.end();
    Shown &shown = g_shown[player];
    if (!ours || *memory<uint8_t>(symbols().page_states + player) <= kPageChoosing) {
        shown = {};
        return runBody();
    }
    GameStage &stage = shown.stage;
    stage.row = row;
    stage.prop = prop;
    stage.object = word(prop + kPropObjectAt);
    GameRoomShot shot;
    stage.seen = shotCamera(shot);
    std::ranges::copy(shot.view_projection, std::begin(stage.view_projection));
    float *step = memory<float>(stage.object + kRootStep, kStepFloats);
    const std::array<float, kStepFloats> held{step[0], step[1], step[2]};
    std::fill_n(step, kStepFloats, 0.0f);
    if (const uint64_t id = g_stage_show.draw(stage)) {
        kickNativeDraw(id);
    }
    runBody();
    std::ranges::copy(held, step);
    const bool pal = symbols().version == "eu";
    stage.seconds += *memory<float>(globals.env.updateframesf) *
                     field_seconds(pal ? dfs::sys::kPalFieldNs : dfs::sys::kNtscFieldNs);
    shown.drawn = true;
}

/** Finds a file in the packs that lie in the memory of the guest. Character Select loads no voice
 *  from the disc and takes it from there. A voice of the host goes into a memory of its own, which
 *  the guest sends to the sound chip in the same tick. The host alone keeps a name there. */
void Call::fileGetMem() {
    const uint32_t name = arg(0);
    const bool ours = name >= kRoomStart && name < kRoomEnd;
    const auto file = ours ? hostFile(name) : std::nullopt;
    if (!file || file->size() > kVoiceMemoryBytes) {
        return runBody();
    }
    std::memcpy(memory<uint8_t>(kVoiceMemory, kVoiceMemoryBytes), file->data(), file->size());
    result(kVoiceMemory);
}

/** The guest remembers where it found a sound. The memory of the voices holds another one by the
 *  next time, so it has to ask again. */
void Call::soundTick() {
    for (uint32_t i = 0; !g_rows.empty() && i < kGameCastSounds; ++i) {
        uint32_t &data =
            slot(symbols().sounds + (kFirstVoiceRow + i) * kSoundBytes + kSoundDataOffset);
        data = data == kVoiceMemory ? 0 : data;
    }
    runBody();
}
