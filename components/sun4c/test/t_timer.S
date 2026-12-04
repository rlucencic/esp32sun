/* The counters and the interrupt register: counter 0's level 10 every
 * 100 microseconds (timed by counter 1, free running from the reset), the
 * limit bit read and cleared, the software requests (levels 1, 4, 6)
 * against PIL and the enable-all bit, counter 1's level 14 masked and not.
 */
#include "prom.h"
    .text
    ENTRY(0, start)
    ENTRY(0x11, soft1)
    ENTRY(0x14, soft4)
    ENTRY(0x16, soft6)
    ENTRY(0x1A, level10)
    ENTRY(0x1E, level14)
    .org 0x1000
start:
    wr %g0, PSR_QUIET, %psr
    nop; nop; nop
    SEG(0, 3)
    PTE(0x0000, PTE_V | PTE_W | PTE_S | PTE_IO | 0x3000)    /* the counters */
    PTE(0x1000, PTE_V | PTE_W | PTE_S | PTE_IO | 0x5000)    /* the interrupt register */
    PTE(0x2000, PTE_V | PTE_W | PTE_S | 0)                  /* RAM */
    SET(0x1000, %l7)
    /* limit 0: 100 microseconds; level 10 and all enabled */
    SET(101 << 10, %o1)
    st %o1, [%g0 + 4]
    or %g0, 0x21, %o0
    stb %o0, [%l7]
    wr %g0, PSR_OPEN, %psr
    nop; nop; nop
1:  cmp %g1, 5
    bl 1b
    nop
    wr %g0, PSR_QUIET, %psr
    nop; nop; nop
    SET(0x2000, %l6)
    ld [%l6], %o2                           /* counter 1 at the first interrupt */
    ld [%l6 + 16], %o3                      /* and at the fifth */
    sub %o3, %o2, %o3
    srl %o3, 10, %o3
    RANGE(%o3, 399, 401, 1)
    ld [%l6 + 0x40], %o0                    /* the first limit read: the bit set */
    CHECK(%o0, 0x80000000 | (101 << 10), 2)
    ld [%g0 + 4], %o0                       /* cleared by that read */
    srl %o0, 31, %o0
    CHECK(%o0, 0, 3)
    ld [%g0], %o0                           /* counter 0 counts 1..100 */
    srl %o0, 10, %o0
    RANGE(%o0, 1, 100, 4)
    /* the software requests */
    or %g0, 0x01, %o0                       /* counter 0 masked */
    stb %o0, [%l7]
    wr %g0, PSR_OPEN, %psr
    nop; nop; nop
    or %g0, 0x03, %o0                       /* level 1 */
    stb %o0, [%l7]
    nop
    CHECK(%g2, 1, 5)
    wr %g0, 0x5A0, %psr                     /* PIL 5 */
    nop; nop; nop
    or %g0, 0x05, %o0                       /* level 4: below PIL */
    stb %o0, [%l7]
    nop
    CHECK(%g2, 1, 6)
    or %g0, 0x0D, %o0                       /* level 6 too */
    stb %o0, [%l7]
    nop
    CHECK(%g2, 0x101, 7)
    wr %g0, PSR_OPEN, %psr                  /* PIL 0: level 4 now */
    nop; nop; nop
    nop
    CHECK(%g2, 0x111, 8)
    or %g0, 0x02, %o0                       /* level 1 without enable-all */
    stb %o0, [%l7]
    nop
    CHECK(%g2, 0x111, 9)
    or %g0, 0x03, %o0
    stb %o0, [%l7]
    nop
    CHECK(%g2, 0x112, 10)
    /* counter 1: 50 microseconds, level 14 */
    SET(51 << 10, %o1)
    st %o1, [%g0 + 12]
    or %g0, 0x81, %o0
    stb %o0, [%l7]
2:  cmp %g3, 2
    bl 2b
    nop
    or %g0, 0x01, %o0                       /* level 14 masked: the limit still reached */
    stb %o0, [%l7]
    or %g0, 700, %o1
3:  subcc %o1, 1, %o1
    bne 3b
    nop
    CHECK(%g3, 2, 11)
    ld [%g0 + 12], %o0
    srl %o0, 31, %o0
    CHECK(%o0, 1, 12)
    DONE

level10:
    ld [%g0 + 4], %l3                       /* the limit: clears the interrupt */
    ld [%g0 + 8], %l4                       /* counter 1 */
    SET(0x2000, %l6)
    sll %g1, 2, %l5
    st %l4, [%l6 + %l5]
    tst %g1
    bne 4f
    nop
    st %l3, [%l6 + 0x40]
4:  add %g1, 1, %g1
    wr %l0, %psr                            /* (the flags back) */
    nop; nop; nop
    jmp %l1
    rett %l2
soft1:
    SET(0x1000, %l3)
    or %g0, 0x01, %l4
    stb %l4, [%l3]
    add %g2, 1, %g2
    jmp %l1
    rett %l2
soft4:
    SET(0x1000, %l3)
    or %g0, 0x01, %l4
    stb %l4, [%l3]
    add %g2, 0x10, %g2
    jmp %l1
    rett %l2
soft6:
    SET(0x1000, %l3)
    or %g0, 0x05, %l4                       /* level 4 still requested */
    stb %l4, [%l3]
    add %g2, 0x100, %g2
    jmp %l1
    rett %l2
level14:
    ld [%g0 + 12], %l3
    add %g3, 1, %g3
    wr %l0, %psr
    nop; nop; nop
    jmp %l1
    rett %l2
