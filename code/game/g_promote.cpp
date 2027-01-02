// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_native.h"
#include "sys/sys_diagnostics.h"
#include <array>
#include <string_view>
#include <vector>

namespace {
template <void (Call::*method)()> void invoke(uint8_t *, R5900Context *, PS2Runtime *);

#include "promoted.inc"

/** Index of a function slot is its byte offset from the table base divided by this shift. */
constexpr uint32_t kSlotShiftBits = 2;

/** Guest functions start on a word boundary, so these low address bits must be clear. */
constexpr uint32_t kSlotAlignMask = 3u;

/** Finds the index of a version name in the version list, or the list size when unknown. */
size_t version_index(const char *name) noexcept {
    for (size_t i = 0; name && i < std::size(versions); ++i) {
        if (versions[i] == name) {
            return i;
        }
    }
    return std::size(versions);
}

std::array<std::vector<game_native_fn>, std::size(versions)> handlers;
size_t active = version_index(TS_VERSION);

/** Counts the function slots the generated table holds. */
inline uint32_t promote_slot_count() {
    if (g_ps2RecompiledFunctionTableEnd <= g_ps2RecompiledFunctionTableBase) {
        return 0;
    }
    return (g_ps2RecompiledFunctionTableEnd - g_ps2RecompiledFunctionTableBase) >> kSlotShiftBits;
}

/** Maps a guest address to its table slot and tells whether the address names a valid slot. */
inline bool promote_slot(uint32_t address, uint32_t &slot) {
    if ((address & kSlotAlignMask) || address < g_ps2RecompiledFunctionTableBase ||
        address >= g_ps2RecompiledFunctionTableEnd) {
        return false;
    }
    slot = (address - g_ps2RecompiledFunctionTableBase) >> kSlotShiftBits;
    return slot < promote_slot_count();
}

constexpr UtilGlobals globals[] = {
    {{0x003590C0, 0x01FD0DA0, 0x003AF970, 0x003AFC58, 0x00382208, 0x00382028, 0x00382320,
      0x003823E8, 0x003AFCD4, 0x003AFCD8, 0x003AFCDC, 0x003AFCE0, 0x003AFCE4, 0x00382488,
      0x00382010, 0x003AFCE8, 0x003AEA34, 0x003AFA24, 0x003AEADC, 0x003AEAE0, 0x01FB1790,
      0x003AE2E4, 0x003AE2F4, 0x003AE2F8, 0x01FB19C0, 0x003AE2FC, 0x003AEACC, 0x003AEAD0,
      0x003AEA94, 0x003566F8, 0x00356800, 0x003B001C, 0x003B0018, 0x003B0170, 0x003B0174,
      0x003B0178, 0x01FEA0A0, 0x003B017C, 0x003B0180, 0x003B0184, 0x003AFB04, 0x0036A590,
      0x0031E180, 0x002F2C80, 0x003AFE20, 0x0021A338, 0x0021A488, 0x002DD990, 0x002DDA10},
     {0x003AFF04, 0x01FBC158, 0x003AE5C8, 0x0032E1C8, 0x0031DF88, 0x003331D8, 0x002251A8,
      0x00333858, 0x003AE748, 0x003AE59C, 0x003AFFB8, 0x003B0010, 0x003AFFF8, 0x003AFFDC,
      0x003AFFD8, 0x003AFFD4, 0x003AFFCC, 0x003B0008, 0x003AE898, 0x003AFFD0, 0x01FC3710,
      0x003AE8B8, 0x003AFE60, 0x003AFE38, 0x003AFE3C, 0x003AFE40, 0x003AE3DC, 0x003AE3D8,
      0x003AE3E0, 0x003AE3E4, 0x003AFE44, 0x003AFE48, 0x003AE278, 0x003AE27C, 0x01FAC5F0,
      0x003AFE0C, 0x003AFE10, 0x003AFE14, 0x003AE280, 0x003AE274, 0x003AFD90, 0x00382638,
      0x00352E80, 0x00352FB0, 0x003AFF1C, 0x00369690, 0x003696A0, 0x003696B0, 0x003696C0,
      0x003696D0, 0x003AFB1C, 0x003AFB24, 0x003B01A4, 0x003ADB90, 0x003AFCA0, 0x003AFC44,
      0x002950B8, 0x002950C8, 0x002950F0, 0x00295140, 0x00220A30, 0x00208EB8, 0x00244D50},
     {0x003AE24C, 0x003AE26C, 0x003ADB4C, 0x003299F0, 0x01FB31C0, 0x003AE31C, 0x003537C0,
      0x00353770, 0x00205DE8, 0x00205518, 0x00238490, 0x003AE504, 0x01FB3220, 0x003AFF2C,
      0x01FC1308, 0x01FC1388, 0x003AE950, 0x01FC4080, 0x003B0060, 0x003AE9E4, 0x00356588,
      0x003B0064, 0x01FC40F8, 0x003B00A0, 0x003B00A4, 0x003AEAF4, 0x003AEB08, 0x003AEB0C,
      0x01FC6410, 0x01FC6450, 0x003AFEB4, 0x0032C310, 0x0032C1C0, 0x0032C210, 0x0032C250,
      0x0032C290, 0x0032C2D0, 0x003AE558, 0x003AE55C, 0x002E1A40, 0x0039A108, 0x003AE4B8,
      0x003A2730, 0x003ACBA8, 0x003AE7D8, 0x00201A60, 0x003AE7B0, 224,        false},
     0x3755c0,
     0x3afc70,
     0x3afc78,
     0x2d71c8,
     0x2d7398,
     0x31c740,
     0x31df68,
     0x3ae760,
     0x3ae764,
     0x3af9d0,
     0x2d7c68,
     0x2d7b68,
     0x32e6a8,
     0x32c4a8,
     0x3afd8c,
     0x3ae5d0,
     0x3af9d4,
     0x3afc6c,
     0x3b0138,
     0x3b0140,
     0x3b0148,
     0x00333920,
     0x002f2c18,
     0x003adb44,
     0x002e5aa8,
     0x002e46e0,
     0x01fe99c0,
     0x00377c80,
     0x003afc88,
     {{0,          0x00333d28, 0x0034cb70, 0,          0,          0x0033b400,
       0,          0,          0x003397a0, 0x0033faf0, 0x003431d8, 0x003444f0,
       0x00345388, 0x00345f28, 0x0034e1c0, 0x00349430, 0x003524d8, 0x00350b98,
       0x0034fbd8, 0,          0,          0x0034acc8, 0x00347070, 0,
       0x0033d610, 0x003474a0, 0x00336d70, 0x003425d0, 0x00352548},
      {0,          0,          0x0034be50, 0,          0, 0x0033a3d8, 0,          0,
       0x00338498, 0x0033ec48, 0,          0,          0, 0,          0x0034d740, 0,
       0,          0,          0,          0,          0, 0x0034a198, 0,          0x00336070,
       0x0033c480, 0,          0,          0x00341160, 0},
      0x00334278},
     0x00333178,
     0x003331a8,
     0x003ae598,
     0x0032dae0,
     0x003340f8,
     0x01fbcc60,
     0x00232d48,
     0x002000c0,
     0x003ae758,
     0x00253710,
     0x003ae8c0,
     0x003ae73c,
     0x003ae740,
     0x003ae744,
     0x0036a6d0,
     0x00375c60,
     0x003afafc,
     0x003afa28,
     0x00269340,
     0x00296b08,
     0x00357330,
     0x003afa24,
     0x003aea30,
     0x003aea54,
     0x003ac874,
     0x00357370,
     0x003aea24,
     0x003aea20,
     0x003aea34,
     0x003aea58,
     0x01fc5f18,
     0x003aea88,
     0x0032ab60,
     0x003198a8,
     0x003ae28c,
     0x00319920,
     0x00202a88,
     0x0021e320,
     0x003690f8,
     0x0032e648,
     0x0032c380,
     0x002b4868,
     0x002e5b5c,
     0x01fbb9c0,
     0x3ae568,
     0x3a0790,
     0x0,
     60,
     0x003AEA5C,
     0x003AEA38,
     0x003AF9C4,
     0x01FB37B0,
     0x003AFE7C,
     0x003AE538,
     0x003AE53C,
     0x003AFF00,
     0x00333868,
     UINT32_MAX,
     0x003AEA2C,
     0x01FC4828,
     0x003590C0,
     0x003650E0,
     0x003AEADC,
     0x003AEAE0,
     0x003AEB38,
     0x003AEB3C,
     0x003B00A8,
     0x00382488,
     0x003AFCF0,
     0x003AEB50,
     0x0035EBD8,
     0x0021FFB8,
     0x003AFA2C,
     0x003AFA30,
     0x0000002C,
     0x003AEB18,
     0x003A9D30,
     0x003AD980,
     0x002E5838,
     0x003AFC30,
     0x003A9A60,
     0x003AFC38,
     0x003AE4A8,
     0x003AE4D8,
     0x003AE4DC,
     0x003AE4E0,
     0x003AE4F8,
     0x003AE4FC,
     0x003AE500,
     0x003AE48C,
     0x003AE490,
     0x003AE494,
     0x003AE498,
     0x003AE49C,
     0x003AE4A0,
     0x003AE4A4,
     0x003AE484,
     0x003AE488,
     0x003AE4AC,
     0x003AE4B0,
     0x003AE474,
     0x003AE480,
     0x00352DA0,
     0x003AE7F4,
     0x01FC1488,
     0x01FC4040,
     0x003AEA14,
     0x003B0074,
     0x01FC6490,
     0x003B00B0,
     0x003B00B8,
     0x003B00C0,
     0x00366218,
     0x003661A0,
     0x0036FDC0,
     2,
     0x0036d688,
     0x0035eb60,
     0x003afa20,
     0x003537e8,
     0x003aea60},
    {{0x0034DEF0, 0x01FC93C0, 0x003A3FF8, 0x003A4360, 0x003770A8, 0x00376EC8, 0x003771C0,
      0x00377288, 0x003A43E4, 0x003A43E8, 0x003A43EC, 0x003A43F0, 0x003A43F4, 0x00377328,
      0x00376EB0, 0x003A43F8, 0x003A30A0, 0x003A40A4, 0x003A3154, 0x003A3158, 0x01FA9E90,
      0x003A2344, 0x003A2354, 0x003A2358, 0x01FAA0C0, 0x003A235C, 0x003A3144, 0x003A3148,
      0x003A310C, 0x0034B510, 0x0034B618, 0x003A4714, 0x003A4710, 0x003A4868, 0x003A486C,
      0x003A4870, 0x01FE2360, 0x003A4874, 0x003A4878, 0x003A487C, 0x003A4220, 0x0035F610,
      0x00312EC0, 0x002ED600, 0x003A451C, 0x00219828, 0x00219978, 0x002D9E50, 0x002D9ED0},
     {0x003A4604, 0x01FB4858, 0x003A2790, 0x00322F40, 0x00312CC8, 0x00327FB0, 0x002243D8,
      0x00328630, 0x003A2958, 0x003A276C, 0x003A46B0, 0x003A4708, 0x003A46F0, 0x003A46D4,
      0x003A46D0, 0x003A46CC, 0x003A46C4, 0x003A4700, 0x003A2D08, 0x003A46C8, 0x01FBBDA0,
      0x003A2D14, 0x003A4558, 0x003A4530, 0x003A4534, 0x003A4538, 0x003A2444, 0x003A2440,
      0x003A2448, 0x003A244C, 0x003A453C, 0x003A4540, 0x003A22EC, 0x003A22F0, 0x01FA4CF0,
      0x003A450C, 0x003A4510, 0x003A4514, 0x003A22F4, 0x003A22E8, 0x003A4498, 0x003774D8,
      0x00347C78, 0x00347DA8, 0x003A4614, 0x0035E710, 0x0035E720, 0x0035E730, 0x0035E740,
      0x0035E750, 0x003A4238, 0x003A4240, 0x003A489C, 0x003A22A8, 0x003A43B0, 0x003A434C,
      0x00291F20, 0x00291F30, 0x00291F58, 0x00291FA8, 0x0021FC90, 0x00208C60, 0x00242C28},
     {0x003A22C0, 0x003A22E0, 0x003A2260, 0x0031E730, 0x01FAB8C0, 0x003A237C, 0x003485B8,
      0x00348568, 0x00205B88, 0x002052B8, 0x00236E30, 0x003A256C, 0x01FAB920, 0x003A4624,
      0x01FB99D8, 0x01FB9A58, 0x003A2E10, 0x01FBC698, 0x003A4758, 0x003A3000, 0x0034B398,
      0x003A475C, 0x01FBC710, 0x003A4798, 0x003A479C, 0x003A316C, 0x003A3180, 0x003A3184,
      0x01FBEA28, 0x01FBEA68, 0x003A45B4, 0x00321060, 0x00320F10, 0x00320F60, 0x00320FA0,
      0x00320FE0, 0x00321020, 0x003A26F0, 0x003A26F4, 0x002DD550, 0x00389918, 0x003A2520,
      0x003962F0, 0x003A1324, 0x003A2AF8, 0x00201AD0, 0x003A2AA8, 224,        true},
     0x36a540,
     0x3a4378,
     0x3a4380,
     0x2d3688,
     0x2d3858,
     0x311480,
     0x312ca8,
     0x3a2a30,
     0x3a2a34,
     0x3a4058,
     0x2d4128,
     0x2d4028,
     0x323480,
     0x321220,
     0x3a4494,
     0x3a27dc,
     0x3a405c,
     0x3a4374,
     0x3a4830,
     0x3a4838,
     0x3a4840,
     0x003286f8,
     0,
     0,
     0x002e1548,
     0x002e01b8,
     0x01fe1fe0,
     0x0036cc00,
     0x003a4390,
     {{0,          0x00328b00, 0x00341968, 0,          0,          0x003301f8,
       0,          0,          0x0032e598, 0x003348e8, 0x00337fd0, 0x003392e8,
       0x0033a180, 0x0033ad20, 0x00342fb8, 0x0033e228, 0x003472d0, 0x00345990,
       0x003449d0, 0,          0,          0x0033fac0, 0x0033be68, 0,
       0x00332408, 0x0033c298, 0x0032bb68, 0x003373c8, 0x00347340},
      {0,          0,          0x00340c48, 0,          0, 0x0032f1d0, 0,          0,
       0x0032d290, 0x00333a40, 0,          0,          0, 0,          0x00342538, 0,
       0,          0,          0,          0,          0, 0x0033ef90, 0,          0x0032ae68,
       0x00331278, 0,          0,          0x00335f58, 0},
      0x00329070},
     0x00327f50,
     0x00327f80,
     0x003a2768,
     0x00322858,
     0x00328ee0,
     0x01fb54a0,
     0x002319c0,
     0x002000d0,
     0x003a2a28,
     0x00250c20,
     0x003a2d20,
     0x003a294c,
     0x003a2950,
     0x003a2954,
     0x0035f750,
     0,
     0x003a4214,
     0x003a40a8,
     0x002665a0,
     0x00293940,
     0x0034c140,
     0x003a40a4,
     0x003a309c,
     0x003a30c0,
     0x003a0ff4,
     0x0034c180,
     0x003a3090,
     0x003a308c,
     0x003a30a0,
     0x003a30c4,
     0x01fbe530,
     0x003a3100,
     0x0031f8b0,
     0x0030e0d0,
     0x003a2300,
     0,
     0x00202898,
     0x0021d6d8,
     0x0035e078,
     0x003233c0,
     0x003210f8,
     0x002b0ee0,
     0x002e15fc,
     0x01fb40c0,
     0x3a2740,
     0x390928,
     0x390908,
     60,
     0x003A30C8,
     0x003A30A4,
     0x003A404C,
     0x01FABEB0,
     0x003A4574,
     0x003A26D0,
     0x003A26D4,
     0x003A4600,
     0x00328640,
     0,
     0x003A3098,
     0x01FBCE40,
     0x0034DEF0,
     0x00359F20,
     0x003A3154,
     0x003A3158,
     0x003A31B0,
     0x003A31B4,
     0x003A47A0,
     0x00377328,
     0x003A4400,
     0x003A31C8,
     0x00353A08,
     0x0021F218,
     0x003A40F8,
     0x003A40FC,
     0x00000030,
     0x003A3190,
     0x0039E770,
     0x003A20D4,
     0x002E12D8,
     0x003A4338,
     0x0039E480,
     0x003A4340,
     0x003A2510,
     0x003A2540,
     0x003A2544,
     0x003A2548,
     0x003A2560,
     0x003A2564,
     0x003A2568,
     0x003A24F4,
     0x003A24F8,
     0x003A24FC,
     0x003A2500,
     0x003A2504,
     0x003A2508,
     0x003A250C,
     0x003A24EC,
     0x003A24F0,
     0x003A2514,
     0x003A2518,
     0x003A24DC,
     0x003A24E8,
     0x00347B98,
     0x003A2B14,
     0x01FB9B58,
     0x01FBC658,
     0x003A3030,
     0x003A476C,
     0x01FBEAA8,
     0x003A47A8,
     0x003A47B0,
     0x003A47B8,
     0x0035B198,
     0x0035B120,
     0x00364D40,
     4,
     0x00362708,
     0x00353990,
     0x003a40a0,
     0x003485e0,
     0x003a30cc},
    {{0x00359450, 0x01FCD820, 0x003C9BD8, 0x003C9EC0, 0x00382608, 0x00382428, 0x00382720,
      0x003827E8, 0x003C9F3C, 0x003C9F40, 0x003C9F44, 0x003C9F48, 0x003C9F4C, 0x00382888,
      0x00382410, 0x003C9F50, 0x003C8C9C, 0x003C9C8C, 0x003C8D44, 0x003C8D48, 0x01FAE210,
      0x003C8534, 0x003C8544, 0x003C8548, 0x01FAE440, 0x003C854C, 0x003C8D34, 0x003C8D38,
      0x003C8CFC, 0x00356A90, 0x00356B98, 0x003CA224, 0x003CA220, 0x003CA378, 0x003CA37C,
      0x003CA380, 0x01FE6B20, 0x003CA384, 0x003CA388, 0x003CA38C, 0x003C9D6C, 0x0036A920,
      0x0031E500, 0x002F3000, 0x003CA020, 0x0021A330, 0x0021A480, 0x002DDD10, 0x002DDD90},
     {0x003CA104, 0x01FB8BD8, 0x003C8818, 0x0032E548, 0x0031E308, 0x00333558, 0x00225198,
      0x00333BD8, 0x003C8998, 0x003C87EC, 0x003CA1C0, 0x003CA218, 0x003CA200, 0x003CA1E4,
      0x003CA1E0, 0x003CA1DC, 0x003CA1D4, 0x003CA210, 0x003C8B00, 0x003CA1D8, 0x01FC0190,
      0x003C8B20, 0x003CA060, 0x003CA038, 0x003CA03C, 0x003CA040, 0x003C862C, 0x003C8628,
      0x003C8630, 0x003C8634, 0x003CA044, 0x003CA048, 0x003C84CC, 0x003C84D0, 0x01FA9070,
      0x003CA00C, 0x003CA010, 0x003CA014, 0x003C84D4, 0x003C84C8, 0x003C9FF8, 0x00382A38,
      0x00353218, 0x00353348, 0x003CA120, 0x00369A20, 0x00369A30, 0x00369A40, 0x00369A50,
      0x00369A60, 0x003C9D84, 0x003C9D8C, 0x003CA3AC, 0x003C6710, 0x003C9F08, 0x003C9EAC,
      0x002953C0, 0x002953D0, 0x002953F8, 0x00295448, 0x00220A20, 0x00208EB8, 0x00245090},
     {0x003C84A0, 0x003C84C0, 0x003C66CC, 0x00329D70, 0x01FAFC40, 0x003C856C, 0x00353B58,
      0x00353B08, 0x00205DE8, 0x00205518, 0x002387D0, 0x003C8754, 0x01FAFCA0, 0x003CA134,
      0x01FBDD88, 0x01FBDE08, 0x003C8BB8, 0x01FC0B00, 0x003CA268, 0x003C8C4C, 0x00356920,
      0x003CA26C, 0x01FC0B78, 0x003CA2A8, 0x003CA2AC, 0x003C8D5C, 0x003C8D70, 0x003C8D74,
      0x01FC2E90, 0x01FC2ED0, 0x003CA0B4, 0x0032C690, 0x0032C540, 0x0032C590, 0x0032C5D0,
      0x0032C610, 0x0032C650, 0x003C87A8, 0x003C87AC, 0x002E1DC0, 0x003B2BE8, 0x003C8708,
      0x003BB280, 0x003C5730, 0x003C8A40, 0x00201A60, 0x003C8A18, 256,        false},
     0x375980,
     0x3c9ed8,
     0x3c9ee0,
     0x2d7548,
     0x2d7718,
     0x31cac0,
     0x31e2e8,
     0x3c89b0,
     0x3c89b4,
     0x3c9c38,
     0x2d7fe8,
     0x2d7ee8,
     0x32ea28,
     0x32c828,
     0x3c9ff4,
     0x3c8820,
     0x3c9c3c,
     0x3c9ed4,
     0x3ca340,
     0x3ca348,
     0x3ca350,
     0x00333ca0,
     0x002f2f98,
     0x003c66c4,
     0x002e5e28,
     0x002e4a60,
     0x01fe6440,
     0x00378080,
     0x003c9ef0,
     {{0,          0x003340a8, 0x0034cef0, 0,          0,          0x0033b780,
       0,          0,          0x00339b20, 0x0033fe70, 0x00343558, 0x00344870,
       0x00345708, 0x003462a8, 0x0034e540, 0x003497b0, 0x00352858, 0x00350f18,
       0x0034ff58, 0,          0,          0x0034b048, 0x003473f0, 0,
       0x0033d990, 0x00347820, 0x003370f0, 0x00342950, 0x003528c8},
      {0,          0,          0x0034c1d0, 0,          0, 0x0033a758, 0,          0,
       0x00338818, 0x0033efc8, 0,          0,          0, 0,          0x0034dac0, 0,
       0,          0,          0,          0,          0, 0x0034a518, 0,          0x003363f0,
       0x0033c800, 0,          0,          0x003414e0, 0},
      0x003345f8},
     0x003334f8,
     0x00333528,
     0x003c87e8,
     0x0032de60,
     0x00334478,
     0x01fb96e0,
     0x00233068,
     0x002000c0,
     0x003c89a8,
     0x00253a40,
     0x003c8b28,
     0x003c898c,
     0x003c8990,
     0x003c8994,
     0x0036aa60,
     0x00376020,
     0x003c9d64,
     0x003c9c90,
     0x00269670,
     0x00296e28,
     0x003576c0,
     0x003c9c8c,
     0x003c8c98,
     0x003c8cbc,
     0x003c53fc,
     0x00357700,
     0x003c8c8c,
     0x003c8c88,
     0x003c8c9c,
     0x003c8cc0,
     0x01fc2998,
     0x003c8cf0,
     0x0032aee0,
     0x00319c28,
     0x003c84e0,
     0x00319ca0,
     0x00202a88,
     0x0021e310,
     0x00369488,
     0x0032e9c8,
     0x0032c700,
     0x002b4bd0,
     0x002e5edc,
     0x01fb8440,
     0x3c87b8,
     0x3b9270,
     0x0,
     50,
     0x003C8CC4,
     0x003C8CA0,
     0x003C9C2C,
     0x01FB0230,
     0x003CA07C,
     0x003C8788,
     0x003C878C,
     0x003CA100,
     0x00333BE8,
     UINT32_MAX,
     0x003C8C94,
     0x01FC12A8,
     0x00359450,
     0x00365470,
     0x003C8D44,
     0x003C8D48,
     0x003C8DA0,
     0x003C8DA4,
     0x003CA2B0,
     0x00382888,
     0x003C9F58,
     0x003C8DB8,
     0x0035EF68,
     0x0021FFA8,
     0x003C9C94,
     0x003C9C98,
     0x0000002C,
     0x003C8D80,
     0x003C2880,
     0x003C6538,
     0x002E5BB8,
     0x003C9E98,
     0x003C25B0,
     0x003C9EA0,
     0x003C86F8,
     0x003C8728,
     0x003C872C,
     0x003C8730,
     0x003C8748,
     0x003C874C,
     0x003C8750,
     0x003C86DC,
     0x003C86E0,
     0x003C86E4,
     0x003C86E8,
     0x003C86EC,
     0x003C86F0,
     0x003C86F4,
     0x003C86D4,
     0x003C86D8,
     0x003C86FC,
     0x003C8700,
     0x003C86C4,
     0x003C86D0,
     0x00353138,
     0x003C8A5C,
     0x01FBDF08,
     0x01FC0AC0,
     0x003C8C7C,
     0x003CA27C,
     0x01FC2F10,
     0x003CA2B8,
     0x003CA2C0,
     0x003CA2C8,
     0x003665A8,
     0x00366530,
     0x00370180,
     2,
     0x0036da18,
     0x0035eef0,
     0x003c9c88,
     0x00353b80,
     0x003c8cc8},
};
constexpr bool kVersionsInOrder =
    versions[0] == "us-2.0" && versions[1] == "us-1.1" && versions[2] == "eu";
static_assert(std::size(globals) == std::size(versions) && kVersionsInOrder);

/** Runs one native method as a guest function and returns to the caller of the guest. */
template <void (Call::*method)()>
void invoke(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime) {
    Call call{ram, ctx, runtime, globals[active]};
    (call.*method)();
    ctx->pc = getRegU32(ctx, kReturnAddressRegister);
}

/** Tells whether every promoted symbol maps to a valid slot and none replaces another handler.
 * With promotion off a host service may lie outside the table, as in a program of made up
 * functions. */
bool promotions_fit(const std::vector<game_native_fn> &table, bool enabled) {
    for (const auto &entry : symbols) {
        if (!entry.handler) {
            continue;
        }
        uint32_t slot = 0;
        const bool mapped = promote_slot(entry.address[active], slot);
        if (enabled && !mapped) {
            return false;
        }
        const bool held = mapped && slot < table.size() && table[slot];
        if (held && table[slot] != entry.handler) {
            return false;
        }
    }
    return true;
}

/** Installs every promoted handler into the table, or clears its slot when promotion is off. A
 * host service stays either way, since its guest code cannot run on an installed edition. */
void apply_promotions(std::vector<game_native_fn> &table, bool enabled) {
    for (const auto &entry : symbols) {
        if (!entry.handler) {
            continue;
        }
        uint32_t slot = 0;
        if (!promote_slot(entry.address[active], slot)) {
            continue;
        }
        if (enabled || entry.host) {
            table[slot] = entry.handler;
        } else if (slot < table.size()) {
            table[slot] = nullptr;
        }
    }
}
} // namespace

