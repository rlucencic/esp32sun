/* SBus slot 3's framebuffer through the machine (machine_test runs it with
 * a bwtwo): the FCode PROM's header at 0, the registers at 0x400000 every
 * 32 bytes (status: 1152 x 900, mono; read only), the memory at 0x800000
 * (read back, 128 KB mirrored, read through the translation caches), the
 * vertical retrace's interrupt at level 7 while the control register's
 * interrupt enable is set, cleared with it; slot 2 (empty) timing out.
 */
#include "prom.h"
    .text
    ENTRY(0, start)
    ENTRY(9, dacc)
    ENTRY(0x17, level7)
    .org 0x1000
start:
    wr %g0, PSR_QUIET, %psr
    nop; nop; nop
    SEG(0, 3)
    PTE(0x0000, PTE_V | PTE_W | PTE_S | PTE_IO | 0xE000)    /* slot 3: the FCode PROM */
    PTE(0x1000, PTE_V | PTE_W | PTE_S | PTE_IO | 0xE400)    /* the registers */
    PTE(0x2000, PTE_V | PTE_W | PTE_S | PTE_IO | 0xE800)    /* the memory */
    PTE(0x3000, PTE_V | PTE_W | PTE_S | PTE_IO | 0xE820)    /* the memory at 128 KB: a mirror */
    PTE(0x4000, PTE_V | PTE_W | PTE_S | PTE_IO | 0xC000)    /* slot 2: nothing */
    PTE(0x6000, PTE_V | PTE_W | PTE_S | PTE_IO | 0x5000)    /* the interrupt register */
    ldub [%g0], %o0
    CHECK(%o0, 0xFD, 1)                                     /* version1 */
    ldub [%g0 + 1], %o0
    CHECK(%o0, 0, 2)
    lduh [%g0 + 8], %o0
    CHECK(%o0, 0x1205, 3)                                   /* b(") "bwtwo" */
    SET(0x1000, %l6)
    ldub [%l6 + 0x11], %o0
    CHECK(%o0, 0x32, 4)                                     /* status: 1152 x 900, mono, no interrupt */
    ldub [%l6 + 0x31], %o0
    CHECK(%o0, 0x32, 5)                                     /* every 32 bytes */
    or %g0, 0xFF, %o1
    stb %o1, [%l6 + 0x11]
    ldub [%l6 + 0x11], %o0
    CHECK(%o0, 0x32, 6)                                     /* read only */
    or %g0, 0x5A, %o1
    stb %o1, [%l6 + 0x14]
    ldub [%l6 + 0x34], %o0
    CHECK(%o0, 0x5A, 7)                                     /* the timing bytes kept */
    /* the memory */
    SET(0x2000, %l5)
    SET(0x12345678, %o1)
    st %o1, [%l5 + 0x90]
    ld [%l5 + 0x90], %o0
    CHECK(%o0, 0x12345678, 8)
    ld [%l5 + 0x90], %o0
    CHECK(%o0, 0x12345678, 9)                               /* (again: through the translation cache) */
    SET(0x3000, %l4)
    ld [%l4 + 0x90], %o0
    CHECK(%o0, 0x12345678, 10)                              /* the mirror */
    or %g0, 0x77, %o1
    stb %o1, [%l4 + 0x91]
    ld [%l5 + 0x90], %o0
    CHECK(%o0, 0x12775678, 11)                              /* a byte written through the mirror */
    /* the vertical retrace: none while the enable is clear */
    SET(0x6000, %l7)
    or %g0, 0x01, %o1                                       /* the interrupt register: enable all */
    stb %o1, [%l7]
    wr %g0, PSR_OPEN, %psr
    nop; nop; nop
    SET(80000, %o2)                                         /* ~20 ms: more than a frame (15 ms) */
1:  subcc %o2, 1, %o2
    bne 1b
    nop
    CHECK(%g1, 0, 12)
    or %g0, 0x80, %o1                                       /* the interrupt enable */
    stb %o1, [%l6 + 0x10]
    SET(80000, %o2)
2:  subcc %o2, 1, %o2
    bne 2b
    nop
    CHECK(%g1, 1, 13)                                       /* one, the handler cleared the enable */
    CHECK(%g2, 0xB2, 14)                                    /* the status in the handler: the interrupt */
    ldub [%l6 + 0x11], %o0
    CHECK(%o0, 0x32, 15)                                    /* cleared with the enable */
    wr %g0, PSR_QUIET, %psr
    nop; nop; nop
    /* slot 2: a timeout */
    or %g0, 0, %g1
    SET(0x4000, %l2)
    ld [%l2], %o0
    CHECK(%g1, 1, 16)
    CHECK(%g2, 0x20, 17)
    DONE

dacc:
    DACC_HANDLER

level7:                                     /* the status, then the enable cleared */
    SET(0x1011, %l3)
    ldub [%l3], %g2
    stb %g0, [%l3 - 1]
    add %g1, 1, %g1
    wr %l0, %psr
    nop; nop; nop
    jmp %l1
    rett %l2
