// SPDX-License-Identifier: GPL-3.0-or-later
// The launcher under its own name, so packaging_test can hold main. A definition on the source file
// would rename the main of the real launcher too.
int launcher_main(int argc, char **argv);
#define main launcher_main
#include "../../packaging/linux/launch.cpp"
