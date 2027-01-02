// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"

/** The native functions of anim/anim.c. */
struct AnimUnit : GuestCall {
    void calDoubleFillets();
    void calDoubleFilletTrans();
    void animUpdate();
    void anim_LoadMatrix();
    void anim_SetMatrixArray();
    void anim_PopModelview();
    void anim_GetModelview();
    void curAnim();
    void curAnimSlot1();
    void curAnimSlot2();
    void curAnimComplete();
    /** Fills in the matrices of the parts that join two animated parts. */
    void fillets(uint32_t index, bool translation);
    /** Runs calMatrices once for a character as if a viewport showed it, so a bot that none shows
     * gets every matrix. The object, its prop, its matrices and the frame step go back as they
     * were, so the match goes on as if nothing had asked. */
    bool poseWhole(uint32_t object, float frames, const std::function<void()> &read);
};
