// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_native.h"
#include "g_system.h"
#include <algorithm>

namespace {
uint32_t treeEntry(Call &c) {
    return c.sys().mtree + 8 * c.word(c.sys().mtreepos);
}
void changeCursor(Call &c, int delta) {
    auto &pos = c.slot(c.sys().cursorstackpos);
    if ((delta > 0 && int32_t(pos) >= 10) || (delta < 0 && int32_t(pos) <= 0))
        return;
    auto mouse = c.memory<int32_t>(c.word(c.globals.front) + 32, 2);
    auto &type = *c.memory<int32_t>(c.sys().mmcursor);
    *c.memory<Cursor>(c.sys().cursorstack + 12 * pos) = {type, mouse[0], mouse[1]};
    pos += delta;
    if (pos < 10) {
        auto saved = c.memory<Cursor>(c.sys().cursorstack + 12 * pos);
        type = saved->type;
        mouse[0] = saved->x;
        mouse[1] = saved->y;
    }
}
void volume(Call &c, uint32_t vol, bool immediate) {
    c.guestCall(c.sys().stream_RPC, immediate ? 192 : 176, (vol << 16) | vol);
}
} // namespace
void Call::gvGetStringValue() {
    auto &v = *memory<GameVariable>(arg(0));
    if (v.display) {
        for (auto p = v.display; word(p + 4); p += 8) {
            if (int32_t(word(p)) != v.value)
                continue;
            auto key = word(p + 4);
            return result(!sys().earlyUS && int32_t(key) < 1246 ? languageText(key) : key);
        }
    }
    auto format = sys().gvFormat + (v.name ? 0 : 8);
    if (!(v.flags & 2))
        return result(nestedCall(globals.vafmt, 48, {format + 16, uint32_t(v.value), v.name}));
    // The EE passes the promoted double in one 64-bit argument register.
    auto nested = *ctx;
    nested.pc = globals.vafmt;
    nested.r[29] = _mm_cvtsi32_si128(getRegU32(ctx, 29) - 48);
    nested.r[4] = _mm_cvtsi32_si128(format);
    nested.r[5] = _mm_cvtsi64_si128(std::bit_cast<int64_t>(double(float(v.value) / 65536.0f)));
    nested.r[6] = _mm_cvtsi32_si128(v.name);
    runtime->dispatchGuestBranch(ram, &nested, nested.pc, ctx->pc, getRegU32(ctx, 31),
                                 PS2Runtime::GuestBranchKind::DirectCall, "vafmt");
    result(getRegU32(&nested, 2));
}
void Call::gvSetValue() {
    auto v = memory<GameVariable>(arg(0));
    auto old = v->value;
    dfs_setVariable(v, arg(1));
    if (v->change)
        guestCall(v->change, arg(0), old);
}
void Call::frontGetPageSize() {
    int count = word(arg(0) + 12);
    dfs_bounds(count > 0 ? memory<PageBox>(word(arg(0) + 8), count) : nullptr, count,
               memory<int>(arg(1), 4));
}
void Call::frontGetBox() {
    auto p = word(arg(0) + 8);
    int n = word(arg(0) + 12);
    for (int i = 0; i < n; i++, p += sizeof(PageBox))
        if (memory<PageBox>(p)->id == uint16_t(arg(1)))
            return result(p);
    result(0);
}
void Call::frontPageSet() {
    auto front = word(globals.front);
    slot(front + 24) = arg(1);
    slot(front + 28) = arg(0);
}
void Call::setStates() {
    std::memset(memory<uint8_t>(sys().mtreepos - 4, 4), arg(0), 4);
}
void Call::pageRoot() {
    slot(sys().mtreepos) = 0;
}
void Call::pageOut() {
    for (unsigned i = 0; i < 4; i++)
        nestedCall(sys().actingsoundStop, 32, {i});
    auto &pos = slot(sys().mtreepos);
    if (int32_t(--pos) >= 0) {
        auto front = word(globals.front);
        slot(front + 24) = word(treeEntry(*this) + 4);
        slot(front + 28) = 0;
    } else
        pos = UINT32_MAX;
    guestCall(sys().soundStart, 142);
}
void Call::pageIn() {
    ++slot(sys().mtreepos);
    slot(treeEntry(*this)) = 0;
    *memory<uint16_t>(word(arg(0)) + 8) = *memory<uint16_t>(arg(0) + 4);
    guestCall(sys().soundStart, 143);
}
void Call::makemtreeTitle() {
    auto title = word(treeEntry(*this));
    *memory<uint8_t>(sys().mtreetitle) = 0;
    if (title)
        nestedCall(globals.concat, 48, {sys().mtreetitle, title});
}
void Call::pageSetTitle() {
    slot(treeEntry(*this)) = arg(0);
    makemtreeTitle();
}
void Call::pageSet() {
    slot(treeEntry(*this) + 4) = arg(1);
    pageSetTitle();
}

