// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "qcommon/com_public.h"
namespace df { class Elf; }
void standalone_bind(const df::Elf &elf);
int standalone_launch(char *program, int (*boot)(const dfs::Launch &),
                      std::filesystem::path directory = {});
#ifdef __ANDROID__
int android_boot(const std::filesystem::path &directory);
#endif
