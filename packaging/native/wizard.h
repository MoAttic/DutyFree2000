// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <string>

namespace installer {

enum class Step { Disc = 1, Welcome, Folder, Upgrade, Ready, Installing, Complete };
enum class Result { Running, Cancelled, Finished };

struct Wizard {
    Step step = Step::Disc;
    Result result = Result::Running;
    bool upgrade = false;
    std::string edition, error;

    bool interactive() const { return result == Result::Running && step != Step::Installing; }
    bool can_cancel() const { return interactive() && step != Step::Complete; }
    bool can_back() const { return can_cancel() && step != Step::Disc; }
    std::string counter() const { return "Step " + std::to_string(int(step)) + " of 7"; }
    std::string action() const {
        if (step == Step::Complete) return "Finish";
        if (step == Step::Ready) return upgrade ? "Upgrade" : "Install";
        return "Next";
    }
    void cancel() {
        if (can_cancel()) result = Result::Cancelled;
    }
    void back() {
        if (!can_back()) return;
        error.clear();
        if (step == Step::Ready && !upgrade) step = Step::Folder;
        else step = Step(int(step) - 1);
        if (step == Step::Disc) edition.clear();
    }
    void validated(const std::string &key) {
        if (!interactive() || step != Step::Disc) return;
        if (key.empty()) {
            error = "Choose a supported TimeSplitters disc image.";
            return;
        }
        edition = key;
        error.clear();
        step = Step::Welcome;
    }
    void target(const std::filesystem::path &path, bool existing) {
        if (!interactive() || step != Step::Folder) return;
        if (!path.is_absolute() || path.lexically_normal() == path.root_path() ||
            path.native().find_first_of(std::filesystem::path("\r\n").native()) != std::string::npos) {
            error = "Choose an absolute install folder below the drive root.";
            return;
        }
        error.clear();
        upgrade = existing;
        step = existing ? Step::Upgrade : Step::Ready;
    }
    void next() {
        if (!interactive()) return;
        switch (step) {
        case Step::Welcome: step = Step::Folder; break;
        case Step::Upgrade: step = Step::Ready; break;
        case Step::Ready: step = Step::Installing; break;
        case Step::Complete: result = Result::Finished; break;
        default: break; // Disc and Folder require validated input.
        }
    }
    void complete(const std::string &failure) {
        if (step != Step::Installing) return;
        error = failure;
        step = Step::Complete;
    }
};

// Dialog units. Every page uses the same horizontal bounds.
struct Layout {
    static constexpr int width = 340, height = 228, margin = 16;
    static constexpr int content = width - 2 * margin;
    static constexpr int right = width - margin;
    static constexpr int footer = height - 28, button = 56, gap = 5;
    static constexpr int back = right - 3 * button - 2 * gap;
};

inline std::string display_path(const std::string &path, size_t limit) {
    if (path.size() <= limit) return path;
    if (limit <= 3) return std::string(limit, '.');
    size_t left = (limit - 3) / 2, right = path.size() - (limit - 3 - left);
    auto continuation = [&](size_t i) { return (path[i] & 0xc0) == 0x80; };
    while (left && continuation(left)) --left;
    while (right < path.size() && continuation(right)) ++right;
    return path.substr(0, left) + "..." + path.substr(right);
}

} // namespace installer
