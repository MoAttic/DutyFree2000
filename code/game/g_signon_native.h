// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of game/signon.c. */
struct SignonUnit : GuestCall {
    void statsGet();
    void settingsGet();
    void settingsNew();
    void signonFileGetFree();
    void signonGetFree();
    void signonFileCount();
    void signonFileSize();
    void signonCount();
    void signonMemCount();
    void signonSet();
    void signonGet();
};
