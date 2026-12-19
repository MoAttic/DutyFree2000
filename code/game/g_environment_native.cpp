// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_environment.h"
#include "g_native.h"

namespace {
uint32_t propFlags(Call &c) {
    return c.word(c.globals.env.proptable + 28 * c.arg(0) + 24);
}
uint32_t door(Call &c) {
    return c.word(c.word(c.globals.env.doors + 4 * c.arg(0)) + 352);
}
void rotate(Call &c, unsigned offset, float speed, bool wrapZero = false) {
    auto angle = c.memory<float>(c.arg(0) + offset);
    *angle = dfs_rotateProp(*angle, *c.memory<float>(c.globals.env.updateframesf), speed, wrapZero);
}
void spawn(Call &c, uint32_t table, uint32_t size, int limit) {
    auto count = c.memory<int32_t>(size);
    dfs_addSpawn(c.memory<uint32_t>(table + 8u * *count, 2), count, limit, c.arg(0), c.arg(1));
}
uint16_t &portalFlags(Call &c) {
    auto portals = c.word(c.globals.env.levelportals);
    return *c.memory<uint16_t>(c.word(portals + 4 * c.arg(0)) + 22);
}
uint32_t controls(Call &c) {
    return c.word(c.word(c.globals.env.currentplayer) + 24);
}
void option(Call &c, uint16_t mask, bool inverted = false) {
    dfs_controlFlag(c.memory<uint16_t>(controls(c) + 2), mask, (c.word(c.arg(0)) != 0) != inverted);
}
uint32_t buffer(Call &c) {
    return c.globals.env.soundbuffers + sizeof(SoundBuffer) * c.arg(0);
}
void clearEffects(Call &c) {
    const auto &e = c.globals.env;
    c.slot(e.numglows) = 0;
    c.slot(e.numflarefx) = 0;
    c.slot(e.numtorches) = 0;
}
} // namespace

void Call::propNeedsBoundsCalculating() {
    result(propFlags(*this) & 1);
}
void Call::propDoCollisionsCanNotPush() {
    result(propFlags(*this) & 16);
}
void Call::propDoCollisionsCanPush() {
    result(propFlags(*this) & 8);
}
void Call::getPropViewportDrawFlags() {
    result(dfs_viewportFlags(localPlayers()));
}
void Call::doorActivate() {
    slot(arg(0) + 28) |= 1;
}
void Call::doorLock() {
    slot(door(*this) + 20) = 1;
}
void Call::doorUnlock() {
    slot(door(*this) + 20) = 0;
}
void Call::doorOpen() {
    slot(door(*this) + 24) = 1;
}
void Call::doorClose() {
    slot(door(*this) + 24) = 0;
}
void Call::corpsePropTick() {
    auto &flags = slot(arg(0) + 16);
    flags = dfs_corpseFlags(flags);
}

void Call::specialEnd() {
    if (!word(sys().restart))
        slot(globals.env.levelspecials) = 0;
}
void Call::scannerPropTick() {
    slot(arg(0) + 140) = 2;
    rotate(*this, 72, 0.5f);
}
void Call::fanPropTick() {
    rotate(*this, 76, 5);
}
void Call::fanshadowPropTick() {
    rotate(*this, 76, 5);
}
void Call::fanscifiPropTick() {
    rotate(*this, 72, -2.5f);
}
void Call::fanChinesePropTick() {
    rotate(*this, 76, -7, true);
}
void Call::mallfan1PropTick() {
    rotate(*this, 88, -4, true);
}
void Call::mallfan2PropTick() {
    rotate(*this, 88, -10, true);
}
void Call::polePropTick() {
    rotate(*this, 76, 1.5f);
}

void Call::enemyAddToWeaponList() {
    spawn(*this, globals.env.weaponspawn, globals.env.numPickupWeapons, 35);
}
void Call::enemyAddToBagList() {
    spawn(*this, globals.env.bagspawn, globals.env.numPickupBags, 6);
}
void Call::enemyAddToHealthList() {
    spawn(*this, globals.env.healthspawn, globals.env.numPickupHealth, 25);
}
void Call::enemyAddToDropList() {
    spawn(*this, globals.env.dropspawn, globals.env.numPickupDrops, 20);
}
void Call::enemyGetNumBases() {
    result(word(globals.env.numBases));
}
void Call::enemyGetBase() {
    result(word(globals.env.bases + arg(0) * 8 + 4));
}
void Call::enemyAddToEscortList() {
    auto &count = slot(globals.env.numEscorts);
    slot(globals.env.escort + 4 * count) = arg(0);
    if (static_cast<int32_t>(count) < 5)
        ++count;
}
void Call::bgPortalDisable() {
    portalFlags(*this) |= 1;
}
void Call::bgPortalEnable() {
    portalFlags(*this) &= ~1;
}

void Call::aimmode_onchange() {
    option(*this, 2, true);
}
void Call::crouchmode_onchange() {
    option(*this, 4, true);
}
void Call::lookahead_onchange() {
    option(*this, 8);
}
void Call::invlook_onchange() {
    option(*this, 1);
}
void Call::autoaim_onchange() {
    option(*this, 128);
}
void Call::vibration_onchange() {
    option(*this, 16);
}
void Call::wpchange_onchange() {
    slot(controls(*this) + 88) = word(arg(0));
}

