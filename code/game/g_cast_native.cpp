// SPDX-License-Identifier: GPL-3.0-or-later
// The characters that the host adds to the guest. Its character table has rows that no character of
// the disc fills. They get a name, a body and a voice before the boot. The native functions of the
// front end, of the files and of the sounds then let the players walk through them on Character
// Select and offer them for the bots.
#include "g_cast.h"
#include "g_dl_native.h"
#include "g_file_native.h"
#include "g_public.h"
#include "g_rooms.h"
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
/** The fields that a PAL console shows in a second. */
constexpr uint32_t kPalFieldRate = 50;

/** How long a field of the console of an edition lasts in seconds. */
float field_seconds(const GuestSymbols &at) {
    const uint64_t field =
        at.frameRate == kPalFieldRate ? dfs::sys::kPalFieldNs : dfs::sys::kNtscFieldNs;
    return static_cast<float>(static_cast<double>(field) /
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

/** Writes into the memory of a guest that has not started. */
class Tables {
  public:
    Tables(uint8_t *ram, const GuestSymbols &at) : ram_(ram), at_(at) {}

    /** Gives every row a character that the guest can load. A profile may name one of a pack that
     *  is gone, and it then gets the first of the disc under the name of a blank row. */
    void clear(uint32_t row) {
        const uint32_t models = chr(row) + voice_offset() + kWordBytes;
        const uint32_t first = chr(0) + voice_offset() + kWordBytes;
        std::memcpy(ram_ + models, ram_ + first, at_.scaleStride - voice_offset() - kWordBytes);
    }

    /** Fills one row. */
    void fill(const GameCastRow &entry) {
        const uint32_t row = entry.row, body = chr(row) + voice_offset();
        put(body + kWordBytes, row);
        put(body + 2 * kWordBytes, row + kSelectProps);
        put(body + kGenderOffset, 0);
        put(body, voice(entry));
        for (const uint32_t prop : {row, row + kSelectProps}) {
            put(at_.proptable + prop * kPropBytes + kPropSkeletonOffset, 0);
        }
        put(at_.unlock_playable_chrs + row * kUnlockBytes, kUnlockOpen);
        std::memcpy(ram_ + at_.fe_animation_list + row * sizeof kPerformance, kPerformance.data(),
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
        return at_.chrs + row * at_.scaleStride;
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
    const GuestSymbols &at_;
    uint32_t next_ = kRoomStart, voices_ = 0;
    std::vector<uint32_t> names_;
};

/** The place of a row in the order of Character Select, or the end for one of a pack. */
uint32_t place_of(const GuestCall &call, uint32_t row) {
    const uint8_t *order = call.memory<uint8_t>(call.globals.characterorder, kOrderRows);
    return static_cast<uint32_t>(std::find(order, order + kOrderRows, row) - order);
}

/** The character in the profile of the player whose page runs. */
uint32_t &chosen(GuestCall &call) {
    const GuestSymbols &at = call.globals;
    const uint32_t player = call.word(call.word(at.front));
    const uint32_t profile = call.word(at.playersignon + player * kWordBytes);
    return call.slot(call.word(at.signonarray) + profile * static_cast<uint32_t>(sizeof(Signon)) +
                     kProfileCharacterOffset);
}
} // namespace

void game_set_cast(uint8_t *ram, std::span<const GameCastRow> rows) {
    const GuestSymbols *at = game_symbols();
    if (!at) {
        throw std::runtime_error("No edition is chosen for the characters of the packs");
    }
    g_rows.clear();
    Tables tables(ram, *at);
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

void cast_browse(GuestCall &call, bool forward) {
    const uint32_t before = g_rows.empty() ? uint32_t{0} : chosen(call);
    const bool of_story = call.arg(0) != 0;
    if (g_rows.empty() || of_story) {
        return call.runBody();
    }
    const auto at = std::ranges::find(g_rows, before);
    const auto edge = forward ? g_rows.end() - 1 : g_rows.begin();
    if (at != g_rows.end() && at != edge) {
        chosen(call) = forward ? *std::next(at) : *std::prev(at);
        return;
    }
    call.runBody();
    if (at != g_rows.end()) {
        return;
    }
    const uint32_t from = place_of(call, before), to = place_of(call, chosen(call));
    if (forward ? to <= from : to >= from) {
        chosen(call) = forward ? g_rows.front() : g_rows.back();
    }
}

void cast_offer_bots(GuestCall &call) {
    uint32_t &count = call.slot(call.globals.chrlistnum);
    const uint32_t *list = call.memory<uint32_t>(call.globals.chrlist, kListRows);
    for (const uint32_t row : g_rows) {
        if (count < kListRows && std::find(list, list + count, row) == list + count) {
            call.slot(call.globals.chrlist + count * kWordBytes) = row;
            ++count;
        }
    }
}

void game_set_stage_show(GameStageShow show) {
    g_stage_show = std::move(show);
    g_shown = {};
}

void cast_pose_stage(uint32_t object) {
    for (Shown &shown : g_shown) {
        if (shown.drawn && shown.stage.object == object) {
            shown.drawn = false;
            g_stage_show.pose(shown.stage);
        }
    }
}

// The page would add the step of the root to the place of the character, so there is none while the
// host poses it.
void cast_draw(GuestCall &call) {
    const GuestSymbols &at = call.globals;
    const uint32_t prop = call.arg(0), player = call.word(call.word(at.front)) % kPagePlayers;
    const auto row = static_cast<uint32_t>(
        *call.memory<uint16_t>(call.word(prop + kPropCharacterAt) + kCharacterRow));
    const bool ours = g_stage_show.pose && std::ranges::find(g_rows, row) != g_rows.end();
    Shown &shown = g_shown[player];
    if (!ours || *call.memory<uint8_t>(at.selectPageStates + player) <= kPageChoosing) {
        shown = {};
        return call.runBody();
    }
    GameStage &stage = shown.stage;
    stage.row = row;
    stage.prop = prop;
    stage.object = call.word(prop + kPropObjectAt);
    GameRoomShot shot;
    stage.seen = shot_camera(call, shot);
    std::ranges::copy(shot.view_projection, std::begin(stage.view_projection));
    float *step = call.memory<float>(stage.object + kRootStep, kStepFloats);
    const std::array<float, kStepFloats> held{step[0], step[1], step[2]};
    std::fill_n(step, kStepFloats, 0.0f);
    if (const uint64_t id = g_stage_show.draw(stage)) {
        kick_native_draw(call, id);
    }
    call.runBody();
    std::ranges::copy(held, step);
    stage.seconds += *call.memory<float>(at.updateframesf) * field_seconds(at);
    shown.drawn = true;
}

// Character Select loads no voice from the disc and takes it from the packs in the memory of the
// guest. A voice of the host goes into a memory of its own, which the guest sends to the sound chip
// in the same tick. The host alone keeps a name in the room for names.
std::optional<uint32_t> cast_voice(const GuestCall &call, uint32_t name) {
    const bool ours = name >= kRoomStart && name < kRoomEnd;
    const auto file = ours ? host_file(call, name) : std::nullopt;
    if (!file || file->size() > kVoiceMemoryBytes) {
        return std::nullopt;
    }
    std::memcpy(call.memory<uint8_t>(kVoiceMemory, kVoiceMemoryBytes), file->data(), file->size());
    return kVoiceMemory;
}

void cast_forget_voices(GuestCall &call) {
    const uint32_t voices = call.globals.sounds + kFirstVoiceRow * kSoundBytes;
    for (uint32_t i = 0; !g_rows.empty() && i < kGameCastSounds; ++i) {
        uint32_t &data = call.slot(voices + i * kSoundBytes + kSoundDataOffset);
        data = data == kVoiceMemory ? 0 : data;
    }
}
