#pragma once

/*
 * A SPARC integer unit, interpreted, platform independent: SPARC V7 (the
 * SPARCstation 1's Fujitsu MB86901A) first, V8's additions as an option for
 * later machines. Written from The SPARC Architecture Manual (Version 8,
 * SPARC International; V7 is V8 without UMUL/SMUL/UDIV/SDIV, SWAP, STBAR
 * and the ancillary state registers).
 *
 * It knows nothing of the machine around it: every access goes through the
 * bus callbacks with its address space identifier (ASI), the interrupt
 * request level comes in through sparc_set_irl(). A bus access that fails
 * (the MMU's protection or a missing page, a bus error) makes the access's
 * trap (instruction_access_exception or data_access_exception).
 *
 * Time is the CPU's clocks: each instruction its documented count, plus
 * whatever the bus adds (sparc_t.clk, which the callbacks may advance for
 * wait states).
 */
#include <stdbool.h>
#include <stdint.h>

#define SPARC_MAX_WINDOWS   32

/* Trap types (tt) */
enum {
    SPARC_TT_RESET = 0x00,
    SPARC_TT_INSN_ACCESS = 0x01,        /* instruction_access_exception */
    SPARC_TT_ILLEGAL = 0x02,
    SPARC_TT_PRIVILEGED = 0x03,
    SPARC_TT_FP_DISABLED = 0x04,
    SPARC_TT_WINDOW_OVERFLOW = 0x05,
    SPARC_TT_WINDOW_UNDERFLOW = 0x06,
    SPARC_TT_ALIGN = 0x07,              /* mem_address_not_aligned */
    SPARC_TT_FP_EXCEPTION = 0x08,
    SPARC_TT_DATA_ACCESS = 0x09,        /* data_access_exception */
    SPARC_TT_TAG_OVERFLOW = 0x0A,
    SPARC_TT_INTERRUPT = 0x10,          /* + level 1-15 */
    SPARC_TT_CP_DISABLED = 0x24,
    SPARC_TT_DIV_ZERO = 0x2A,           /* (V8) */
    SPARC_TT_TRAP = 0x80,               /* + Ticc's number */
};

/* The standard address spaces */
enum {
    SPARC_ASI_USER_INSN = 0x08,
    SPARC_ASI_SUPER_INSN = 0x09,
    SPARC_ASI_USER_DATA = 0x0A,
    SPARC_ASI_SUPER_DATA = 0x0B,
};

/* The model: what differs between implementations */
typedef struct {
    int nwindows;                       /* register windows: the MB86901's 7 */
    uint8_t impl, ver;                  /* PSR's implementation and version */
    uint8_t fpu_ver;                    /* FSR.ver (0: no FPU; 3: Weitek 3170) */
    bool v8;                            /* V8's instructions */
} sparc_model_t;

/* The machine's side. Accesses are big-endian values of 1, 2 or 4 bytes
 * (doublewords as two words, the even address first); a non-zero
 * return from an access is a failure (its trap), nothing changed.
 */
typedef struct {
    void *ctx;
    int (*fetch)(void *ctx, int asi, uint32_t addr, uint32_t *insn);
    int (*read)(void *ctx, int asi, uint32_t addr, int size, uint32_t *value);
    int (*write)(void *ctx, int asi, uint32_t addr, int size, uint32_t value);
    /* LDSTUB's read and write of 0xFF, one indivisible access (NULL: a read
     * then a write)
     */
    int (*ldstub)(void *ctx, int asi, uint32_t addr, uint32_t *value);
    /* Optional, for speed: the host memory of the 4 KB page an instruction
     * fetch at addr just found (big-endian bytes; NULL: none). The CPU then
     * fetches from that page without a call until the machine says its
     * mappings changed (sparc_flush_fetch()).
     */
    const uint8_t *(*fetch_page)(void *ctx, int asi, uint32_t addr);
} sparc_bus_t;

