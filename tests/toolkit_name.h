/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <ctype.h>
#include <stdbool.h>
#include <stddef.h>

/** Tells whether a text for the player names the setup toolkit, in any case of letters. */
static inline bool names_toolkit(const char *text) {
    static const char name[] = "shimmy";
    for (; *text != '\0'; ++text) {
        size_t same = 0;
        while (name[same] != '\0' && tolower((unsigned char)text[same]) == name[same]) {
            ++same;
        }
        if (name[same] == '\0') {
            return true;
        }
    }
    return false;
}
