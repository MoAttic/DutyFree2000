// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_misc_native.h"
extern "C" {
#include "g_math.h"
#include "g_util.h"
}
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <optional>
#include <stdexcept>

namespace {
/** The bytes of the shared text that vafmt returns. */
constexpr uint32_t kTextBytes = 1024;
/** The arguments after the format that come in registers. The others lie on the stack of the
 * caller, eight bytes to each. */
constexpr int kRegisterArguments = 7;
constexpr uint32_t kArgumentBytes = 8;

/** Hands out the arguments after a format, one after the other. */
class Arguments {
  public:
    explicit Arguments(const GuestCall &call) : call_(call) {}

    uint64_t next() {
        uint64_t value = 0;
        const int i = taken_++;
        if (i < kRegisterArguments) {
            std::memcpy(&value, &call_.ctx->r[kFirstArgRegister + 1 + i], sizeof value);
        } else {
            const uint32_t at = getRegU32(call_.ctx, kStackPointerRegister) +
                                static_cast<uint32_t>(i - kRegisterArguments) * kArgumentBytes;
            std::memcpy(&value, call_.memory<uint8_t>(at, kArgumentBytes), sizeof value);
        }
        return value;
    }
    int32_t number() {
        return static_cast<int32_t>(next());
    }

  private:
    const GuestCall &call_;
    int taken_ = 0;
};

/** One place of a format: how to fill it and with what kind of value. */
struct Place {
    bool left = false, zeros = false, plus = false, space = false, prefix = false, wide = false;
    size_t width = 0;
    std::optional<int> precision;
    char kind = 0;
};

/** Reads a format from its first letter on. */
class Format {
  public:
    explicit Format(std::string_view text) : rest_(text) {}

    bool ended() const {
        return rest_.empty();
    }
    char letter() {
        if (rest_.empty()) {
            return 0;
        }
        const char c = rest_.front();
        rest_.remove_prefix(1);
        return c;
    }

    /** Reads a place from behind its percent sign. */
    Place place(Arguments &arguments) {
        Place p;
        while (flag(p)) {
            letter();
        }
        const int width = count(arguments);
        p.left = p.left || width < 0;
        p.width = static_cast<size_t>(std::abs(width));
        if (take('.')) {
            const int precision = count(arguments);
            if (precision >= 0) {
                p.precision = precision;
            }
        }
        while (!rest_.empty() &&
               std::string_view("hlqL").find(rest_.front()) != std::string_view::npos) {
            p.wide = letter() != 'h' || p.wide;
        }
        p.kind = letter();
        return p;
    }

  private:
    bool take(char wanted) {
        const bool found = !rest_.empty() && rest_.front() == wanted;
        rest_.remove_prefix(found ? 1 : 0);
        return found;
    }
    /** Notes the flag that comes next, if one does. */
    bool flag(Place &p) const {
        switch (rest_.empty() ? 0 : rest_.front()) {
        case '-':
            return p.left = true;
        case '0':
            return p.zeros = true;
        case '+':
            return p.plus = true;
        case ' ':
            return p.space = true;
        case '#':
            return p.prefix = true;
        default:
            return false;
        }
    }
    /** Reads a number, or takes it from the arguments for a star. None is zero. */
    int count(Arguments &arguments) {
        if (take('*')) {
            return arguments.number();
        }
        int value = 0;
        const auto read = std::from_chars(rest_.data(), rest_.data() + rest_.size(), value);
        rest_.remove_prefix(static_cast<size_t>(read.ptr - rest_.data()));
        return value;
    }

    std::string_view rest_;
};

/** A value as letters, with what stands before its digits. */
struct Value {
    std::string sign, digits;
    bool number = true;
};

/** The sign that a number shows. */
std::string sign_of(const Place &p, bool negative) {
    if (negative) {
        return "-";
    }
    if (p.plus) {
        return "+";
    }
    return p.space ? " " : "";
}

/** The digits of a whole number in a base, at least as many as the precision asks for. */
std::string whole_digits(const Place &p, uint64_t value, int base) {
    constexpr size_t kMostDigits = 64;
    std::array<char, kMostDigits> letters{};
    const auto end =
        std::to_chars(letters.data(), letters.data() + letters.size(), value, base).ptr;
    std::string digits(letters.data(), end);
    if (p.precision) {
        const auto least = static_cast<size_t>(*p.precision);
        if (value == 0 && least == 0) {
            return "";
        }
        digits.insert(0, least > digits.size() ? least - digits.size() : 0, '0');
    }
    return digits;
}

/** A text in capital letters. */
std::string upper(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](char c) {
        return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
    });
    return text;
}

/** A whole number that can be negative. */
Value signed_value(const Place &p, uint64_t bits) {
    const auto value = p.wide ? static_cast<int64_t>(bits) : static_cast<int32_t>(bits);
    const uint64_t size =
        value < 0 ? 0 - static_cast<uint64_t>(value) : static_cast<uint64_t>(value);
    constexpr int kTen = 10;
    return {sign_of(p, value < 0), whole_digits(p, size, kTen)};
}