uint32_t game_symbol_address(std::string_view name) {
    for (const auto &entry : symbols) {
        if (entry.name == name && active < handlers.size()) {
            return entry.address[active];
        }
    }
    return 0;
}

GamePose game_pose(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime) {
    return [=](uint32_t object, float frames, const std::function<void()> &read) {
        Call call{ram, ctx, runtime, globals[active]};
        return call.poseWhole(object, frames, read);
    };
}

/** Names the active game version, or unknown when none is selected. */
const char *game_version() {
    return active < handlers.size() ? versions[active].data() : "unknown";
}

/** Widens the view of the current player after a guest matrix multiply writes its result. */
void game_view_after_multiply(uint8_t *ram, uint32_t destination) {
    if (active >= std::size(globals)) {
        return;
    }
    Call call{ram, nullptr, nullptr, globals[active]};
    call.viewWiden(destination);
}

GameRoomTable game_room_table() {
    if (active >= std::size(globals)) {
        return {};
    }
    return {globals[active].levelrooms, globals[active].bgNumRooms};
}

GameCorpseTable game_corpse_table() {
    if (active >= std::size(globals)) {
        return {};
    }
    // The first US release marks no override with 0, the later editions with -1.
    const uint32_t unfaded = globals[active].system.earlyUS ? 0 : UINT32_MAX;
    return {globals[active].spawngroups, globals[active].corpseDataUsed, unfaded};
}

