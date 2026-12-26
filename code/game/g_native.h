// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
extern "C" {
#include "g_collision.h"
#include "g_fx.h"
#include "g_geometry.h"
#include "g_joy.h"
#include "g_level.h"
#include "g_math.h"
#include "g_move.h"
#include "g_rtc.h"
#include "g_state.h"
#include "g_util.h"
#include "g_world.h"
}
#include "ps2_runtime.h"
#include "sys/sys_interp.h"
#include <bit>
#include <cstdlib>
#include <initializer_list>
#include <string_view>

/** Named numbers of the native bridge: argument slots, register numbers, strides and
 * offsets of guest data. */
constexpr int kArg3 = 3;
constexpr int kArg4 = 4;
constexpr int kArg5 = 5;
constexpr int kArg6 = 6;
constexpr int kArg7 = 7;
constexpr int kClockBytes = 8;
constexpr int kCrcTableEntries = 256;
constexpr float kDegreesPerHalfTurn = 180.0f;
constexpr int kFileSizeFrameBytes = 32;
constexpr int kFirstArgRegister = 4;
constexpr int kFpArg0 = 12;
constexpr int kFpArg1 = 13;
constexpr int kFpArg2 = 14;
constexpr int kFpArg3 = 15;
constexpr int kFpArg4 = 16;
constexpr int kFpArg5 = 17;
constexpr int kGameParamsFlagsOffset = 80;
constexpr int kGameParamsModeOffset = 72;
constexpr int kGunCount = 33;
constexpr int kJoyControllerCount = 8;
constexpr int kLevelCount = 37;
constexpr int kListNextOffset = 68;
constexpr uint32_t kMinPlayerAddressBytes = 0x00100000u;
constexpr int kParticleRateOffset = 44;
constexpr int kParticleViewmaskOffset = 48;
constexpr float kPiRadians = 3.14159265f;
constexpr int kPlayerStatsRowCount = 14;
constexpr int kQuaternionAxisZ = 3;
constexpr int kRegionShiftBits = 28;
constexpr int kReturnAddressRegister = 31;
constexpr uint32_t kScratchBaseAddress = 0x70000000u;
constexpr int kScratchRegion = 7;
constexpr int kSlerpFrameBytes = 96;
constexpr int kStackPointerRegister = 29;
constexpr int kTextureBufferLimit = 512;
constexpr int kTextureFormatWordIndex = 9;
constexpr int kTextureSizeCount = 28;
constexpr int kTextureWordCount = 10;
constexpr int kVec3Count = 3;
constexpr int kVec4Count = 4;
constexpr int kWallSegmentFloatCount = 8;
constexpr int kWordAlignMask = 3;
constexpr int kWordBytes = 4;

/** Data symbols from the same Decomp maps as promoted.tsv. */
struct SystemGlobals {
    uint32_t mem_eternal_at, memBuffer, restart, window, windowsave, musicstate, gv_musicvolume,
        gv_playmusic, stream_RPC, soundStart, actingsoundStop, debugmenujoymode, propText, mtreepos,
        mtree, mtreetitle, w_w, cursorstack, cursorstackpos, mmcursor, tiles, zoomtilewcx,
        zoomtiledest, numactivepads, numactiveintlinks, linkmode, curpadnum, lastpadnum,
        padfileinname, padfileoutname, spadalloc, mask_bits, border, cplens, cplext, cpdist, cpdext,
        lbits, dbits, exit, propLabel, matrixLabel, padFormat, editSteps, gvFormat, memMark,
        screenHeight;
    bool earlyUS;
};

/** Guest addresses of the memory card, signon, timer and display state of the session. */
struct SessionGlobals {
    uint32_t curgamestatus, playersignon, signonarray, signoninfo, pcarray, unlock_playable_chrs,
        unlockedEx, unlock_challengemode, demoheader, gamestate, mcseq_windowopened, useclusters,
        mcseq_result, mcseq_controller, mcseq_extra, mcseq_extras, mcseq_pollcount, mcseq_curcard,
        mcseq_state, pollcounter, mcseq_cards, mcseq_flags, iconfilesize, checkcards_cards_array,
        checkcards_free_array, checkcards_state_array, mcardstate, mcardresult, port, slot,
        getentspace_path, getentspace_retval, buflen, memdbbuffer, dbuf, curbuf, lastbuf, curbufat,
        dballoc, printfree, numtimers, timers, zoomboxes, levels, numlevels, ipdefocus, ipinvert,
        ipblur, ipfisheye, ipviewzb, roomlights, roomlightinitial, fixed_rgba, gfxtag, pushgfxtag,
        framenum, gunLeftHandAble, gunRightHandAble, gunLeftHandActive, gunRightHandActive,
        signonGet, memcardFileSize, mcseqUnvalidateCards;
};

/** Guest addresses of props, doors, pickups, sound buffers and effect lists. */
struct EnvironmentGlobals {
    uint32_t proptable, doors, levelspecials, updateframesf, weaponspawn, bagspawn, healthspawn,
        dropspawn, numPickupWeapons, numPickupBags, numPickupHealth, numPickupDrops, numBases,
        bases, escort, numEscorts, levelportals, currentplayer, levelpads, levellinks, soundbuffers,
        thissoundbuf, sound_core, sound_voice, soundbatch, soundbatchlen, num_instances,
        num_deleted_instances, doclip, disptunenums, gv_tune, numfreeitems, freeitems, addptr,
        testptr, drawptr, numzbvals, numglows, numflarefx, numtorches, zbuffer, zbval, sounds,
        scratchbuffer, ioploadbuf, fileSize, fileLoadTo, sceSdTransToIOP, sceSdRemote;
};

