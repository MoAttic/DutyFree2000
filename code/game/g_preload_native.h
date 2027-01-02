// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of file/preload.c. */
struct PreloadUnit : GuestCall {
    void preloadReset();
    void preloadInsert();
    void preloadAddFile();
    void preloadAddOb();
    void preloadAddTexName();
    void preloadAddTexNum();
    void preloadGetFile();
    void preloadGetOb();
    void preloadGetTexName();
    void preloadGetTexNum();
    void preloadExec();
    void preloadPass2Insert();
    void preloadPass2AddTexNum();
    void preloadPass2Exec();
};
