// SPDX-License-Identifier: GPL-3.0-or-later
#include "chd.h"
#include "chd_fixture.h"
#include "df_recomp.h"
#include "df_versions.h"
#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

void push_u16(std::vector<uint8_t> &b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>(v >> 8));
}

void push_u32(std::vector<uint8_t> &b, uint32_t v) {
    for (int i = 0; i < 4; ++i)
        b.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
}

void put_u32(std::vector<uint8_t> &b, size_t off, uint32_t v) {
    for (int i = 0; i < 4; ++i)
        b[off + i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
}

std::vector<uint8_t> dirrec(uint32_t lba, uint32_t size, uint8_t flags, const std::string &rname) {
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

void make_iso(const fs::path &path,
              const std::vector<std::pair<std::string, std::vector<uint8_t>>> &files) {
    uint32_t next_lba = 18;
    struct Ent {
        std::string name;
        uint32_t lba, size;
    };
    std::vector<Ent> entries;
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> sectors;
    for (const auto &[name, data] : files) {
        uint32_t nsec = std::max<uint32_t>(1, static_cast<uint32_t>((data.size() + 2047) / 2048));
        entries.push_back({name, next_lba, static_cast<uint32_t>(data.size())});
        std::vector<uint8_t> padded(nsec * 2048, 0);
        std::memcpy(padded.data(), data.data(), data.size());
        sectors.emplace_back(next_lba, std::move(padded));
        next_lba += nsec;
    }
    std::vector<uint8_t> img(next_lba * 2048, 0);
    std::vector<uint8_t> root;
    auto add = [&](const std::vector<uint8_t> &r) { root.insert(root.end(), r.begin(), r.end()); };
    add(dirrec(17, 2048, 2, std::string(1, '\0')));
    add(dirrec(17, 2048, 2, std::string(1, '\1')));
    for (const auto &e : entries)
        add(dirrec(e.lba, e.size, 0, e.name + ";1"));
    std::memcpy(&img[17 * 2048], root.data(), root.size());

    uint8_t *pvd = &img[16 * 2048];
    pvd[0] = 1;
    std::memcpy(pvd + 1, "CD001", 5);
    pvd[6] = 1;
    auto rr = dirrec(17, 2048, 2, std::string(1, '\0'));
    std::memcpy(pvd + 156, rr.data(), 34);
    put_u32(img, 16 * 2048 + 158, 17);
    put_u32(img, 16 * 2048 + 166, 2048);

    for (const auto &[lba, padded] : sectors) {
        std::memcpy(&img[lba * 2048], padded.data(), padded.size());
    }
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(img.data()), static_cast<std::streamsize>(img.size()));
}

std::vector<uint8_t>
make_raw_iso_bytes(const std::vector<std::pair<std::string, std::vector<uint8_t>>> &files) {
    uint32_t next_lba = 18;
    struct Ent {
        std::string name;
        uint32_t lba, size;
    };
    std::vector<Ent> entries;
    std::vector<std::vector<uint8_t>> blocks(22, std::vector<uint8_t>(2048, 0));
    for (const auto &[name, data] : files) {
        uint32_t nsec = std::max<uint32_t>(1, static_cast<uint32_t>((data.size() + 2047) / 2048));
        assert(next_lba + nsec <= blocks.size());
        entries.push_back({name, next_lba, static_cast<uint32_t>(data.size())});
        for (uint32_t i = 0; i < nsec; ++i) {
            size_t off = i * 2048u;
            size_t n = std::min<size_t>(2048, data.size() - off);
            std::memcpy(blocks[next_lba + i].data(), data.data() + off, n);
        }
        next_lba += nsec;
    }
    std::vector<uint8_t> root;
    auto add = [&](const std::vector<uint8_t> &r) { root.insert(root.end(), r.begin(), r.end()); };
    add(dirrec(17, 2048, 2, std::string(1, '\0')));
    add(dirrec(17, 2048, 2, std::string(1, '\1')));
    for (const auto &e : entries)
        add(dirrec(e.lba, e.size, 0, e.name + ";1"));
    std::memcpy(blocks[17].data(), root.data(), root.size());

    blocks[16][0] = 1;
    std::memcpy(&blocks[16][1], "CD001", 5);
    blocks[16][6] = 1;
    auto rr = dirrec(17, 2048, 2, std::string(1, '\0'));
    std::memcpy(&blocks[16][156], rr.data(), 34);
    put_u32(blocks[16], 158, 17);
    put_u32(blocks[16], 166, 2048);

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

void make_synthetic_elf(const fs::path &path, uint32_t base_addr, uint32_t klib_addr,
                        const std::vector<std::pair<int, std::string>> &syscalls_list) {
    std::vector<uint8_t> text(klib_addr - base_addr, 0);
    struct Sym {
        std::string name;
        uint32_t val, sz;
        uint8_t type;
    };
    std::vector<Sym> syms = {{"", 0, 0, 0}};
    for (const auto &[num, name] : syscalls_list) {
        uint32_t fn_addr = base_addr + static_cast<uint32_t>(text.size());
        syms.push_back({name, fn_addr, 16, 2});
        uint32_t imm = static_cast<uint32_t>(num) & 0xFFFFu;
        push_u32(text, 0x24030000u | imm);
        push_u32(text, 0x0000000Cu);
        push_u32(text, 0x03E00008u);
        push_u32(text, 0);
    }
    uint32_t game_addr = base_addr + static_cast<uint32_t>(text.size());
    syms.push_back({"sceSifInitRpc", game_addr, 8, 2});
    push_u32(text, 0x03E00008u);
    push_u32(text, 0);
    uint32_t klib_end = game_addr;

    std::vector<uint8_t> strtab = {0};
    std::vector<uint8_t> symtab;
    for (const auto &s : syms) {
        uint32_t noff = 0;
        if (!s.name.empty()) {
            noff = static_cast<uint32_t>(strtab.size());
            strtab.insert(strtab.end(), s.name.begin(), s.name.end());
            strtab.push_back(0);
        }
        push_u32(symtab, noff);
        push_u32(symtab, s.val);
        push_u32(symtab, s.sz);
        symtab.push_back(s.type);
        symtab.push_back(0);
        push_u16(symtab, 1);
    }

    std::string ss("klib.s\0tail.c\0", 14);
    std::vector<uint8_t> fdrs;
    auto push_fdr = [&](uint32_t adr, int32_t rss) {
        push_u32(fdrs, adr);
        push_u32(fdrs, static_cast<uint32_t>(rss));
        push_u32(fdrs, 0);
        push_u32(fdrs, static_cast<uint32_t>(ss.size()));
        fdrs.resize(fdrs.size() + 56, 0);
    };
    push_fdr(klib_addr, 0);
    push_fdr(klib_end, 7);

    std::string shstr("\0.text\0.symtab\0.strtab\0.mdebug\0.shstrtab\0", 41);

    uint32_t off = 52 + 32;
    uint32_t text_off = off;
    off += static_cast<uint32_t>(text.size());
    uint32_t sym_off = off;
    off += static_cast<uint32_t>(symtab.size());
    uint32_t str_off = off;
    off += static_cast<uint32_t>(strtab.size());
    uint32_t mdebug_off = off;
    std::vector<uint8_t> mdebug(96, 0);
    mdebug[0] = 0x09;
    mdebug[1] = 0x70;
    put_u32(mdebug, 4 + 13 * 4, static_cast<uint32_t>(ss.size()));
    put_u32(mdebug, 4 + 14 * 4, mdebug_off + 96);
    put_u32(mdebug, 4 + 17 * 4, 2);
    put_u32(mdebug, 4 + 18 * 4, mdebug_off + 96 + static_cast<uint32_t>(ss.size()));
    mdebug.insert(mdebug.end(), ss.begin(), ss.end());
    mdebug.insert(mdebug.end(), fdrs.begin(), fdrs.end());
    off += static_cast<uint32_t>(mdebug.size());
    uint32_t shstr_off = off;
    off += static_cast<uint32_t>(shstr.size());
    uint32_t shoff = off;

    std::vector<uint8_t> ehdr(52, 0);
    const uint8_t ident[7] = {0x7f, 'E', 'L', 'F', 1, 1, 1};
    std::memcpy(ehdr.data(), ident, sizeof ident);
    ehdr[16] = 2;
    ehdr[18] = 8;
    ehdr[20] = 1;
    put_u32(ehdr, 24, base_addr);
    put_u32(ehdr, 28, 52);
    put_u32(ehdr, 32, shoff);
    ehdr[40] = 52;
    ehdr[42] = 32;
    ehdr[44] = 1;
    ehdr[46] = 40;
    ehdr[48] = 6;
    ehdr[50] = 5;

    std::vector<uint8_t> phdr;
    push_u32(phdr, 1);
    push_u32(phdr, text_off);
    push_u32(phdr, base_addr);
    push_u32(phdr, base_addr);
    push_u32(phdr, static_cast<uint32_t>(text.size()));
    push_u32(phdr, static_cast<uint32_t>(text.size()));
    push_u32(phdr, 5);
    push_u32(phdr, 16);

    std::vector<uint8_t> shdrs;
    auto add_sh = [&](uint32_t ni, uint32_t st, uint32_t fl, uint32_t ad, uint32_t so, uint32_t sz,
                      uint32_t lk = 0) {
        push_u32(shdrs, ni);
        push_u32(shdrs, st);
        push_u32(shdrs, fl);
        push_u32(shdrs, ad);
        push_u32(shdrs, so);
        push_u32(shdrs, sz);
        push_u32(shdrs, lk);
        push_u32(shdrs, 0);
        push_u32(shdrs, 4);
        push_u32(shdrs, st == 2 ? 16 : 0);
    };
    add_sh(0, 0, 0, 0, 0, 0);
    add_sh(1, 1, 6, base_addr, text_off, static_cast<uint32_t>(text.size()));
    add_sh(7, 2, 0, 0, sym_off, static_cast<uint32_t>(symtab.size()), 3);
    add_sh(15, 3, 0, 0, str_off, static_cast<uint32_t>(strtab.size()));
    add_sh(23, 1, 0, 0, mdebug_off, static_cast<uint32_t>(mdebug.size()));
    add_sh(31, 3, 0, 0, shstr_off, static_cast<uint32_t>(shstr.size()));

    std::ofstream out(path, std::ios::binary);
    auto wr = [&](const auto &v) {
        out.write(reinterpret_cast<const char *>(v.data()), static_cast<std::streamsize>(v.size()));
    };
    wr(ehdr);
    wr(phdr);
    wr(text);
    wr(symtab);
    wr(strtab);
    wr(mdebug);
    wr(shstr);
    wr(shdrs);
}

} // namespace

int main(int argc, char **argv) {
    fs::path root = (argc > 1) ? fs::path(argv[1]) : fs::current_path();
    fs::path data_dir = root / "data";

    auto reg = df::load_versions(data_dir / "versions.json");
    assert(reg.size() == 3);
    assert(df::find_version_by_id(reg, "us-2.0")->disc_id == "SLUS_200.90");
    assert(df::find_version_by_id(reg, "us-1.1")->disc_id == "SLUS_200.90");
    const auto *eu = df::find_version_by_id(reg, "eu");
    assert(eu->disc_id == "SLES_500.78" && eu->vmode == "pal" && eu->romver == "0200EC20040614");

    for (const auto &v : reg) {
        const auto *got = df::detect_version_by_sha256(reg, v.sha256);
        assert(got && got->id == v.id && got->disc_id == v.disc_id);
    }
    assert(df::detect_version_by_sha256(reg, std::string(64, '0')) == nullptr);

    auto cnf_eu = df::parse_system_cnf("BOOT2 = cdrom0:\\SLES_500.78;1\nVER = 1.00\nVMODE = PAL\n");
    assert(cnf_eu["boot_file"] == "SLES_500.78" && cnf_eu["vmode"] == "PAL");
    auto cnf_us =
        df::parse_system_cnf("BOOT2 = cdrom0:\\SLUS_200.90;1\nVER = 1.10\nVMODE = NTSC\n");
    assert(cnf_us["boot_file"] == "SLUS_200.90" && cnf_us["ver"] == "1.10");

    fs::path tmp = fs::temp_directory_path() / "df-setup-version-test";
    fs::remove_all(tmp);
    fs::create_directories(tmp);

    // Setup detection & rejection.
    {
        std::string s11 = "\x7f"
                          "ELFus-1.1-test-bytes";
        std::string seu = "\x7f"
                          "ELFeu-test-bytes";
        std::vector<uint8_t> b11(s11.begin(), s11.end());
        std::vector<uint8_t> beu(seu.begin(), seu.end());
        auto mock = reg;
        for (auto &v : mock) {
            if (v.id == "us-1.1") {
                v.elf_size = b11.size();
                v.sha256 = df::sha256_hex(b11.data(), b11.size());
                v.raw["sha256"] = v.sha256;
            }
            if (v.id == "eu") {
                v.elf_size = beu.size();
                v.sha256 = df::sha256_hex(beu.data(), beu.size());
                v.raw["sha256"] = v.sha256;
            }
        }
        fs::path out_eu = tmp / "out_eu";
        auto [vid, meta] = df::verify_and_write_program(
            beu, out_eu, std::nullopt, mock, std::vector<df::IsoFile>{{"SYSTEM.CNF", 18, 40}});
        assert(vid == "eu" && meta.at("disc_id") == "SLES_500.78");
        assert(fs::is_regular_file(out_eu / "SLES_500.78"));
        std::ifstream mf(out_eu / "version.json");
        assert(nlohmann::json::parse(mf).at("romver") == "0200EC20040614");

        auto [vid2, meta2] = df::verify_and_write_program(b11, tmp / "out_11", "us-1.1", mock);
        (void)meta2;
        assert(vid2 == "us-1.1");

        bool threw = false;
        try {
            (void)df::verify_and_write_program(beu, tmp / "bad", "us-2.0", mock);
        } catch (const std::exception &) {
            threw = true;
        }
        assert(threw);

        fs::path bad_iso = tmp / "unknown.iso";
        std::string cnf = "BOOT2 = cdrom0:\\SLES_500.78;1\nVMODE = PAL\n";
        std::vector<uint8_t> bad_elf(68, 0);
        bad_elf[0] = 0x7f;
        bad_elf[1] = 'E';
        bad_elf[2] = 'L';
        bad_elf[3] = 'F';
        make_iso(bad_iso, {{"SYSTEM.CNF", {cnf.begin(), cnf.end()}}, {"SLES_500.78", bad_elf}});
        threw = false;
        try {
            df::run_setup(bad_iso, tmp / "out_bad", std::nullopt, std::nullopt, data_dir);
        } catch (const std::exception &e) {
            threw = true;
            assert(std::string(e.what()).find("unknown program sha256") != std::string::npos);
        }
        assert(threw);

        // Native CHD reading without external chdman across formats.
        auto raw_disc = make_raw_iso_bytes(
            {{"SYSTEM.CNF", {cnf.begin(), cnf.end()}}, {"SLES_500.78", bad_elf}});
        int fmt_idx = 0;
        for (auto fmt : {fixture::Format::V4Zlib, fixture::Format::V5Raw, fixture::Format::Cdzl,
                         fixture::Format::Cdlz}) {
            auto chd_bytes = fixture::image(raw_disc, fmt, tmp);
            fs::path chd_path = tmp / ("synthetic_" + std::to_string(fmt_idx) + ".chd");
            {
                std::ofstream out(chd_path, std::ios::binary);
                out.write(reinterpret_cast<const char *>(chd_bytes.data()),
                          static_cast<std::streamsize>(chd_bytes.size()));
            }
            {
                chd::Image img(chd_path);
                assert(img.prepare());
                df::IsoReader iso(img);
                assert(iso.files().size() == 2);
                bool saw_elf = false;
                for (const auto &f : iso.files()) {
                    if (f.path == "SLES_500.78") {
                        assert(iso.read_extent(f.lba, f.size) == bad_elf);
                        saw_elf = true;
                    }
                }
                assert(saw_elf);
            }
            threw = false;
            try {
                df::run_setup(chd_path, tmp / ("out_chd_" + std::to_string(fmt_idx)), std::nullopt,
                              std::nullopt, data_dir);
            } catch (const std::exception &e) {
                threw = true;
                assert(std::string(e.what()).find("unknown program sha256") != std::string::npos);
            }
            assert(threw);

            fs::path expanded = tmp / ("expanded_" + std::to_string(fmt_idx) + ".bin");
            threw = false;
            try {
                df::run_setup(chd_path, tmp / ("out_chd_exp_" + std::to_string(fmt_idx)),
                              std::nullopt, expanded, data_dir);
            } catch (const std::exception &e) {
                threw = true;
                assert(std::string(e.what()).find("unknown program sha256") != std::string::npos);
            }
            assert(threw);
            assert(fs::is_regular_file(expanded));
            df::IsoReader exp_iso(expanded);
            assert(exp_iso.files().size() == 2);
            ++fmt_idx;
        }

        // Corrupt CHD rejected cleanly without invoking any subprocess.
        fs::path bad_chd = tmp / "corrupt.chd";
        {
            std::ofstream out(bad_chd, std::ios::binary);
            out << "NOT_A_CHD_HEADER";
        }
        threw = false;
        try {
            df::run_setup(bad_chd, tmp / "out_corrupt", std::nullopt, std::nullopt, data_dir);
        } catch (const std::exception &e) {
            threw = true;
            assert(std::string(e.what()).find("Invalid CHD") != std::string::npos);
        }
        assert(threw);
    }

    // mkconfig and syscalls across multiple versions.
    for (const auto &[tag, klib_addr] : std::vector<std::pair<std::string, uint32_t>>{
             {"us-1.1", 0x002cc1c0}, {"eu", 0x002d0080}}) {
        fs::path elf_p = tmp / (tag + ".elf");
        make_synthetic_elf(elf_p, 0x00200008, klib_addr,
                           {{2, "SetGsCrt"}, {-47, "iWakeupThread"}, {75, "GetOsdConfigParam"}});
        fs::path toml_p = tmp / (tag + ".toml");
        auto [total, over_n, rec_n] = df::generate_config(elf_p, tmp / (tag + "_gen"), toml_p);
        assert(total == 4 && over_n == 1 && rec_n == 3);
        std::ifstream tf(toml_p);
        std::string txt((std::istreambuf_iterator<char>(tf)), std::istreambuf_iterator<char>());
        assert(txt.find("stubs = [\"sceSifInitRpc\"]") != std::string::npos);

        fs::path sc_p = tmp / (tag + "_syscalls.tsv");
        size_t n = df::extract_syscalls(elf_p, sc_p);
        assert(n == 3);
        std::ifstream sf(sc_p);
        std::vector<std::string> rows;
        std::string line;
        while (std::getline(sf, line))
            rows.push_back(line);
        assert(rows.size() == 4);
        assert(rows[1].rfind("-47\tiWakeupThread\t", 0) == 0);
        assert(rows[2].rfind("2\tSetGsCrt\t", 0) == 0);
        assert(rows[3].rfind("75\tGetOsdConfigParam\t", 0) == 0);
    }

    fs::remove_all(tmp);
    return 0;
}