typedef struct sparc {
    /* the current window's registers, flat: r[0] 0 (writes to %g0 dropped),
       the globals, then outs, locals, ins (copied to and from w[] as CWP
       changes) */
    uint32_t r[32];
    uint32_t pc, npc;
    /* Time: the CPU's clocks since power-on are clk_base + run_len - budget
       (sparc_clk()); a run counts its budget down to its end */
    uint64_t clk_base;
    int32_t budget, run_len;
    /* the code page fetched from (bus.fetch_page): its tag (address | S; 2: none), memory */
    uint32_t ftag;
    const uint8_t *fpage;

    /* PSR, field by field */
    uint8_t icc;                        /* N Z V C as bits 3-0 */
    uint8_t s, ps, et, ef, ec, pil, cwp;
    uint32_t wim, tbr, y;
    uint32_t f[32];                     /* FPU registers (f0-f31; doubles in even/odd pairs) */
    uint32_t fsr;                       /* Floating-Point State Register */
    uint8_t irl;                        /* the interrupt request level, 0-15 */

    bool error_mode;                    /* a trap with traps disabled: stopped */
    uint8_t last_tt;                    /* the last trap's type (error mode's too) */

    uint32_t w[SPARC_MAX_WINDOWS * 16];  /* window w's outs at 16w, locals at 16w + 8 (the current one's in r[]) */
    uint8_t attn;                       /* error mode, a hook or an interrupt to take: step's slow checks */

    sparc_model_t model;
    sparc_bus_t bus;

    uint64_t insns;                     /* instructions executed */
    uint64_t traps;                     /* traps taken (error mode's included) */
    /* A hook before each instruction (NULL: none): traces, breakpoints */
    void (*hook)(struct sparc *s);
    /* The debugger (emudbg.h): NULL without one */
    void *dbg;
    const uint8_t *dbg_map;
} sparc_t;

void sparc_init(sparc_t *s, const sparc_model_t *model, const sparc_bus_t *bus);
/* The reset trap: supervisor, traps disabled, PC 0 */
void sparc_reset(sparc_t *s);
/* Runs until the clock reaches `until` (or error mode, or sparc_end_run());
 * returns the instructions run
 */
uint64_t sparc_run(sparc_t *s, uint64_t until);

/* The CPU's clocks since power-on (exact inside a run too: bus callbacks) */
static inline uint64_t sparc_clk(const sparc_t *s)
{
    return s->clk_base + (uint32_t)(s->run_len - s->budget);
}

/* From a bus callback: sparc_run() returns after the instruction under way */
static inline void sparc_end_run(sparc_t *s)
{
    s->clk_base = sparc_clk(s);
    s->run_len = s->budget = 0;
}

/* From a bus callback: the run ends at `until` if that's sooner (a device's
 * next event moved closer)
 */
static inline void sparc_set_until(sparc_t *s, uint64_t until)
{
    uint64_t now = sparc_clk(s);
    if (s->budget > 0 && until < now + (uint32_t)s->budget) {
        s->clk_base = now;
        s->run_len = s->budget = until > now ? (int32_t)(until - now) : 0;
    }
}

/* Time passing outside the CPU (a reset's) */
static inline void sparc_add_clk(sparc_t *s, uint32_t clocks)
{
    s->clk_base += clocks;
}

/* The machine's mappings changed: fetches go through the bus again */
static inline void sparc_flush_fetch(sparc_t *s)
{
    s->ftag = 2;
}
/* One instruction (or the trap it, or an interrupt, makes) */
void sparc_step(sparc_t *s);
void sparc_set_irl(sparc_t *s, int level);

uint32_t sparc_get_psr(const sparc_t *s);
void sparc_set_psr(sparc_t *s, uint32_t psr);  /* (CWP's window registers follow) */
static inline uint32_t sparc_reg(const sparc_t *s, int r) { return s->r[r & 31]; }
void sparc_set_reg(sparc_t *s, int r, uint32_t v);
/* Any window's register (0-7 its outs, 8-15 its locals), the current one's
 * included (for tests and debuggers)
 */
uint32_t sparc_window_reg(const sparc_t *s, int window, int r);
void sparc_set_window_reg(sparc_t *s, int window, int r, uint32_t v);

/* An instruction as text (DOS DEBUG's terseness, the assembler's syntax):
 * at pc (for branch targets), into buf; returns buf
 */
char *sparc_disasm(uint32_t insn, uint32_t pc, char *buf, int len);
