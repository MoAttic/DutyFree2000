// SPDX-License-Identifier: GPL-3.0-or-later
#include "iop/ps2_mc_fs.h"
#include "sys/sys_public.h"
#include <algorithm>
#include <cstring>
#include <ctime>
#include <set>

namespace ps2_mc {
namespace {
constexpr unsigned pages = 16384, base = 41, root = base * 2, capacity = 8135;
// One root cluster plus 8000 user clusters. The remaining clusters are spares.
constexpr unsigned usable = 8001;
constexpr unsigned used = 0x80000000u, end = 0xffffffffu, vacant = 0x7fffffffu;
constexpr char signature[] = "Sony PS2 Memory Card Format 1.2.0.0";
constexpr int missing = -4, invalid = -5, full = -3;
unsigned half(const uint8_t *p) {
    return p[0] | (p[1] << 8);
}
unsigned word(const uint8_t *p) {
    return half(p) | (half(p + 2) << 16);
}
void put16(uint8_t *p, unsigned x) {
    p[0] = x;
    p[1] = x >> 8;
}
void put(uint8_t *p, unsigned x) {
    put16(p, x);
    put16(p + 2, x >> 16);
}
void stamp(uint8_t *p) {
    auto t = std::time(nullptr) + 9 * 3600;
    std::tm now{};
#ifdef _WIN32
    gmtime_s(&now, &t);
#else
    gmtime_r(&t, &now);
#endif
    p[0] = 0;
    p[1] = now.tm_sec;
    p[2] = now.tm_min;
    p[3] = now.tm_hour;
    p[4] = now.tm_mday;
    p[5] = now.tm_mon + 1;
    put16(p + 6, now.tm_year + 1900);
}

// Each set bit contributes its column address and its complement. Odd byte
// parity contributes the same pair for the row within the 128-byte quarter.
constexpr auto columns = [] {
    std::array<uint8_t, 256> codes{};
    for (unsigned i = 0; i < 256; ++i)
        for (unsigned bit = 0; bit < 8; ++bit)
            if (i & (1u << bit))
                codes[i] ^= 0x80 | (bit << 4) | (7 - bit);
    return codes;
}();
std::array<uint8_t, 12> ecc(const uint8_t *data) {
    std::array<uint8_t, 12> result{};
    for (int q = 0; q < 12; q += 3) {
        unsigned col = 0, low = 0, high = 0;
        for (unsigned i = 0; i < 128; ++i) {
            auto code = columns[*data++];
            col ^= code;
            if (code & 128) {
                low ^= ~i;
                high ^= i;
            }
        }
        result[q] = ~col & 0x77;
        result[q + 1] = ~low & 127;
        result[q + 2] = ~high & 127;
    }
    return result;
}
bool erased(const uint8_t *p, size_t size) {
    return std::all_of(p, p + size, [](uint8_t b) { return b == 0xff; });
}
bool directory(const uint8_t *p) {
    return half(p) & 0x20;
}
bool exists(const uint8_t *p) {
    return half(p) & 0x8000;
}
std::string name(const uint8_t *p) {
    auto s = reinterpret_cast<const char *>(p + 64);
    return {s, strnlen(s, 32)};
}
void init(uint8_t *p, unsigned mode, const std::string &leaf, unsigned cluster, unsigned length) {
    std::memset(p, 0, 512);
    put16(p, mode);
    put(p + 4, length);
    stamp(p + 8);
    put(p + 16, cluster);
    std::memcpy(p + 24, p + 8, 8);
    std::memcpy(p + 64, leaf.data(), leaf.size());
}
bool matches(std::string_view pattern, std::string_view value) {
    size_t p = 0, v = 0, star = std::string_view::npos, retry = 0;
    while (v < value.size()) {
        if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            retry = v;
        } else if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == value[v])) {
            ++p;
            ++v;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            v = ++retry;
        } else
            return false;
    }
    return pattern.find_first_not_of('*', p) == std::string_view::npos;
}
std::string parent_path(const std::string &s) {
    return s.substr(0, std::max<size_t>(1, s.rfind('/')));
}
} // namespace

const uint8_t *Card::page(unsigned n) const {
    return reinterpret_cast<const uint8_t *>(image.data()) + n * stride;
}
uint8_t *Card::edit(unsigned n) {
    dirty.set(n);
    return reinterpret_cast<uint8_t *>(image.data()) + n * stride;
}
unsigned Card::fat(unsigned c) const {
    return word(page(tables[c / 256] * 2 + c / 128 % 2) + 4 * (c % 128));
}
void Card::link(unsigned c, unsigned v) {
    put(edit(tables[c / 256] * 2 + c / 128 % 2) + 4 * (c % 128), v);
}
unsigned Card::slot(unsigned dir, unsigned i) const {
    return root + chains.at(dir)[i / 2] * 2 + i % 2;
}

