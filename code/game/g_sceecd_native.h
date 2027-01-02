// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"
#include "g_public.h"

/** The native functions of util/sceecd.c. */
struct SceecdUnit : GuestCall {
    void makeInt();
    void sceeCdSearchFile();
};

/** Where a file of the disc starts and how many bytes it has, by the search that the host gave.
 *  Throws when no disc is open, and the search throws for a file that is not there. */
GameDiscPlace disc_place(const std::string &path);