void Call::padEnd() {
    if (!word(sys().restart)) {
        slot(globals.env.levelpads) = 0;
        slot(globals.env.levellinks) = 0;
    }
}
void Call::soundSelectBuffer() {
    slot(globals.env.thissoundbuf) = buffer(*this);
}
void Call::soundResetBuffer() {
    dfs_resetBuffer(memory<SoundBuffer>(buffer(*this)));
}
void Call::soundCreateBuffer() {
    auto b = memory<SoundBuffer>(buffer(*this));
    b->start = arg(1);
    b->size = arg(2) - arg(1);
    // The generated tail jump enters the reset body without another dispatch.
    dfs_resetBuffer(b);
}
void Call::soundSetChannel() {
    slot(globals.env.sound_core) = arg(0);
    slot(globals.env.sound_voice) = arg(1);
}
void Call::soundBatchAdd() {
    auto &count = slot(globals.env.soundbatchlen);
    if (static_cast<int32_t>(count) < 200) {
        auto entry = memory<SoundCommand>(globals.env.soundbatch + count * sizeof(SoundCommand));
        *entry = {static_cast<uint16_t>(arg(0)), static_cast<uint16_t>(arg(1)), arg(2)};
        ++count;
    }
}
void Call::soundBatchReset() {
    slot(globals.env.soundbatchlen) = 0;
}
void Call::soundLoad() {
    const auto &e = globals.env;
    const uint32_t entry = e.sounds + arg(0) * 36u;
    if (word(entry + 24))
        return;
    const uint32_t file = word(entry + 4);
    const int32_t size = static_cast<int32_t>(nestedCall(e.fileSize, 32, {file}));
    nestedCall(e.fileLoadTo, 32, {file, e.scratchbuffer, static_cast<uint32_t>(size)});
    int32_t len = size - 64;
    if (len < 0)
        len = 0;
    const uint32_t data = e.scratchbuffer + 64;
    if (len >= 16) {
        while (len & 0x3f) {
            std::memcpy(memory<uint8_t>(data + static_cast<uint32_t>(len), 16),
                        memory<uint8_t>(data + static_cast<uint32_t>(len - 16), 16), 16);
            len += 16;
        }
    }
    const uint32_t iop_buf = word(e.ioploadbuf);
    nestedCall(e.sceSdTransToIOP, 32, {data, iop_buf, static_cast<uint32_t>(len), 1});
    auto *buf = memory<SoundBuffer>(word(e.thissoundbuf));
    const uint32_t spu_addr = buf->current;
    slot(entry + 24) = spu_addr;
    slot(entry + 32) = static_cast<uint32_t>(len);
    buf->current += static_cast<uint32_t>(len);
    buf->remaining -= static_cast<uint32_t>(len);
    // Synchronous host SPU transfer completes immediately; skip the PS2 hardware busy loop.
    nestedCall(e.sceSdRemote, 48, {1, 0x80d0, 1, 0, iop_buf, spu_addr, static_cast<uint32_t>(len)});
    nestedCall(e.sceSdRemote, 32, {1, 0x80f0, 1, 1});
}

void Call::obRestart() {
    slot(globals.env.num_instances) = 0;
    slot(globals.env.num_deleted_instances) = 0;
}
void Call::obLoadSetClip() {
    slot(globals.env.doclip) = arg(0);
}
void Call::obInstDelete() {
    dfs_deleteInstance(memory<uint32_t>(arg(0), 8), &slot(globals.env.num_deleted_instances));
}
void Call::obInstSetOverrideStates() {
    auto states = memory<uint32_t>(arg(0) + 296, 4);
    states[0] = arg(1);
    states[1] = arg(2);
    states[2] = arg(3);
    states[3] = static_cast<uint8_t>(arg(4));
}

void Call::mmGetTuneNum() {
    result(*memory<uint8_t>(globals.env.disptunenums + word(globals.env.gv_tune)));
}
void Call::debugitems() {
    result(word(globals.env.numfreeitems));
}
void Call::mmAllocItem() {
    auto &head = slot(globals.env.freeitems);
    auto item = head;
    if (item)
        dfs_claimItem(memory<uint32_t>(item, 2), &head, &slot(globals.env.numfreeitems));
    result(item);
}
void Call::specialfxFreeSpawn() {
    if (arg(0))
        slot(arg(0)) = UINT32_MAX;
}
void Call::zbtestRestart() {
    const auto &e = globals.env;
    slot(e.addptr) = slot(e.testptr) = 2;
    slot(e.drawptr) = 0;
    slot(e.numzbvals) = slot(e.numzbvals + 4) = slot(e.numzbvals + 8) = 0;
    clearEffects(*this);
}
void Call::zbtestEnd() {
    if (!word(sys().restart)) {
        slot(globals.env.zbuffer) = 0;
        auto values = memory<uint32_t>(globals.env.zbval, 3);
        values[0] = values[1] = values[2] = 0;
    }
}
void Call::zbtestAdvanceAddPtr() {
    dfs_advanceDepth(memory<int32_t>(globals.env.addptr));
}
void Call::zbtestAdvanceTestPtr() {
    dfs_advanceDepth(memory<int32_t>(globals.env.testptr));
}
void Call::zbtestAdvanceDrawPtr() {
    const auto &e = globals.env;
    clearEffects(*this);
    slot(e.numzbvals + 4 * word(e.drawptr)) = 0;
    dfs_advanceDepth(memory<int32_t>(e.drawptr));
}
