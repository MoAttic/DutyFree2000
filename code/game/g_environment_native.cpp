// SPDX-License-Identifier: GPL-3.0-or-later
extern "C" {
#include "g_environment.h"
}
#include "g_native.h"
#include <algorithm>
#include <utility>
#include <vector>

/** Named numbers of the environment routines: record offsets, limits, masks and frame sizes. */
namespace {
constexpr int kBagSpawnLimit = 6;
constexpr int kBaseEntryBytes = 8;
constexpr int kControlsWeaponChangeOffset = 88;
constexpr int kCorpseFlagsOffset = 16;
constexpr int kDoorActivateOffset = 28;
constexpr int kDoorBodyOffset = 352;
constexpr int kDoorLockedOffset = 20;
constexpr int kDoorOpenOffset = 24;
constexpr int kDropSpawnLimit = 20;
constexpr int kEscortLimit = 5;
constexpr int kHealthSpawnLimit = 25;
constexpr int kInstanceWordCount = 8;
constexpr int kOptionMaskAutoAim = 128;
constexpr int kOptionMaskCrouch = 4;
constexpr int kOptionMaskLookAhead = 8;
constexpr int kOptionMaskVibration = 16;
constexpr int kOverrideFlagsIndex = 3;
constexpr int kOverrideStateCount = 4;
constexpr int kOverrideStatesOffset = 296;
constexpr int kPlayerControlsOffset = 24;
constexpr int kPortalFlagsOffset = 22;
constexpr int kPropEntryBytes = 28;
constexpr int kPropFlagCanNotPush = 16;
constexpr int kPropFlagCanPush = 8;
constexpr int kPropFlagsOffset = 24;
constexpr int kSoundBatchLimit = 200;
constexpr uint32_t kSpawnEntryBytes = 8u;
constexpr uint32_t kSoundBufferBytes = sizeof(SoundBuffer);
constexpr uint32_t kSoundCommandBytes = sizeof(SoundCommand);
constexpr int kTwoWordBytes = 8;
constexpr int kWeaponSpawnLimit = 35;
constexpr int kZbValCount = 3;
} // namespace

namespace {
/** Reads the flag word of a prop table entry. */
uint32_t propFlags(Call &c) {
    return c.word(c.globals.env.proptable + kPropEntryBytes * c.arg(0) + kPropFlagsOffset);
}
/** Returns the door body address of the door the call names. */
uint32_t door(Call &c) {
    return c.word(c.word(c.globals.env.doors + kWordBytes * c.arg(0)) + kDoorBodyOffset);
}
/** Appends a spawn point to a pickup table up to its limit. */
void spawn(Call &c, uint32_t table, uint32_t size, int limit) {
    auto count = c.memory<int32_t>(size);
    dfs_addSpawn(c.memory<uint32_t>(table + kSpawnEntryBytes * static_cast<uint32_t>(*count), 2),
                 count, limit, c.arg(0), c.arg(1));
}
/** Returns a reference to the flag half word of a level portal. */
uint16_t &portalFlags(Call &c) {
    auto portals = c.word(c.globals.env.levelportals);
    return *c.memory<uint16_t>(c.word(portals + kWordBytes * c.arg(0)) + kPortalFlagsOffset);
}
/** Returns the control settings address of the current player. */
uint32_t controls(Call &c) {
    return c.word(c.word(c.globals.env.currentplayer) + kPlayerControlsOffset);
}
/** Sets or clears one control option bit from the value the call names. */
void option(Call &c, uint16_t mask, bool inverted = false) {
    dfs_controlFlag(c.memory<uint16_t>(controls(c) + 2), mask, (c.word(c.arg(0)) != 0) != inverted);
}
/** Returns the guest address of the sound buffer the call selects. */
uint32_t buffer(Call &c) {
    return c.globals.env.soundbuffers + kSoundBufferBytes * c.arg(0);
}
/** Resets the glow, flare and torch counters. */
void clearEffects(Call &c) {
    const auto &e = c.globals.env;
    c.slot(e.numglows) = 0;
    c.slot(e.numflarefx) = 0;
    c.slot(e.numtorches) = 0;
}
} // namespace

