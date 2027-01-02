// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of mapmaker/mm_dialogs.c. */
struct MmDialogsUnit : GuestCall {
    void mmResetCursorPos();
    void mmPushCursorPos();
    void mmPopCursorPos();
    void zoomtileWindow();
    void zoomtileWindowDest();
    void zoomtileWindowTick();
    void zoomtileSizeToDist();
    void mmDialogsSetCurLightCol();
    void mmDialogsGetCurLightColRGB();
    void zoomtileZoomed();
};
