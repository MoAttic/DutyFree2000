// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
namespace installer {
struct Version {
    const char *key, *boot;
    unsigned size;
    const char *digest, *json, *name;
};

inline constexpr Version versions[] = {
#include "versions.inc"
};
} // namespace installer