/** Guest addresses of every data symbol one game version exposes to native code. */
struct UtilGlobals {
    EnvironmentGlobals env;
    SessionGlobals session;
    SystemGlobals system;
    uint32_t crc_table, seed, count, cosine, sine;
    uint32_t controllers, playercontrollers, level, local_count, wall_backface;
    uint32_t arcsine, arccosine, stats, game_params, active_chars, stat_limit;
    uint32_t camera, paused, bullets, head, tail;
    uint32_t levels, languages, language, compare, number, groups, sizes, textureBuffer;
    LevelSetups setups;
    uint32_t awards, medals, gameframe, challengedefs, gunpresets, temporary,
        frontmpgGetGunComboNum, bossCheckParm, soundOption, mmfileGetInfo, mmtempbuffer,
        unlockedcheats, selectedcheats, allowedcheats, weather, g_SinTable, s_MovingPropRoom,
        chrinfo, propDelete, particleFree, roomdata, currentplayer, levelrooms, bgNumRooms,
        frameSeconds;
    uint32_t tilerotang, roombb, portaldata, levelportals, bgNumPortals, bglights, numbglights,
        pAnimations, fonts, curfont, ascii8to7, textSize, gameGetRankTeam, guncombos, medaltext,
        teamdata, vafmt, concat, timeString, teamFormat, bagFormat, firstTeam, frameRate;
    uint32_t bgNumVolumes, levelvolumes, lastfloorheight, animMTX, animMTXarray, animMTX_stackpos,
        animMTX_offset, challengescore, cheatdefs, overrideStart, leveltextures, roomseals,
        proptable;
    uint32_t chrs, levelpads, levellinks, numpads, numlinks, numactivehalllinks, bases, currentbase,
        controlPanelActivated, PropWallsFloors, statsGetPlayer, lastHit, possibleHit, scaleStride,
        padOne, enemyForward, enemyPi, printString, rtcBuffer, rtcFormat, rtcInvalid;
    uint32_t displaypos, invincible, invisible, collisions, displayspeed, displayperfstats,
        displayrooms, viewportals, viewportalrects, viewfloors, viewwalls, viewvolumes, viewguns,
        viewbg, padlinkedit, propedit, turtlecpu, turtlegs, ontext, offtext, frontdefs, front,
        splitmsgs, custompalette, curlightcol, zoomdestframes, hr_routes, hr_openlist,
        hr_closedlist, hr_freelist, guns, ammoinfo, loadbuf, comboFieldBytes;
    uint32_t spawngroups, corpseDataUsed;
};

constexpr uint32_t kWorldRoomBytes = sizeof(WorldRoom);
constexpr uint32_t kRoomViewBytes = sizeof(RoomView);

/** The address of a named guest symbol in the active version, zero when it has none. */
uint32_t game_symbol_address(std::string_view name);

/** One native call: the guest memory, register context and runtime, with the promoted routines as
 * members. */
struct Call {
    uint8_t *ram;
    R5900Context *ctx;
    PS2Runtime *runtime;
    const UtilGlobals &globals;

    uint32_t arg(int i) const {
        return getRegU32(ctx, kFirstArgRegister + i);
    }
    int32_t sarg(int i) const {
        return static_cast<int32_t>(arg(i));
    }
    void result(int32_t value) {
        result(static_cast<uint32_t>(value));
    }
    void result(uint32_t value) {
        int64_t extended = static_cast<int32_t>(value);
        std::memcpy(&ctx->r[2], &extended, sizeof extended);
    }

    template <typename T> T *memory(uint32_t address, uint32_t count = 1) const {
        // Native code needs the same contiguous scratchpad as EE loads and DMA.
        // Validate the whole span before returning a pointer, without wrapping.
        const bool scratch = (address >> kRegionShiftBits) == kScratchRegion;
        const uint32_t offset =
            scratch ? address - kScratchBaseAddress : address & kPhysicalAddressMask;
        const uint32_t size = scratch ? PS2Runtime::scratchpadSize : PS2_RAM_SIZE;
        const bool unmapped = !scratch && !ram;
        const bool unfit = offset >= size || offset % alignof(T);
        if (unmapped || unfit || count > (size - offset) / sizeof(T)) {
            if (runtime) {
                runtime->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
            }
            std::abort();
        }
        return reinterpret_cast<T *>((scratch ? PS2Runtime::scratchpad() : ram) + offset);
    }

    JoyController *controller(bool local = false) const {
        return controllerFor(arg(0), local);
    }
    JoyController *controllerFor(uint32_t player, bool local) const {
        if (!local) {
            player = joy_player(player, *memory<int32_t>(globals.level),
                                *memory<int32_t>(globals.local_count));
        }
        auto index = *memory<uint32_t>(globals.playercontrollers + player * kWordBytes);
        return memory<JoyController>(globals.controllers +
                                     index * static_cast<uint32_t>(sizeof(JoyController)));
    }
    PlayerStats *row(int32_t index);
    float matchTime();
    const SystemGlobals &sys() const {
        return globals.system;
    }
    uint32_t &slot(uint32_t p) {
        return *memory<uint32_t>(p);
    }
    const SessionGlobals &session() const {
        return globals.session;
    }
    void propNeedsBoundsCalculating();
    void propDoCollisionsCanNotPush();
    void propDoCollisionsCanPush();
    void getPropViewportDrawFlags();
    void doorActivate();
    void doorLock();
    void doorUnlock();
    void doorOpen();
    void doorClose();
    void corpsePropTick();
    void animUpdate();
    bool poseWhole(uint32_t object, float frames, const std::function<void()> &read);
    void specialEnd();
    void scannerPropTick();
    void fanPropTick();
    void fanshadowPropTick();
    void fanscifiPropTick();
    void fanChinesePropTick();
    void mallfan1PropTick();
    void mallfan2PropTick();
    void polePropTick();
    void enemyAddToWeaponList();
    void enemyAddToBagList();
    void enemyAddToHealthList();
    void enemyAddToDropList();
    void enemyGetNumBases();
    void enemyGetBase();
    void enemyAddToEscortList();
    void bgPortalDisable();
    void bgPortalEnable();
    void aimmode_onchange();
    void crouchmode_onchange();
    void lookahead_onchange();
    void invlook_onchange();
    void autoaim_onchange();
    void wpchange_onchange();
    void vibration_onchange();
    void padEnd();
    void soundSelectBuffer();
    void soundResetBuffer();
    void soundCreateBuffer();
    void soundSetChannel();
    void soundBatchAdd();
    void soundBatchReset();
    void soundLoad();
    void obRestart();
    void obLoadSetClip();
    void obInstDelete();
    void obInstSetOverrideStates();
    void mmGetTuneNum();
    void debugitems();
    void mmAllocItem();
    void specialfxFreeSpawn();
    void zbtestRestart();
    void zbtestEnd();
    void zbtestAdvanceAddPtr();
    void zbtestAdvanceTestPtr();
    void zbtestAdvanceDrawPtr();

