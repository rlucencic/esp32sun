/*
 * Test PROMs for the sun4c machine (machine_test.c runs them as the boot
 * PROM): the CPU starts at 0 in boot state, supervisor, traps disabled; its
 * registers are 0 from power-on. Assembled at 0 without a linker: code
 * reaches labels by branches, absolute addresses are written as numbers.
 *
 * %g6 counts the checks, %g7 the failed ones, %g4 holds the last failed
 * one's number; %g5 is CHECK's. A test ends with DONE (ta 1 with traps
 * disabled: the CPU's error mode, where the harness stops); the trap
 * handlers count in %g1 and leave the SER and SEVAR in %g2 and %g3.
 */
#define SET(v, r)       sethi %hi(v), r; or r, %lo(v), r
#define CHECK(r, v, id) SET(v, %g5); cmp r, %g5; be 98f; nop; add %g7, 1, %g7; or %g0, id, %g4; 98: add %g6, 1, %g6
/* lo <= r <= hi, unsigned */
#define RANGE(r, lo, hi, id) SET(lo, %g5); cmp r, %g5; blu 97f; nop; SET(hi, %g5); cmp r, %g5; bleu 98f; nop; \
                        97: add %g7, 1, %g7; or %g0, id, %g4; 98: add %g6, 1, %g6
#define DONE            wr %g0, 0x80, %psr; nop; nop; nop; ta 1
/* A trap table entry (in ascending order): tt's 16 bytes, a branch to its handler */
#define ENTRY(tt, label) .org (tt) * 16; ba label; rd %psr, %l0

/* PSR: supervisor, traps enabled, PIL 15 (no interrupts) or 0 */
#define PSR_QUIET       0xFA0
#define PSR_OPEN        0x0A0

/* The MMU: a segment's PMEG, a page's entry (in the current context) */
#define SEG(va, pmeg)   SET(va, %l4); or %g0, pmeg, %l5; stba %l5, [%l4] 3
#define PTE(va, pte)    SET(va, %l4); SET(pte, %l5); sta %l5, [%l4] 4
#define PTE_V           0x80000000
#define PTE_W           0x40000000
#define PTE_S           0x20000000
#define PTE_IO          0x04000000      /* type 1 */
#define PTE_VME         0x08000000      /* type 2 */

/* System space (ASI 2) */
#define SYS_CONTEXT     0x30000000
#define SYS_ENABLE      0x40000000
#define SYS_SER         0x60000000

/* The data access handler: counts, the SER (read: cleared) and the SEVAR,
 * then the instruction after the one that faulted
 */
#define DACC_HANDLER    SET(SYS_SER, %l4); lda [%l4] 2, %g2; add %l4, 4, %l4; lda [%l4] 2, %g3; \
                        add %g1, 1, %g1; jmp %l2; rett %l2 + 4