/** Returns the bounds recalculation bit of a prop. */
void Call::propNeedsBoundsCalculating() {
    result(propFlags(*this) & 1);
}
/** Returns the bit that stops a prop from pushing others. */
void Call::propDoCollisionsCanNotPush() {
    result(propFlags(*this) & kPropFlagCanNotPush);
}
/** Returns the bit that lets a prop push others. */
void Call::propDoCollisionsCanPush() {
    result(propFlags(*this) & kPropFlagCanPush);
}
/** Returns the draw flags of the props for the local player count. */
void Call::getPropViewportDrawFlags() {
    result(dfs_viewportFlags(static_cast<unsigned>(localPlayers())));
}
/** Sets the activation bit of a door. */
void Call::doorActivate() {
    slot(arg(0) + kDoorActivateOffset) |= 1;
}
/** Locks a door. */
void Call::doorLock() {
    slot(door(*this) + kDoorLockedOffset) = 1;
}
/** Unlocks a door. */
void Call::doorUnlock() {
    slot(door(*this) + kDoorLockedOffset) = 0;
}
/** Marks a door as opening. */
void Call::doorOpen() {
    slot(door(*this) + kDoorOpenOffset) = 1;
}
/** Marks a door as closing. */
void Call::doorClose() {
    slot(door(*this) + kDoorOpenOffset) = 0;
}
/** Updates the flags of a corpse prop for one frame. */
void Call::corpsePropTick() {
    auto &flags = slot(arg(0) + kCorpseFlagsOffset);
    flags = dfs_corpseFlags(flags);
}

/** Clears the level special pointer unless the level restarts. */
void Call::specialEnd() {
    if (!word(sys().restart)) {
        slot(globals.env.levelspecials) = 0;
    }
}

/** Adds a spawn point to the weapon pickup list. */
void Call::enemyAddToWeaponList() {
    spawn(*this, globals.env.weaponspawn, globals.env.numPickupWeapons, kWeaponSpawnLimit);
}
/** Adds a spawn point to the bag pickup list. */
void Call::enemyAddToBagList() {
    spawn(*this, globals.env.bagspawn, globals.env.numPickupBags, kBagSpawnLimit);
}
/** Adds a spawn point to the health pickup list. */
void Call::enemyAddToHealthList() {
    spawn(*this, globals.env.healthspawn, globals.env.numPickupHealth, kHealthSpawnLimit);
}
/** Adds a spawn point to the drop pickup list. */
void Call::enemyAddToDropList() {
    spawn(*this, globals.env.dropspawn, globals.env.numPickupDrops, kDropSpawnLimit);
}
/** Returns the number of enemy bases. */
void Call::enemyGetNumBases() {
    result(word(globals.env.numBases));
}
/** Returns the entry of one enemy base. */
void Call::enemyGetBase() {
    result(word(globals.env.bases + arg(0) * kBaseEntryBytes + kWordBytes));
}
/** Appends an escort to the escort list up to its limit. */
void Call::enemyAddToEscortList() {
    auto &count = slot(globals.env.numEscorts);
    slot(globals.env.escort + kWordBytes * count) = arg(0);
    if (static_cast<int32_t>(count) < kEscortLimit) {
        ++count;
    }
}
/** Sets the disabled bit of a level portal. */
void Call::bgPortalDisable() {
    portalFlags(*this) |= 1;
}
/** Clears the disabled bit of a level portal. */
void Call::bgPortalEnable() {
    portalFlags(*this) &= static_cast<uint16_t>(~1u);
}

/** Applies the aim mode option to the controls. */
void Call::aimmode_onchange() {
    option(*this, 2, true);
}
/** Applies the crouch mode option to the controls. */
void Call::crouchmode_onchange() {
    option(*this, kOptionMaskCrouch, true);
}
/** Applies the look ahead option to the controls. */
void Call::lookahead_onchange() {
    option(*this, kOptionMaskLookAhead);
}
/** Applies the inverted look option to the controls. */
void Call::invlook_onchange() {
    option(*this, 1);
}
/** Applies the auto aim option to the controls. */
void Call::autoaim_onchange() {
    option(*this, kOptionMaskAutoAim);
}
/** Applies the vibration option to the controls. */
void Call::vibration_onchange() {
    option(*this, kOptionMaskVibration);
}
/** Applies the weapon change option to the controls. */
void Call::wpchange_onchange() {
    slot(controls(*this) + kControlsWeaponChangeOffset) = word(arg(0));
}