    void chrMuzzleFlash();
    void gunChrMuzzleOff();
    void gunShouldKeepWithNoAmmo();
    void gunCanDetonateMines();
    void gunLeftHandAble();
    void gunRightHandAble();
    void gunLeftHandActive();
    void gunRightHandActive();
    void gunBothHandsActive();
    void gunDoesAutoAim();
    void statsGet();
    void settingsGet();
    void settingsNew();
    void signonFileGetFree();
    void signonGetFree();
    void signonFileCount();
    void signonFileSize();
    void signonCount();
    void signonMemCount();
    void signonSet();
    void signonGet();
    void chrPlayable();
    void challengeModeAvail();
    void demoGetHeader();
    void demoEnd();
    void mcseqWindowClose();
    void mcseqGetRequiredSpace();
    void mcseqGetResult();
    void mcseqController();
    void mcseqAddOption();
    void mcseqPollLoop();
    void mcseqPollCount();
    void mcseqUnvalidateCards();
    void mcseqGetCurCard();
    void mcseqSetCurCard();
    void mcseqGetNumCards();
    void mcseqMake();
    void mcardIconClusters();
    void mcardCheckCards();
    void mcardSelectCard();
    void mcardFormat();
    void mcardGetEntSpace();
    void mcardGetResult();
    void memcardFileSize();
    void ilinkOKToTick();
    void ilinkGetNumLocalPlayers();
    void ilinkGetStartLocalPlayerNum();
    void ilinkIsILinkGame();
    void memdbRestart();
    void memdbTick();
    void memdbAlloc();
    void memdbPrintFree();
    void timerRestart();
    void timerReset();
    void timerRelease();
    void zoomboxInit();
    void zoomboxSet();
    void zoomboxTick();
    void frontredReset();
    void ipIsFisheyeOn();
    void ipTick();
    void roomlightEnd();
    void roomlightGetRoomColourIntensity();
    void roomlightSet();
    void dlSetFixedRGBA();
    void dlPushDmaTag();
    void dlPopDmaTag();
    void timeMake();
    void timeTickRetrace();
    void memGetFreeLevel();
    void memGetFreeEter();
    void memMark();
    void memCheck();
    void memLocalFree();
    void memEnd();
    void memMake();
    void memReset();
    void memAlloc();
    void memAllocAlign64();
    void memFree();
    void windowMake();
    void windowSet();
    void windowSave();
    void windowSwitch();
    void windowRestart();
    void windowReset();
    void AllocMem();
    void AllocReset();
    void huft_build();
    void inflate_codes();
    void inflate_stored();
    void inflate_fixed();
    void inflate_dynamic();
    void FlushOut();
    void gvGetStringValue();
    void gvSetValue();
    void frontGetPageSize();
    void frontGetBox();
    void frontPageSet();
    void setStates();
    void pageRoot();
    void pageOut();
    void pageIn();
    void pageSetTitle();
    void pageSet();
    void makemtreeTitle();
    void mmResetCursorPos();
    void mmPushCursorPos();
    void mmPopCursorPos();
    void zoomtileWindow();
    void zoomtileWindowDest();
    void zoomtileSizeToDist();
    void zoomtileWindowTick();
    void debugmenuSetJoyMode();
    void debugmenuGetJoyMode();
    void getpropview();
    void cyclepropview();
    void startmoveview();
    void startgameview();
    void startthirdpersonview();
    void toggleinvincible();
    void notdone();
    void padFileInName();
    void padFileOutName();
    void editTranslate();
    void editRotate();
    void deletelink();
    void deletepad();
    void newlink();
    void createlink();
    void musicGetState();
    void musicSetVol();
    void musicSetFrontEndVolume();
    void menuText(bool enabled);
    void routeSearch(bool byHall);
    int32_t comboField(uint32_t combo, unsigned field) const;
    void getdisplaypos();
    void getinvincible();
    void getinvisible();
    void getcollisions();
    void getdisplayspeed();
    void getdisplayperfstats();
    void getdisplayrooms();
    void getviewportals();
    void getviewportalrects();
    void getviewfloors();
    void getviewwalls();
    void getviewvolumes();
    void getviewguns();
    void getviewbg();
    void getpadlinkedit();
    void getpropedit();
    void getturtlecpu();
    void getturtlegs();
    void toggledisplaypos();
    void toggleinvisible();
    void togglecollisions();
    void toggledisplayspeed();
    void toggledisplayperfstats();
    void toggledisplayrooms();
    void toggleviewportals();
    void toggleviewportalrects();
    void toggleviewfloors();
    void toggleviewwalls();
    void toggleviewvolumes();
    void toggleviewguns();
    void toggleviewbg();
    void togglepadlinkedit();
    void togglepropedit();
    void toggleturtlecpu();
    void toggleturtlegs();
    void getmoveview();
    void getgameview();
    void getthirdpersonview();
    void frontSet();
    void frontGet();
    void gvDispIndex();
    void frontRestart();
    void splitMessageClear();
    void mmDialogsSetCurLightCol();
    void mmDialogsGetCurLightColRGB();
    void zoomtileZoomed();
    void hr_initroutes();
    void hr_findroute();
    void hr_findroutetohall();
    void gunSetAmmoToMax();
    void makeInt();
    void bgRoomGetLevel();
    void bgTileSetRoomNums();
    void bgTileSetTextureNums();
    void bgRoomBBIntersection();
    void bgFloorBBIntersection();
    void bgFloorBBIntersectionXZ();
    void bgWallBBIntersection();
    void bgPortalBBIntersection();
    void bgGetNeighbours();
    void bgGetFloors();
    void bgGetWalls();
    void bgGetGlass();
    void bgGetVolume();
    void moveFindFloorHeight();
    void anim_LoadMatrix();
    void anim_SetMatrixArray();
    void anim_SetModelview();
    void anim_PopModelview();
    void anim_GetModelview();
    void curAnim();
    void curAnimSlot1();
    void curAnimSlot2();
    void curAnimComplete();
    void curAnimSpeed();
    void obRelocate();
    void partSetTextureOffset();
    void obSetTexList();
    void obInstResetOverride();
    void challengeGetSetupNum();
    void challengeGetSetup();
    void challengeGetScore();
    void challengeGetScoreCondition();
    void GetChallengeTimeLeft();
    void cheatsReset();
    uint32_t scoreCondition(uint32_t index) const;
    void chrConfirmLastHitPart();
    void chrGetLastHitPart();
    void chrSetLastHitPart();
    void chrCountKills();
    void chrCountLosses();
    void teamGetScore();
    void chrGetScore();
    void chrGetScale();
    void chrGetChrHeadProp();
    void chrGetChrHeadPropUse();
    void findlink();
    void padGetLinkNum();
    void findpadslinked2pad();
    void padvalid();
    void counthallpads();
    void padFlagsToString();
    void padTogglePadFlag();
    void linkEnable();
    void linkDisable();
    void findTwinPlugPad();
    void padLinkTileSetPads();
    void enemyOnPad();
    void enemyGetTargetPad();
    void checkInFront();
    void checkInFrontOfPad();
    void checkInFrontOfDir();
    void checkAimingFront();
    void checkSide();
    void propControlPanelActivated();
    void propGetOriginalWalls();
    void propGetOriginalFloors();
    void propGetName();
    void propSetOb();
    void propSetHandler();
    void getPropType();
    void propNeedsWallsFloorsCalculating();
    void rtcFormatTime();
    void challengeIsBestScore();
    void cheatsChrSelect();
    void cheatsArcade();
    void cheatsStory();
    void padNumFromExtref();
    void StatsCalcMedals();
    void bgVolumeTransform();
    void bgFloorTransform();
    void bgWallTransform();
    void bgGlassTransform();
    void bgRoombbTransform();
    void bgPortalTransform();
    void bgRoomInitBB();
    void bgPortalInitBB();
    void bgTileSetPortalNums();
    void bglightRestart();
    void bglightReset();
    void bglightAdd();
    void obCalcChunkBounds();
    void texinfoRelocate();
    void getKeyFrames();
    void calGlobalMatrices();
    void calGlobalMatricesNode(uint32_t parts, uint32_t matrices, int32_t idx, int32_t parent);
    void calDoubleFillets();
    void calDoubleFilletTrans();
    void textSelect();
    void GetXOffset();
    void textWidth();
    void textHeight();
    void gameGetTeamName();
    void gameFormatBagTagTime();
    void gameFormatTime();
    void fillets(uint32_t index, bool translation);
    void textMetric(unsigned offset);
    void StatsTick();
    void StatsBodyPartHit();
    void StatsKillMade();
    void StatsCalc();
    void StatsLifeReset();
    void StatsAddToLife();
    void StatsGetOverallLifestats();
    void StatsGetAward();
    void StatsGetNumAwards();
    uint32_t word(uint32_t address) const;
    int32_t sword(uint32_t address) const {
        return static_cast<int32_t>(word(address));
    }
    uint32_t cheats() const;
    uint32_t param(unsigned i) const;
    int32_t sparam(unsigned i) const {
        return static_cast<int32_t>(param(i));
    }
    uint32_t challenge() const;
    void gameModeDisplayRank();
    void lvGetTuneNum();
    uint32_t combos();
    void lvGetGunComboNums();
    void lvIsValidGunCombo();
    void wind(float *out);
    void weatherGetWindAtPosition();
    void weatherCalcWindStrengthInDir();
    void decalGetRoomFromProp();
    void decalGetBulletTexScaleCol();
    void disconnect();
    RoomView *views(uint32_t player, uint32_t room, uint32_t n);
    void isroomvisible();
    void isRoomVisibleByAnyPlayer();
    void bgIsAnyRoomsVisibleByPlayer();
    WorldRoom *rooms(uint32_t n);
    void bgRoomBBIntersectionNumRooms();
    void bgCalcRoomArray();
    void UnlockCombo() {
        result(0);
    }
    void UnlockCombo2() {
        result(0);
    }
    void joyNum() {
        result(joy_count(memory<JoyController>(globals.controllers, kJoyControllerCount)));
    }
    void joyFixVal() {
        ctx->f[0] = joy_fix(static_cast<int32_t>(arg(0)), ctx->f[kFpArg0]);
    }
    void joyBut() {
        result(joy_buttons(controller()));
    }
    void joyNewBut() {
        result(controller()->pressed);
    }
    void joyReleaseBut() {
        result(controller()->released);
    }
    void joyClearButs() {
        joy_clear(controller(), arg(1));
    }
    void joyClearAll() {
        joy_clear_all(controller());
    }
    void joySetCentreZone() {
        controller()->centre = ctx->f[kFpArg0];
    }
    void joyGetAxis() {
        ctx->f[0] = joy_axis(controller(), arg(1));
    }
    void joySetShock() {
        joy_shock(controller(), static_cast<int32_t>(arg(1)), static_cast<int32_t>(arg(2)));
    }
    void joyGetShockLeft() {
        result(controller()->left);
    }
    void joyGetShockRight() {
        result(controller()->right);
    }
    void joyNewButLOCAL() {
        result(controller(true)->pressed);
    }
    void joyButLOCAL() {
        result(joy_buttons(controller(true)));
    }
    void joyGetAxisLOCAL() {
        ctx->f[0] = joy_axis(controller(true), arg(1));
    }

