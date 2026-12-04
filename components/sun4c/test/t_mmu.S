/* The MMU: pages, aliases, protection (read only, supervisor only, from
 * user mode), the hole, invalid entries, the referenced and modified bits,
 * contexts and the context register's two copies, the maps' widths, an
 * instruction access exception.
 */
#include "prom.h"
    .text
    ENTRY(0, start)
    ENTRY(1, iacc)
    ENTRY(9, dacc)
    ENTRY(0x90, back)                       /* ta 0x10 from user mode */
    .org 0x1000
start:
    wr %g0, PSR_QUIET, %psr
    nop; nop; nop
    SEG(0, 3)
    PTE(0x0000, PTE_V | PTE_W | PTE_S | 0)
    PTE(0x1000, PTE_V | PTE_S | 1)          /* read only */
    PTE(0x2000, PTE_V | PTE_W | 2)          /* the user's */
    PTE(0x3000, PTE_V | PTE_W | PTE_S | 0)  /* page 0 again */
    PTE(0x7000, PTE_V | PTE_IO | 0x6000)    /* user code: the EPROM's 0x7000 */
    SET(0xCAFEBABE, %o1)
    st %o1, [%g0]
    SET(0x3000, %l6)
    ld [%l6], %o0
    CHECK(%o0, 0xCAFEBABE, 1)
    SET(0x1000, %l6)
    st %o1, [%l6]
    CHECK(%g1, 1, 2)
    CHECK(%g2, 0x8040, 3)                   /* protection, a write */
    CHECK(%g3, 0x1000, 4)
    ld [%l6], %o0
    CHECK(%g1, 1, 5)
    lda [%g0] 4, %o0
    CHECK(%o0, 0xE3000000, 6)               /* V W S, referenced, modified */
    lda [%l6] 4, %o0
    CHECK(%o0, 0xA2000001, 7)               /* V S, referenced */
    SET(0x40000000, %l6)                    /* the hole */
    ld [%l6], %o0
    CHECK(%g1, 2, 8)
    CHECK(%g2, 0x80, 9)
    CHECK(%g3, 0x40000000, 10)
    SET(0x5000, %l6)                        /* an invalid entry */
    ld [%l6], %o0
    CHECK(%g1, 3, 11)
    CHECK(%g2, 0x80, 12)
    /* context 1: segment 0 in PMEG 4, its page 0 physical page 5 */
    SET(SYS_CONTEXT, %l7)
    or %g0, 1, %o0
    stba %o0, [%l7] 2
    lduba [%l7] 2, %o0
    CHECK(%o0, 1, 13)
    add %l7, 1, %l6
    lduba [%l6] 2, %o0
    CHECK(%o0, 1, 14)                       /* the cache's copy */
    SEG(0, 4)
    PTE(0, PTE_V | PTE_W | PTE_S | 5)
    SET(0x11111111, %o1)
    st %o1, [%g0]
    stba %g0, [%l7] 2
    ld [%g0], %o0
    CHECK(%o0, 0xCAFEBABE, 15)
    PTE(0x4000, PTE_V | PTE_W | PTE_S | 5)
    SET(0x4000, %l6)
    ld [%l6], %o0
    CHECK(%o0, 0x11111111, 16)
    /* the maps' widths */
    lduba [%g0] 3, %o0
    CHECK(%o0, 3, 17)
    SET(0x00800000, %l6)
    or %g0, 0xFF, %o0
    stba %o0, [%l6] 3
    lduba [%l6] 3, %o0
    CHECK(%o0, 0x7F, 18)
    SET(0x6000, %l6)
    SET(0xFFFFFFFF, %o0)
    sta %o0, [%l6] 4
    lda [%l6] 4, %o0
    CHECK(%o0, 0xFF00FFFF, 19)
    sta %g0, [%l6] 4
    /* user mode at 0x7000: its load from a supervisor page faults */
    wr %g0, 0x80, %psr                      /* S, PS 0, traps off, CWP 0 */
    nop; nop; nop
    SET(0x7000, %l1)
    SET(0x7004, %l2)
    jmp %l1
    rett %l2
back_here:                                  /* window 0 again, traps off */
    wr %g0, PSR_QUIET, %psr
    nop; nop; nop
    CHECK(%g1, 4, 20)
    CHECK(%g2, 0x40, 21)                    /* protection, a read */
    CHECK(%g3, 0, 22)
    CHECK(%i5, 0x5A5A5A5A, 23)              /* (the user's %o5) */
    /* a user fetch from a supervisor page */
    wr %g0, 0x80, %psr
    nop; nop; nop
    SET(0x7100, %l1)
    SET(0x7104, %l2)
    jmp %l1
    rett %l2
after_iacc:
    wr %g0, PSR_QUIET, %psr
    nop; nop; nop
    CHECK(%g1, 5, 24)
    CHECK(%g2, 0x40, 25)
    CHECK(%g3, 0, 26)
    DONE

dacc:
    DACC_HANDLER
iacc:
    SET(SYS_SER, %l4)
    lda [%l4] 2, %g2
    add %l4, 4, %l4
    lda [%l4] 2, %g3
    add %g1, 1, %g1
    ba after_iacc
    nop
back:
    ba back_here
    nop

    .org 0x7000
    ld [%g0], %o0                           /* supervisor only: stepped over */
    SET(0x2000, %o1)
    SET(0x5A5A5A5A, %o2)
    st %o2, [%o1]
    ld [%o1], %o5
    ta 0x10
    .org 0x7100
    jmp %g0                                 /* page 0: supervisor only */
    nop
