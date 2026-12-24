// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "native_vectors.h"
namespace {
constexpr uint32_t getdisplaypos[] = {0x0020D6F8, 0x0020D448, 0x0020D6F8};
constexpr uint32_t getinvincible[] = {0x0020D778, 0x0020D4C8, 0x0020D778};
constexpr uint32_t getinvisible[] = {0x0020D7B0, 0x0020D500, 0x0020D7B0};
constexpr uint32_t getcollisions[] = {0x0020D7E8, 0x0020D538, 0x0020D7E8};
constexpr uint32_t getdisplayspeed[] = {0x0020D858, 0x0020D5A8, 0x0020D858};
constexpr uint32_t getdisplayperfstats[] = {0x0020D878, 0x0020D5C8, 0x0020D878};
constexpr uint32_t getdisplayrooms[] = {0x0020D898, 0x0020D5E8, 0x0020D898};
constexpr uint32_t getviewportals[] = {0x0020D8D0, 0x0020D620, 0x0020D8D0};
constexpr uint32_t getviewportalrects[] = {0x0020D908, 0x0020D658, 0x0020D908};
constexpr uint32_t getviewfloors[] = {0x0020D940, 0x0020D690, 0x0020D940};
constexpr uint32_t getviewwalls[] = {0x0020D978, 0x0020D6C8, 0x0020D978};
constexpr uint32_t getviewvolumes[] = {0x0020D9B0, 0x0020D700, 0x0020D9B0};
constexpr uint32_t getviewguns[] = {0x0020D9E8, 0x0020D738, 0x0020D9E8};
constexpr uint32_t getviewbg[] = {0x0020DA20, 0x0020D770, 0x0020DA20};
constexpr uint32_t getpadlinkedit[] = {0x0020DA58, 0x0020D7A8, 0x0020DA58};
constexpr uint32_t getpropedit[] = {0x0020DA90, 0x0020D7E0, 0x0020DA90};
constexpr uint32_t getturtlecpu[] = {0x0020DAB0, 0x0020D800, 0x0020DAB0};
constexpr uint32_t getturtlegs[] = {0x0020DAD0, 0x0020D820, 0x0020DAD0};
constexpr uint32_t toggledisplaypos[] = {0x0020D6E0, 0x0020D430, 0x0020D6E0};
constexpr uint32_t toggleinvisible[] = {0x0020D798, 0x0020D4E8, 0x0020D798};
constexpr uint32_t togglecollisions[] = {0x0020D7D0, 0x0020D520, 0x0020D7D0};
constexpr uint32_t toggledisplayspeed[] = {0x0020D810, 0x0020D560, 0x0020D810};
constexpr uint32_t toggledisplayperfstats[] = {0x0020D828, 0x0020D578, 0x0020D828};
constexpr uint32_t toggledisplayrooms[] = {0x0020D840, 0x0020D590, 0x0020D840};
constexpr uint32_t toggleviewportals[] = {0x0020D8B8, 0x0020D608, 0x0020D8B8};
constexpr uint32_t toggleviewportalrects[] = {0x0020D8F0, 0x0020D640, 0x0020D8F0};
constexpr uint32_t toggleviewfloors[] = {0x0020D928, 0x0020D678, 0x0020D928};
constexpr uint32_t toggleviewwalls[] = {0x0020D960, 0x0020D6B0, 0x0020D960};
constexpr uint32_t toggleviewvolumes[] = {0x0020D998, 0x0020D6E8, 0x0020D998};
constexpr uint32_t toggleviewguns[] = {0x0020D9D0, 0x0020D720, 0x0020D9D0};
constexpr uint32_t toggleviewbg[] = {0x0020DA08, 0x0020D758, 0x0020DA08};
constexpr uint32_t togglepadlinkedit[] = {0x0020DA40, 0x0020D790, 0x0020DA40};
constexpr uint32_t togglepropedit[] = {0x0020DA78, 0x0020D7C8, 0x0020DA78};
constexpr uint32_t toggleturtlecpu[] = {0x0020DAF0, 0x0020D840, 0x0020DAF0};
constexpr uint32_t toggleturtlegs[] = {0x0020DB08, 0x0020D858, 0x0020DB08};
constexpr uint32_t getmoveview[] = {0x0020D530, 0x0020D280, 0x0020D530};
constexpr uint32_t getgameview[] = {0x0020D568, 0x0020D2B8, 0x0020D568};
constexpr uint32_t getthirdpersonview[] = {0x0020D598, 0x0020D2E8, 0x0020D598};
constexpr uint32_t frontSet[] = {0x0022CB20, 0x0022BCB8, 0x0022CE40};
constexpr uint32_t frontGet[] = {0x0022CB40, 0x0022BCD8, 0x0022CE60};
constexpr uint32_t gvDispIndex[] = {0x0022C378, 0x0022B510, 0x0022C698};
constexpr uint32_t frontRestart[] = {0x0022CA70, 0x0022BC08, 0x0022CD90};
constexpr uint32_t splitMessageClear[] = {0x00230AE0, 0x0022FB40, 0x00230E00};
constexpr uint32_t mmDialogsSetCurLightCol[] = {0x0024FAC0, 0x0024D1F0, 0x0024FE00};
constexpr uint32_t mmDialogsGetCurLightColRGB[] = {0x0024FAE0, 0x0024D210, 0x0024FE20};
constexpr uint32_t zoomtileZoomed[] = {0x002505F0, 0x0024DD20, 0x00250920};
constexpr uint32_t hr_initroutes[] = {0x00265EB0, 0x00263118, 0x002661E0};
constexpr uint32_t hr_findroute[] = {0x00265FC0, 0x00263228, 0x002662F0};
constexpr uint32_t hr_findroutetohall[] = {0x00266000, 0x00263268, 0x00266330};
constexpr uint32_t gunSetAmmoToMax[] = {0x0028D3A8, 0x0028A320, 0x0028D6D0};
constexpr uint32_t makeInt[] = {0x002B3920, 0x002AFFB0, 0x002B3C88};
constexpr uint32_t displaypos[] = {0x003AE4A8, 0x003A2510, 0x003C86F8};
constexpr uint32_t invincible[] = {0x003AE4D8, 0x003A2540, 0x003C8728};
constexpr uint32_t invisible[] = {0x003AE4DC, 0x003A2544, 0x003C872C};
constexpr uint32_t collisions[] = {0x003AE4E0, 0x003A2548, 0x003C8730};
constexpr uint32_t displayspeed[] = {0x003AE4F8, 0x003A2560, 0x003C8748};
constexpr uint32_t displayperfstats[] = {0x003AE4FC, 0x003A2564, 0x003C874C};
constexpr uint32_t displayrooms[] = {0x003AE500, 0x003A2568, 0x003C8750};
constexpr uint32_t viewportals[] = {0x003AE48C, 0x003A24F4, 0x003C86DC};
constexpr uint32_t viewportalrects[] = {0x003AE490, 0x003A24F8, 0x003C86E0};
constexpr uint32_t viewfloors[] = {0x003AE494, 0x003A24FC, 0x003C86E4};
constexpr uint32_t viewwalls[] = {0x003AE498, 0x003A2500, 0x003C86E8};
constexpr uint32_t viewvolumes[] = {0x003AE49C, 0x003A2504, 0x003C86EC};
constexpr uint32_t viewguns[] = {0x003AE4A0, 0x003A2508, 0x003C86F0};
constexpr uint32_t viewbg[] = {0x003AE4A4, 0x003A250C, 0x003C86F4};
constexpr uint32_t padlinkedit[] = {0x003AE484, 0x003A24EC, 0x003C86D4};
constexpr uint32_t propedit[] = {0x003AE488, 0x003A24F0, 0x003C86D8};
constexpr uint32_t turtlecpu[] = {0x003AE4AC, 0x003A2514, 0x003C86FC};
constexpr uint32_t turtlegs[] = {0x003AE4B0, 0x003A2518, 0x003C8700};
constexpr uint32_t ontext[] = {0x003AE474, 0x003A24DC, 0x003C86C4};
constexpr uint32_t offtext[] = {0x003AE480, 0x003A24E8, 0x003C86D0};
constexpr uint32_t frontdefs[] = {0x00352DA0, 0x00347B98, 0x00353138};
constexpr uint32_t front[] = {0x003AE7F4, 0x003A2B14, 0x003C8A5C};
constexpr uint32_t splitmsgs[] = {0x01FC1488, 0x01FB9B58, 0x01FBDF08};
constexpr uint32_t custompalette[] = {0x01FC4040, 0x01FBC658, 0x01FC0AC0};
constexpr uint32_t curlightcol[] = {0x003AEA14, 0x003A3030, 0x003C8C7C};
constexpr uint32_t zoomdestframes[] = {0x003B0074, 0x003A476C, 0x003CA27C};
constexpr uint32_t hr_routes[] = {0x01FC6490, 0x01FBEAA8, 0x01FC2F10};
constexpr uint32_t hr_openlist[] = {0x003B00B0, 0x003A47A8, 0x003CA2B8};
constexpr uint32_t hr_closedlist[] = {0x003B00B8, 0x003A47B0, 0x003CA2C0};
constexpr uint32_t hr_freelist[] = {0x003B00C0, 0x003A47B8, 0x003CA2C8};
constexpr uint32_t guns[] = {0x00366218, 0x0035B198, 0x003665A8};
constexpr uint32_t ammoinfo[] = {0x003661A0, 0x0035B120, 0x00366530};
constexpr uint32_t loadbuf[] = {0x0036FDC0, 0x00364D40, 0x00370180};
constexpr uint32_t guncombos[] = {0x003690F8, 0x0035E078, 0x00369488};
constexpr uint32_t levelpads[] = {0x003AEADC, 0x003A3154, 0x003C8D44};
struct Flag {
    const uint32_t *address, *get, *toggle, *exclusive;
};
constexpr Flag flags[] = {
    {displaypos, getdisplaypos, toggledisplaypos, nullptr},
    {invincible, getinvincible, nullptr, nullptr},
    {invisible, getinvisible, toggleinvisible, nullptr},
    {collisions, getcollisions, togglecollisions, nullptr},
    {displayspeed, getdisplayspeed, toggledisplayspeed, nullptr},
    {displayperfstats, getdisplayperfstats, toggledisplayperfstats, nullptr},
    {displayrooms, getdisplayrooms, toggledisplayrooms, nullptr},
    {viewportals, getviewportals, toggleviewportals, nullptr},
    {viewportalrects, getviewportalrects, toggleviewportalrects, nullptr},
    {viewfloors, getviewfloors, toggleviewfloors, nullptr},
    {viewwalls, getviewwalls, toggleviewwalls, nullptr},
    {viewvolumes, getviewvolumes, toggleviewvolumes, nullptr},
    {viewguns, getviewguns, toggleviewguns, nullptr},
    {viewbg, getviewbg, toggleviewbg, nullptr},
    {padlinkedit, getpadlinkedit, togglepadlinkedit, propedit},
    {propedit, getpropedit, togglepropedit, padlinkedit},
    {turtlecpu, getturtlecpu, toggleturtlecpu, nullptr},
    {turtlegs, getturtlegs, toggleturtlegs, nullptr},
};
struct DebugFlags : NativeVectors {
    using NativeVectors::NativeVectors;
    static constexpr unsigned data = 0x500000;
    void menus() {
        word(ontext[index], data);
        word(offtext[index], data + 8);
        for (auto flag : flags) {
            auto address = flag.address[index];
            for (unsigned state : {0u, 1u, 2u}) {
                word(address, state);
                assert(run(flag.get, Integer, {}) == (state ? data : data + 8));
                if (!flag.toggle)
                    continue;
                if (flag.exclusive)
                    word(flag.exclusive[index], 1);
                run(flag.toggle, None, {});
                assert(word_at(address) == 1 - state);
                if (flag.exclusive)
                    assert(!word_at(flag.exclusive[index]));
            }
        }
        for (unsigned mode : {0, 1, 2, 3}) {
            word(v.camera, mode);
            assert(run(getmoveview, Integer, {}) == (mode == 3 ? data : data + 8));
            assert(run(getgameview, Integer, {}) == (mode == 0 ? data : data + 8));
            assert(run(getthirdpersonview, Integer, {}) == (mode == 2 ? data : data + 8));
        }
    }
    void pages() {
        auto base = frontdefs[index];
        for (unsigned i = 0; i < 4; ++i) {
            auto player = base + 44 * i;
            word(player + 20, 5);
            word(player + 24, data);
            assert(run(frontGet, Integer, {i}) == player);
            run(frontSet, None, {i});
            assert(word_at(front[index]) == player);
        }
        run(frontRestart, None, {});
        for (unsigned i = 0; i < 4; ++i) {
            assert(!word_at(base + 44 * i + 20));
            assert(!word_at(base + 44 * i + 24));
        }
        word(data, 7);
        word(data + 4, 1);
        word(data + 8, 4);
        word(data + 12, 2);
        word(data + 16, 8);
        word(data + 20, 0);
        assert(run(gvDispIndex, Integer, {data, 4}) == 1);
        assert(run(gvDispIndex, Integer, {data, 8}) == -1);
        auto message = splitmsgs[index] + 520;
        word(message, 9);
        word(message + 4, 8);
        run(splitMessageClear, None, {2});
        assert(!word_at(message) && word_at(message + 4) == 8);
        word(curlightcol[index], 0x23);
        run(mmDialogsSetCurLightCol, None, {0xff001122});
        assert(word_at(custompalette[index] + 12) == 0xff001122);
        assert(run(mmDialogsGetCurLightColRGB, Integer, {}) == int32_t(0xff001122));
        for (auto n : {0u, 1u, ~0u}) {
            word(zoomdestframes[index], n);
            assert(run(zoomtileZoomed, Integer, {}) == (n == 0));
        }
    }
    void routes() {
        auto pool = hr_routes[index];
        word(hr_openlist[index], 3);
        word(hr_closedlist[index], 2);
        word(hr_freelist[index], 1);
        word(pool, 0xabcd0000);
        run(hr_initroutes, None, {});
        assert(word_at(pool) == 0xabcd0001 && (word_at(pool + 999 * 16) & 65535) == 65535);
        assert(word_at(hr_openlist[index]) == ~0u && word_at(hr_closedlist[index]) == ~0u);
        assert(!word_at(hr_freelist[index]));
        word(data, 0);
        word(pool + 4, 5 << 16);
        word(pool + 16, 65535);
        word(pool + 20, (9 << 16) | 1);
        word(levelpads[index], data + 64);
        word(data + 72, 6);
        word(data + 100, 17);
        assert(run(hr_findroute, Integer, {data, 9}) == 1);
        assert(run(hr_findroute, Integer, {data, 7}) == -1);
        assert(run(hr_findroutetohall, Integer, {data, 17}) == 9);
        assert(run(hr_findroutetohall, Integer, {data, 7}) == -1);
    }
    void ammo() {
        for (unsigned gun : {2, 3}) {
            word(guns[index] + 400 * gun + 16, gun + 1);
            word(ammoinfo[index] + 8 * (gun + 1), 100 * gun);
        }
        for (bool valid : {true, false}) {
            unsigned left = valid ? 2 : ~0u, right = valid ? 3 : 30;
            if (index == 1) {
                word(guncombos[index] + 20, left);
                word(guncombos[index] + 24, right);
            } else {
                word(guncombos[index] + 8, left << 16);
                word(guncombos[index] + 12, right);
            }
            word(data + 632, 0);
            word(data + 636, 0);
            run(gunSetAmmoToMax, None, {data, 1});
            assert(word_at(data + 632) == (valid ? 200u : 0u));
            assert(word_at(data + 636) == (valid ? 300u : 0u));
        }
    }
    void vectors() {
        menus();
        pages();
        routes();
        ammo();
        word(loadbuf[index] + 2048, 0x33221100);
        word(loadbuf[index] + 2052, 0xfe);
        assert(run(makeInt, Integer, {17, 1}) == int32_t(0xfe332211));
        assert(run(makeInt, Integer, {15, 0}) == -1);
        assert(run(makeInt, Integer, {28, 0}) == -1);
        std::printf("%s debug_flags vectors=%u\n", v.name, calls);
    }
};
} // namespace
static int test_main(int argc, char **argv) {
    return runVectors<DebugFlags>(argc, argv);
}

int main(int argc, char **argv) {
    test_begin();
    const int status = test_main(argc, argv);
    return test_finish() != 0 ? 1 : status;
}