/** Returns the guest address of the current player pointer of the active version. */
uint32_t game_view_player_pointer() {
    return active < std::size(globals) ? globals[active].currentplayer : 0;
}

/** Selects the active version by name and tells whether the name is known. */
bool game_promote_select(const char *version) {
    active = version_index(version);
    return active < handlers.size();
}

/** Installs the native handlers of one version into the function table when it fits. */
bool game_register_native_promotions(const char *version) {
    if (!game_promote_select(version)) {
        return false;
    }
    auto &table = handlers[active];
    const bool enabled = dfs::sys::diagnostics().native_promote;
    if (!promotions_fit(table, enabled)) {
        return false;
    }
    const uint32_t slot_count = promote_slot_count();
    if (table.size() < slot_count) {
        table.resize(slot_count, nullptr);
    }
    apply_promotions(table, enabled);
    return true;
}

/** Promotes one guest address to a native handler unless the slot is invalid or taken. */
bool game_promote_address(uint32_t address, game_native_fn handler) {
    uint32_t slot = 0;
    if (!handler || active >= handlers.size() || !promote_slot(address, slot)) {
        return false;
    }
    auto &table = handlers[active];
    const uint32_t slot_count = promote_slot_count();
    if (table.size() < slot_count) {
        table.resize(slot_count, nullptr);
    }
    if (table[slot]) {
        return false;
    }
    table[slot] = handler;
    return true;
}

