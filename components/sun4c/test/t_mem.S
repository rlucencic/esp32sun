/* Memory (run with 8 MB: sets 0 and 1 of 4 MB): a 4 MB set's mirrors,
 * the sets apart, an empty set (writes lost, all ones read, no trap),
 * PA26, PA27 and VME space time out, big-endian bytes.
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
    PTE(0x0000, PTE_V | PTE_W | PTE_S | 0x0000)     /* set 0 */
    PTE(0x1000, PTE_V | PTE_W | PTE_S | 0x0400)     /* set 0 + 4 MB */
    PTE(0x2000, PTE_V | PTE_W | PTE_S | 0x1000)     /* set 1 */
    PTE(0x3000, PTE_V | PTE_W | PTE_S | 0x2000)     /* set 2: empty */
    PTE(0x4000, PTE_V | PTE_W | PTE_S | 0x4000)     /* PA26 */
    PTE(0x5000, PTE_V | PTE_W | PTE_S | 0x8000)     /* PA27 */
    PTE(0x6000, PTE_V | PTE_W | PTE_S | 0x0C00)     /* set 0 + 12 MB */
    PTE(0x7000, PTE_V | PTE_W | PTE_S | PTE_VME)
    SET(0x01234567, %o1)
    st %o1, [%g0]
    SET(0x1000, %l6)
    ld [%l6], %o0
    CHECK(%o0, 0x01234567, 1)
    SET(0x6000, %l6)
    ld [%l6], %o0
    CHECK(%o0, 0x01234567, 2)
    SET(0x89ABCDEF, %o1)
    SET(0x1000, %l6)
    st %o1, [%l6]
    ld [%g0], %o0
    CHECK(%o0, 0x89ABCDEF, 3)
    SET(0x2000, %l6)
    st %g0, [%l6]
    ld [%g0], %o0
    CHECK(%o0, 0x89ABCDEF, 4)
    SET(0x3000, %l6)
    st %g0, [%l6]
    ld [%l6], %o0
    CHECK(%o0, 0xFFFFFFFF, 5)
    ldub [%l6 + 3], %o0
    CHECK(%o0, 0xFF, 6)
    CHECK(%g1, 0, 7)
    SET(0x4000, %l6)
    ld [%l6], %o0
    CHECK(%g1, 1, 8)
    CHECK(%g2, 0x20, 9)                     /* a timeout */
    CHECK(%g3, 0x4000, 10)
    SET(0x5004, %l6)
    st %g0, [%l6]
    CHECK(%g1, 2, 11)
    CHECK(%g2, 0x8020, 12)                  /* a timeout, a write */
    CHECK(%g3, 0x5004, 13)
    SET(0x7000, %l6)
    ld [%l6], %o0
    CHECK(%g1, 3, 14)
    CHECK(%g2, 0x20, 15)
    SET(0x01020304, %o1)
    st %o1, [%g0]
    ldub [%g0 + 1], %o0
    CHECK(%o0, 2, 16)
    lduh [%g0 + 2], %o0
    CHECK(%o0, 0x0304, 17)
    SET(0x2000, %l6)
    SET(0xA0B0C0D0, %o1)
    st %o1, [%l6 + 8]
    DONE

dacc:
    DACC_HANDLER
