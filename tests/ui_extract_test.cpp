// SPDX-License-Identifier: GPL-3.0-or-later
#include "chd_fixture.h"
#include "df_elf.h"
#include "df_ui_extract.h"
#include "df_versions.h"
#include "dfs_check.h"
#include "fakes/fake_host.h"
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <zlib.h>

namespace fs = std::filesystem;

namespace {

void write_file(const fs::path &path, std::string_view bytes) {
    df::host::fake_disk().put(path, std::string(bytes));
}

void write_file(const fs::path &path, const std::vector<uint8_t> &bytes) {
    write_file(path, {reinterpret_cast<const char *>(bytes.data()), bytes.size()});
}

void push_u32(std::vector<uint8_t> &out, uint32_t v) {
    for (int i = 0; i < 4; ++i)
        out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
}

std::vector<uint8_t> to_bytes(const std::string &s) {
    return std::vector<uint8_t>(s.begin(), s.end());
}

std::vector<uint8_t> gzip_compress(const std::vector<uint8_t> &src) {
    z_stream zs{};
    assert(deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 16 + MAX_WBITS, 8,
                        Z_DEFAULT_STRATEGY) == Z_OK);
    std::vector<uint8_t> out(src.size() + 64);
    zs.next_in = const_cast<Bytef *>(src.data());
    zs.avail_in = static_cast<uInt>(src.size());
    zs.next_out = out.data();
    zs.avail_out = static_cast<uInt>(out.size());
    int ret = deflate(&zs, Z_FINISH);
    assert(ret == Z_STREAM_END);
    out.resize(zs.total_out);
    deflateEnd(&zs);
    return out;
}

std::vector<uint8_t> make_pak(const std::vector<uint8_t> &data, int unpacked_override = -1,
                              uint32_t offset = 12, const std::string &name = "texture.qpm") {
    uint32_t len = static_cast<uint32_t>(data.size());
    uint32_t count = (unpacked_override < 0) ? len : static_cast<uint32_t>(unpacked_override);
    uint32_t comp = (unpacked_override < 0) ? 0u : len;
    std::vector<uint8_t> out = {'P', '4', 'C', 'K'};
    push_u32(out, 12u + len);
    push_u32(out, 60u);
    out.insert(out.end(), data.begin(), data.end());
    size_t rec = out.size();
    out.resize(rec + 48, 0);
    std::memcpy(&out[rec], name.data(), std::min<size_t>(name.size(), 48));
    push_u32(out, offset);
    push_u32(out, count);
    push_u32(out, comp);
    return out;
}

std::vector<std::pair<std::string, std::vector<uint8_t>>>
unpack_pak(const std::vector<uint8_t> &data) {
    return df::extract_pack_textures(
        [&](size_t off, size_t sz) {
            if (off + sz > data.size())
                throw std::runtime_error("out of bounds");
            return std::vector<uint8_t>(data.begin() + static_cast<std::ptrdiff_t>(off),
                                        data.begin() + static_cast<std::ptrdiff_t>(off + sz));
        },
        data.size());
}