bool Card::mount(std::filesystem::path path) {
    *this = Card{};
    location = std::move(path);
    std::error_code ec;
    auto size = std::filesystem::file_size(location, ec);
    if (ec == std::errc::no_such_file_or_directory)
        return format(true) == 0;
    if (ec || (size != pages * 528 && size != pages * 512))
        return false;
    stride = size / pages;
    if (dfs::sys::read_file(location, image) != dfs::sys::Read::ok || image.size() != size)
        return false;
    if (erased(page(0), size))
        return true;
    bool blank = true;
    if (stride == 528) {
        for (unsigned i = 0; i < pages; ++i) {
            auto p = page(i);
            if (erased(p, 528))
                continue;
            blank = blank && erased(p, 512);
            auto code = ecc(p);
            if (!std::equal(code.begin(), code.end(), p + 512))
                return false;
        }
        if (blank)
            return true;
    }
    ready = validate();
    return ready;
}

bool Card::validate() {
    auto s = page(0);
    if (std::memcmp(s, signature, sizeof signature) || half(s + 40) != 512 || half(s + 42) != 2 ||
        half(s + 44) != 16 || word(s + 48) != 8192 || word(s + 52) != base ||
        word(s + 56) != capacity || word(s + 60) != 0 || word(s + 64) != 1023 ||
        word(s + 68) != 1022 || s[336] != 2)
        return false;
    unsigned indirect = word(s + 80);
    if (indirect < 8 || indirect >= base)
        return false;
    std::set<unsigned> metadata{indirect};
    for (unsigned i = 0; i < tables.size(); ++i) {
        unsigned n = word(page(2 * indirect) + 4 * i);
        if (n < 8 || n >= base || !metadata.insert(n).second)
            return false;
        tables[i] = n;
    }
    std::bitset<capacity> seen;
    struct Item {
        unsigned entry, parent, index;
    };
    std::vector<Item> pending{{root, root, 0}};
    while (!pending.empty()) {
        auto [entry, parent, index] = pending.back();
        pending.pop_back();
        auto e = page(entry);
        unsigned length = word(e + 4), c = word(e + 16);
        bool dir = directory(e);
        if (!exists(e) || dir == bool(half(e) & 16) || length > capacity * 1024 ||
            (dir && length < 2))
            return false;
        auto &chain = chains[entry];
        unsigned count = dir ? (length + 1) / 2 : (length + 1023) / 1024;
        for (unsigned i = 0; i < count; ++i) {
            if (c >= capacity || seen[c])
                return false;
            seen.set(c);
            chain.push_back(c);
            unsigned next = fat(c);
            if (!(next & used))
                return false;
            c = next == end ? end : next & vacant;
        }
        if (c != end)
            return false;
        if (!dir)
            continue;
        auto dot = page(slot(entry, 0)), up = page(slot(entry, 1));
        if (!exists(dot) || !directory(dot) || name(dot) != "." || !exists(up) || !directory(up) ||
            name(up) != ".." || word(dot + 16) != chains.at(parent).front() ||
            word(dot + 20) != index || std::memcmp(up + 16, page(slot(parent, 0)) + 16, 8))
            return false;
        std::set<std::string> names;
        for (unsigned i = 2; i < length; ++i) {
            unsigned child = slot(entry, i);
            if (!exists(page(child)))
                continue;
            auto leaf = name(page(child));
            if (leaf.empty() || leaf == "." || leaf == ".." ||
                leaf.find_first_of("/\\:") != std::string::npos || !names.insert(leaf).second)
                return false;
            pending.push_back({child, entry, i});
        }
    }
    for (unsigned i = 0; i < capacity; ++i)
        if (!seen[i] && (fat(i) & used) && fat(i) != 0xfffffffdU)
            return false;
    return true;
}

void Card::dots(unsigned dir, unsigned parent, unsigned index) {
    auto dot = edit(slot(dir, 0)), up = edit(slot(dir, 1));
    init(dot, 0x8427, ".", chains.at(parent).front(), dir == root ? 2 : 0);
    put(dot + 20, index);
    auto p = page(slot(parent, 0));
    init(up, dir == root ? 0xa426 : 0x8427, "..", word(p + 16), 0);
    put(up + 20, word(p + 20));
    std::memcpy(up + 8, p + 8, 8);
    std::memcpy(up + 24, p + 8, 8);
}