/** Clears the level pad and link pointers unless the level restarts. */
void Call::padEnd() {
    if (!word(sys().restart)) {
        slot(globals.env.levelpads) = 0;
        slot(globals.env.levellinks) = 0;
    }
}
/** Makes the selected sound buffer the current one. */
void Call::soundSelectBuffer() {
    slot(globals.env.thissoundbuf) = buffer(*this);
}
/** Resets the selected sound buffer to empty. */
void Call::soundResetBuffer() {
    dfs_resetBuffer(memory<SoundBuffer>(buffer(*this)));
}
/** Sets the range of a sound buffer and resets it. */
void Call::soundCreateBuffer() {
    auto b = memory<SoundBuffer>(buffer(*this));
    b->start = arg(1);
    b->size = arg(2) - arg(1);
    // The generated tail jump enters the reset body without another dispatch.
    dfs_resetBuffer(b);
}
/** Stores the sound core and voice numbers. */
void Call::soundSetChannel() {
    slot(globals.env.sound_core) = arg(0);
    slot(globals.env.sound_voice) = arg(1);
}
/** Adds a sound command to the batch while it has room. */
void Call::soundBatchAdd() {
    auto &count = slot(globals.env.soundbatchlen);
    if (static_cast<int32_t>(count) < kSoundBatchLimit) {
        auto entry = memory<SoundCommand>(globals.env.soundbatch + count * kSoundCommandBytes);
        *entry = {static_cast<uint16_t>(arg(0)), static_cast<uint16_t>(arg(1)), arg(2)};
        ++count;
    }
}
/** Empties the sound command batch. */
void Call::soundBatchReset() {
    slot(globals.env.soundbatchlen) = 0;
}

/** Resets the object instance counters. */
void Call::obRestart() {
    slot(globals.env.num_instances) = 0;
    slot(globals.env.num_deleted_instances) = 0;
}
/** Stores the clip setting of the object loader. */
void Call::obLoadSetClip() {
    slot(globals.env.doclip) = arg(0);
}
/** Deletes an object instance and counts it as deleted. */
void Call::obInstDelete() {
    dfs_deleteInstance(memory<uint32_t>(arg(0), kInstanceWordCount),
                       &slot(globals.env.num_deleted_instances));
}
/** Stores the four override state words of an object instance. */
void Call::obInstSetOverrideStates() {
    auto states = memory<uint32_t>(arg(0) + kOverrideStatesOffset, kOverrideStateCount);
    states[0] = arg(1);
    states[1] = arg(2);
    states[2] = arg(kArg3);
    states[kOverrideFlagsIndex] = static_cast<uint8_t>(arg(kArg4));
}

/** Returns the tune number the display table maps the current tune to. */
void Call::mmGetTuneNum() {
    result(*memory<uint8_t>(globals.env.disptunenums + word(globals.env.gv_tune)));
}
/** Returns the number of free debug menu items. */
void Call::debugitems() {
    result(word(globals.env.numfreeitems));
}
/** Takes one item from the free menu item list. */
void Call::mmAllocItem() {
    auto &head = slot(globals.env.freeitems);
    auto item = head;
    if (item) {
        dfs_claimItem(memory<uint32_t>(item, 2), &head, &slot(globals.env.numfreeitems));
    }
    result(item);
}
/** Frees an effect spawn slot by marking it empty. */
void Call::specialfxFreeSpawn() {
    if (arg(0)) {
        slot(arg(0)) = UINT32_MAX;
    }
}
/** Resets the depth test pointers and counters. */
void Call::zbtestRestart() {
    const auto &e = globals.env;
    slot(e.addptr) = slot(e.testptr) = 2;
    slot(e.drawptr) = 0;
    slot(e.numzbvals) = slot(e.numzbvals + kWordBytes) = slot(e.numzbvals + kTwoWordBytes) = 0;
    clearEffects(*this);
}
/** Clears the depth buffer pointers unless the level restarts. */
void Call::zbtestEnd() {
    if (!word(sys().restart)) {
        slot(globals.env.zbuffer) = 0;
        auto values = memory<uint32_t>(globals.env.zbval, kZbValCount);
        values[0] = values[1] = values[2] = 0;
    }
}
/** Advances the depth test add pointer. */
void Call::zbtestAdvanceAddPtr() {
    dfs_advanceDepth(memory<int32_t>(globals.env.addptr));
}
/** Advances the depth test test pointer. */
void Call::zbtestAdvanceTestPtr() {
    dfs_advanceDepth(memory<int32_t>(globals.env.testptr));
}
/** Advances the depth test draw pointer and clears its counter. */
void Call::zbtestAdvanceDrawPtr() {
    const auto &e = globals.env;
    clearEffects(*this);
    slot(e.numzbvals + kWordBytes * word(e.drawptr)) = 0;
    dfs_advanceDepth(memory<int32_t>(e.drawptr));
}