void put_u32(std::vector<uint8_t> &b, size_t off, uint32_t v) {
    for (int i = 0; i < 4; ++i)
        b[off + i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
}

std::vector<uint8_t> iso_dirrec(uint32_t lba, uint32_t size, uint8_t flags,
                                const std::string &rname) {
    size_t pad = (rname.size() & 1u) ? 0u : 1u;
    size_t ln = 33 + rname.size() + pad;
    std::vector<uint8_t> rec(ln, 0);
    rec[0] = static_cast<uint8_t>(ln);
    put_u32(rec, 2, lba);
    put_u32(rec, 10, size);
    rec[25] = flags;
    rec[32] = static_cast<uint8_t>(rname.size());
    std::memcpy(&rec[33], rname.data(), rname.size());
    return rec;
}

std::vector<uint8_t>
make_multi_pak(const std::vector<std::pair<std::string, std::vector<uint8_t>>> &files) {
    std::vector<uint8_t> out = {'P', '4', 'C', 'K', 0, 0, 0, 0, 0, 0, 0, 0};
    struct Entry {
        std::string name;
        uint32_t off, unpacked, comp;
    };
    std::vector<Entry> entries;
    for (const auto &[name, raw] : files) {
        auto gz = gzip_compress(raw);
        uint32_t off = static_cast<uint32_t>(out.size());
        out.insert(out.end(), gz.begin(), gz.end());
        entries.push_back(
            {name, off, static_cast<uint32_t>(raw.size()), static_cast<uint32_t>(gz.size())});
    }
    uint32_t dir_start = static_cast<uint32_t>(out.size());
    uint32_t dir_len = static_cast<uint32_t>(entries.size() * 60u);
    put_u32(out, 4, dir_start);
    put_u32(out, 8, dir_len);
    for (const auto &e : entries) {
        size_t rec = out.size();
        out.resize(rec + 48, 0);
        std::memcpy(&out[rec], e.name.data(), std::min<size_t>(e.name.size(), 48));
        push_u32(out, e.off);
        push_u32(out, e.unpacked);
        push_u32(out, e.comp);
    }
    return out;
}

std::vector<uint8_t> make_ui_elf(uint32_t base_addr) {
    // .rodata layout: [0x000..0x078) 5 font structs (24B each), [0x080..0x0B2) 5 glyph tables (10B
    // each), [0x0C0..0x540) shared extra/grid buffer (0x480B), [0x540..0x546) "Hello\0".
    std::vector<uint8_t> rodata(0x550, 0);
    for (uint32_t i = 0; i < 5; ++i) {
        size_t off = i * 24u;
        put_u32(rodata, off + 0, base_addr + 0x080u + i * 10u);
        put_u32(rodata, off + 4, base_addr + 0x0C0u);
        put_u32(rodata, off + 8, base_addr + 0x0C0u);
        put_u32(rodata, off + 12, 12);
        put_u32(rodata, off + 20, 14);
    }
    std::memcpy(&rodata[0x540], "Hello", 6);

    std::string shstr("\0.rodata\0.shstrtab\0", 19);
    uint32_t ro_off = 52 + 32;
    uint32_t shstr_off = ro_off + static_cast<uint32_t>(rodata.size());
    uint32_t shoff = shstr_off + static_cast<uint32_t>(shstr.size());

    std::vector<uint8_t> elf(52, 0);
    const uint8_t ident[7] = {0x7f, 'E', 'L', 'F', 1, 1, 1};
    std::memcpy(elf.data(), ident, sizeof ident);
    elf[16] = 2;
    elf[18] = 8;
    elf[20] = 1;
    put_u32(elf, 24, base_addr);
    put_u32(elf, 28, 52);
    put_u32(elf, 32, shoff);
    elf[40] = 52;
    elf[42] = 32;
    elf[44] = 1;
    elf[46] = 40;
    elf[48] = 3;
    elf[50] = 2;

    // 1 program header covering .rodata
    push_u32(elf, 1);
    push_u32(elf, ro_off);
    push_u32(elf, base_addr);
    push_u32(elf, base_addr);
    push_u32(elf, static_cast<uint32_t>(rodata.size()));
    push_u32(elf, static_cast<uint32_t>(rodata.size()));
    push_u32(elf, 4);
    push_u32(elf, 16);

    elf.insert(elf.end(), rodata.begin(), rodata.end());
    elf.insert(elf.end(), shstr.begin(), shstr.end());

    auto add_sh = [&](uint32_t ni, uint32_t st, uint32_t fl, uint32_t ad, uint32_t so,
                      uint32_t sz) {
        push_u32(elf, ni);
        push_u32(elf, st);
        push_u32(elf, fl);
        push_u32(elf, ad);
        push_u32(elf, so);
        push_u32(elf, sz);
        push_u32(elf, 0);
        push_u32(elf, 0);
        push_u32(elf, 4);
        push_u32(elf, 0);
    };
    add_sh(0, 0, 0, 0, 0, 0);
    add_sh(1, 1, 2, base_addr, ro_off, static_cast<uint32_t>(rodata.size()));
    add_sh(9, 3, 0, 0, shstr_off, static_cast<uint32_t>(shstr.size()));
    return elf;
}

std::vector<uint8_t> make_ui_raw_disc(const std::vector<uint8_t> &elf,
                                      const std::vector<uint8_t> &pak) {
    assert(elf.size() <= 2048 && pak.size() <= 2048);
    std::vector<std::vector<uint8_t>> blocks(22, std::vector<uint8_t>(2048, 0));
    blocks[16][0] = 1;
    std::memcpy(&blocks[16][1], "CD001", 5);
    blocks[16][6] = 1;
    auto rr = iso_dirrec(17, 2048, 2, std::string(1, '\0'));
    std::memcpy(&blocks[16][156], rr.data(), 34);
    put_u32(blocks[16], 158, 17);
    put_u32(blocks[16], 166, 2048);

    std::vector<uint8_t> root;
    auto add_r = [&](const std::vector<uint8_t> &r) {
        root.insert(root.end(), r.begin(), r.end());
    };
    add_r(iso_dirrec(17, 2048, 2, std::string(1, '\0')));
    add_r(iso_dirrec(17, 2048, 2, std::string(1, '\1')));
    add_r(iso_dirrec(19, static_cast<uint32_t>(elf.size()), 0, "SLUS_200.90;1"));
    add_r(iso_dirrec(18, 2048, 2, "PAK"));
    std::memcpy(blocks[17].data(), root.data(), root.size());

    std::vector<uint8_t> pakdir;
    auto add_p = [&](const std::vector<uint8_t> &r) {
        pakdir.insert(pakdir.end(), r.begin(), r.end());
    };
    add_p(iso_dirrec(18, 2048, 2, std::string(1, '\0')));
    add_p(iso_dirrec(17, 2048, 2, std::string(1, '\1')));
    add_p(iso_dirrec(20, static_cast<uint32_t>(pak.size()), 0, "MISC.PAK;1"));
    std::memcpy(blocks[18].data(), pakdir.data(), pakdir.size());

    std::memcpy(blocks[19].data(), elf.data(), elf.size());
    std::memcpy(blocks[20].data(), pak.data(), pak.size());

    std::vector<uint8_t> raw;
    raw.reserve(blocks.size() * 2352);
    for (const auto &b : blocks) {
        std::vector<uint8_t> sec(2352, 0);
        std::memset(&sec[1], 0xff, 10);
        sec[15] = 1;
        std::memcpy(&sec[16], b.data(), 2048);
        raw.insert(raw.end(), sec.begin(), sec.end());
    }
    return raw;
}

} // namespace

