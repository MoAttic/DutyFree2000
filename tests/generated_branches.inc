// SPDX-License-Identifier: GPL-3.0-or-later
/* The branch calls in the form the patched PS2Recomp writes. Do not reformat: generated_branch_test
 * matches these lines against the format texts the setup patches into the emitter. */
// clang-format off
    if (!runtime->dispatchGuestBranch(rdram, ctx, {0x100008u, 0x200000u, 0x200008u, PS2Runtime::GuestBranchKind::DirectCall, "JAL"})) {
        return;
    }
    if (!runtime->dispatchGuestBranch(rdram, ctx, {0x100008u, 0x200000u, 0x0u, PS2Runtime::GuestBranchKind::DirectJump, "J"})) {
        return;
    }
    if (!runtime->dispatchGuestBranch(rdram, ctx, {jumpTarget, 0x200000u, 0x200008u, PS2Runtime::GuestBranchKind::IndirectCall, "JALR"})) {
        return;
    }
    if (!runtime->dispatchGuestBranch(rdram, ctx, {jumpTarget, 0x200000u, 0x0u, PS2Runtime::GuestBranchKind::IndirectJump, "JR"})) {
        return;
    }
    (void)runtime->dispatchGuestBranch(rdram, ctx, {jumpTarget, 0x200000u, 0u, PS2Runtime::GuestBranchKind::Return, "JR $ra"});
// clang-format on
