// SPDX-License-Identifier: GPL-3.0-or-later
// The window of the game data intake: the system file dialog, the MoTech extraction screen and a
// message box.
#include "df_elf.h"
#include "disc.h"
#include "extract_assets.h"
#include "extract_view.h"
#include "intake.h"
#include "level/p4ck.h"
#include "sys/sys_report.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <vector>
extern "C" {
#include <motech/extract_packs.h>
}

namespace dfs::intake {
namespace {
namespace fs = std::filesystem;

constexpr const char *kTitle = "DutyFree2000";
/** The size the window opens with. */
constexpr int kWidth = 1280, kHeight = 720;
/** How long one wait for an event of the file dialog lasts, in milliseconds. */
constexpr int kWaitMs = 100;
/** The wait between two pictures of a moving screen, in milliseconds. */
constexpr int kFrameMs = 16;
/** How long the size of a new window must hold before its first picture, in nanoseconds. */
constexpr uint64_t kQuietNs = 250'000'000;
/** The longest a new window is given to reach its size, in nanoseconds. */
constexpr uint64_t kMostSettleNs = 2'000'000'000;
/** The nanoseconds of a second. */
constexpr double kSecondNs = 1e9;
/** The rows of a screen that repairs: the lost pack, the disc and the disc it keeps. */
constexpr size_t kRepairRows = 3;
/** The bytes of a kibibyte and of a mebibyte. */
constexpr size_t kBytesPerKiB = 1024;
constexpr size_t kBytesPerMiB = kBytesPerKiB * kBytesPerKiB;
/** The most mebibytes of a sound of the disc. */
constexpr size_t kMostSoundMiB = 4;
constexpr size_t kMostSoundBytes = kMostSoundMiB * kBytesPerMiB;

/** What the file dialog answered. The callback may run on another thread. */
struct Picked {
    std::atomic<bool> done{false};
    std::optional<std::filesystem::path> path;
    std::string error;
};

/** Records the answer of the file dialog. */
void SDLCALL on_picked(void *userdata, const char *const *files, int) {
    auto &picked = *static_cast<Picked *>(userdata);
    if (!files) {
        picked.error = SDL_GetError();
    } else if (*files) {
        picked.path = std::filesystem::path(reinterpret_cast<const char8_t *>(*files));
    }
    picked.done = true;
}

/** Starts the video system of SDL, or throws. */
void start_video() {
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        throw std::runtime_error(std::string("Cannot open a window: ") + SDL_GetError());
    }
}

/** Reads the font and the sweep sound from a disc image. */
DiscAssets load_assets(const fs::path &path, const std::string &edition) {
    installer::DiscImage image(path);
    const auto contents = image.disc.identify();
    const df::Elf elf({contents.elf.begin(), contents.elf.end()});
    const auto reader = [&image](installer::Entry pack) -> df::p4ck::Reader {
        return [&image, pack](size_t offset, size_t size) {
            const std::string bytes = image.disc.range(pack, offset, size);
            return std::vector<uint8_t>(bytes.begin(), bytes.end());
        };
    };
    const installer::Entry front = contents.packs.at("MISC.PAK");
    const PackFiles files = [&](const std::string &name) {
        for (const auto &[pack_name, pack] : contents.packs) {
            if (!pack_name.ends_with(".PAK")) {
                continue;
            }
            const auto read = reader(pack);
            const auto entries = df::p4ck::directory(read, pack.size);
            const auto held = std::any_of(entries.begin(), entries.end(),
                                          [&name](const auto &e) { return e.name == name; });
            if (held) {
                return df::p4ck::file(read, entries, name, kMostSoundBytes);
            }
        }
        throw std::runtime_error("The disc has no " + name);
    };
    const DiscProgram program{
        [&elf](uint32_t address, uint32_t size) { return elf.view(address, size); },
        [&elf](uint32_t address) { return elf.string_at(address); }};
    return read_disc_assets(program, disc_addresses(edition),
                            df::level::pack_textures(reader(front), front.size), files);
}

/** The name of an edition as the list of the screen shows it. */
const char *edition_name(const std::string &edition) {
    for (const auto &version : installer::versions) {
        if (edition == version.key) {
            return version.name;
        }
    }
    throw std::runtime_error("No screen is known for the edition " + edition);
}

/** Throws when a call of the screen refuses. */
void must(int status) {
    if (status != MOTECH_OK) {
        throw std::logic_error(std::string("The extraction screen refused: ") +
                               motech_status_name(status));
    }
}

/** The open extraction screen with its window, its sound and what it read from the disc. */
class Screen {
  public:
    /** Opens the window on a screen with a place for that many rows, or throws. */
    explicit Screen(size_t rows) {
        must(motech_extract_screen_init(&model_, rows, {&Screen::whoosh, this}, DF_APP_VERSION));
        start_video();
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD | SDL_INIT_AUDIO)) {
            dfs_write_text(stderr, "DutyFree2000: no gamepad or sound on the screen: %s\n",
                           SDL_GetError());
        }
        if (!SDL_CreateWindowAndRenderer(kTitle, kWidth, kHeight, SDL_WINDOW_RESIZABLE, &window_,
                                         &renderer_)) {
            const std::string reason = SDL_GetError();
            SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_AUDIO);
            throw std::runtime_error("Cannot open a window: " + reason);
        }
    }
    Screen(const Screen &) = delete;
    Screen &operator=(const Screen &) = delete;
    ~Screen() {
        SDL_DestroyTexture(texture_);
        SDL_DestroyRenderer(renderer_);
        SDL_DestroyWindow(window_);
        SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD);
        // A dismissed screen leaves its sweep playing over the game. SDL_Quit closes the stream.
        if (model_.phase != MOTECH_EXTRACT_DISMISSED) {
            SDL_DestroyAudioStream(audio_);
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
        }
    }

    /** Lists the disc, finds the fonts and waits the pause. False when closed. */
    bool begin(const fs::path &disc, const std::string &edition, const Failure *lost) {
        if (lost) {
            const auto items = item_names(*lost);
            const MoTechExtractFailure again = shown(*lost, items);
            must(motech_extract_screen_add_repair(&model_, &again));
            kept_ = plain(disc.filename().string());
        }
        must(motech_extract_screen_add_rom(&model_, edition_name(edition)));
        settle();
        draw();
        assets_ = load_assets(disc, edition);
        open_sound();
        const MoTechExtractTheme theme = game_theme();
        must(motech_extract_screen_fonts_ready(&model_, &theme));
        last_ = SDL_GetTicksNS();
        while (model_.phase == MOTECH_EXTRACT_PAUSE) {
            if (!step()) {
                return false;
            }
            SDL_Delay(kFrameMs);
        }
        return step();
    }

    /** Shows a report. False when closed. */
    bool report(const installer::Report &report) {
        const MoTechExtractProgress progress = to_progress(report);
        must(motech_extract_screen_progress(&model_, &progress));
        return step();
    }

    /** Shows the end and waits for a press. False when closed. */
    bool finish(const installer::Extracted &made, double seconds) {
        const MoTechExtractSummary summary{made.assets, made.bytes, seconds};
        if (!kept_.empty()) {
            must(motech_extract_screen_add_kept(&model_, kept_.c_str()));
        }
        must(motech_extract_screen_complete(&model_, &summary));
        return await_press() == MOTECH_EXTRACT_PRESS_CONTINUE;
    }

    /** Lists the failed packs and waits for a press. True when the game goes on. */
    bool stop(const std::vector<Failure> &failed) {
        for (const Failure &failure : failed) {
            const auto items = item_names(failure);
            const MoTechExtractFailure row = shown(failure, items);
            must(motech_extract_screen_add_failure(&model_, &row));
        }
        must(motech_extract_screen_stop(&model_));
        settle();
        last_ = SDL_GetTicksNS();
        draw();
        return await_press() == MOTECH_EXTRACT_PRESS_CONTINUE;
    }

  private:
    /** The paths a failure names, as a row of the screen takes them. */
    static std::vector<const char *> item_names(const Failure &failure) {
        std::vector<const char *> items;
        for (size_t i = 0; i < failure.result.item_count; ++i) {
            items.push_back(failure.result.items[i]);
        }
        return items;
    }

    /** A failed pack as the screen shows it. It points into the failure and the items. */
    static MoTechExtractFailure shown(const Failure &failure,
                                      const std::vector<const char *> &items) {
        const MoTechPackResult &result = failure.result;
        MoTechExtractFault fault = MOTECH_EXTRACT_FAULT_FILES;
        if (result.whole) {
            fault = result.status == MOTECH_ERR_NOT_FOUND ? MOTECH_EXTRACT_FAULT_PACK_MISSING
                                                          : MOTECH_EXTRACT_FAULT_PACK_CORRUPT;
        }
        const char *rom =
            failure.essential && !result.rom_found ? "TimeSplitters disc image" : nullptr;
        constexpr const char *kFaultWords = nullptr; // the audit keeps no words of a reader
        return {failure.pack.c_str(),
                result.missing,
                result.corrupt,
                items.data(),
                items.size(),
                rom,
                fault,
                kFaultWords,
                failure.essential};
    }

    /** A file name in printable ASCII, which a row of the screen holds. */
    static std::string plain(std::string name) {
        std::replace_if(name.begin(), name.end(), [](char c) { return c < ' ' || c > '~'; }, '?');
        return name;
    }

    /** Waits for a press and says what it did. PRESS_NONE when the player closed the window. */
    MoTechExtractPress await_press() {
        // A press made while the disc was read does not dismiss a screen nobody has seen.
        SDL_PumpEvents();
        SDL_FlushEvents(SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP);
        SDL_FlushEvents(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP);
        SDL_FlushEvents(SDL_EVENT_GAMEPAD_BUTTON_DOWN, SDL_EVENT_GAMEPAD_BUTTON_UP);
        SDL_FlushEvents(SDL_EVENT_FINGER_DOWN, SDL_EVENT_FINGER_UP);
        while (model_.phase != MOTECH_EXTRACT_DISMISSED) {
            if (!step()) {
                return MOTECH_EXTRACT_PRESS_NONE;
            }
            SDL_Delay(kFrameMs);
        }
        return press_;
    }

    /** Plays the sweep sound of the disc. */
    static void whoosh(void *user) {
        auto &screen = *static_cast<Screen *>(user);
        if (!screen.audio_) {
            return;
        }
        const auto &samples = screen.assets_.whoosh.samples;
        const auto bytes = static_cast<int>(samples.size() * sizeof samples.front());
        if (!SDL_PutAudioStreamData(screen.audio_, samples.data(), bytes) ||
            !SDL_FlushAudioStream(screen.audio_) || !SDL_ResumeAudioStreamDevice(screen.audio_)) {
            dfs_write_text(stderr, "DutyFree2000: the screen sound did not play: %s\n",
                           SDL_GetError());
        }
    }

    /** Opens the sound device at the rate of the sweep. A machine without one stays silent. */
    void open_sound() {
        const SDL_AudioSpec spec{SDL_AUDIO_S16, 1, static_cast<int>(assets_.whoosh.rate)};
        audio_ =
            SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (!audio_) {
            dfs_write_text(stderr, "DutyFree2000: no sound device for the screen: %s\n",
                           SDL_GetError());
        }
    }

    /**
     * Shows the window in black and pumps its events until the compositor leaves its size alone,
     * so the bar never changes size after its first picture. The events stay queued for step().
     */
    void settle() {
        // A compositor may size a window only once it shows a picture.
        if (!SDL_SetRenderDrawColor(renderer_, 0, 0, 0, SDL_ALPHA_OPAQUE) ||
            !SDL_RenderClear(renderer_) || !SDL_RenderPresent(renderer_)) {
            throw std::runtime_error(std::string("Cannot draw the screen: ") + SDL_GetError());
        }
        if (!SDL_SyncWindow(window_)) {
            dfs_write_text(stderr, "DutyFree2000: the screen window is slow to settle: %s\n",
                           SDL_GetError());
        }
        int width = 0, height = 0;
        const uint64_t start = SDL_GetTicksNS();
        uint64_t changed = start;
        for (uint64_t now = start; now - changed < kQuietNs && now - start < kMostSettleNs;
             now = SDL_GetTicksNS()) {
            SDL_PumpEvents();
            int wide = 0, high = 0;
            const bool read = SDL_GetRenderOutputSize(renderer_, &wide, &high);
            const bool resized = wide != width || high != height;
            if (read && resized) {
                width = wide;
                height = high;
                changed = now;
            }
            SDL_Delay(kFrameMs);
        }
    }

    /** Takes the events, moves the screen on and draws it. False when the player closed it. */
    bool step() {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                return false;
            }
            if (event.type == SDL_EVENT_GAMEPAD_ADDED) {
                // The subsystem closes its gamepads when it quits.
                (void)SDL_OpenGamepad(event.gdevice.which);
            }
            if (is_press(event)) {
                const MoTechExtractPress press = motech_extract_screen_press(&model_);
                press_ = press == MOTECH_EXTRACT_PRESS_NONE ? press_ : press;
            }
        }
        const uint64_t now = SDL_GetTicksNS();
        must(motech_extract_screen_advance(&model_, static_cast<double>(now - last_) / kSecondNs));
        last_ = now;
        draw();
        return true;
    }

    /** Draws the screen at the size of the window. */
    void draw() {
        int width = 0, height = 0;
        if (!SDL_GetRenderOutputSize(renderer_, &width, &height) || width <= 0 || height <= 0) {
            return;
        }
        if (!texture_ || width != canvas_.width || height != canvas_.height) {
            SDL_DestroyTexture(texture_);
            texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32,
                                         SDL_TEXTUREACCESS_STREAMING, width, height);
            if (!texture_) {
                throw std::runtime_error(std::string("Cannot draw the screen: ") + SDL_GetError());
            }
            canvas_.width = width;
            canvas_.height = height;
        }
        MoTechExtractFrame frame{};
        must(motech_extract_screen_frame(&model_, static_cast<float>(width),
                                         static_cast<float>(height), &frame));
        paint(frame, &assets_.font, canvas_);
        SDL_UpdateTexture(texture_, nullptr, canvas_.pixels.data(),
                          width * static_cast<int>(sizeof canvas_.pixels.front()));
        SDL_RenderTexture(renderer_, texture_, nullptr, nullptr);
        SDL_RenderPresent(renderer_);
    }

    MoTechExtractScreen model_{};
    MoTechExtractPress press_ = MOTECH_EXTRACT_PRESS_NONE;
    std::string kept_; // The disc a repair keeps, as the screen names it.
    DiscAssets assets_;
    Canvas canvas_;
    SDL_Window *window_ = nullptr;
    SDL_Renderer *renderer_ = nullptr;
    SDL_Texture *texture_ = nullptr;
    SDL_AudioStream *audio_ = nullptr;
    uint64_t last_ = 0;
};