    void bufferAdd(uint32_t bits, unsigned width) {
        auto cursor = memory<uint32_t>(arg(0));
        joy_write(cursor, memory<uint8_t>(*cursor, width), bits, width);
    }
    uint32_t bufferRemove(unsigned width) {
        auto cursor = memory<uint32_t>(arg(0));
        return joy_read(cursor, memory<uint8_t>(*cursor, width), width);
    }
    void BuffAddu8() {
        bufferAdd(arg(1), 1);
    }
    void BuffAddu16() {
        bufferAdd(arg(1), 2);
    }
    void BuffAddu32() {
        bufferAdd(arg(1), kWordBytes);
    }
    void BuffAddfloat() {
        bufferAdd(std::bit_cast<uint32_t>(ctx->f[kFpArg0]), kWordBytes);
    }
    void BuffRemoveu8() {
        result(bufferRemove(1));
    }
    void BuffRemoveu16() {
        result(bufferRemove(2));
    }
    void BuffRemoveu32() {
        result(bufferRemove(kWordBytes));
    }
    void BuffRemovefloat() {
        ctx->f[0] = std::bit_cast<float>(bufferRemove(kWordBytes));
    }

    void calcfloorheight() {
        ctx->f[0] =
            move_floor_height(point(0), point(1), point(2), ctx->f[kFpArg0], ctx->f[kFpArg1]);
    }
    void DistFromWallSq() {
        // f12 is the unused height. The normal limit is in f13.
        ctx->f[0] = move_wall_distance_sq(point(0), vec(1, kWallSegmentFloatCount),
                                          arg(2) ? vec(2, 2) : nullptr, ctx->f[kFpArg1],
                                          *memory<float>(globals.wall_backface));
    }

