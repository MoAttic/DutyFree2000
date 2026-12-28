// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "g_public.h"
#include "iop/iop_call.h"
#include "native_vectors.h"
#include "shim.h"
namespace {
constexpr uint32_t memGetFreeLevel[] = {0x00201E70, 0x00201EC0, 0x00201E70};
constexpr uint32_t memGetFreeEter[] = {0x00201E80, 0x00201ED0, 0x00201E80};
constexpr uint32_t memMark[] = {0x00201A60, 0x00201AD0, 0x00201A60};
constexpr uint32_t memCheck[] = {0x00201AC0, 0x00201B18, 0x00201AC0};
constexpr uint32_t memLocalFree[] = {0x00201E50, 0x00201EA0, 0x00201E50};
constexpr uint32_t memEnd[] = {0x00201C10, 0x00201C60, 0x00201C10};
constexpr uint32_t memMake[] = {0x00201B38, 0x00201B88, 0x00201B38};
constexpr uint32_t memReset[] = {0x00201BB0, 0x00201C00, 0x00201BB0};
constexpr uint32_t memAlloc[] = {0x00201C38, 0x00201C88, 0x00201C38};
constexpr uint32_t memAllocAlign64[] = {0x00201D38, 0x00201D88, 0x00201D38};
constexpr uint32_t memFree[] = {0x00201DD0, 0x00201E20, 0x00201DD0};
constexpr uint32_t windowMake[] = {0x0020C328, 0x0020C0D0, 0x0020C328};
constexpr uint32_t windowSave[] = {0x0020C518, 0x0020C2C0, 0x0020C518};
constexpr uint32_t windowSwitch[] = {0x0020C5D0, 0x0020C378, 0x0020C5D0};
constexpr uint32_t windowRestart[] = {0x0020C378, 0x0020C120, 0x0020C378};
constexpr uint32_t windowReset[] = {0x0020C410, 0x0020C1B8, 0x0020C410};
constexpr uint32_t AllocMem[] = {0x0021A750, 0x00219C40, 0x0021A748};
constexpr uint32_t AllocReset[] = {0x0021A7A0, 0x00219C90, 0x0021A798};
constexpr uint32_t huft_build[] = {0x0021A7B0, 0x00219CA0, 0x0021A7A8};
constexpr uint32_t inflate_codes[] = {0x0021AD98, 0x0021A288, 0x0021AD90};
constexpr uint32_t inflate_stored[] = {0x0021B2E0, 0x0021A7D0, 0x0021B2D8};
constexpr uint32_t inflate_fixed[] = {0x0021B4E0, 0x0021A9D0, 0x0021B4D8};
constexpr uint32_t inflate_dynamic[] = {0x0021B660, 0x0021AB50, 0x0021B658};
constexpr uint32_t FlushOut[] = {0x0021BE88, 0x0021B378, 0x0021BE80};
constexpr uint32_t gvSetValue[] = {0x0022C308, 0x0022B4A0, 0x0022C628};
constexpr uint32_t frontfxBgGfx[] = {0x0022BD10, 0x0022AEE0, 0x0022C030};
constexpr uint32_t frontGetPageSize[] = {0x0022C3B0, 0x0022B548, 0x0022C6D0};
constexpr uint32_t frontGetBox[] = {0x0022C470, 0x0022B608, 0x0022C790};
constexpr uint32_t frontPageSet[] = {0x0022CEB0, 0x0022C048, 0x0022D1D0};
constexpr uint32_t setStates[] = {0x002300A8, 0x0022F120, 0x002303C8};
constexpr uint32_t pageRoot[] = {0x00230140, 0x0022F1B8, 0x00230460};
constexpr uint32_t pageOut[] = {0x00230148, 0x0022F1C0, 0x00230468};
constexpr uint32_t pageIn[] = {0x002301C0, 0x0022F238, 0x002304E0};
constexpr uint32_t pageSetTitle[] = {0x002301F8, 0x0022F270, 0x00230518};
constexpr uint32_t pageSet[] = {0x00230218, 0x0022F290, 0x00230538};
constexpr uint32_t makemtreeTitle[] = {0x002300B8, 0x0022F130, 0x002303D8};
constexpr uint32_t mmResetCursorPos[] = {0x0024FCF0, 0x0024D420, 0x00250030};
constexpr uint32_t mmPushCursorPos[] = {0x0024FD58, 0x0024D488, 0x00250098};
constexpr uint32_t mmPopCursorPos[] = {0x0024FDE8, 0x0024D518, 0x00250128};
constexpr uint32_t zoomtileWindow[] = {0x00250500, 0x0024DC30, 0x00250840};
constexpr uint32_t zoomtileWindowDest[] = {0x00250538, 0x0024DC68, 0x00250870};
constexpr uint32_t zoomtileSizeToDist[] = {0x00250600, 0x0024DD30, 0x00250930};
constexpr uint32_t zoomtileWindowTick[] = {0x00250558, 0x0024DC88, 0x00250890};
constexpr uint32_t debugmenuSetJoyMode[] = {0x0020DB20, 0x0020D870, 0x0020DB20};
constexpr uint32_t debugmenuGetJoyMode[] = {0x0020DB28, 0x0020D878, 0x0020DB28};
constexpr uint32_t getpropview[] = {0x0020D628, 0x0020D378, 0x0020D628};
constexpr uint32_t cyclepropview[] = {0x0020D5C8, 0x0020D318, 0x0020D5C8};
constexpr uint32_t startmoveview[] = {0x0020D528, 0x0020D278, 0x0020D528};
constexpr uint32_t startgameview[] = {0x0020D560, 0x0020D2B0, 0x0020D560};
constexpr uint32_t startthirdpersonview[] = {0x0020D590, 0x0020D2E0, 0x0020D590};
constexpr uint32_t toggleinvincible[] = {0x0020D750, 0x0020D4A0, 0x0020D750};
constexpr uint32_t notdone[] = {0x0020D808, 0x0020D558, 0x0020D808};
constexpr uint32_t padFileInName[] = {0x00264058, 0x002612C0, 0x00264388};
constexpr uint32_t padFileOutName[] = {0x002640E8, 0x00261350, 0x00264418};
constexpr uint32_t deletelink[] = {0x00264738, 0x002619A0, 0x00264A68};
constexpr uint32_t deletepad[] = {0x00264798, 0x00261A00, 0x00264AC8};
constexpr uint32_t newlink[] = {0x00264868, 0x00261AD0, 0x00264B98};
constexpr uint32_t createlink[] = {0x00264AF8, 0x00261D60, 0x00264E28};
constexpr uint32_t musicGetState[] = {0x00205AD0, 0x00205870, 0x00205AD0};
constexpr uint32_t musicSetVol[] = {0x00205BD8, 0x00205978, 0x00205BD8};
constexpr uint32_t musicSetFrontEndVolume[] = {0x00205BF8, 0x00205998, 0x00205BF8};
constexpr uint32_t mem_eternal_at[] = {0x003AE24C, 0x003A22C0, 0x003C84A0};
constexpr uint32_t restart[] = {0x003ADB4C, 0x003A2260, 0x003C66CC};
constexpr uint32_t window[] = {0x003299F0, 0x0031E730, 0x00329D70};
constexpr uint32_t windowsave[] = {0x01FB31C0, 0x01FAB8C0, 0x01FAFC40};
constexpr uint32_t musicstate[] = {0x003AE31C, 0x003A237C, 0x003C856C};
constexpr uint32_t gv_musicvolume[] = {0x003537C0, 0x003485B8, 0x00353B58};
constexpr uint32_t gv_playmusic[] = {0x00353770, 0x00348568, 0x00353B08};
constexpr uint32_t stream_RPC[] = {0x00205DE8, 0x00205B88, 0x00205DE8};
constexpr uint32_t soundStart[] = {0x00205518, 0x002052B8, 0x00205518};
constexpr uint32_t actingsoundStop[] = {0x00238490, 0x00236E30, 0x002387D0};
constexpr uint32_t text_111[] = {0x01FB3220, 0x01FAB920, 0x01FAFCA0};
constexpr uint32_t propLabel[] = {0x0039A108, 0x00389918, 0x003B2BE8};
constexpr uint32_t matrixLabel[] = {0x003AE4B8, 0x003A2520, 0x003C8708};
constexpr uint32_t mtreepos[] = {0x003AFF2C, 0x003A4624, 0x003CA134};
constexpr uint32_t mtree[] = {0x01FC1308, 0x01FB99D8, 0x01FBDD88};
constexpr uint32_t mtreetitle[] = {0x01FC1388, 0x01FB9A58, 0x01FBDE08};
constexpr uint32_t w_w[] = {0x003AE950, 0x003A2E10, 0x003C8BB8};
constexpr uint32_t cursorstackpos[] = {0x003B0060, 0x003A4758, 0x003CA268};
constexpr uint32_t mmcursor[] = {0x003AE9E4, 0x003A3000, 0x003C8C4C};
constexpr uint32_t tiles[] = {0x00356588, 0x0034B398, 0x00356920};
constexpr uint32_t zoomtilewcx[] = {0x003B0064, 0x003A475C, 0x003CA26C};
constexpr uint32_t numactivepads[] = {0x003B00A0, 0x003A4798, 0x003CA2A8};
constexpr uint32_t numactiveintlinks[] = {0x003B00A4, 0x003A479C, 0x003CA2AC};
constexpr uint32_t linkmode[] = {0x003AEAF4, 0x003A316C, 0x003C8D5C};
constexpr uint32_t curpadnum[] = {0x003AEB08, 0x003A3180, 0x003C8D70};
constexpr uint32_t lastpadnum[] = {0x003AEB0C, 0x003A3184, 0x003C8D74};
constexpr uint32_t padfileinname[] = {0x01FC6410, 0x01FBEA28, 0x01FC2E90};
constexpr uint32_t padfileoutname[] = {0x01FC6450, 0x01FBEA68, 0x01FC2ED0};
constexpr uint32_t spadalloc[] = {0x003AFEB4, 0x003A45B4, 0x003CA0B4};
constexpr uint32_t mask_bits[] = {0x0032C310, 0x00321060, 0x0032C690};
constexpr uint32_t border[] = {0x0032C1C0, 0x00320F10, 0x0032C540};
constexpr uint32_t lbits[] = {0x003AE558, 0x003A26F0, 0x003C87A8};
constexpr uint32_t dbits[] = {0x003AE55C, 0x003A26F4, 0x003C87AC};
constexpr uint32_t padFormat[] = {0x003A2730, 0x003962F0, 0x003BB280};
constexpr uint32_t editSteps[] = {0x003ACBA8, 0x003A1324, 0x003C5730};
constexpr uint32_t gv_playsound[] = {0x00353798, 0x00348590, 0x00353B30};
constexpr uint32_t actingsound[] = {0x01FC12F8, 0x01FB99C8, 0x01FBDD78};
constexpr uint32_t playercontrollers[] = {0x0031DF68, 0x00312CA8, 0x0031E2E8};
constexpr uint32_t controllers[] = {0x0031C740, 0x00311480, 0x0031CAC0};
constexpr uint32_t lvlevelnum[] = {0x003AE760, 0x003A2A30, 0x003C89B0};
constexpr uint32_t currentplayer[] = {0x003AFA24, 0x003A40A4, 0x003C9C8C};
constexpr uint32_t levelpads[] = {0x003AEADC, 0x003A3154, 0x003C8D44};
constexpr uint32_t levellinks[] = {0x003AEAE0, 0x003A3158, 0x003C8D48};
constexpr uint32_t numlinks[] = {0x003AEB3C, 0x003A31B4, 0x003C8DA4};
constexpr uint32_t numactivehalllinks[] = {0x003B00A8, 0x003A47A0, 0x003CA2B0};
constexpr uint32_t front[] = {0x003AE7F4, 0x003A2B14, 0x003C8A5C};
constexpr uint32_t cammode[] = {0x003AF9D4, 0x003A405C, 0x003C9C3C};
constexpr uint32_t invincible[] = {0x003AE4D8, 0x003A2540, 0x003C8728};
constexpr uint32_t printString[] = {0x002E5838, 0x002E12D8, 0x002E5BB8};
constexpr uint32_t concatenate[] = {0x002E5B5C, 0x002E15FC, 0x002E5EDC};
constexpr uint32_t soundBuffer[] = {0x01FB2000, 0x01FAA700, 0x01FAEA80};
uint32_t rpc;
/** How often the made up guest windowRestart ran. */
static unsigned restarts;

struct MemoryWindows : NativeVectors {
    using NativeVectors::NativeVectors;
    static constexpr uint32_t data = 0x600000, player = 0x602000, page = 0x604000, boxes = 0x605000,
                              pads = 0x606000, links = 0x607000;
    void dependencies() {
        imports.sif_call = [](const IopCall &call) {
            rpc = call.fn;
            return true;
        };
        word(gv_playsound[index], 0);
        for (int i = 0; i < 4; i++)
            word(actingsound[index] + i * 4, UINT32_MAX);
        auto attach = [&](const uint32_t *address, game_native_fn fn) {
            g_ps2RecompiledFunctionTable[(address[index] - 0x200000) / 4] = fn;
        };
        for (auto address : {soundStart, actingsoundStop})
            attach(address,
                   [](uint8_t *, R5900Context *c, PS2Runtime *) { c->pc = getRegU32(c, 31); });
        attach(stream_RPC, [](uint8_t *p, R5900Context *c, PS2Runtime *) {
            rpc = getRegU32(c, 4);
            for (unsigned i = 0; i < std::size(versions); i++)
                if (versions[i].gp == getRegU32(c, 28)) {
                    auto value = getRegU32(c, 5);
                    std::memcpy(p + soundBuffer[i], &value, 4);
                }
            c->pc = getRegU32(c, 31);
        });
        attach(concatenate, [](uint8_t *p, R5900Context *c, PS2Runtime *) {
            auto dst = reinterpret_cast<char *>(p + getRegU32(c, 4));
            auto src = reinterpret_cast<char *>(p + getRegU32(c, 5));
            std::memmove(dst + std::strlen(dst), src, std::strlen(src) + 1);
            c->pc = getRegU32(c, 31);
        });
        attach(printString, [](uint8_t *p, R5900Context *c, PS2Runtime *) {
            std::snprintf(reinterpret_cast<char *>(p + getRegU32(c, 4)), 64,
                          reinterpret_cast<char *>(p + getRegU32(c, 5)), int(getRegU32(c, 6)));
            c->pc = getRegU32(c, 31);
        });
        for (unsigned offset : {0, 40, 72})
            std::memcpy(&ram[padFormat[index] + offset], "pad%d", 6);
        for (int i = 0; i < 6; ++i)
            word(editSteps[index] + 4 * i, bits(0.01f));
        for (unsigned i = 0; i <= 16; ++i) {
            uint16_t mask = (1u << i) - 1;
            std::memcpy(&ram[mask_bits[index] + 2 * i], &mask, 2);
        }
    }
    void memory() {
        constexpr unsigned pool = 0x800000, level = pool + 0x72b000;
        run(memMake, None, {pool, 0x72b400});
        assert(run(memGetFreeLevel, Integer, {}) == 1024);
        assert(run(memGetFreeEter, Integer, {}) == 0x72b000);
        assert(run(memAlloc, Integer, {4, 1}) == level);
        assert(run(memAllocAlign64, Integer, {8, 1}) == level + 64);
        assert(run(memAlloc, Integer, {32, 0}) == level + 992);
        run(memFree, None, {level + 992});
        assert(run(memCheck, Integer, {level + 992}) == 1);
        run(memAlloc, Integer, {16, 0});
        run(memLocalFree, None, {});
        assert(word_at(mem_eternal_at[index] + 20) == 952);
        ram[data] = 3;
        assert(run(memCheck, Integer, {data}) == 0);
        run(memMark, None, {data, data + 9});
        assert(run(memCheck, Integer, {data + 8}) == 1);
        assert(ram[data] == (index == 1 ? 0 : 'm'));
        run(memReset, None, {});
        word(restart[index], 0);
        run(memEnd, None, {});
        assert(!word_at(mem_eternal_at[index] + 12));
    }
    void screen() {
        auto w = window[index];
        run(windowMake, None, {});
        word(w + 12, 640);
        run(windowSave, None, {});
        word(w + 12, 320);
        run(windowSwitch, None, {});
        assert(word_at(w + 12) == 640 && word_at(windowsave[index] + 12) == 320);
        // windowReset restarts the windows through the guest routine.
        g_ps2RecompiledFunctionTable[(windowRestart[index] - 0x200000) / 4] =
            [](uint8_t *, R5900Context *ctx, PS2Runtime *) {
                ++restarts;
                ctx->pc = getRegU32(ctx, 31);
            };
        const unsigned before = restarts;
        run(windowReset, None, {});
        assert(restarts == before + 1);
    }
    /** The wallpaper notes where its waves stand and the game still draws it. */
    void wallpaper() {
        constexpr uint32_t waves[] = {0x003AE7B0, 0x003A2AA8, 0x003C8A18};
        const float values[] = {1.5f, 0.2f, 0.25f, 0.0f, 0.5f};
        for (unsigned i = 0; i < 5; ++i) {
            word(waves[index] + 4 * i, bits(values[i]));
        }
        static unsigned bodies;
        game_set_body_runner([](uint8_t *, R5900Context *ctx, PS2Runtime *) {
            ++bodies;
            ctx->pc = getRegU32(ctx, 31);
        });
        const unsigned before = bodies;
        assert(!game_take_menu_wallpaper());
        run(frontfxBgGfx, None, {});
        const auto at = game_take_menu_wallpaper();
        assert(bodies == before + 1 && at && !game_take_menu_wallpaper());
        assert(at->time == 1.5f && at->scroll_x1 == 0.2f && at->scroll_y1 == 0.25f);
        assert(at->scroll_y2 == 0.5f && at->field_height == (index == 2 ? 256 : 224));
    }
    void pages() {
        word(front[index], player);
        word(data + 4, 2);
        word(data + 8, 7);
        word(data + 12, 0);
        word(data + 16, data + 64);
        word(data + 20, 0);
        word(data + 64, 2);
        word(data + 68, data + 96);
        run(gvSetValue, None, {data, 8});
        word(data + 12, 1);
        run(gvSetValue, None, {data, 10});
        assert(word_at(data) == 7);
        word(page, page + 64);
        word(page + 4, 31);
        word(page + 8, boxes);
        word(page + 12, 2);
        word(boxes, 3 | (5 << 16));
        word(boxes + 4, 8 | (10 << 16));
        word(boxes + 32, 31);
        wallpaper();
        run(frontGetPageSize, None, {page, page + 32});
        assert(word_at(page + 40) == 11 && word_at(page + 44) == 15);
        assert(run(frontGetBox, Integer, {page, 31}) == boxes + 24);
        assert(run(frontGetBox, Integer, {page, 32}) == 0);
        run(frontPageSet, None, {3, page});
        assert(word_at(player + 24) == page);
        run(setStates, None, {0xab});
        assert(word_at(mtreepos[index] - 4) == 0xabababab);
        run(pageRoot, None, {});
        std::memcpy(&ram[data + 96], "test", 5);
        run(pageSet, None, {data + 96, page});
        assert(word_at(mtree[index] + 4) == page);
        run(pageIn, None, {page});
        assert(word_at(page + 72) == 31);
        run(pageSetTitle, None, {data + 96});
        run(makemtreeTitle, None, {});
        assert(!std::memcmp(&ram[mtreetitle[index]], "test", 5));
        run(pageOut, None, {});
        assert(!word_at(mtreepos[index]));
        run(pageOut, None, {});
        assert(word_at(mtreepos[index]) == UINT32_MAX);
    }
    void editor() {
        word(w_w[index], 640);
        word(w_w[index] + 4, 224);
        word(cursorstackpos[index], 0);
        run(mmResetCursorPos, None, {});
        assert(word_at(player + 32) == 320u << 16);
        word(player + 32, 33);
        word(mmcursor[index], 7);
        run(mmPushCursorPos, None, {});
        assert(word_at(mmcursor[index]) == 16);
        run(mmPopCursorPos, None, {});
        assert(word_at(player + 32) == 33 && word_at(mmcursor[index]) == 7);
        run(zoomtileWindow, None, {6, 4, 640});
        assert(word_at(zoomtilewcx[index] + 12) == (index == 2 ? 256 : 224));
        run(zoomtileWindowDest, None, {20, 8, 320, 2});
        run(zoomtileWindowTick, None, {});
        assert(word_at(zoomtilewcx[index]) == 13);
        word(tiles[index], data);
        for (unsigned size = 1; size <= 4; size++) {
            word(data, size);
            word(data + 4, 1);
            assert(run(zoomtileSizeToDist, Float, {0}) == bits(size == 1   ? 10
                                                               : size == 2 ? 15
                                                               : size == 3 ? 19
                                                                           : 50));
        }
        run(debugmenuSetJoyMode, None, {7});
        assert(run(debugmenuGetJoyMode, Integer, {}) == 7);
        run(startmoveview, None, {});
        assert(word_at(cammode[index]) == 3);
        run(startthirdpersonview, None, {});
        assert(word_at(cammode[index]) == 1);
        run(startgameview, None, {});
        assert(!word_at(cammode[index]));
        word(currentplayer[index], player);
        word(player + 384, 1);
        std::memcpy(&ram[propLabel[index]], "abcdefgh", 9);
        std::memcpy(&ram[matrixLabel[index]], "ijklmn", 7);
        for (unsigned mode : {4, 9}) {
            run(cyclepropview, None, {});
            assert(word_at(cammode[index]) == mode);
            assert(run(getpropview, Integer, {}) == text_111[index]);
            auto label = mode == 4 ? propLabel[index] : matrixLabel[index];
            assert(!std::memcmp(&ram[text_111[index]], &ram[label], mode == 4 ? 9 : 7));
        }
        word(invincible[index], 0);
        run(toggleinvincible, None, {});
        assert(word_at(invincible[index]) == 1);
        run(notdone, None, {});
    }
    void navigation() {
        word(lvlevelnum[index], 27);
        word(v.params + 72, 2);
        assert(run(padFileInName, Integer, {}) == padfileinname[index]);
        word(v.params + 72, 4);
        run(padFileInName, Integer, {});
        assert(run(padFileOutName, Integer, {}) == padfileoutname[index]);
        word(playercontrollers[index], 0);
        word(controllers[index] + 288, 0x3008);
        word(controllers[index] + 292, 1);
        word(controllers[index] + 340, 0);
        word(levelpads[index], pads);
        word(levellinks[index], links);
        word(numlinks[index], 0);
        word(pads + 4, 1);
        word(pads + 32, 1);
        word(lastpadnum[index], 0);
        word(curpadnum[index], 1);
        word(linkmode[index], 2);
        word(numactivepads[index], 2);
        word(numactiveintlinks[index], 0);
        word(numactivehalllinks[index], 0);
        assert(run(newlink, Integer, {}) == links);
        run(createlink, None, {pads, pads + 28});
        assert(word_at(links) == 5);
        run(createlink, None, {pads, pads + 28});
        assert(word_at(numlinks[index]) == 1);
        run(deletelink, None, {links});
        assert(word_at(links) == 4);
        word(pads + 36, 1);
        run(createlink, None, {pads, pads + 28});
        assert(word_at(numactivehalllinks[index]) == 1);
        run(deletepad, None, {pads});
        assert(!word_at(numactivehalllinks[index]) && word_at(numactivepads[index]) == 1);
    }
    void music() {
        word(musicstate[index], 7);
        assert(run(musicGetState, Integer, {}) == 7);
        run(musicSetVol, None, {32, 1});
        assert(rpc == 192 && word_at(soundBuffer[index]) == 0x200020);
        word(gv_playmusic[index], 1);
        word(gv_musicvolume[index], 16);
        word(lvlevelnum[index], 102);
        run(musicSetFrontEndVolume, None, {});
        assert(rpc == 176 && word_at(soundBuffer[index]) == 0x1fff1fff);
    }
    void inflate() {
        auto state = spadalloc[index];
        constexpr uint32_t input = data + 1024, slide = 0x1500000, output = 0x1600000;
        run(AllocReset, None, {});
        assert(run(AllocMem, Integer, {3}) == 0x70000000);
        assert(word_at(state) == 0x70000004);
        word(state + 4, input);
        word(state + 8, 0);
        word(state + 12, 7);
        word(state + 16, slide);
        word(state + 20, 32767);
        word(state + 24, 0);
        word(state + 28, output);
        word(state + 32, 0);
        word(state + 36, 0);
        word(input, 0xfffc0003);
        word(input + 4, 0x434241);
        assert(run(inflate_stored, Integer, {}) == 0);
        run(FlushOut, None, {});
        assert(!std::memcmp(&ram[output + 32767], "ABC", 3));
        word(data, 1);
        word(data + 4, 1);
        word(data + 12, 5);
        word(sp - 1744 + 80, 0x12340000);
        word(sp - 1744 + 84, 0x56780000);
        run(AllocReset, None, {});
        assert(run(huft_build, Integer, {data, 2, 2, 0, 0, data + 8, data + 12}) == 0);
        assert(word_at(data + 8) == 0x70000008 && word_at(data + 12) == 1);
        word(data + 32, 0x110);
        word(data + 36, 65);
        word(data + 40, 0x10f);
        word(data + 44, 256);
        word(state + 8, 0);
        word(input, 2);
        assert(run(inflate_codes, Integer, {data + 32, 0, 1, 1}) == 0);
        assert(ram[slide] == 65);
        word(state + 8, 0);
        word(state + 20, 0);
        word(state + 32, 0);
        word(state + 36, 0);
        run(AllocReset, None, {});
        word(input, 0x8e);
        assert(run(inflate_fixed, Integer, {}) == 0);
        assert(word_at(state + 20) == 1 && ram[slide] == 65);
        word(state + 8, 0);
        word(state + 20, 0);
        word(state + 32, 0);
        word(state + 36, 0);
        run(AllocReset, None, {});
        word(input, 31);
        assert(run(inflate_dynamic, Integer, {}) == 1);
        // Two one-bit symbols in each tree. Emit one literal followed by end-of-block.
        word(lbits[index], 9);
        word(dbits[index], 6);
        for (unsigned i = 0; i < 19; i++)
            word(border[index] + i * 4, i);
        word(state + 8, 0);
        word(state + 12, 64);
        std::memset(&ram[input], 0, 64);
        unsigned cursor = 0;
        auto append = [&](unsigned value, unsigned n) {
            for (unsigned j = 0; j < n; j++, cursor++)
                ram[input + cursor / 8] |= ((value >> j) & 1) << (cursor % 8);
        };
        append(0, 5);
        append(1, 5);
        append(14, 4);
        for (unsigned j = 0; j < 18; j++)
            append(word_at(border[index] + 4 * j) < 2, 3);
        for (unsigned j = 0; j < 259; j++)
            append(j == 65 || j >= 256, 1);
        append(2, 2);
        assert(run(inflate_dynamic, Integer, {}) == 0);
        assert(word_at(state + 20) == 1 && ram[slide] == 65);
    }
    /** The allocator marks its whole arenas, several megabytes of guest memory. */
    void large_vectors() {
        dependencies();
        memory();
        std::printf("%s memory_windows large vectors=%u\n", v.name, calls);
    }
    void vectors() {
        dependencies();
        screen();
        pages();
        editor();
        navigation();
        music();
        inflate();
        std::printf("%s memory_windows vectors=%u\n", v.name, calls);
    }
};
} // namespace
static int test_main(int argc, char **argv) {
    gs_init(); // the guest field loop queues its readout, so the raster thread has to run
    return runVectors<MemoryWindows>(argc, argv);
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
