/* Boot state: supervisor instruction fetches (and ASI 9 loads) from the
 * EPROM at any address (its VA16:0), data accesses through the MMU; the
 * EPROM through the MMU at type 1 0x6000000 with VA16:0 for its address;
 * leaving boot state with the EPROM mapped where the code runs.
 */
#include "prom.h"
    .text
    ENTRY(0, start)
    ENTRY(9, dacc)
    .org 0xFF0
    .word 0x12345678, 0x9ABCDEF0
    .org 0x1000
start:
    wr %g0, PSR_QUIET, %psr
    nop; nop; nop
    /* power-on: the SER and the system enable register clear */
    SET(SYS_SER, %l6)
    lda [%l6] 2, %o0
    CHECK(%o0, 0, 1)
    SET(SYS_ENABLE, %l6)
    lduba [%l6] 2, %o0
    CHECK(%o0, 0, 2)
    /* ASI 9 in boot state: the EPROM, at any address */
    SET(0xFF0, %l6)
    lda [%l6] 9, %o0
    CHECK(%o0, 0x12345678, 3)
    SET(0xFFE80FF4, %l6)
    lda [%l6] 9, %o0
    CHECK(%o0, 0x9ABCDEF0, 4)
    SET(0x20FF1, %l6)
    lduba [%l6] 9, %o0
    CHECK(%o0, 0x34, 5)
    SET(0x30FF0, %l6)                       /* VA16 one: the EPROM's second 64 KB */
    lda [%l6] 9, %o0
    CHECK(%o0, 0x0BADF00D, 15)
    /* data loads go through the MMU: all invalid after power-on */
    SET(0xFF0, %l6)
    ld [%l6], %o0
    CHECK(%g1, 1, 6)
    CHECK(%g2, 0x80, 7)
    CHECK(%g3, 0xFF0, 8)
    /* code at 0xFFE83000: the EPROM's 0x3000 */
    SET(0xFFE83000, %l6)
    jmp %l6
    nop

    .org 0x3000
    call 1f
    nop
1:  CHECK(%o7, 0xFFE83000, 9)
    /* the EPROM through the MMU (PA23:12 ignored) */
    SEG(0x00400000, 1)
    PTE(0x00400000, PTE_V | PTE_S | PTE_IO | 0x6123)
    SET(0x00400FF0, %l6)
    ld [%l6], %o0
    CHECK(%o0, 0x12345678, 10)
    SET(0x00400000, %l6)
    lda [%l6] 4, %o0
    CHECK(%o0, 0xA6006123, 11)              /* referenced */
    /* the trap table where the EPROM will be mapped */
    SET(0xFFE80000, %l6)
    wr %l6, %tbr
    /* the EPROM's 32 pages at 0xFFE80000 (PMEG 2), then out of boot state */
    SEG(0xFFE80000, 2)
    SET(0xFFE80000, %l4)
    SET(PTE_V | PTE_S | PTE_IO | 0x6000, %l5)
    or %g0, 32, %l7
    sethi 4, %l3                            /* 0x1000 */
2:  sta %l5, [%l4] 4
    add %l5, 1, %l5
    subcc %l7, 1, %l7
    bne 2b
    add %l4, %l3, %l4
    SET(SYS_ENABLE, %l6)
    or %g0, 0x80, %o0
    stba %o0, [%l6] 2
    lduba [%l6] 2, %o0
    CHECK(%o0, 0x80, 12)
    /* out of boot state ASI 9 goes through the MMU too */
    SET(0xFFE80FF0, %l6)
    lda [%l6] 9, %o0
    CHECK(%o0, 0x12345678, 13)
    SET(0xFF0, %l6)
    lda [%l6] 9, %o0
    CHECK(%g1, 2, 14)
    DONE

dacc:
    DACC_HANDLER

    .org 0x10FF0
    .word 0x0BADF00D
