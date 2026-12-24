// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_elf.h"
#include "df_recomp.h"
#include "ui/options_store.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <utility>
#include <vector>
#include <zlib.h>

namespace fs = std::filesystem;

/** The bytes of the last PNG file a run saved. */
static std::vector<uint8_t> last_file(const fs::path &folder) {
    std::vector<fs::path> files;
    for (const auto &entry : fs::directory_iterator(folder))
        files.push_back(entry.path());
    assert(!files.empty());
    std::ifstream in(*std::max_element(files.begin(), files.end()), std::ios::binary);
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
    assert(data.size() > 24);
    return data;
}

/** The rows of the last PNG file a run saved: a filter byte and the RGB bytes of each pixel. */
static std::vector<uint8_t> picture(const fs::path &folder, size_t width = 640,
                                    size_t height = 448) {
    const std::vector<uint8_t> data = last_file(folder);
    std::vector<uint8_t> packed;
    for (size_t at = 8; at + 12 <= data.size();) {
        const size_t size = df::read_u32_be(&data[at]);
        if (std::memcmp(&data[at + 4], "IDAT", 4) == 0)
            packed.insert(packed.end(), &data[at + 8], &data[at + 8] + size);
        at += size + 12;
    }
    std::vector<uint8_t> rows(height * (1 + width * 3));
    uLongf size = rows.size();
    assert(uncompress(rows.data(), &size, packed.data(), packed.size()) == Z_OK);
    assert(size == rows.size());
    return rows;
}

/** Whether the pixel of a picture has these colors, give or take a little rounding. */
static bool shows(const std::vector<uint8_t> &rows, size_t x, size_t y, const int (&rgb)[3],
                  size_t width = 640) {
    for (size_t i = 0; i < 3; ++i)
        if (std::abs(rows[y * (1 + width * 3) + 1 + x * 3 + i] - rgb[i]) > 3)
            return false;
    return true;
}

static void put16(std::vector<uint8_t> &b, size_t off, uint16_t v) {
    b[off] = static_cast<uint8_t>(v & 0xFFu);
    b[off + 1] = static_cast<uint8_t>(v >> 8);
}