    using Row = float[kVec4Count];
    Row *matrix(int i) const {
        return memory<Row>(arg(i), kVec4Count);
    }
    float *vec(int i, unsigned n = kVec4Count) const {
        return memory<float>(arg(i), n);
    }
    uint64_t *seed() const {
        return memory<uint64_t>(globals.seed);
    }
    uint32_t *count() const {
        return memory<uint32_t>(globals.count);
    }
    uint32_t *table() const {
        return memory<uint32_t>(globals.crc_table, kCrcTableEntries);
    }

    void newrndseed() {
        util_newrndseed(seed(), count(), arg(0));
    }
    void newrnd2() {
        result(util_newrnd2(seed()));
    }
    void newrnd() {
        result(util_newrnd(seed(), count()));
    }
    void crcCalc() {
        result(util_crcCalc(memory<uint8_t>(arg(0), arg(1)), arg(1), table()));
    }
    void crcCheck() {
        result(util_crcCheck(memory<uint8_t>(arg(0), arg(1)), arg(1), table(), arg(2)));
    }
    void PowerOf2() {
        result(util_PowerOf2(arg(0)));
    }

    void matrixTrans() {
        util_matrixTrans(matrix(0), ctx->f[kFpArg0], ctx->f[kFpArg1], ctx->f[kFpArg2]);
    }
    void matrixScale() {
        float s = ctx->f[kFpArg0];
        util_matrixScaleSet(matrix(0), s, s, s);
    }
    void matrixScaleSet() {
        util_matrixScaleSet(matrix(0), ctx->f[kFpArg0], ctx->f[kFpArg1], ctx->f[kFpArg2]);
    }
    void matrixSetTrans() {
        util_matrixSetTrans(matrix(0), ctx->f[kFpArg0], ctx->f[kFpArg1], ctx->f[kFpArg2]);
    }
    void matrixDoScaleX() {
        util_matrixDoScaleX(matrix(0), ctx->f[kFpArg0]);
    }
    void matrixOrtho() {
        auto f = ctx->f + kFpArg0;
        const OrthoSpec spec = {f[0], f[1], f[2], f[kArg3], f[kArg4], f[kArg5]};
        util_matrixOrtho(matrix(0), &spec);
    }
    void matrixVecMul() {
        util_matrixVecMul(matrix(0), vec(1, kVec3Count));
    }
    void matrixVecRot() {
        util_matrixVecRot(matrix(0), vec(1, kVec3Count));
    }
    void matrixVecTrans() {
        util_matrixVecTrans(matrix(0), vec(1, kVec3Count));
    }
    void matrixVec3Mul4() {
        util_matrixVec3Mul4(matrix(0), vec(1, kVec3Count), vec(2));
    }
    void matrixVecMulAligned() {
        util_matrixVecMul(matrix(0), vec(1));
    }
    void matrixVecRotAligned() {
        util_matrixVecRot(matrix(0), vec(1));
    }
    void matrixVec3Mul4Aligned() {
        // VU loads both operands before the store, even for in-place calls.
        float out[kVec4Count];
        util_matrixVec3Mul4(matrix(0), vec(1), out);
        std::memcpy(vec(2), out, sizeof out);
    }
    void matrixToQuaternion() {
        util_matrixToQuaternion(vec(0), matrix(1));
    }
    void matrixToQuaternionNew() {
        float out[kVec4Count];
        util_matrixToQuaternion(out, matrix(1));
        std::memcpy(vec(0), out, sizeof out);
    }
    void calInbetweenMatrix() {
        util_calInbetweenMatrix(matrix(1), matrix(2));
    }
    void matrixLerp() {
        util_matrixLerp(matrix(0), matrix(1), matrix(2), ctx->f[kFpArg0]);
    }
    void quaternionToMatrix() {
        util_quaternionToMatrix(matrix(0), vec(1));
    }
    void quaternionLerp() {
        util_quaternionLerp(vec(0), vec(1), vec(2), ctx->f[kFpArg0]);
    }
    void quaternionMul() {
        util_quaternionMul(vec(0), vec(1), vec(2));
    }
    void quaternionInvert() {
        util_quaternionInvert(vec(0), vec(1));
    }
    void quaternionNormalise() {
        util_quaternionNormalise(vec(0));
    }