void Call::mmResetCursorPos() {
    auto mouse = memory<int32_t>(word(globals.front) + 32, 2);
    for (int i = 0; i < 2; i++)
        mouse[i] = int32_t(word(sys().w_w + i * 4) << 16) >> 1;
    std::fill_n(memory<Cursor>(sys().cursorstack, 10), 10, Cursor{16, mouse[0], mouse[1]});
}
void Call::mmPushCursorPos() {
    changeCursor(*this, 1);
}
void Call::mmPopCursorPos() {
    changeCursor(*this, -1);
}
void Call::zoomtileWindow() {
    auto z = memory<Zoom>(sys().zoomtilewcx);
    *z = {int(arg(0)), int(arg(1)), int(arg(2)), 0, 0};
    dfs_zoom(z, sys().screenHeight);
}
void Call::zoomtileWindowDest() {
    slot(globals.zoomdestframes) = arg(3);
    for (int i = 0; i < 3; i++)
        slot(sys().zoomtiledest + 4 * i) = arg(i);
}
void Call::zoomtileWindowTick() {
    dfs_zoomTick(memory<Zoom>(sys().zoomtilewcx), memory<int32_t>(sys().zoomtiledest, 3),
                 sys().screenHeight);
}
void Call::zoomtileSizeToDist() {
    auto tile = memory<int32_t>(word(sys().tiles + 4 * arg(0)), 2);
    ctx->f[0] = dfs_tileDistance(tile[0], tile[1]);
}

void Call::debugmenuSetJoyMode() {
    slot(sys().debugmenujoymode) = arg(0);
}
void Call::debugmenuGetJoyMode() {
    result(word(sys().debugmenujoymode));
}
void Call::startmoveview() {
    slot(globals.camera) = 3;
}
void Call::startgameview() {
    slot(globals.camera) = 0;
}
void Call::startthirdpersonview() {
    slot(globals.camera) = 1;
}
void Call::cyclepropview() {
    auto player = word(globals.currentplayer);
    slot(player + 904) = word(player + 384);
    auto &mode = slot(globals.camera);
    mode = mode == 4 || mode == 5 ? 9 : 4;
}
void Call::getpropview() {
    if (!word(word(globals.currentplayer) + 904))
        return menuText(false);
    auto mode = word(globals.camera);
    bool prop = mode == 4 || mode == 5;
    auto label = prop ? sys().propLabel : sys().matrixLabel + (mode == 9 ? 0 : 8);
    unsigned n = prop ? 9 : mode == 9 ? 7 : 4;
    std::memcpy(memory<char>(sys().propText, n), memory<char>(label, n), n);
    result(sys().propText);
}
void Call::toggleinvincible() {
    auto &flag = slot(globals.invincible);
    flag = 1 - flag;
    guestCall(sys().soundStart, flag ? 150 : 151);
}
void Call::notdone() {}
void Call::musicGetState() {
    result(word(sys().musicstate));
}
void Call::musicSetVol() {
    volume(*this, arg(0), arg(1));
}
void Call::musicSetFrontEndVolume() {
    int vol = word(sys().gv_playmusic) ? int32_t(word(sys().gv_musicvolume) * 0x3fff) >> 4 : 0;
    if (word(globals.level) == 102)
        vol >>= 1;
    volume(*this, vol, false);
}
