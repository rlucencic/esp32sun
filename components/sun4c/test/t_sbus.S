/* SBus slot 0 through the machine: the S4-DMA's ID word and CSR (the
 * device ID, RESET at power-on), the ESP's byte registers every 4 bytes,
 * its interrupt through the DMA's INT_EN to level 3, the LANCE's RAP and
 * RDP as halfwords, slot 1 (empty) timing out.
 */
#include "prom.h"
    .text
    ENTRY(0, start)
    ENTRY(9, dacc)
    ENTRY(0x13, level3)
    .org 0x1000
start:
    wr %g0, PSR_QUIET, %psr
    nop; nop; nop
    SEG(0, 3)
    PTE(0x0000, PTE_V | PTE_W | PTE_S | PTE_IO | 0x8000)    /* slot 0: the ID word */
    PTE(0x1000, PTE_V | PTE_W | PTE_S | PTE_IO | 0x8400)    /* the DMA registers */
    PTE(0x2000, PTE_V | PTE_W | PTE_S | PTE_IO | 0x8800)    /* the ESP */
    PTE(0x3000, PTE_V | PTE_W | PTE_S | PTE_IO | 0x8C00)    /* the LANCE */
    PTE(0x4000, PTE_V | PTE_W | PTE_S | PTE_IO | 0xA000)    /* slot 1: nothing */
    PTE(0x5000, PTE_V | PTE_W | PTE_S | 0)                  /* RAM */
    PTE(0x6000, PTE_V | PTE_W | PTE_S | PTE_IO | 0x5000)    /* the interrupt register */
    ld [%g0], %o0
    CHECK(%o0, 0xFE810101, 1)
    SET(0x1000, %l6)
    ld [%l6], %o0
    CHECK(%o0, 0x80000080, 2)                               /* ID 1000, RESET */
    st %g0, [%l6]
    ld [%l6], %o0
    CHECK(%o0, 0x80000000, 3)
    /* the ESP: the configuration register at +0x20 */
    SET(0x2000, %l5)
    or %g0, 0x07, %o1
    stb %o1, [%l5 + 0x20]
    ldub [%l5 + 0x20], %o0
    CHECK(%o0, 0x07, 4)
    /* an illegal command: INT/ to the DMA's INT_PEND, no interrupt without INT_EN */
    or %g0, 0x10, %o1
    stb %o1, [%l5 + 0x0C]
    ld [%l6], %o0
    CHECK(%o0, 0x80000001, 5)
    SET(0x6000, %l7)
    or %g0, 0x01, %o1                                       /* the interrupt register: enable all */
    stb %o1, [%l7]
    wr %g0, PSR_OPEN, %psr
    nop; nop; nop
    nop
    CHECK(%g1, 0, 6)
    or %g0, 0x10, %o1                                       /* INT_EN: level 3 */
    st %o1, [%l6]
    nop
    nop
    wr %g0, PSR_QUIET, %psr
    nop; nop; nop
    SET(0x5000, %l4)
    ld [%l4], %o0
    CHECK(%o0, 0x40, 7)                                     /* the handler read: illegal command */
    ld [%l6], %o0
    CHECK(%o0, 0x80000010, 8)                               /* INT_PEND gone with the read */
    /* the LANCE: RAP and RDP */
    SET(0x3000, %l3)
    sth %g0, [%l3 + 2]
    lduh [%l3], %o0
    CHECK(%o0, 0x0004, 9)                                   /* CSR0: STOP */
    or %g0, 3, %o1
    sth %o1, [%l3 + 2]
    lduh [%l3 + 2], %o0
    CHECK(%o0, 3, 10)
    /* slot 1: a timeout */
    CHECK(%g1, 0, 11)
    SET(0x4000, %l2)
    ld [%l2], %o0
    CHECK(%g1, 1, 12)
    CHECK(%g2, 0x20, 13)
    DONE

dacc:
    DACC_HANDLER

level3:                                     /* the ESP's interrupt register read (INT/ released), kept in RAM */
    SET(0x2014, %l3)
    ldub [%l3], %l4
    SET(0x5000, %l3)
    st %l4, [%l3]
    wr %l0, %psr
    nop; nop; nop
    jmp %l1
    rett %l2