/** A whole number without a sign, in the base that its place asks for. */
Value unsigned_value(const Place &p, uint64_t bits) {
    const uint64_t value = p.wide ? bits : static_cast<uint32_t>(bits);
    constexpr int kEight = 8, kTen = 10, kSixteen = 16;
    switch (p.kind) {
    case 'u':
        return {"", whole_digits(p, value, kTen)};
    case 'o': {
        std::string digits = whole_digits(p, value, kEight);
        return {p.prefix && !digits.starts_with('0') ? "0" : "", std::move(digits)};
    }
    case 'X':
        return {p.prefix && value ? "0X" : "", upper(whole_digits(p, value, kSixteen))};
    case 'p':
        return {"0x", whole_digits(p, value, kSixteen)};
    default:
        return {p.prefix && value ? "0x" : "", whole_digits(p, value, kSixteen)};
    }
}

/** A number with a fraction. */
Value float_value(const Place &p, uint64_t bits) {
    constexpr int kUsualPrecision = 6;
    constexpr size_t kMostLetters = 512;
    const auto value = std::bit_cast<double>(bits);
    std::array<char, kMostLetters> letters{};
    std::chars_format shape = std::chars_format::fixed;
    if (p.kind == 'e' || p.kind == 'E') {
        shape = std::chars_format::scientific;
    } else if (p.kind == 'g' || p.kind == 'G') {
        shape = std::chars_format::general;
    }
    const auto end = std::to_chars(letters.data(), letters.data() + letters.size(), value, shape,
                                   p.precision.value_or(kUsualPrecision));
    if (end.ec != std::errc()) {
        throw std::runtime_error("The game formats a number with too many digits");
    }
    std::string digits(letters.data(), end.ptr);
    const bool negative = digits.starts_with('-');
    digits.erase(0, negative ? 1 : 0);
    const bool capital = p.kind == 'E' || p.kind == 'G';
    return {sign_of(p, negative), capital ? upper(std::move(digits)) : std::move(digits)};
}

/** The text that an argument points at. A precision cuts it. */
Value text_value(const GuestCall &call, const Place &p, uint32_t address) {
    const uint32_t letters = p.precision ? static_cast<uint32_t>(*p.precision) : kTextBytes;
    return {"", address ? call.text(address, letters) : std::string("(null)").substr(0, letters),
            false};
}

/** Tells whether the kind of a place is one of some letters. */
bool is_kind(const Place &p, std::string_view kinds) {
    return p.kind != 0 && kinds.find(p.kind) != std::string_view::npos;
}
constexpr std::string_view kSignedKinds = "di", kUnsignedKinds = "uoxXp", kFloatKinds = "feEgG";

/** Turns the next argument into the letters of a place. */
Value value_of(const GuestCall &call, const Place &p, Arguments &arguments) {
    if (p.kind == '%') {
        return {"", "%", false};
    }
    const uint64_t bits = arguments.next();
    if (is_kind(p, kSignedKinds)) {
        return signed_value(p, bits);
    }
    if (is_kind(p, kUnsignedKinds)) {
        return unsigned_value(p, bits);
    }
    if (is_kind(p, kFloatKinds)) {
        return float_value(p, bits);
    }
    if (p.kind == 's') {
        return text_value(call, p, static_cast<uint32_t>(bits));
    }
    if (p.kind == 'c') {
        return {"", std::string(1, static_cast<char>(bits)), false};
    }
    throw std::runtime_error(std::string("The game formats a text with an unknown place: ") +
                             p.kind);
}

/** Fills a value up to the width of its place. */
std::string filled(const Place &p, const Value &value) {
    const size_t letters = value.sign.size() + value.digits.size();
    const size_t missing = p.width > letters ? p.width - letters : 0;
    if (p.left) {
        return value.sign + value.digits + std::string(missing, ' ');
    }
    // A precision says how many digits a whole number has, so no zeros fill its place then.
    const bool counted = p.precision && !is_kind(p, kFloatKinds);
    const bool zeros = p.zeros && value.number;
    if (zeros && !counted) {
        return value.sign + std::string(missing, '0') + value.digits;
    }
    return std::string(missing, ' ') + value.sign + value.digits;
}
} // namespace

/** Formats a text into the shared buffer of the game and returns it. */
void MiscUnit::vafmt() {
    const std::string source = text(arg(0), PS2_RAM_SIZE);
    Format format(source);
    Arguments arguments(*this);
    std::string made;
    while (!format.ended()) {
        const char c = format.letter();
        if (c == '%') {
            const Place p = format.place(arguments);
            made += filled(p, value_of(*this, p, arguments));
        } else {
            made += c;
        }
    }
    if (made.size() >= kTextBytes) {
        throw std::runtime_error("The game formats a text that is longer than its buffer");
    }
    std::memcpy(memory<char>(globals.vafmtText, kTextBytes), made.c_str(), made.size() + 1);
    result(globals.vafmtText);
}

/** Returns the exponent of the power of two that holds a number. */
void MiscUnit::PowerOf2() {
    result(util_PowerOf2(arg(0)));
}

/** Lists the items from the largest key down. */
void MiscUnit::bubbleSort() {
    int n = static_cast<int32_t>(arg(2));
    if (n <= 0) {
        return;
    }
    const auto count = static_cast<uint32_t>(n);
    auto out = memory<uint32_t>(arg(1), count);
    dfs_bubbleSort(memory<int32_t>(arg(0), 2 * count), out, n, arg(0));
}
