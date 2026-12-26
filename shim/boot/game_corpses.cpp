// SPDX-License-Identifier: GPL-3.0-or-later
// Only words are moved here, so every machine of a match gets the same bytes.
#include "boot/game_corpses.h"
#include "boot/game_figure.h"
#include "g_public.h"

namespace dfs::corpses {
using figure::kObjectModel;
using figure::peek;
namespace {
/** From a prop: its type, which a corpse has its own of, its object and its corpse record. */
constexpr uint32_t kPropType = 8, kPropObject = 32, kPropRecord = 352, kCorpseType = 4096;
/** The corpse records of the guest, each with a word that says it is used. */
constexpr uint32_t kRecords = 30;
/** The spawn transitions: how many, their bytes, the words of one, and the types that are free and
 *  that fade a corpse out. */
constexpr uint32_t kTransitions = 14, kTransitionBytes = 32, kPhaseWord = 4, kLockedWord = 8,
                   kPropWord = 12, kTimeWord = 16, kDetachedWord = 20, kSpecialWord = 24,
                   kColourWord = 28;
constexpr uint32_t kFreeType = UINT32_MAX, kFadeType = 5;
/** From an object: the words that override how it is drawn, the last one its alpha. */
constexpr uint32_t kOverrideStates = 296, kOverrideSecondByte = 4, kOverrideThirdByte = 8,
                   kOverrideAlpha = 12;

/** Writes the words of an object that override how it is drawn so that none does. */
void show_unfaded(uint32_t object, uint32_t unfaded) {
    const uint32_t states = object + kOverrideStates;
    if (!peek<uint32_t>(states + kOverrideAlpha)) {
        return;
    }
    ::guest::wr32(states, unfaded);
    ::guest::wr32(states + kOverrideSecondByte, UINT32_MAX);
    ::guest::wr32(states + kOverrideThirdByte, UINT32_MAX);
    ::guest::wr32(states + kOverrideAlpha, 0);
}

/** The address of the first transition with a type and, when one is given, a prop. Zero for none.
 */
uint32_t transition(uint32_t first, uint32_t type, std::optional<uint32_t> prop) {
    for (uint32_t i = 0; first != 0 && i < kTransitions; ++i) {
        const uint32_t at = first + i * kTransitionBytes;
        if (peek<uint32_t>(at) != type) {
            continue;
        }
        if (!prop || peek<uint32_t>(at + kPropWord) == prop) {
            return at;
        }
    }
    return 0;
}
} // namespace

bool stands(const Corpse &corpse) {
    const auto type = peek<uint32_t>(corpse.prop + kPropType);
    const auto object = peek<uint32_t>(corpse.prop + kPropObject);
    const auto model = peek<uint32_t>(corpse.object + kObjectModel);
    const auto record = peek<uint32_t>(corpse.prop + kPropRecord);
    const auto index = record ? peek<uint32_t>(*record) : std::nullopt;
    const bool other = type != kCorpseType || object != corpse.object || !corpse.model;
    const bool unrecorded = !index || *index >= kRecords;
    if (other || model != corpse.model || unrecorded) {
        return false;
    }
    const auto used =
        peek<uint32_t>(game_corpse_table().used + *index * static_cast<uint32_t>(sizeof(uint32_t)));
    return used && *used != 0;
}

std::optional<Corpse> read(uint32_t object, uint32_t prop) {
    const auto model = peek<uint32_t>(object + kObjectModel);
    const Corpse corpse{prop, object, model.value_or(0)};
    return stands(corpse) ? std::optional(corpse) : std::nullopt;
}

bool take(const Corpse &corpse) {
    const GameCorpseTable table = game_corpse_table();
    const uint32_t at = transition(table.transitions, kFadeType, corpse.prop);
    if (at == 0) {
        return false;
    }
    ::guest::wr32(at, kFreeType);
    show_unfaded(corpse.object, table.unfaded);
    return true;
}

bool give_back(const Corpse &corpse) {
    const uint32_t at = transition(game_corpse_table().transitions, kFreeType, {});
    if (at == 0) {
        return false;
    }
    ::guest::wr32(at, kFadeType);
    ::guest::wr32(at + kPhaseWord, 0);
    ::guest::wr32(at + kLockedWord, 1);
    ::guest::wr32(at + kPropWord, corpse.prop);
    ::guest::wr32(at + kTimeWord, 0); // the float zero
    ::guest::wr32(at + kDetachedWord, 1);
    ::guest::wr32(at + kSpecialWord, 0);
    ::guest::wr32(at + kColourWord, UINT32_MAX);
    return true;
}
} // namespace dfs::corpses