    float *point(int i) const {
        return vec(i, kVec3Count);
    }
    float spill(unsigned i) const {
        return memory<float>(getRegU32(ctx, kStackPointerRegister), 2 * i + 1)[size_t{2} * i];
    }
    void matrixLook() {
        auto f = ctx->f + kFpArg0;
        const LookSpec look{
            {f[0], f[1], f[2]}, {f[kArg3], f[kArg4], f[kArg5]}, {f[kArg6], f[kArg7], spill(0)}};
        dfs_matrixLook(matrix(0), &look);
    }
    void matrixLookAt() {
        dfs_matrixLookAt(matrix(0), point(1), point(2), point(kArg3));
        // The look at is the view state of the next camTick. The last one before it is the view of
        // that tick.
        dfs::sys::live_camera().capture(&matrix(0)[0][0]);
    }
    float guestTrig(uint32_t target, float angle) {
        R5900Context nested = *ctx;
        nested.pc = target;
        nested.f[kFpArg0] = angle;
        runtime->dispatchGuestBranch(ram, &nested,
                                     {target, ctx->pc, getRegU32(ctx, kReturnAddressRegister),
                                      PS2Runtime::GuestBranchKind::DirectCall, "guestTrig"});
        return nested.f[0];
    }
    GuestTrig trig() {
        return {this,
                [](void *self, uint32_t target, float x) {
                    return static_cast<Call *>(self)->guestTrig(target, x);
                },
                globals.sine,
                globals.cosine,
                globals.arcsine,
                globals.arccosine};
    }
    void matrixRotX() {
        dfs_matrixAxis(trig(), matrix(0), 0, ctx->f[kFpArg0]);
    }
    void matrixRotY() {
        dfs_matrixAxis(trig(), matrix(0), 1, ctx->f[kFpArg0]);
    }
    void matrixRotZ() {
        dfs_matrixAxis(trig(), matrix(0), 2, ctx->f[kFpArg0]);
    }
    void matrixRotZXY() {
        dfs_matrixRotZXY(trig(), matrix(0), ctx->f[kFpArg0], ctx->f[kFpArg1], ctx->f[kFpArg2]);
    }
    void matrixTransRotY() {
        dfs_matrixAxis(trig(), matrix(0), 1, ctx->f[kFpArg3]);
        matrixSetTrans();
    }
    void matrixTransRotZXY() {
        dfs_matrixRotZXY(trig(), matrix(0), ctx->f[kFpArg3], ctx->f[kFpArg4], ctx->f[kFpArg5]);
        matrixSetTrans();
    }
    // The camera player record, from currentplayer. Offsets are from the CamPlayer layout in cam.c,
    // the same in all three versions.
    static constexpr uint32_t kPlayerTanY = 0xfc, kPlayerTanX = 0x100, kPlayerFov = 0x104,
                              kPlayerProjection = 0x6e0, kPlayerCombined = 0x6e8,
                              kPlayerSize = 0x6f0;
    // Zero when there is no player yet or the pointer is not inside RAM.
    uint32_t viewPlayer() const {
        if (!ram || !globals.currentplayer) {
            return 0;
        }
        const uint32_t player = word(globals.currentplayer);
        const uint32_t offset = player & kPhysicalAddressMask;
        const bool misplaced = player < kMinPlayerAddressBytes || (player & kWordAlignMask);
        const bool scratch = (player >> kRegionShiftBits) == kScratchRegion;
        if (misplaced || scratch || offset > PS2_RAM_SIZE - kPlayerSize) {
            return 0;
        }
        return player;
    }
    void matrixPerspective() {
        const PerspectiveSpec spec{ctx->f[kFpArg0], ctx->f[kFpArg1], ctx->f[kFpArg2],
                                   ctx->f[kFpArg3]};
        dfs_matrixPerspective(trig(), matrix(0), &spec);
        // The guest takes tanY from the player fov right after this call, so a fov override goes
        // there too. The scope or weapon zoom field the game asked for is scaled by the override
        // over 60, never flattened to it.
        const uint32_t player = viewPlayer();
        if (dfs_viewFovOverride() > 0 && player && word(player + kPlayerProjection) == arg(0)) {
            *memory<float>(player + kPlayerFov) =
                dfs_viewFov(ctx->f[kFpArg1] * kDegreesPerHalfTurn / kPiRadians);
        }
    }
    // Called after every guest matrix multiply. camTick ends by writing the combined matrix of the
    // current player, after it has set tanX, so that multiply is where the horizontal tangent gets
    // widened with the projection.
    void viewWiden(uint32_t destination) {
        const uint32_t player = viewPlayer();
        if (!player || word(player + kPlayerCombined) != destination) {
            return;
        }
        for (auto &slot : g_view_slots) {
            if (slot.player != player && slot.player) {
                continue;
            }
            slot.player = player;
            float *tan_x = memory<float>(player + kPlayerTanX);
            *tan_x = dfs_viewTanX(*tan_x, slot.last);
            // One snapshot per guest tick, since camTick ends here. A new camera player is a cut.
            static uint32_t last_player = 0;
            dfs::sys::live_camera().tick(player != last_player);
            last_player = player;
            return;
        }
    }
    void matrixroll() {
        dfs_matrixroll(trig(), matrix(0), point(1), ctx->f[kFpArg0]);
    }
    void matrix2Euler() {
        dfs_matrix2Euler(trig(), matrix(0), point(1));
    }
    void rot2fquat() {
        dfs_rot2fquat(trig(), point(0), vec(1));
    }
    void quaternionSlerp() {
        dfs_quaternionSlerp(trig(), vec(0), vec(1), vec(2), ctx->f[kFpArg0]);
    }
    void quaternionSlerp2() {
        // The endpoint loads qt from the incoming guest frame before initializing it.
        float t = ctx->f[kFpArg0];
        uint32_t sp = getRegU32(ctx, kStackPointerRegister) - kSlerpFrameBytes;
        auto frame = memory<float>(sp, kVec4Count);
        R5900Context nested = *ctx;
        nested.r[kStackPointerRegister] = _mm_cvtsi32_si128(static_cast<int32_t>(sp));
        Call local{ram, &nested, runtime, globals};
        const QuaternionBlend blend{vec(0), vec(1), vec(2), t, frame};
        dfs_quaternionSlerp2(local.trig(), &blend);
    }

    uint32_t nestedCall(uint32_t target, uint32_t frame, std::initializer_list<uint32_t> args) {
        auto nested = *ctx;
        nested.pc = target;
        if (frame) {
            nested.r[kStackPointerRegister] = _mm_cvtsi32_si128(
                static_cast<int32_t>(getRegU32(ctx, kStackPointerRegister) - frame));
        }
        unsigned i = kFirstArgRegister;
        for (auto value : args) {
            nested.r[i++] = _mm_cvtsi64_si128(static_cast<int32_t>(value));
        }
        runtime->dispatchGuestBranch(ram, &nested,
                                     {target, ctx->pc, getRegU32(ctx, kReturnAddressRegister),
                                      PS2Runtime::GuestBranchKind::DirectCall, "nestedCall"});
        return getRegU32(&nested, 2);
    }
    int guestCall(uint32_t target, uint32_t first, uint32_t second = 0) {
        return static_cast<int32_t>(nestedCall(target, 0, {first, second}));
    }
    uint32_t languageText(uint32_t key) const {
        return word(word(globals.languages + kWordBytes * word(globals.language)) +
                    kWordBytes * key);
    }
    LevelTable levels() {
        return {this, memory<LevelEntry>(globals.levels, kLevelCount),
                [](void *self, uint32_t key) {
                    auto &c = *static_cast<Call *>(self);
                    if (!c.globals.languages) {
                        return key;
                    }
                    return c.languageText(static_cast<uint32_t>(static_cast<int16_t>(key)));
                },
                [](void *self, uint32_t a, uint32_t b) {
                    auto &c = *static_cast<Call *>(self);
                    return c.guestCall(c.globals.compare, a, b);
                },
                [](void *self, uint32_t a) {
                    auto &c = *static_cast<Call *>(self);
                    return c.guestCall(c.globals.number, a);
                }};
    }
    void lvGetNumFromName() {
        result(dfs_levelNumber(levels(), arg(0)));
    }
    void lvGetNameFromNum() {
        result(dfs_levelField(levels(), arg(0), LevelName));
    }
    void levelField(LevelField field) {
        result(dfs_levelField(levels(), *memory<uint32_t>(globals.level), field));
    }
    void lvGetSkyPropNum() {
        levelField(LevelSky);
    }
    void lvGetGlowTexNum() {
        levelField(LevelGlow);
    }
    void lvGetBgCol() {
        levelField(LevelBackground);
    }
    void lvGetARCADESetup() {
        result(dfs_setup(&globals.setups, arg(0), 0));
    }
    void lvGetSTORYSetup() {
        result(dfs_setup(&globals.setups, arg(0), 1));
    }
    void lvGetLevelSetup() {
        result(dfs_levelSetup(&globals.setups, arg(0),
                              *memory<int32_t>(globals.game_params + kGameParamsModeOffset)));
    }