void Card::reset() {
    files.clear();
    current = "/";
    query.clear();
    cursor = 0;
}
int Card::format(bool formatted) {
    reset();
    chains.clear();
    ready = formatted;
    image.assign(pages * stride, '\xff');
    dirty.set();
    if (formatted) {
        auto s = edit(0);
        std::memset(s, 0, 340);
        std::memcpy(s, signature, sizeof signature);
        put16(s + 40, 512);
        put16(s + 42, 2);
        put16(s + 44, 16);
        put16(s + 46, 0xff00);
        put(s + 48, 8192);
        put(s + 52, base);
        put(s + 56, capacity);
        put(s + 64, 1023);
        put(s + 68, 1022);
        put(s + 80, 8);
        std::memset(s + 208, 0xff, 128);
        s[336] = 2;
        s[337] = 0x2b;
        for (unsigned i = 0; i < tables.size(); ++i) {
            tables[i] = 9 + i;
            put(edit(16) + 4 * i, tables[i]);
        }
        for (unsigned c = 0; c < capacity; ++c)
            link(c, c ? vacant : end);
        chains[root] = {0};
        dots(root, root, 0);
    }
    return flush();
}

int Card::flush(int fd) {
    return files.contains(fd) ? flush() : missing;
}
int Card::flush() {
    if (dirty.none())
        return 0;
    if (ready && stride == 528) {
        for (unsigned i = 0; i < pages; ++i)
            if (dirty[i]) {
                auto p = edit(i);
                auto code = ecc(p);
                std::copy(code.begin(), code.end(), p + 512);
                std::memset(p + 524, 0, 4);
            }
    }
    if (!dfs::sys::write_atomic(location, image)) {
        // A later close must never publish a change which already failed.
        ready = false;
        dirty.reset();
        reset();
        return invalid;
    }
    dirty.reset();
    return 0;
}

int Card::free_clusters() const {
    if (!ready)
        return 0;
    int count = 0;
    for (unsigned i = 0; i < usable; ++i)
        if (!(fat(i) & used))
            ++count;
    return count;
}

// Callers reserve space for the entire operation before modifying either chain.
void Card::resize(unsigned entry, unsigned count) {
    auto &chain = chains.at(entry);
    while (chain.size() > count) {
        link(chain.back(), vacant);
        chain.pop_back();
    }
    for (unsigned i = 1; chain.size() < count; ++i) {
        if (fat(i) & used)
            continue;
        if (!chain.empty())
            link(chain.back(), used | i);
        link(i, end);
        chain.push_back(i);
        for (unsigned j = 0; j < 2; ++j)
            std::memset(edit(root + 2 * i + j), 0, 512);
    }
    if (!chain.empty())
        link(chain.back(), end);
    put(edit(entry) + 16, chain.empty() ? end : chain.front());
}

std::string Card::absolute(const std::string &path) const {
    if (!ready || path.empty() || path.find_first_of("\\:") != std::string::npos ||
        path.find('\0') != std::string::npos)
        return {};
    std::string out = path.front() == '/' ? "/" : current;
    for (size_t pos = 0; pos < path.size();) {
        auto slash = path.find('/', pos);
        auto part = path.substr(pos, slash - pos);
        if (part == "..")
            out = parent_path(out);
        else if (!part.empty() && part != ".") {
            if (part.size() > 32)
                return {};
            if (out != "/")
                out += '/';
            out += part;
        }
        if (slash == std::string::npos)
            break;
        pos = slash + 1;
    }
    return out.size() < 1024 ? out : std::string{};
}
unsigned Card::lookup(const std::string &path) const {
    if (path.empty())
        return 0;
    unsigned dir = root;
    for (size_t pos = 1; pos < path.size();) {
        if (!directory(page(dir)))
            return 0;
        auto slash = path.find('/', pos);
        auto part = path.substr(pos, slash - pos);
        unsigned found = 0;
        for (unsigned i = 2; i < word(page(dir) + 4); ++i) {
            auto n = slot(dir, i);
            if (exists(page(n)) && name(page(n)) == part) {
                found = n;
                break;
            }
        }
        if (!found)
            return 0;
        dir = found;
        if (slash == std::string::npos)
            break;
        pos = slash + 1;
    }
    return dir;
}
int Card::free_entries(const std::string &path) {
    auto dir = lookup(absolute(path));
    if (!dir || !directory(page(dir)))
        return missing;
    int count = free_clusters() * 2;
    for (unsigned i = 2; i < chains.at(dir).size() * 2; ++i)
        if (i >= word(page(dir) + 4) || !exists(page(slot(dir, i))))
            ++count;
    return count;
}
int Card::insert(unsigned parent, const std::string &leaf, bool dir) {
    if (!parent || !directory(page(parent)) || leaf.find_first_of("*?") != std::string::npos)
        return missing;
    unsigned length = word(page(parent) + 4), i = 2;
    while (i < length && exists(page(slot(parent, i))))
        ++i;
    bool grow = i == chains.at(parent).size() * 2;
    if (free_clusters() < int(grow) + int(dir))
        return full;
    if (grow)
        resize(parent, i / 2 + 1);
    if (i == length)
        put(edit(parent) + 4, length + 1);
    stamp(edit(parent) + 24);
    unsigned n = slot(parent, i);
    init(edit(n), dir ? 0x8427 : 0x8497, leaf, end, dir ? 2 : 0);
    chains.emplace(n, Chain{});
    if (dir) {
        resize(n, 1);
        dots(n, parent, i);
    }
    return n;
}
void Card::detach(unsigned parent, unsigned entry) {
    chains.erase(entry);
    std::memset(edit(entry), 0, 512);
    unsigned n = word(page(parent) + 4);
    while (n > 2 && !exists(page(slot(parent, n - 1))))
        --n;
    put(edit(parent) + 4, n);
    stamp(edit(parent) + 24);
    resize(parent, (n + 1) / 2);
}
bool Card::busy(unsigned n) const {
    return std::any_of(files.begin(), files.end(),
                       [n](const auto &item) { return item.second.entry == n; });
}

