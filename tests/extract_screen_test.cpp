// SPDX-License-Identifier: GPL-3.0-or-later
// The extraction screen of the game on a made up disc: the look it swaps to, the lines under its
// bar, its pixels, the press that dismisses it and what it reads from the disc.
#include "boot/extract_assets.h"
#include "boot/extract_view.h"
#include "dfs_check.h"
#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <vector>
extern "C" {
#include <motech/font.h>
}

namespace {
using dfs::intake::Canvas;
using dfs::intake::GameFont;

/** The size the screen is drawn at. */
constexpr int kWide = 640, kHigh = 360;

int g_whooshes = 0;

constexpr const char *kRelease = "0.1.0-unstable.7";

void count_whoosh(void *) {
    ++g_whooshes;
}

MoTechExtractScreen screen_at_the_fonts() {
    MoTechExtractScreen screen{};
    CHECK(motech_extract_screen_init(&screen, 1, {count_whoosh, nullptr}, kRelease) == MOTECH_OK);
    return screen;
}

MoTechExtractScreen screen_with_the_disc() {
    MoTechExtractScreen screen = screen_at_the_fonts();
    const MoTechExtractTheme theme = dfs::intake::game_theme();
    CHECK(motech_extract_screen_fonts_ready(&screen, &theme) == MOTECH_OK);
    CHECK(motech_extract_screen_advance(&screen, MOTECH_EXTRACT_PAUSE_SECONDS) == MOTECH_OK);
    CHECK(motech_extract_screen_add_rom(&screen, "TimeSplitters (USA)") == MOTECH_OK);
    return screen;
}

MoTechExtractFrame frame_of(const MoTechExtractScreen &screen) {
    MoTechExtractFrame frame{};
    CHECK(motech_extract_screen_frame(&screen, kWide, kHigh, &frame) == MOTECH_OK);
    return frame;
}

bool shows(const MoTechExtractFrame &frame, std::string_view text) {
    for (size_t i = 0; i < frame.line_count; ++i) {
        if (std::string_view(frame.lines[i].text).find(text) != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

/** The line of a frame that holds exactly a text. */
const MoTechExtractLine &line_of(const MoTechExtractFrame &frame, std::string_view text) {
    for (size_t i = 0; i < frame.line_count; ++i) {
        if (std::string_view(frame.lines[i].text) == text) {
            return frame.lines[i];
        }
    }
    CHECK(!"the frame has the line");
    return frame.lines[0];
}

/** A font whose every letter is a solid block of 4 by 8 texels. */
GameFont block_font() {
    GameFont font;
    font.sheet = {4, 8, std::vector<uint32_t>(32, 0xffffffffu)};
    for (auto &letter : font.letters.letters) {
        letter = {0, 0, 4, 8, 0, 1, 0, 0};
    }
    return font;
}

Canvas drawn(const MoTechExtractScreen &screen, const GameFont *font) {
    Canvas canvas{kWide, kHigh, {}};
    dfs::intake::paint(frame_of(screen), font, canvas);
    return canvas;
}

uint32_t pixel(const Canvas &canvas, float x, float y) {
    return canvas.pixels[static_cast<size_t>(y) * kWide + static_cast<size_t>(x)];
}

/** Tells whether every pixel of a canvas is black, white or grey. */
bool is_monochrome(const Canvas &canvas) {
    return std::all_of(canvas.pixels.begin(), canvas.pixels.end(), [](uint32_t p) {
        const uint32_t red = p & 0xffu;
        return ((p >> 8) & 0xffu) == red && ((p >> 16) & 0xffu) == red;
    });
}

void the_font_swaps_after_the_pause_and_the_bar_stays_white() {
    MoTechExtractScreen screen = screen_at_the_fonts();
    const MoTechExtractTheme theme = dfs::intake::game_theme();
    CHECK(motech_extract_screen_fonts_ready(&screen, &theme) == MOTECH_OK);
    CHECK(motech_extract_screen_advance(&screen, 0.49) == MOTECH_OK);
    MoTechExtractFrame frame = frame_of(screen);
    CHECK(frame.font == MOTECH_EXTRACT_BUILTIN_FONT && frame.fill_color.r == 1.0f);
    CHECK(motech_extract_screen_advance(&screen, 0.01) == MOTECH_OK);
    frame = frame_of(screen);
    CHECK(frame.font == dfs::intake::kGameFontId && frame.fill_color.g == 1.0f);
    CHECK(!shows(frame, "font"));
}

bool same_box(const MoTechRect &a, const MoTechRect &b) {
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

/** Tells whether two frames place every part alike, whatever their fonts. */
bool same_geometry(const MoTechExtractFrame &a, const MoTechExtractFrame &b) {
    bool same =
        same_box(a.track, b.track) && same_box(a.fill, b.fill) && a.line_count == b.line_count;
    for (size_t i = 0; same && i < a.line_count; ++i) {
        const MoTechExtractLine &one = a.lines[i], &other = b.lines[i];
        same = one.x == other.x && one.baseline_y == other.baseline_y && one.size == other.size &&
               one.align == other.align && one.checked == other.checked;
    }
    for (size_t i = 0; same && i < MOTECH_EXTRACT_WORDMARK_PARTS; ++i) {
        same = same_box(a.wordmark[i].dst, b.wordmark[i].dst);
    }
    return same;
}

/** Tells whether two canvases are alike on every row of the bar. */
bool same_bar(const Canvas &a, const Canvas &b, const MoTechRect &track) {
    const auto from = static_cast<std::ptrdiff_t>(static_cast<size_t>(track.y) * kWide);
    const auto to = static_cast<std::ptrdiff_t>(static_cast<size_t>(track.y + track.h) * kWide);
    return std::equal(a.pixels.begin() + from, a.pixels.begin() + to, b.pixels.begin() + from);
}

void the_font_swap_moves_and_resizes_nothing() {
    MoTechExtractScreen screen = screen_at_the_fonts();
    CHECK(motech_extract_screen_add_rom(&screen, "TimeSplitters (USA)") == MOTECH_OK);
    screen.fraction = 0.5f;
    const MoTechExtractFrame before = frame_of(screen);
    const Canvas built_in = drawn(screen, nullptr);
    const MoTechExtractTheme theme = dfs::intake::game_theme();
    CHECK(motech_extract_screen_fonts_ready(&screen, &theme) == MOTECH_OK);
    CHECK(same_geometry(before, frame_of(screen)));
    CHECK(motech_extract_screen_advance(&screen, MOTECH_EXTRACT_PAUSE_SECONDS) == MOTECH_OK);
    const MoTechExtractFrame after = frame_of(screen);
    CHECK(after.font == dfs::intake::kGameFontId && before.font != after.font);
    CHECK(same_geometry(before, after));
    const GameFont font = block_font();
    CHECK(same_bar(built_in, drawn(screen, &font), before.track));
}

void every_report_writes_a_plain_line_under_the_bar() {
    MoTechExtractScreen screen = screen_with_the_disc();
    const installer::Report unpacking{"PAK/MISC.PAK", 1, 3, 0.5f};
    const MoTechExtractProgress progress = dfs::intake::to_progress(unpacking);
    CHECK(motech_extract_screen_progress(&screen, &progress) == MOTECH_OK);
    CHECK(shows(frame_of(screen), "Unpacking PAK/MISC.PAK  (1 / 3)"));
}

/** A phone turned to portrait and back keeps the sizes of the bar and lays it on the new width. */
void a_turned_screen_keeps_its_sizes_and_stays_on_the_surface() {
    const MoTechExtractScreen screen = screen_with_the_disc();
    const MoTechExtractFrame wide = frame_of(screen);
    MoTechExtractFrame tall{};
    CHECK(motech_extract_screen_frame(&screen, kHigh, kWide, &tall) == MOTECH_OK);
    CHECK(tall.track.h == wide.track.h);
    CHECK(tall.track.x >= 0.0f && tall.track.x + tall.track.w <= kHigh);
    CHECK(tall.track.y > kHigh && tall.track.y + tall.track.h <= kWide);
    const MoTechExtractFrame back = frame_of(screen);
    CHECK(back.track.y == wide.track.y && back.track.w == wide.track.w);
}

void the_built_in_picture_is_black_with_a_white_bar_and_the_wordmark_top_right() {
    const MoTechExtractScreen screen = screen_at_the_fonts();
    MoTechExtractScreen moving = screen;
    moving.fraction = 0.5f;
    const Canvas canvas = drawn(moving, nullptr);
    const MoTechExtractFrame frame = frame_of(moving);
    CHECK(pixel(canvas, 0, 0) == 0xff000000u && pixel(canvas, kWide - 1, 0) == 0xff000000u);
    CHECK(pixel(canvas, frame.fill.x + frame.fill.w / 2, frame.fill.y + frame.fill.h / 2) ==
          0xffffffffu);
    const MoTechRect mark = frame.wordmark[1].dst;
    bool inked = false;
    for (int x = static_cast<int>(mark.x); x < static_cast<int>(mark.x + mark.w); ++x) {
        inked = inked || pixel(canvas, static_cast<float>(x), mark.y + mark.h / 2) != 0xff000000u;
    }
    CHECK(inked);
    CHECK(mark.x > kWide / 2.0f && mark.y + mark.h < kHigh / 4.0f);
    CHECK(is_monochrome(canvas));
}

void the_game_picture_writes_in_the_font_of_the_disc_in_white() {
    MoTechExtractScreen screen = screen_with_the_disc();
    const MoTechExtractSummary summary{318, 48 * 1024 * 1024, 1.9};
    CHECK(motech_extract_screen_complete(&screen, &summary) == MOTECH_OK);
    const GameFont font = block_font();
    const Canvas canvas = drawn(screen, &font);
    const MoTechExtractFrame frame = frame_of(screen);
    CHECK(shows(frame, "Press any button") && shows(frame, "Complete. 318 assets"));
    const MoTechExtractLine &prompt = line_of(frame, "Press any button");
    bool white = false;
    for (int dx = -20; dx <= 20; ++dx) {
        white = white || pixel(canvas, prompt.x + static_cast<float>(dx), prompt.baseline_y - 2) ==
                             0xffffffffu;
    }
    CHECK(white);
    CHECK(is_monochrome(canvas));
    bool refused = false;
    try {
        (void)drawn(screen, nullptr);
    } catch (const std::logic_error &) {
        refused = true;
    }
    CHECK(refused);
}

void a_space_is_never_drawn() {
    MoTechExtractScreen screen = screen_with_the_disc();
    const MoTechExtractSummary summary{1, 1, 0};
    CHECK(motech_extract_screen_complete(&screen, &summary) == MOTECH_OK);
    // Only the space has ink, and the H that the size of a line is taken from, which no line holds.
    GameFont font = block_font();
    for (size_t at = 1; at < font.letters.letters.size(); ++at) {
        if (at != 'H' - ' ') {
            font.letters.letters[at].height = 0;
        }
    }
    const Canvas canvas = drawn(screen, &font);
    const MoTechExtractFrame frame = frame_of(screen);
    const MoTechExtractLine &prompt = line_of(frame, "Press any button");
    for (int dx = -60; dx <= 60; ++dx) {
        CHECK(pixel(canvas, prompt.x + static_cast<float>(dx), prompt.baseline_y - 2) ==
              0xff000000u);
    }
}

/** The frame holds the rows, the status, the prompt, POWERED BY and the release, all drawn. */
void every_line_of_the_frame_is_drawn_to_the_last() {
    MoTechExtractScreen screen = screen_with_the_disc();
    const MoTechExtractSummary summary{1, 1, 0};
    CHECK(motech_extract_screen_complete(&screen, &summary) == MOTECH_OK);
    const MoTechExtractFrame frame = frame_of(screen);
    CHECK(frame.line_count == 5);
    const MoTechExtractLine &release = line_of(frame, kRelease);
    CHECK(release.align == MOTECH_EXTRACT_ALIGN_LEFT);
    CHECK(release.x < kWide / 4.0f && release.baseline_y < kHigh / 4.0f);
    const MoTechExtractLine &label = line_of(frame, "POWERED BY");
    CHECK(label.x > kWide / 2.0f && label.baseline_y < kHigh / 4.0f);
    CHECK(label.align == MOTECH_EXTRACT_ALIGN_RIGHT);
    const GameFont font = block_font();
    const Canvas canvas = drawn(screen, &font);
    bool inked = false;
    for (int dx = -20; dx < 0; ++dx) {
        inked = inked || pixel(canvas, label.x + static_cast<float>(dx), label.baseline_y - 2) !=
                             0xff000000u;
    }
    CHECK(inked);
    // A right aligned line ends on its x.
    CHECK(pixel(canvas, label.x + 1.5f, label.baseline_y - 2) == 0xff000000u);
}

/** Tells whether the right half of the check mark of a line has ink. No text reaches it. */
bool shows_check(const Canvas &canvas, const MoTechExtractLine &line, float text_width) {
    MoTechExtractPlacement place{};
    CHECK(motech_extract_line_place(&line, text_width, &place) == MOTECH_OK);
    const MoTechFontQuad &check = place.check;
    bool inked = false;
    for (float y = check.y0; y < check.y1; y += 1.0f) {
        for (float x = (check.x0 + check.x1) / 2; x < check.x1; x += 1.0f) {
            inked = inked || pixel(canvas, x, y) != 0xff000000u;
        }
    }
    return inked;
}

void a_finished_row_ends_with_a_check_mark_in_both_fonts() {
    MoTechExtractScreen screen{};
    CHECK(motech_extract_screen_init(&screen, 2, {count_whoosh, nullptr}, kRelease) == MOTECH_OK);
    CHECK(motech_extract_screen_add_rom(&screen, "TimeSplitters (USA)") == MOTECH_OK);
    // The next ROM finishes the row above it, here still before the font swap.
    CHECK(motech_extract_screen_add_rom(&screen, "TimeSplitters 2 (USA)") == MOTECH_OK);
    MoTechExtractFrame frame = frame_of(screen);
    CHECK(frame.font == MOTECH_EXTRACT_BUILTIN_FONT);
    const MoTechExtractLine &plain = line_of(frame, "Extracting TimeSplitters (USA)");
    CHECK(plain.checked);
    float width = 0;
    CHECK(motech_font_measure(plain.text, plain.size, &width) == MOTECH_OK);
    CHECK(shows_check(drawn(screen, nullptr), plain, width));

    const MoTechExtractTheme theme = dfs::intake::game_theme();
    CHECK(motech_extract_screen_fonts_ready(&screen, &theme) == MOTECH_OK);
    CHECK(motech_extract_screen_advance(&screen, MOTECH_EXTRACT_PAUSE_SECONDS) == MOTECH_OK);
    frame = frame_of(screen);
    const MoTechExtractLine &swapped = line_of(frame, "Extracting TimeSplitters (USA)");
    // A font with no ink leaves the check mark, which comes from the built in atlas. Without a
    // bearing each letter advances 4 texels. Its capitals are 8 high, drawn at 0.7 of the size.
    GameFont blank = block_font();
    blank.sheet.texels.assign(blank.sheet.texels.size(), 0);
    for (auto &letter : blank.letters.letters) {
        letter.bearing = 0;
    }
    const float across = 0.7f * swapped.size / (8.0f * dfs::sys::kMenuLine);
    const auto texels = static_cast<float>(std::strlen(swapped.text) * 4);
    CHECK(shows_check(drawn(screen, &blank), swapped, texels * across));
}

void only_the_press_of_a_button_counts() {
    SDL_Event event{};
    event.type = SDL_EVENT_KEY_DOWN;
    CHECK(dfs::intake::is_press(event));
    event.key.repeat = true;
    CHECK(!dfs::intake::is_press(event));
    for (const uint32_t type :
         {SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_GAMEPAD_BUTTON_DOWN, SDL_EVENT_FINGER_DOWN}) {
        event = {};
        event.type = type;
        CHECK(dfs::intake::is_press(event));
    }
    for (const uint32_t type :
         {SDL_EVENT_MOUSE_MOTION, SDL_EVENT_KEY_UP, SDL_EVENT_GAMEPAD_AXIS_MOTION}) {
        event = {};
        event.type = type;
        CHECK(!dfs::intake::is_press(event));
    }
}

void a_press_on_the_finished_screen_plays_the_sweep_once_and_dismisses() {
    g_whooshes = 0;
    MoTechExtractScreen screen = screen_with_the_disc();
    CHECK(motech_extract_screen_press(&screen) == MOTECH_EXTRACT_PRESS_NONE && g_whooshes == 0);
    const MoTechExtractSummary summary{1, 1, 0};
    CHECK(motech_extract_screen_complete(&screen, &summary) == MOTECH_OK);
    CHECK(motech_extract_screen_press(&screen) == MOTECH_EXTRACT_PRESS_CONTINUE && g_whooshes == 1);
    CHECK(screen.phase == MOTECH_EXTRACT_DISMISSED);
    CHECK(motech_extract_screen_press(&screen) == MOTECH_EXTRACT_PRESS_NONE && g_whooshes == 1);
    const GameFont font = block_font();
    const Canvas canvas = drawn(screen, &font);
    CHECK(std::all_of(canvas.pixels.begin(), canvas.pixels.end(),
                      [](uint32_t p) { return p == 0xff000000u; }));
}

/** A program that holds the letter tables, the sound table and the name of a sound. */
struct FakeProgram {
    static constexpr uint32_t kFonts = 0x1000, kGlyphs = 0x2000, kSpacing = 0x3000, kPairs = 0x4000,
                              kSounds = 0x10000, kName = 0x20000;
    std::vector<uint8_t> memory = std::vector<uint8_t>(0x30000, 0);

    void put(uint32_t at, uint32_t value) {
        std::memcpy(&memory[at], &value, sizeof value);
    }

    FakeProgram() {
        for (uint32_t face = 0; face < 3; ++face) {
            put(kFonts + face * 24, kGlyphs);
            put(kFonts + face * 24 + 4, kSpacing);
            put(kFonts + face * 24 + 8, kPairs);
        }
        put(kSounds + 143 * 36 + 4, kName);
    }

    dfs::intake::DiscProgram program() {
        return {[this](uint32_t address, uint32_t size) {
                    return std::span<const uint8_t>(memory).subspan(address, size);
                },
                [](uint32_t address) {
                    CHECK(address == kName);
                    return std::string("host0:sfx/sweep.vag");
                }};
    }
};

void the_font_and_the_sweep_are_read_from_the_disc() {
    FakeProgram fake;
    const std::string header = "Q6\n4 4\n255\n";
    std::vector<uint8_t> texture(header.begin(), header.end());
    texture.resize(header.size() + 4 * 4 * 4, 0x40);
    std::vector<std::string> asked;
    const df::level::TextureReader textures = [&](std::string_view name) {
        asked.emplace_back(name);
        return texture;
    };
    const df::level::Sound sweep{22050, std::vector<int16_t>(56, 1000), std::nullopt};
    const auto assets =
        dfs::intake::read_disc_assets(fake.program(), {FakeProgram::kFonts, FakeProgram::kSounds},
                                      textures, [&](const std::string &name) {
                                          asked.push_back(name);
                                          return df::level::write_vag(sweep);
                                      });
    CHECK((asked == std::vector<std::string>{"textures/misc/font07.qpm", "sfx/sweep.vag"}));
    CHECK(assets.font.sheet.width == 4 && assets.font.sheet.height == 4);
    CHECK(assets.whoosh.rate == 22050 && assets.whoosh.samples.size() >= 56);
}

void an_edition_the_game_does_not_have_is_refused() {
    CHECK(dfs::intake::disc_addresses("eu").sounds == 0x0031e500);
    bool refused = false;
    try {
        (void)dfs::intake::disc_addresses("us-9.9");
    } catch (const std::runtime_error &) {
        refused = true;
    }
    CHECK(refused);
}

} // namespace

int main() {
    test_begin();
    the_font_swaps_after_the_pause_and_the_bar_stays_white();
    the_font_swap_moves_and_resizes_nothing();
    a_turned_screen_keeps_its_sizes_and_stays_on_the_surface();
    every_report_writes_a_plain_line_under_the_bar();
    the_built_in_picture_is_black_with_a_white_bar_and_the_wordmark_top_right();
    the_game_picture_writes_in_the_font_of_the_disc_in_white();
    a_space_is_never_drawn();
    every_line_of_the_frame_is_drawn_to_the_last();
    a_finished_row_ends_with_a_check_mark_in_both_fonts();
    only_the_press_of_a_button_counts();
    a_press_on_the_finished_screen_plays_the_sweep_once_and_dismisses();
    the_font_and_the_sweep_are_read_from_the_disc();
    an_edition_the_game_does_not_have_is_refused();
    return test_finish();
}