/** The screen, open from the start of an extraction to its end. */
std::unique_ptr<Screen> g_screen;
} // namespace

/** Asks the player for a disc image. Empty when they cancel. Throws when no window opens. */
std::optional<std::filesystem::path> pick_disc() {
    static constexpr SDL_DialogFileFilter kFilter{"TimeSplitters disc image", "chd;iso;bin"};
    start_video();
    Picked picked;
    SDL_ShowOpenFileDialog(on_picked, &picked, nullptr, &kFilter, 1, nullptr, false);
    while (!picked.done) {
        SDL_WaitEventTimeout(nullptr, kWaitMs);
        SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    if (!picked.error.empty()) {
        throw std::runtime_error("Cannot open the file dialog: " + picked.error);
    }
    return picked.path;
}

/** A player of a desktop puts the disc image in a folder, so nothing is asked for. */
std::optional<std::filesystem::path> fetch_disc() {
    return std::nullopt;
}

bool begin_screen(const std::filesystem::path &disc, const std::string &edition,
                  const Failure *lost) {
    // A repair also lists the lost pack and the disc it keeps.
    g_screen = std::make_unique<Screen>(lost ? kRepairRows : size_t{1});
    return g_screen->begin(disc, edition, lost);
}

bool show_failures(const std::vector<Failure> &failed) {
    return Screen(MOTECH_EXTRACT_FAILURE_ROWS).stop(failed);
}

bool show_progress(const installer::Report &report) {
    return g_screen->report(report);
}

bool finish_screen(const installer::Extracted &made, double seconds) {
    return g_screen->finish(made, seconds);
}

/** Closes the extraction screen. */
void close_progress() {
    g_screen.reset();
}

/** Tells the player why the last step failed. */
void show_error(const std::string &message) {
    (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, kTitle, message.c_str(), nullptr);
}

} // namespace dfs::intake
