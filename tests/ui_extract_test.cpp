// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_elf.h"
#include "df_ui_extract.h"
#include <cassert>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>
#include <zlib.h>

namespace {

void push_u32(std::vector<uint8_t> &out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
}

std::vector<uint8_t> to_bytes(const std::string &s) {
    return std::vector<uint8_t>(s.begin(), s.end());
}

std::vector<uint8_t> gzip_compress(const std::vector<uint8_t> &src) {
    z_stream zs{};
    assert(deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY) == Z_OK);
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

std::vector<uint8_t> make_pak(const std::vector<uint8_t> &data,
                              int unpacked_override = -1,
                              uint32_t offset = 12,
                              const std::string &name = "texture.qpm") {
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

std::vector<std::pair<std::string, std::vector<uint8_t>>> unpack_pak(const std::vector<uint8_t> &data) {
    return df::extract_pack_textures(
        [&](size_t off, size_t sz) {
            if (off + sz > data.size()) throw std::runtime_error("out of bounds");
            return std::vector<uint8_t>(data.begin() + static_cast<std::ptrdiff_t>(off),
                                        data.begin() + static_cast<std::ptrdiff_t>(off + sz));
        },
        data.size());
}

} // namespace

int main() {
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
        try { (void)df::decode_qpm_texture(bad); } catch (const std::exception &) { threw = true; }
        assert(threw);
    };
    { auto v = indexed; v.pop_back(); expect_bad_tex(v); }
    { auto v = indexed; v.push_back(0); expect_bad_tex(v); }
    { auto v = to_bytes("Q8\n0 2\n255 v 256\n"); v.resize(v.size() + 1028, 0); expect_bad_tex(v); }
    { auto v = to_bytes("M8\n2 2\n255 v 256 9\n"); v.resize(v.size() + 1029, 0); expect_bad_tex(v); }
    { auto v = to_bytes("M8\n2 2\n256 v 256 2\n"); v.resize(v.size() + 1029, 0); expect_bad_tex(v); }

    auto packed = make_pak(indexed);
    auto got = unpack_pak(packed);
    assert(got.size() == 1 && got[0].first == "texture.qpm" && got[0].second == dec_idx);

    auto compressed = gzip_compress(indexed);
    auto got_gz = unpack_pak(make_pak(compressed, static_cast<int>(indexed.size())));
    assert(got_gz.size() == 1 && got_gz[0].first == "texture.qpm" && got_gz[0].second == dec_idx);

    auto expect_bad_pak = [](const std::vector<uint8_t> &bad) {
        bool threw = false;
        try { (void)unpack_pak(bad); } catch (const std::exception &) { threw = true; }
        assert(threw);
    };
    { auto v = packed; v.pop_back(); expect_bad_pak(v); }
    expect_bad_pak(make_pak(indexed, -1, 10));
    expect_bad_pak(make_pak(indexed, -1, 13));
    expect_bad_pak(make_pak(indexed, -1, 12, std::string(48, 'x')));
    expect_bad_pak(make_pak(compressed, 2));
    { auto c = compressed; c.pop_back(); expect_bad_pak(make_pak(c, static_cast<int>(indexed.size()))); }
    return 0;
}