    int localPlayers() {
        return *memory<int32_t>(globals.local_count);
    }
    void particleGetScale() {
        ctx->f[0] = dfs_particleScale(localPlayers());
    }
    void particleGetNum() {
        result(dfs_particleCount(localPlayers(), sarg(0)));
    }
    void particleSetViewmask() {
        if (arg(0)) {
            *memory<uint32_t>(arg(0) + kParticleViewmaskOffset) = arg(1);
        }
    }
    void particleUpdateRate() {
        if (arg(0)) {
            *memory<int32_t>(arg(0) + kParticleRateOffset) =
                dfs_particleRate(localPlayers(), ctx->f[kFpArg0]);
        }
    }
    /** Tells the listener of an explosion and then runs its damage, which is all that one tick of
     *  an explosion particle does. */
    void particleExplosionTick();
    void getlastinusedlist() {
        auto node = *memory<uint32_t>(globals.groups + arg(0) * kWordBytes);
        while (node) {
            auto next = *memory<uint32_t>(node + kListNextOffset);
            if (!next) {
                break;
            }
            node = next;
        }
        result(node);
    }
    void GSBufferWidth() {
        auto tex = memory<uint32_t>(arg(0), kTextureWordCount);
        result(dfs_bufferWidth(tex[1], static_cast<uint8_t>(tex[kTextureFormatWordIndex])));
    }
    void emGetNextPos() {
        auto buffer = memory<TextureBuffer>(*memory<uint32_t>(globals.textureBuffer));
        if (buffer->count < 0 || buffer->count > kTextureBufferLimit) {
            runtime->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
            std::abort();
        }
        result(dfs_nextPosition(buffer, memory<TextureSize>(globals.sizes, kTextureSizeCount),
                                globals.sizes, memory<uint32_t>(arg(0), kTextureWordCount),
                                sarg(1)));
    }