namespace {
constexpr int kObjectModelOffset = 0;
constexpr int kObjectMatricesOffset = 4;
constexpr int kObjectPropOffset = 244;
constexpr int kModelMatricesOffset = 4;
constexpr int kPropIdOffset = 4;
constexpr int kPropTypeOffset = 8;
constexpr int kPropCharacterOffset = 352;
/** From a prop: its state bits, and among them one for each viewport that shows it. */
constexpr int kPropStateOffset = 16;
constexpr uint32_t kPropViewportBits = 0x0f000000;
/** The bytes of an object instance and of a prop, as far as calMatrices writes them, and the most
 *  matrices a model has. */
constexpr uint32_t kInstanceBytes = 296, kPropBytes = 608;
constexpr int32_t kMostMatrices = 127;
constexpr int kCharacterModeOffset = 8;
constexpr int kPlayerLiveOffset = 1764;
constexpr uint32_t kCharacterProp = 8;
constexpr uint32_t kPickupProp = 16;
constexpr uint32_t kSpecialProp = 4096;
constexpr int32_t kAnimatedProps = 80;
constexpr uint32_t kHeldMode = 3;
constexpr int kMatrixFloats = 16;
constexpr uint32_t kMatrixBytes = kMatrixFloats * sizeof(float);
/** calMatrices stands right behind animUpdate in every edition. */
constexpr uint32_t kUpdateBytes = 272;

GameBodyHooks g_body_hooks;
game_native_fn g_body_runner;
} // namespace

void game_set_body_runner(game_native_fn runner) {
    g_body_runner = runner;
}

game_native_fn game_body_runner() {
    return g_body_runner;
}

void game_set_body_hooks(const GameBodyHooks &hooks) {
    g_body_hooks = hooks;
}
const GameBodyHooks &game_body_hooks() {
    return g_body_hooks;
}

namespace {
/** Tells whether a prop is a character that the game does not hold still. */
bool is_character(const Call &c, uint32_t prop) {
    return c.word(prop + kPropTypeOffset) == kCharacterProp &&
           c.word(c.word(prop + kPropCharacterOffset) + kCharacterModeOffset) != kHeldMode;
}
/** Tells whether the guest rebuilds every matrix of a character. For a bot that no viewport shows
 *  it animates the root alone and still chains every part onto its parent, so the other matrices
 *  hold the last ones chained once more, far from any body. Bots come after the players. */
bool is_posed_whole(const Call &c, uint32_t prop) {
    const uint32_t character = c.word(prop + kPropCharacterOffset);
    return static_cast<int32_t>(c.word(character)) <
               static_cast<int32_t>(c.word(c.globals.local_count)) ||
           (c.word(prop + kPropStateOffset) & kPropViewportBits) != 0;
}
/** Tells whether a prop is one of the pickups and specials with an animation. */
bool is_animated(const Call &c, uint32_t prop) {
    const uint32_t type = c.word(prop + kPropTypeOffset);
    const bool pickup = type == kPickupProp || type == kSpecialProp;
    return pickup && static_cast<int32_t>(c.word(prop + kPropIdOffset)) < kAnimatedProps;
}
/** Keeps runs of guest bytes and puts them back when it goes. */
class Kept {
    std::vector<std::pair<uint8_t *, std::vector<uint8_t>>> runs;