static void put32(std::vector<uint8_t> &b, size_t off, uint32_t v) {
    for (int i = 0; i < 4; ++i)
        b[off + i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
}

int main(int argc, char **argv) {
    assert(argc >= 2);
    std::string exe = argv[1];

    std::vector<uint8_t> header(52, 0);
    const uint8_t ident[7] = {0x7f, 'E', 'L', 'F', 1, 1, 1};
    std::memcpy(header.data(), ident, sizeof ident);
    put16(header, 16, 2);
    put16(header, 18, 8);
    put32(header, 20, 1);
    put32(header, 24, 4);
    put32(header, 28, 52);
    put16(header, 40, 52);
    put16(header, 42, 32);
    put16(header, 44, 1);

    std::vector<uint8_t> segment(32, 0);
    put32(segment, 0, 1);
    put32(segment, 4, 84);
    put32(segment, 8, 4);
    put32(segment, 12, 4);
    put32(segment, 16, 1);
    put32(segment, 20, 1);
    put32(segment, 24, 5);
    put32(segment, 28, 4);

    auto concat = [](const std::vector<uint8_t> &a, const std::vector<uint8_t> &b,
                     const std::string &tail) {
        std::vector<uint8_t> out = a;
        out.insert(out.end(), b.begin(), b.end());
        out.insert(out.end(), tail.begin(), tail.end());
        return out;
    };

    fs::path work = fs::temp_directory_path() / "df-boot-runner-test";
    fs::remove_all(work);
    fs::create_directories(work);
    fs::path prog = work / "program.elf";

    // The boot reads its diagnostics from the config.cfg of its scratch preferences. The
    // fixtures run headless and keep the small synthetic tables, so promotion is off.
    TsOptions options;
    options.diag_headless = 1;
    options.diag_native_promote = 0;
    options.rng_seed = "7";
    const fs::path user = work / "xdg" / "TimeSplitters" / "Recomp" / "user";
    {
        OptionsStore store(std::make_shared<dfs::Engine>(user));
        assert(store.request(options).empty());
    }
    const std::string data_home = "XDG_DATA_HOME=" + (work / "xdg").string();
    const std::string home = "HOME=" + (work / "home").string();

    std::vector<std::pair<std::vector<uint8_t>, int>> cases = {
        {concat(header, segment, "*"), 0},
        {concat(header, segment, "?"), 3},
        {concat(header, segment, ""), 1},
        {header, 1},
        {{}, 1},
    };
    for (const auto &[data, expected_code] : cases) {
        std::ofstream out(prog, std::ios::binary);
        out.write(reinterpret_cast<const char *>(data.data()),
                  static_cast<std::streamsize>(data.size()));
        out.close();
        auto r = df::run_process({"env", data_home, home, exe, prog.filename().string()}, work);
        assert(r.exit_code == expected_code);
        // The engine boots first, and its seed cvar reaches the generator of the guest.
        assert(r.stderr_data.find("rng seed 7\n") != std::string::npos);
        assert(r.stderr_data.find("guest rng pinned to ") != std::string::npos);
    }
    // A program that plays a sound hears it through the MoTech mixer at the volume of the file.
    options.master = 50;
    options.diag_audio_stats = 1;
    {
        OptionsStore store(std::make_shared<dfs::Engine>(user));
        assert(store.request(options).empty());
    }
    const auto tone = concat(header, segment, "+");
    std::ofstream(prog, std::ios::binary)
        .write(reinterpret_cast<const char *>(tone.data()),
               static_cast<std::streamsize>(tone.size()));
    const auto played =
        df::run_process({"env", data_home, home, exe, prog.filename().string()}, work);
    assert(played.exit_code == 0);
    assert(played.stderr_data.find("audio: tag=shutdown") != std::string::npos);
    assert(played.stderr_data.find(" spu2_peak=512 ") != std::string::npos);
    assert(played.stderr_data.find(" mixed_peak=256 ") != std::string::npos);
    // A program that draws saves the same picture from a run without a window, on the software
    // device, and from a run in a window, on the GL device of this machine.
    std::ofstream(prog, std::ios::binary)
        .write(reinterpret_cast<const char *>(concat(header, segment, "#").data()), 85);
    options.diag_audio_stats = 0;
    options.diag_capture_every = 15;
    options.diag_capture_max = 10;
    // A third run leaves the Render Scale to the window, which opens at twice the size of the
    // frame.
    std::vector<uint8_t> pictures[2];
    struct Drawing {
        const char *folder;
        int headless, render_scale;
    };
    for (const Drawing &one : {Drawing{"soft", 1, 100}, {"gl", 0, 100}, {"window", 0, 0}}) {
        const int headless = one.headless;
        const fs::path frames = work / one.folder;
        fs::create_directories(frames);
        options.diag_headless = headless;
        options.render_scale = one.render_scale;
        options.diag_capture_dir = frames.string();
        {
            OptionsStore store(std::make_shared<dfs::Engine>(user));
            assert(store.request(options).empty());
        }
        // The driver behind the window keeps memory at exit, which no code of ours owns.
        const auto drew = df::run_process({"env", data_home, home, "SDL_VIDEO_DRIVER=offscreen",
                                           "SDL_AUDIO_DRIVER=dummy", "LSAN_OPTIONS=detect_leaks=0",
                                           exe, prog.filename().string()},
                                          work);
        if (drew.exit_code != 0)
            std::fprintf(stderr, "%s\n", drew.stderr_data.c_str());
        assert(drew.exit_code == 0);
        assert(headless ||
               drew.stderr_data.find("guest: the pad heard the key\n") != std::string::npos);
        if (one.render_scale == 0) {
            const std::vector<uint8_t> file = last_file(frames);
            assert(df::read_u32_be(&file[16]) == 1280 && df::read_u32_be(&file[20]) == 896);
            // The program drew before the window opened, so its picture was stretched to the size.
            const auto large = picture(frames, 1280, 896);
            assert(shows(large, 10, 10, {0x20, 0x40, 0x60}, 1280));
            assert(shows(large, 300, 240, {0x8F, 0x9F, 0xAF}, 1280));
            assert(shows(large, 900, 220, {0x8F, 0xDF, 0x9F}, 1280));
            continue;
        }
        pictures[headless] = picture(frames);
        assert(shows(pictures[headless], 5, 5, {0x20, 0x40, 0x60}));
        assert(shows(pictures[headless], 150, 120, {0x8F, 0x9F, 0xAF}));
        assert(shows(pictures[headless], 450, 110, {0x8F, 0xDF, 0x9F}));
    }
    size_t apart = 0;
    for (size_t i = 0; i < pictures[0].size(); ++i)
        apart += std::abs(pictures[0][i] - pictures[1][i]) > 8 ? 1 : 0;
    assert(apart <= pictures[0].size() / 200);
    options.diag_headless = 1;
    options.diag_capture_dir.clear();
    options.diag_capture_every = options.diag_capture_max = 0;
    assert(df::run_process({"env", data_home, home, exe}, work).exit_code == 2);
    // A settings file with a bad value, or one that is no console script, stops the boot.
    for (const char *bad : {"seta diag_headless 2\n", "{\"diag_headless\": 1}\n"}) {
        std::ofstream(user / "config.cfg", std::ios::trunc) << bad;
        auto r = df::run_process({"env", data_home, home, exe, prog.filename().string()}, work);
        assert(r.exit_code == 1);
        assert(r.stderr_data.find("Invalid config.cfg") != std::string::npos);
    }
    fs::remove_all(work);
    return 0;
}