int Card::remove(const std::string &path) {
    auto s = absolute(path);
    auto n = lookup(s);
    if (!n || n == root || busy(n))
        return missing;
    if (directory(page(n))) {
        for (unsigned i = 2; i < word(page(n) + 4); ++i)
            if (exists(page(slot(n, i))))
                return -6;
        if (current == s)
            current = "/";
    }
    resize(n, 0);
    detach(lookup(parent_path(s)), n);
    return flush();
}

int Card::move(const std::string &from, const std::string &to) {
    auto a = absolute(from), b = absolute(to);
    unsigned n = lookup(a);
    if (!n || n == root || b.empty() || lookup(b) || busy(n) || b.starts_with(a + "/"))
        return missing;
    bool moving_cwd = current == a || current.starts_with(a + "/");
    if (moving_cwd && current.size() - a.size() + b.size() >= 1024)
        return missing;
    unsigned parent = lookup(parent_path(a)), dest = lookup(parent_path(b));
    auto leaf = b.substr(b.rfind('/') + 1);
    if (leaf.find_first_of("*?") != std::string::npos)
        return missing;
    if (parent != dest) {
        int target = insert(dest, leaf, false);
        if (target < 0)
            return target;
        std::memcpy(edit(target), page(n), 512);
        chains[target] = std::move(chains.at(n));
        detach(parent, n);
        n = target;
        if (directory(page(n))) {
            unsigned i = 2;
            while (slot(dest, i) != n)
                ++i;
            dots(n, dest, i);
            for (unsigned j = 2; j < word(page(n) + 4); ++j) {
                auto child = slot(n, j);
                if (exists(page(child)) && directory(page(child)))
                    std::memcpy(edit(slot(child, 1)) + 16, page(slot(n, 0)) + 16, 8);
            }
        }
    }
    if (moving_cwd)
        current.replace(0, a.size(), b);
    std::memset(edit(n) + 64, 0, 32);
    std::memcpy(edit(n) + 64, leaf.data(), leaf.size());
    return flush();
}

