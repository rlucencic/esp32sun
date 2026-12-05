/* The Type 4 keyboard through the keyboard/mouse SCC (machine_test runs it
 * with a framebuffer: the keyboard plugged in): channel A at 1200 baud
 * (time constant 126 at 4.9152 MHz, x16), the reset command answered with
 * 0xFF, 4, 0x7F; the layout with 0xFE, 0 (US). Channel B's receiver on
 * for the mouse (machine_test sends it moves afterwards).
 */
#include "prom.h"
    .text
    ENTRY(0, start)
    ENTRY(9, dacc)
    .org 0x1000
start:
    wr %g0, PSR_QUIET, %psr
    nop; nop; nop
    SEG(0, 3)
    PTE(0x0000, PTE_V | PTE_W | PTE_S | PTE_IO | 0xF0000)   /* the keyboard/mouse SCC */
    SET(4, %l6)                                             /* channel A's control port (B's at 0) */
    or %g0, 9, %o1                                          /* WR9: hardware reset */
    stb %o1, [%l6]
    or %g0, 0xC0, %o1
    stb %o1, [%l6]
    or %g0, 0, %l5                                          /* channel A, then B: */
    or %g0, 2, %l3
3:  or %g0, 4, %o1                                          /* WR4: x16, 1 stop bit */
    stb %o1, [%l6]
    or %g0, 0x44, %o1
    stb %o1, [%l6]
    or %g0, 11, %o1                                         /* WR11: the BRG for both */
    stb %o1, [%l6]
    or %g0, 0x50, %o1
    stb %o1, [%l6]
    or %g0, 12, %o1                                         /* WR12/13: 126 (1200 baud) */
    stb %o1, [%l6]
    or %g0, 126, %o1
    stb %o1, [%l6]
    or %g0, 13, %o1
    stb %o1, [%l6]
    stb %g0, [%l6]
    or %g0, 14, %o1                                         /* WR14: the BRG on, from PCLK */
    stb %o1, [%l6]
    or %g0, 0x03, %o1
    stb %o1, [%l6]
    or %g0, 3, %o1                                          /* WR3: 8 bits, receiver on */
    stb %o1, [%l6]
    or %g0, 0xC1, %o1
    stb %o1, [%l6]
    or %g0, 5, %o1                                          /* WR5: 8 bits, transmitter on */
    stb %o1, [%l6]
    or %g0, 0x68, %o1
    stb %o1, [%l6]
    subcc %l3, 1, %l3
    bne 3b
    or %g0, 0, %l6                                          /* (then channel B at 0) */
    SET(4, %l6)
    /* reset: 0xFF, 4, 0x7F */
    or %g0, 0x01, %o1
    stb %o1, [%l6 + 2]
    call getc
    nop
    CHECK(%o0, 0xFF, 1)
    call getc
    nop
    CHECK(%o0, 0x04, 2)
    call getc
    nop
    CHECK(%o0, 0x7F, 3)
    /* the layout: 0xFE, 0 */
    or %g0, 0x0F, %o1
    stb %o1, [%l6 + 2]
    call getc
    nop
    CHECK(%o0, 0xFE, 4)
    call getc
    nop
    CHECK(%o0, 0x00, 5)
    /* the LEDs: no answer (the next byte is theirs, not a reset) */
    or %g0, 0x0E, %o1
    stb %o1, [%l6 + 2]
    call wait_tx
    nop
    or %g0, 0x01, %o1
    stb %o1, [%l6 + 2]
    call wait_tx
    nop
    SET(40000, %o2)                                         /* (two characters' time) */
4:  subcc %o2, 1, %o2
    bne 4b
    nop
    ldub [%l6], %o0
    and %o0, 1, %o0
    CHECK(%o0, 0, 6)                                        /* nothing came */
    DONE

/* A character from channel A (RR0 bit 0), ~100 ms at most: -1 if none */
getc:
    SET(400000, %o2)
1:  ldub [%l6], %o3
    andcc %o3, 1, %g0
    bne 2f
    subcc %o2, 1, %o2
    bne 1b
    nop
    retl
    or %g0, -1, %o0
2:  retl
    ldub [%l6 + 2], %o0

/* channel A's transmit buffer empty (RR0 bit 2) */
wait_tx:
1:  ldub [%l6], %o3
    andcc %o3, 4, %g0
    be 1b
    nop
    retl
    nop

dacc:
    DACC_HANDLER

    .org 0x2000                             /* (machine_test idles the CPU here afterwards) */
idle:
    ba idle
    nop