bool game_promote_wrap(uint32_t address, game_native_fn wrapper, game_native_fn *previous) {
    uint32_t slot = 0;
    if (!wrapper || active >= handlers.size() || !promote_slot(address, slot)) {
        return false;
    }
    auto &table = handlers[active];
    const uint32_t slot_count = promote_slot_count();
    if (table.size() < slot_count) {
        table.resize(slot_count, nullptr);
    }
    *previous = table[slot];
    table[slot] = wrapper;
    return true;
}

/** Promotes a named guest symbol of the active version to a native handler. */
bool game_promote_symbol(const char *symbol, game_native_fn handler) {
    if (!symbol || active >= handlers.size()) {
        return false;
    }
    for (const auto &entry : symbols) {
        if (entry.name == symbol) {
            return game_promote_address(entry.address[active], handler);
        }
    }
    return false;
}

/** Returns the native handler promoted at a guest address, or null when there is none. */
game_native_fn game_promote_lookup(uint32_t address) {
    if (active >= handlers.size()) {
        return nullptr;
    }
    const auto &table = handlers[active];
    uint32_t slot = 0;
    if (table.empty() || !promote_slot(address, slot) || slot >= table.size()) {
        return nullptr;
    }
    return table[slot];
}

/** Returns the handler table of the active version and writes its slot count. */
const game_native_fn *game_promote_table(uint32_t *slot_count) {
    if (active >= handlers.size()) {
        if (slot_count) {
            *slot_count = 0;
        }
        return nullptr;
    }
    const auto &table = handlers[active];
    if (slot_count) {
        *slot_count = static_cast<uint32_t>(table.size());
    }
    return table.empty() ? nullptr : table.data();
}

/** Drops every promoted handler and resets the active version to the build default. */
void game_promote_clear() {
    for (auto &table : handlers) {
        table.clear();
    }
    active = version_index(TS_VERSION);
}
