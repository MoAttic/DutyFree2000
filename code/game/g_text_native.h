// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of text/text.c. */
struct TextUnit : GuestCall {
    void textSelect();
    void GetXOffset();
    void textWidth();
    void textHeight();
    /** Keep the font walker and variadic formatting in their guest dependencies. */
    void textMetric(unsigned offset);
};

/** A text of the language in play, by its number. */
uint32_t language_text(const GuestCall &call, uint32_t key);