int Card::open(const std::string &path, unsigned flags, int fd) {
    if (!ready)
        return invalid;
    if (!(flags & 0x40) && (!(flags & 3) || fd < 0 || files.contains(fd)))
        return missing;
    auto s = absolute(path);
    if (s.empty())
        return missing;
    unsigned n = lookup(s);
    bool dir = flags & 0x40;
    if (!n) {
        if (!dir && !(flags & 0x200))
            return missing;
        int index = insert(lookup(parent_path(s)), s.substr(s.rfind('/') + 1), dir);
        if (index < 0)
            return index;
        n = index;
    }
    if (dir)
        return directory(page(n)) ? flush() : missing;
    if (directory(page(n)) || ((flags & 2) && !(half(page(n)) & 2)) ||
        ((flags & 1) && !(half(page(n)) & 1)))
        return missing;
    if ((flags & 0x400) && (flags & 2)) {
        resize(n, 0);
        put(edit(n) + 4, 0);
        stamp(edit(n) + 24);
    }
    files[fd] = {n, (flags & 0x100) ? word(page(n) + 4) : 0, flags};
    return fd;
}
int Card::close(int fd) {
    if (!files.erase(fd))
        return missing;
    return flush();
}
int Card::seek(int fd, int32_t delta, unsigned origin) {
    auto it = files.find(fd);
    if (it == files.end() || origin > 2)
        return missing;
    auto &f = it->second;
    int64_t pos = int64_t(delta) + (origin == 0   ? 0
                                    : origin == 1 ? f.pos
                                                  : word(page(f.entry) + 4));
    if (pos < 0 || pos > capacity * 1024)
        return missing;
    f.pos = pos;
    return f.pos;
}
int Card::read(int fd, std::span<uint8_t> out) {
    auto it = files.find(fd);
    if (it == files.end() || !(it->second.flags & 1))
        return missing;
    auto &f = it->second;
    unsigned length = word(page(f.entry) + 4);
    if (f.pos >= length)
        return 0;
    unsigned count = std::min<size_t>(out.size(), length - f.pos);
    for (unsigned i = 0; i < count;) {
        unsigned bytes = std::min(count - i, 512 - f.pos % 512);
        std::memcpy(out.data() + i, page(slot(f.entry, f.pos / 512)) + f.pos % 512, bytes);
        i += bytes;
        f.pos += bytes;
    }
    return count;
}
int Card::write(int fd, std::span<const uint8_t> head, std::span<const uint8_t> data) {
    auto it = files.find(fd);
    if (it == files.end() || !(it->second.flags & 2))
        return missing;
    auto &f = it->second;
    if (head.empty() && data.empty())
        return 0;
    if (head.size() > capacity * 1024 - f.pos ||
        data.size() > capacity * 1024 - f.pos - head.size())
        return full;
    unsigned length = word(page(f.entry) + 4);
    unsigned next = f.pos + head.size() + data.size();
    if (next > length) {
        unsigned count = (next + 1023) / 1024;
        if (count > chains.at(f.entry).size() + free_clusters())
            return full;
        resize(f.entry, count);
        // Imported files can have nonzero padding in their last cluster.
        for (unsigned i = length; i < f.pos;) {
            unsigned bytes = std::min(f.pos - i, 512 - i % 512);
            std::memset(edit(slot(f.entry, i / 512)) + i % 512, 0, bytes);
            i += bytes;
        }
        put(edit(f.entry) + 4, next);
    }
    for (auto part : {head, data}) {
        while (!part.empty()) {
            unsigned bytes = std::min<size_t>(part.size(), 512 - f.pos % 512);
            std::memcpy(edit(slot(f.entry, f.pos / 512)) + f.pos % 512, part.data(), bytes);
            part = part.subspan(bytes);
            f.pos += bytes;
        }
    }
    stamp(edit(f.entry) + 24);
    return head.size() + data.size();
}
int Card::chdir(const std::string &path) {
    auto s = absolute(path);
    auto n = lookup(s);
    if (!n || !directory(page(n)))
        return missing;
    current = s;
    return 0;
}
int Card::getdir(const std::string &path, bool more, std::vector<TableEntry> &out, unsigned limit) {
    auto s = absolute(path);
    if (s.empty())
        return missing;
    auto dir = lookup(parent_path(s));
    if (!dir || !directory(page(dir)))
        return missing;
    if (!more || s != query) {
        cursor = 2;
        query = s;
    }
    auto pattern = s.substr(s.rfind('/') + 1);
    out.clear();
    while (cursor < word(page(dir) + 4) && out.size() < limit) {
        auto e = page(slot(dir, cursor++));
        if (!exists(e) || !matches(pattern, name(e)))
            continue;
        auto &item = out.emplace_back();
        std::memcpy(item.data(), e + 8, 8);
        std::memcpy(item.data() + 8, e + 24, 8);
        if (!directory(e))
            put(item.data() + 16, word(e + 4));
        put16(item.data() + 20, half(e));
        std::memcpy(item.data() + 32, e + 64, 32);
    }
    return out.size();
}
int Card::setinfo(const std::string &path, unsigned fields, const uint8_t *info) {
    auto n = lookup(absolute(path));
    if (!n || !info)
        return missing;
    if (fields & 1)
        put16(edit(n), (half(page(n)) & 0x8030) | (half(info + 20) & 0x7fcf));
    if (fields & 2)
        std::memcpy(edit(n) + 8, info, 8);
    if (fields & 4)
        std::memcpy(edit(n) + 24, info + 8, 8);
    return flush();
}
} // namespace ps2_mc
