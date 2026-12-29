// SPDX-License-Identifier: GPL-3.0-or-later
// The disc intake of the Android game: when the file picker opens, what each end of it does and
// what the player is told. The phone, the disc reader and the host files are faked.
#include "dfs_check.h"
#include "disc_intake.h"
#include "fakes/fake_host.h"
#include "install.h"
#include "sys/sys_report.h"
#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using df::host::fake_disk;

namespace {

const fs::path kFiles = "/data/files";
const fs::path kCopy = kFiles / dfs::android::kPickedDisc;
const fs::path kEdition = kFiles / "packs/eu";

/** What the fake phone answers and what it was asked. */
struct FakePhone {
    ShimmyPickFileOpen open = SHIMMY_PICK_FILE_OPENED;
    /** The end of each pick, in order. A pick is pending for one look first. */
    std::vector<ShimmyPickFileState> ends;
    /** The text each finished copy holds. */
    std::vector<std::string> copies;
    std::vector<std::string> destinations, said;
    size_t picks = 0, waits = 0;
    bool pending = false;

    dfs::android::Phone phone() {
        dfs::android::Phone p;
        p.open_picker = [this](const std::string &destination) {
            destinations.push_back(destination);
            pending = true;
            return open;
        };
        p.picker_state = [this] {
            if (pending) {
                pending = false;
                return SHIMMY_PICK_FILE_PENDING;
            }
            const auto end = picks < ends.size() ? ends[picks] : SHIMMY_PICK_FILE_CANCELLED;
            if (end == SHIMMY_PICK_FILE_COPIED)
                fake_disk().put(kCopy, copies.at(picks));
            ++picks;
            return end;
        };
        p.wait = [this] { ++waits; };
        p.say = [this](const std::string &text) { said.push_back(text); };
        return p;
    }

    bool heard(const std::string &text) const {
        return std::any_of(said.begin(), said.end(), [&](const std::string &line) {
            return line.find(text) != std::string::npos;
        });
    }
};

std::string g_extract_error;

void a_picked_disc_is_extracted_and_its_copy_removed() {
    fake_disk().clear();
    FakePhone fake;
    fake.ends = {SHIMMY_PICK_FILE_COPIED};
    fake.copies = {"disc"};
    const auto result = dfs::android::take_in_disc(kFiles, fake.phone());
    CHECK(result.status == dfs::intake::Status::Extracted && result.folder == kEdition);
    CHECK((fake.destinations == std::vector<std::string>{"media/disc.bin"}));
    CHECK(fake.waits == 1);
    CHECK(fake_disk().has(kEdition / "disc.bin") && !fake_disk().has(kCopy));
    CHECK(fake.heard("Select your TimeSplitters disc image"));
    // One message for each quarter of the way.
    CHECK(fake.heard("Unpacking PAK/MISC.PAK 10%") && fake.heard("Unpacking PAK/MISC.PAK 30%"));
    CHECK(!fake.heard("Unpacking PAK/MISC.PAK 20%"));
}

void a_copy_that_is_already_there_opens_no_picker() {
    fake_disk().clear();
    fake_disk().put(kCopy, "disc");
    FakePhone fake;
    CHECK(dfs::android::take_in_disc(kFiles, fake.phone()).status ==
          dfs::intake::Status::Extracted);
    CHECK(fake.destinations.empty() && !fake_disk().has(kCopy));
}

void a_wrong_file_is_named_and_the_player_picks_again() {
    fake_disk().clear();
    FakePhone fake;
    fake.ends = {SHIMMY_PICK_FILE_COPIED, SHIMMY_PICK_FILE_COPIED};
    fake.copies = {"photo", "disc"};
    CHECK(dfs::android::take_in_disc(kFiles, fake.phone()).status ==
          dfs::intake::Status::Extracted);
    CHECK(fake.picks == 2 && fake.heard("Unsupported program"));
}

void a_cancelled_pick_leaves_nothing() {
    fake_disk().clear();
    FakePhone fake;
    CHECK(dfs::android::take_in_disc(kFiles, fake.phone()).status ==
          dfs::intake::Status::Cancelled);
    CHECK(!fake_disk().has(kCopy) && !fake_disk().has(kEdition / "disc.bin"));
}

void an_earlier_pick_is_waited_for() {
    fake_disk().clear();
    FakePhone fake;
    fake.open = SHIMMY_PICK_FILE_BUSY;
    fake.ends = {SHIMMY_PICK_FILE_COPIED};
    fake.copies = {"disc"};
    CHECK(dfs::android::take_in_disc(kFiles, fake.phone()).status ==
          dfs::intake::Status::Extracted);
}

void a_picker_that_fails_is_told_to_the_player() {
    fake_disk().clear();
    FakePhone closed;
    closed.open = SHIMMY_PICK_FILE_UNAVAILABLE;
    CHECK(dfs::android::take_in_disc(kFiles, closed.phone()).status ==
          dfs::intake::Status::NoMedia);
    CHECK(closed.heard("Cannot open the file picker"));
    FakePhone full;
    full.ends = {SHIMMY_PICK_FILE_FAILED};
    CHECK(dfs::android::take_in_disc(kFiles, full.phone()).status == dfs::intake::Status::NoMedia);
    CHECK(full.heard("Cannot copy the picked file"));
}

void a_failed_extraction_removes_the_copy() {
    fake_disk().clear();
    g_extract_error = "No space left.";
    FakePhone fake;
    fake.ends = {SHIMMY_PICK_FILE_COPIED};
    fake.copies = {"disc"};
    CHECK(dfs::android::take_in_disc(kFiles, fake.phone()).status == dfs::intake::Status::Failed);
    CHECK(fake.heard("No space left.") && !fake_disk().has(kCopy));
    g_extract_error.clear();
}

} // namespace

namespace installer {
std::string validate_disc(const fs::path &path) {
    if (fake_disk().text(path) != "disc")
        throw std::runtime_error("Unsupported program.");
    return "eu";
}
Extracted extract(const fs::path &, const fs::path &stage, const Progress &progress,
                  const std::string &expected) {
    for (float part : {0.1f, 0.2f, 0.3f})
        progress({Activity::Unpacking, "PAK/MISC.PAK", 1, 2, 0, part});
    if (!g_extract_error.empty())
        throw std::runtime_error(g_extract_error);
    fake_disk().put(stage / "disc.bin", "extracted");
    return {expected, 1, 1};
}
} // namespace installer

extern "C" void dfs_write_text(FILE *, const char *, ...) {}

int main() {
    test_begin();
    a_picked_disc_is_extracted_and_its_copy_removed();
    a_copy_that_is_already_there_opens_no_picker();
    a_wrong_file_is_named_and_the_player_picks_again();
    a_cancelled_pick_leaves_nothing();
    an_earlier_pick_is_waited_for();
    a_picker_that_fails_is_told_to_the_player();
    a_failed_extraction_removes_the_copy();
    return test_finish();
}