    int32_t playerLimit() const {
        return dfs_playerLimit(*memory<int32_t>(globals.game_params + kGameParamsModeOffset),
                               *memory<uint32_t>(globals.game_params + kGameParamsFlagsOffset),
                               *memory<int32_t>(globals.local_count),
                               *memory<int32_t>(globals.active_chars));
    }
    float *stat(uint32_t offset = 0) const {
        if (static_cast<int32_t>(arg(1)) >= playerLimit()) {
            return nullptr;
        }
        return memory<float>(globals.stats + arg(1) * StatsStride + offset + arg(0) * kWordBytes);
    }
    float *gunStat() const {
        return static_cast<int32_t>(arg(2)) < kGunCount
                   ? stat(static_cast<uint32_t>(offsetof(PlayerStats, guns) +
                                                arg(2) * sizeof(PlayerStats::guns[0])))
                   : nullptr;
    }
    float *charStat() const {
        return static_cast<int32_t>(arg(2)) < playerLimit()
                   ? stat(static_cast<uint32_t>(offsetof(PlayerStats, characters) +
                                                arg(2) * sizeof(PlayerStats::characters[0])))
                   : nullptr;
    }
    void StatsGetGun() {
        auto p = gunStat();
        ctx->f[0] = p ? *p : 0;
    }
    void StatsGetChar() {
        auto p = charStat();
        ctx->f[0] = p ? *p : 0;
    }
    void StatsSetGun() {
        if (auto p = gunStat()) {
            *p = ctx->f[kFpArg0];
        }
    }
    void StatsSetChar() {
        if (auto p = charStat()) {
            *p = ctx->f[kFpArg0];
        }
    }
    void StatsAddGun() {
        if (auto p = gunStat()) {
            *p += ctx->f[kFpArg0];
        }
    }
    void StatsAddChar() {
        if (auto p = charStat()) {
            *p += ctx->f[kFpArg0];
        }
    }
    void StatsResetStruct() {
        dfs_resetStatsRow(memory<PlayerStats>(arg(0)),
                          *memory<float>(globals.stat_limit - kWordBytes));
    }
    void StatsReset() {
        dfs_resetStats(memory<PlayerStats>(globals.stats, kPlayerStatsRowCount),
                       *memory<float>(globals.stat_limit - kWordBytes));
    }
    void StatsRestart() {
        StatsReset();
    }
    StatColumn column() const {
        int limit = playerLimit();
        int count = static_cast<int32_t>(arg(1));
        int rows = limit < count ? limit : count;
        if (rows <= 0) {
            return {nullptr, 0};
        }
        return {memory<float>(globals.stats + arg(0) * kWordBytes,
                              static_cast<uint32_t>((rows - 1) * (StatsStride / kWordBytes) + 1)),
                rows};
    }
    void StatsSet() {
        if (auto value = stat()) {
            *value = ctx->f[kFpArg0];
        }
    }
    void StatsAdd() {
        if (auto value = stat()) {
            *value += ctx->f[kFpArg0];
        }
    }
    void StatsGet() {
        auto value = stat();
        ctx->f[0] = value ? *value : 0.0f;
    }
    void StatsGetMax() {
        result(dfs_statExtreme(column(), sarg(1), -1.0f, true));
    }
    void StatsGetMin() {
        result(dfs_statExtreme(column(), sarg(1), *memory<float>(globals.stat_limit), false));
    }
    void StatsGetAverage() {
        ctx->f[0] = dfs_statAverage(column(), sarg(1));
    }
    void camSetMode() {
        *memory<uint32_t>(globals.camera) = arg(0);
    }
    void camGetMode() {
        result(*memory<uint32_t>(globals.camera));
    }
    void timePause() {
        dfs_timePause(memory<int32_t>(globals.paused), sarg(0));
    }
    void timeGetPause() {
        result(*memory<int32_t>(globals.paused) != 0);
    }
    void bulletGetGroupType() {
        result(dfs_bulletGetGroupType(sarg(0)));
    }
    void bulletTypeExplosive() {
        result(dfs_bulletTypeExplosive(sarg(0)));
    }
    void insertBullet(bool head) {
        auto end = memory<int32_t>((head ? globals.head : globals.tail) + arg(1) * kWordBytes);
        auto links = *memory<uint32_t>(globals.bullets) + kWordBytes;
        auto node = memory<BulletLinks>(links + arg(0) * BulletStride);
        auto neighbor = memory<BulletLinks>(links + static_cast<uint32_t>(*end) * BulletStride);
        dfs_insertBullet(node, neighbor, end, sarg(0), head);
    }
    void addhead() {
        insertBullet(true);
    }
    void addtail() {
        insertBullet(false);
    }
    void axisQuaternion(unsigned axis) {
        auto q = vec(0);
        float half = ctx->f[kFpArg0] * 0.5f;
        float cosine = guestTrig(globals.cosine, half);
        dfs_axisQuaternion(q, axis, cosine, guestTrig(globals.sine, half));
    }
    void rotx2fquat() {
        axisQuaternion(1);
    }
    void roty2fquat() {
        axisQuaternion(2);
    }
    void rotz2fquat() {
        axisQuaternion(kQuaternionAxisZ);
    }
    void v3Normalize() {
        dfs_v3Normalize(point(0), point(1));
    }
    void v3NormalizeFaster() {
        dfs_v3NormalizeFaster(point(0), point(1));
    }
    void bcd2int() {
        result(dfs_bcd2int(sarg(0)));
    }
    void int2bcd() {
        result(dfs_int2bcd(sarg(0)));
    }
    void clock2u32() {
        result(dfs_clock2u32(memory<uint8_t>(arg(0), kClockBytes)));
    }
    void u322clock() {
        dfs_u322clock(memory<uint8_t>(arg(0), kClockBytes), arg(1));
    }
    void bubbleSort() {
        int n = static_cast<int32_t>(arg(2));
        if (n <= 0) {
            return;
        }
        const auto count = static_cast<uint32_t>(n);
        auto out = memory<uint32_t>(arg(1), count);
        dfs_bubbleSort(memory<int32_t>(arg(0), 2 * count), out, n, arg(0));
    }
    float *circleNormal() const {
        return arg(0) ? vec(0, 2) : nullptr;
    }
    void hittestMoveCircleToPoint() {
        auto f = ctx->f + kFpArg0;
        const CircleSweep sweep{f[0], f[1], f[2], f[kArg3], f[kArg4]};
        const Point2 point{f[kArg5], f[kArg6]};
        ctx->f[0] = dfs_hittestMoveCircleToPoint(&sweep, &point, circleNormal());
    }
    void hittestMoveCircleToLine() {
        auto f = ctx->f + kFpArg0;
        const CircleSweep sweep{f[0], f[1], f[2], f[kArg3], f[kArg4]};
        const Point2 a{f[kArg5], f[kArg6]};
        const Point2 b{f[kArg7], spill(0)};
        ctx->f[0] = dfs_hittestMoveCircleToLine(&sweep, &a, &b, circleNormal());
    }
    void hittestMoveCircleToCircle() {
        auto f = ctx->f + kFpArg0;
        const CircleSweep sweep{f[0], f[1], f[2], f[kArg3], f[kArg4]};
        const Circle2 other{f[kArg5], f[kArg6], f[kArg7]};
        ctx->f[0] = dfs_hittestMoveCircleToCircle(&sweep, &other, circleNormal());
    }
    void hittestLineBox() {
        result(dfs_hittestLineBox(point(0), point(1), point(2), point(kArg3)));
    }
    void hittestLineTri() {
        const Ray3 ray{point(0), point(1)};
        const Triangle3 tri{point(2), point(kArg3), point(kArg4)};
        result(dfs_hittestLineTri(&ray, &tri, optionalPoint(kArg5), optionalPoint(kArg6)));
    }
    void hittestLinePoly() {
        auto n = arg(kArg4);
        if (!n) {
            runtime->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
            std::abort();
        }
        auto indices = memory<uint8_t>(arg(kArg3), n);
        unsigned last = 0;
        for (unsigned i = 0; i < n; ++i) {
            if (indices[i] > last) {
                last = indices[i];
            }
        }
        const Ray3 ray{point(0), point(1)};
        const Polygon3 poly{memory<float[kVec3Count]>(arg(2), last + 1), indices,
                            static_cast<int>(n), point(kArg5)};
        result(dfs_hittestLinePoly(&ray, &poly, optionalPoint(kArg6), optionalPoint(kArg7)));
    }
    void hittestLineCyl() {
        auto f = ctx->f + kFpArg0;
        const Cylinder3 cylinder{f[0], f[1], f[2], f[kArg3], f[kArg4]};
        const CylinderSweep sweep{f[kArg5], f[kArg6], f[kArg7], spill(0), spill(1), spill(2)};
        result(dfs_hittestLineCyl(point(0), point(1), &cylinder, &sweep));
    }
    void HitTestLineCylinder() {
        const Ray3 ray{point(0), point(1)};
        const LineSegment3 axis{point(2), point(kArg3)};
        result(dfs_HitTestLineCylinder(&ray, &axis, ctx->f[kFpArg0], optionalPoint(kArg4),
                                       optionalPoint(kArg5)));
    }
    void HitTestDistanceLineSegmentToLineSegmentSquared() {
        const LineSegment3 first{point(0), point(1)};
        const LineSegment3 second{point(2), point(kArg3)};
        ctx->f[0] = dfs_HitTestDistanceLineSegmentToLineSegmentSquared(
            &first, &second, optionalPoint(kArg4), optionalPoint(kArg5));
    }
    float *optionalPoint(int i) const {
        return arg(i) ? point(i) : nullptr;
    }
    void hittestBoxBox() {
        result(geom_boxBox(point(0), point(1), point(2), point(kArg3)));
    }
    void HitTestLineSphere() {
        const Ray3 ray{point(0), point(1)};
        result(geom_lineSphere(&ray, point(2), ctx->f[kFpArg0], optionalPoint(kArg3),
                               optionalPoint(kArg4)));
    }
    void HitTestLineBox() {
        const Ray3 ray{point(0), point(1)};
        const Box3 box{point(2), point(kArg3)};
        result(geom_lineBox(&ray, &box, optionalPoint(kArg4), optionalPoint(kArg5)));
    }
    void HitTestDistancePointToLineSquared() {
        ctx->f[0] = geom_pointLine(point(0), point(1), point(2), optionalPoint(kArg3));
    }
    void HitTestDistancePointToLineSegmentSquared() {
        ctx->f[0] = geom_pointSegment(point(0), point(1), point(2), optionalPoint(kArg3));
    }
    void HitTestDistanceLineSegmentToPlane() {
        const LineSegment3 segment{point(0), point(1)};
        ctx->f[0] = geom_segmentPlane(&segment, point(2), point(kArg3), optionalPoint(kArg4),
                                      optionalPoint(kArg5));
    }
};
