// SPDX-License-Identifier: GPL-3.0-or-later
// A folder of its own for each run of a test, so builds that test side by side never meet, and the
// files a test keeps in it.
#pragma once
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace dfs::test {
/** An empty folder below the temp folder of the system. No other process has its name, and it goes
 *  away with its content at the end of the scope. */
class ScratchFolder {
  public:
    /** Creates the folder. The name starts with the given text. Throws when none can be made. */
    explicit ScratchFolder(const std::string &name) {
        constexpr int kTries = 100;
        std::random_device random;
        const auto parent = std::filesystem::temp_directory_path();
        for (int i = 0; i < kTries; ++i) {
            path_ = parent / (name + "-" + std::to_string(random()));
            // False means that the folder was there before, so another run owns it.
            if (std::filesystem::create_directory(path_)) {
                return;
            }
        }
        throw std::filesystem::filesystem_error("No free scratch folder", path_,
                                                std::make_error_code(std::errc::file_exists));
    }
    /** Removes the folder. One that cannot go stays behind, since a test has ended by then. */
    ~ScratchFolder() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    ScratchFolder(const ScratchFolder &) = delete;
    ScratchFolder &operator=(const ScratchFolder &) = delete;

    /** The path of the folder. */
    const std::filesystem::path &path() const {
        return path_;
    }

  private:
    std::filesystem::path path_;
};

/** Reads a whole file. Throws when it cannot be read. */
inline std::string read_file(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    return {std::istreambuf_iterator<char>(in), {}};
}

/** Makes a file hold exactly these bytes. Throws when it cannot be written. */
inline void write_file(const std::filesystem::path &path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
}
/** The same for bytes that are no text. */
inline void write_file(const std::filesystem::path &path, const std::vector<uint8_t> &bytes) {
    write_file(path, std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()));
}
} // namespace dfs::test
