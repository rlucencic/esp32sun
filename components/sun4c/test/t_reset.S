/* Resets: power-on (the SER clear), the watchdog's (the CPU's error mode:
 * SE_WATCHDOG set, the MMU and RAM kept), the software reset (the system
 * enable register's bit 2: SE_WATCHDOG clear, the register cleared).
 * A stage number in RAM says which start this is.
 */
#include "prom.h"
    .text
    ENTRY(0, start)
    .org 0x1000
start:
    SET(SYS_SER, %l6)
    lda [%l6] 2, %o3                        /* (read: cleared) */
    lda [%g0] 4, %o4                        /* VA 0's entry: kept across resets */
    SEG(0, 3)
    PTE(0, PTE_V | PTE_W | PTE_S | 0)
    ld [%g0], %o5
    cmp %o5, 1
    be second
    nop
    cmp %o5, 2
    be third
    nop
    CHECK(%o3, 0, 1)
    CHECK(%o4, 0, 2)
    or %g0, 1, %o0
    st %o0, [%g0]
    ta 5                                    /* traps off: error mode, the watchdog */
second:
    CHECK(%o3, 1, 3)                        /* SE_WATCHDOG */
    CHECK(%o4, 0xE3000000, 4)               /* the entry as it was: referenced, modified */
    or %g0, 2, %o0
    st %o0, [%g0]
    SET(SYS_ENABLE, %l6)
    or %g0, 0x84, %o0                       /* a software reset (and out of boot state) */
    stba %o0, [%l6] 2
    CHECK(%g0, 1, 5)                        /* (never here) */
    DONE
third:
    CHECK(%o3, 0, 6)
    SET(SYS_ENABLE, %l6)
    lduba [%l6] 2, %o0
    CHECK(%o0, 0, 7)
    DONE