  public:
    Kept() = default;
    Kept(const Kept &) = delete;
    Kept &operator=(const Kept &) = delete;
    void keep(uint8_t *at, size_t size) {
        runs.emplace_back(at, std::vector<uint8_t>(at, at + size));
    }
    ~Kept() {
        for (const auto &[at, bytes] : runs) {
            std::copy(bytes.begin(), bytes.end(), at);
        }
    }
};
/** Tells the listener of the characters and corpses that the matrices of an object were rebuilt. */
void tell_rebuilt(const Call &c, uint32_t object, uint32_t prop, bool character) {
    if (character) {
        const auto hear = is_posed_whole(c, prop) ? g_body_hooks.posed : g_body_hooks.moved;
        if (hear) {
            hear(object, prop);
        }
    } else if (c.word(prop + kPropTypeOffset) == kSpecialProp && g_body_hooks.corpse) {
        g_body_hooks.corpse(object, prop); // the guest gives its corpses this type
    }
}
} // namespace

void Call::particleExplosionTick() {
    // From an explosion particle: its radius, centre and the other arguments of its damage.
    constexpr uint32_t kRadius = 12, kCentre = 28, kKind = 932, kFirst = 936, kSecond = 948,
                       kSource = 960, kOwner = 964;
    constexpr uint32_t kCentreFloats = 3;
    const uint32_t particle = arg(0);
    const float radius = *memory<float>(particle + kRadius);
    if (const auto blasted = g_body_hooks.blasted; blasted && !game_demo_replaying(ram)) {
        blasted(particle, memory<float>(particle + kCentre, kCentreFloats), radius);
    }
    ctx->f[kFpArg0] = radius;
    nestedCall(game_symbol_address("explosionDamage"), 0,
               {word(particle + kOwner), particle + kCentre, word(particle + kKind),
                particle + kFirst, particle + kSecond, word(particle + kSource)});
}

void Call::runBody() {
    g_body_runner(ram, ctx, runtime);
}

/** Runs the guest animUpdate, then tells the body listener when it rebuilt the matrices of a
 *  moving character or prop from its animation. */
void Call::animUpdate() {
    const uint32_t object = arg(0), model = word(object + kObjectModelOffset);
    const bool modelled = model && word(model + kModelMatricesOffset);
    const bool live = word(word(globals.currentplayer) + kPlayerLiveOffset) != 0;
    const bool placed = word(object + kObjectMatricesOffset) != 0;
    const bool drawn = modelled && live && placed;
    const uint32_t prop = drawn ? word(object + kObjectPropOffset) : 0;
    const bool character = drawn && is_character(*this, prop);
    const bool animated = drawn && is_animated(*this, prop);
    const bool rebuilds = character || animated;
    runBody();
    poseStage(object);
    if (rebuilds && !game_demo_replaying(ram)) {
        tell_rebuilt(*this, object, prop, character);
    }
}

/** Runs calMatrices once for a character as if a viewport showed it, so a bot that none shows gets
 *  every matrix. The object, its prop, its matrices and the frame step go back as they were, so the
 *  match goes on as if nothing had asked. */
bool Call::poseWhole(uint32_t object, float frames, const std::function<void()> &read) {
    const uint32_t model = word(object + kObjectModelOffset),
                   prop = word(object + kObjectPropOffset),
                   matrices = word(object + kObjectMatricesOffset);
    const bool absent = !model || !matrices || !prop;
    if (absent || !is_character(*this, prop)) {
        return false;
    }
    const int32_t count = sword(model + kModelMatricesOffset);
    if (count < 1 || count > kMostMatrices) {
        return false;
    }
    float *step = memory<float>(globals.env.updateframesf);
    const uint32_t bytes = static_cast<uint32_t>(count) * kMatrixBytes;
    Kept kept;
    kept.keep(memory<uint8_t>(object, kInstanceBytes), kInstanceBytes);
    kept.keep(memory<uint8_t>(prop, kPropBytes), kPropBytes);
    kept.keep(memory<uint8_t>(matrices, bytes), bytes);
    kept.keep(reinterpret_cast<uint8_t *>(step), sizeof *step);
    *step *= frames;
    *memory<uint32_t>(prop + kPropStateOffset) |= kPropViewportBits;
    guestCall(game_symbol_address("animUpdate") + kUpdateBytes, object);
    read();
    return true;
}
