// SPDX-License-Identifier: GPL-3.0-or-later
// A machine of one processor, so a test steps its physics on its own thread. Extra threads add CPU
// time to a heap of ragdolls, and every number of threads gives the same bits. The linker wraps the
// processor count.
unsigned one_processor() asm("__wrap__ZNSt6thread20hardware_concurrencyEv");

unsigned one_processor() {
    return 1;
}
