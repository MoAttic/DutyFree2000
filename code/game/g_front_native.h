// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of front/front.c. */
struct FrontUnit : GuestCall {
    void gvSetValue();
    void frontGetPageSize();
    void frontGetBox();
    void frontPageSet();
    void frontSet();
    void frontGet();
    void frontRestart();
    void gvDispIndex();
};