int main() {
    test_begin();
    std::vector<uint8_t> indexed = to_bytes("Q8\n2 2\n255 v 256\n");
    indexed.resize(indexed.size() + 1024, 0);
    indexed.insert(indexed.end(), {0, 1, 2, 3});

    auto dec_idx = df::decode_qpm_texture(indexed);
    assert(df::read_u32_le(&dec_idx[0]) == 2 && df::read_u32_le(&dec_idx[4]) == 2 &&
           df::read_u32_le(&dec_idx[8]) == 1 && df::read_u32_le(&dec_idx[12]) == 256);

    std::vector<uint8_t> direct = to_bytes("Q6\n2 2\n255\n");
    direct.resize(direct.size() + 16, 0);
    auto dec_dir = df::decode_qpm_texture(direct);
    assert(df::read_u32_le(&dec_dir[0]) == 2 && df::read_u32_le(&dec_dir[4]) == 2 &&
           df::read_u32_le(&dec_dir[8]) == 1 && df::read_u32_le(&dec_dir[12]) == 0);

    std::vector<uint8_t> mips = to_bytes("M8\n2 2\n255 v 256 2\n");
    mips.resize(mips.size() + 1029, 0);
    auto dec_mip = df::decode_qpm_texture(mips);
    assert(df::read_u32_le(&dec_mip[0]) == 2 && df::read_u32_le(&dec_mip[4]) == 2 &&
           df::read_u32_le(&dec_mip[8]) == 2 && df::read_u32_le(&dec_mip[12]) == 256);

    auto expect_bad_tex = [](const std::vector<uint8_t> &bad) {
        bool threw = false;
        try {
            (void)df::decode_qpm_texture(bad);
        } catch (const std::exception &) {
            threw = true;
        }
        assert(threw);
    };
    {
        auto v = indexed;
        v.pop_back();
        expect_bad_tex(v);
    }
    {
        auto v = indexed;
        v.push_back(0);
        expect_bad_tex(v);
    }
    {
        auto v = to_bytes("Q8\n0 2\n255 v 256\n");
        v.resize(v.size() + 1028, 0);
        expect_bad_tex(v);
    }
    {
        auto v = to_bytes("M8\n2 2\n255 v 256 9\n");
        v.resize(v.size() + 1029, 0);
        expect_bad_tex(v);
    }
    {
        auto v = to_bytes("M8\n2 2\n256 v 256 2\n");
        v.resize(v.size() + 1029, 0);
        expect_bad_tex(v);
    }

    auto packed = make_pak(indexed);
    auto got = unpack_pak(packed);
    assert(got.size() == 1 && got[0].first == "texture.qpm" && got[0].second == dec_idx);

    auto compressed = gzip_compress(indexed);
    auto got_gz = unpack_pak(make_pak(compressed, static_cast<int>(indexed.size())));
    assert(got_gz.size() == 1 && got_gz[0].first == "texture.qpm" && got_gz[0].second == dec_idx);

    auto expect_bad_pak = [](const std::vector<uint8_t> &bad) {
        bool threw = false;
        try {
            (void)unpack_pak(bad);
        } catch (const std::exception &) {
            threw = true;
        }
        assert(threw);
    };
    {
        auto v = packed;
        v.pop_back();
        expect_bad_pak(v);
    }
    expect_bad_pak(make_pak(indexed, -1, 10));
    expect_bad_pak(make_pak(indexed, -1, 13));
    expect_bad_pak(make_pak(indexed, -1, 12, std::string(48, 'x')));
    expect_bad_pak(make_pak(compressed, 2));
    {
        auto c = compressed;
        c.pop_back();
        expect_bad_pak(make_pak(c, static_cast<int>(indexed.size())));
    }

    // End-to-end write_ui_archive from native CHD without external chdman.
    {
        const fs::path tmp = "/w";

        const uint32_t base_addr = 0x00100000u;
        auto elf = make_ui_elf(base_addr);
        std::string elf_sha = df::sha256_hex(elf.data(), elf.size());

        {
            std::ostringstream vf;
            vf << "{\"versions\":{\"us-1.1\":{\"name\":\"Test\",\"disc_id\":\"SLUS_200.90\","
               << "\"elf_size\":" << elf.size() << ",\"sha256\":\"" << elf_sha << "\"}}}\n";
            write_file(tmp / "data/versions.json", vf.str());
        }
        {
            std::ostringstream sf;
            sf << "us-1.1\tdata\tfonts\t0x100000\t0x78\n";
            const std::array<const char *, 5> syms = {"h09font", "h07font", "newsfont",
                                                      "squarefont", "itckabelfont"};
            for (size_t i = 0; i < syms.size(); ++i) {
                sf << "us-1.1\tdata\t" << syms[i] << "\t0x" << std::hex
                   << (base_addr + 0x80u + i * 10u) << "\t0xa" << std::dec << "\n";
            }
            write_file(tmp / "data/ui_symbols.tsv", sf.str());
        }

        const std::array<const char *, 5> ftex = {"font09", "font07", "newsfont", "squarefont",
                                                  "itckabelfont"};
        std::vector<std::pair<std::string, std::vector<uint8_t>>> pak_files;
        for (const char *ft : ftex) {
            pak_files.emplace_back(std::string("textures/misc/") + ft + ".qpm", indexed);
        }
        auto pak = make_multi_pak(pak_files);
        auto raw_disc = make_ui_raw_disc(elf, pak);
        auto chd_bytes = fixture::image(raw_disc, fixture::Format::Cdzl);
        fs::path chd_path = tmp / "ui_test.chd";
        write_file(chd_path, chd_bytes);

        fs::path out_tsui = tmp / "out.tsui";
        size_t records = df::write_ui_archive(chd_path, out_tsui, "us-1.1", tmp / "data");
        assert(records >= 11); // 5 font metrics + >=1 string + 5 font textures
        assert(df::host::fake_disk().text(out_tsui).starts_with("TSUI"));
        // The scratch folder of the write is gone and only the inputs and the archive remain.
        assert(df::host::fake_disk().files.size() == 4);

        // Corrupt CHD rejected cleanly.
        fs::path bad_chd = tmp / "bad.chd";
        write_file(bad_chd, std::string_view("NOT_A_CHD"));
        bool threw = false;
        try {
            (void)df::write_ui_archive(bad_chd, tmp / "bad.tsui", std::nullopt, tmp / "data");
        } catch (const std::exception &e) {
            threw = true;
            assert(std::string(e.what()).find("Invalid CHD") != std::string::npos);
        }
        assert(threw);
    }
    return test_finish();
}
