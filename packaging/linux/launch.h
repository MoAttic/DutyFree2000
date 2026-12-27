// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace df::launcher {

/** Starts the installed game or a version folder. Returns only when nothing was started, with the
 *  exit status. */
int run(int argc, char **argv);

} // namespace df::launcher
