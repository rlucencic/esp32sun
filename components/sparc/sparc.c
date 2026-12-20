/*
 * The SPARC integer unit (sparc.h), from The SPARC Architecture Manual
 * Version 8's instruction definitions (Appendix B) and its ISP
 * descriptions (Appendix C); V7 is V8 less what `model.v8` adds.
 *
 * PC and nPC as the architecture has them: an instruction runs at PC, a
 * delayed control transfer changes nPC, the annul bit skips the delay
 * slot. Traps are precise: an instruction that traps changes nothing but
 * what the trap does. The register windows: window w's outs at w[16w],
 * its locals at w[16w + 8], its ins the outs of window w + 1 (mod
 * NWINDOWS); the current window's 24 kept flat in r[] (copied as CWP
 * changes).
 *
 * Not here yet: the FPU (EF can't be set: every FP instruction traps
 * fp_disabled), a coprocessor (none on Sun's machines: cp_disabled).
 */
#include <string.h>
#include "sparc.h"

/* Clocks an instruction takes, from the Fujitsu MB86901 Product
 * Description's table (1988): most 1, loads 2, stores 3, the doubles one
 * more, LDSTUB 4, JMPL and RETT 2; a branch 1 taken, 2 not; Ticc 1, 4 when
 * it traps. A trap's entry 3 (the interrupt response's best case; Ticc's
 * 1 + 3). An annulled delay slot: a cycle when the branch was taken
 * (BA,a), within the untaken branch's second cycle otherwise (our reading)
 */
enum { CLK_LOAD = 2, CLK_STORE = 3, CLK_LDD = 3, CLK_STD = 4, CLK_ATOMIC = 4, CLK_JMPL = 2, CLK_TRAP = 3 };

enum { ICC_C = 1, ICC_V = 2, ICC_Z = 4, ICC_N = 8 };

/* The current window's 24 registers from w[] into r[] (CWP's), or back */
static void load_window(sparc_t *s)
{
    const uint32_t *outs = &s->w[s->cwp * 16];
    memcpy(&s->r[8], outs, 16 * sizeof(uint32_t));
    memcpy(&s->r[24], &s->w[((s->cwp + 1) % s->model.nwindows) * 16], 8 * sizeof(uint32_t));
}

static void store_window(sparc_t *s)
{
    memcpy(&s->w[s->cwp * 16], &s->r[8], 16 * sizeof(uint32_t));
    memcpy(&s->w[((s->cwp + 1) % s->model.nwindows) * 16], &s->r[24], 8 * sizeof(uint32_t));
}

static void set_cwp(sparc_t *s, uint8_t cwp)
{
    store_window(s);
    s->cwp = cwp;
    load_window(s);
}

/* The slow checks step makes before an instruction: wanted? */
static inline void update_attn(sparc_t *s)
{
    s->attn = s->error_mode || s->hook || (s->et && s->irl && (s->irl == 15 || s->irl > s->pil));
}

void sparc_set_reg(sparc_t *s, int r, uint32_t v)
{
    if (r & 31) {
        s->r[r & 31] = v;
    }
}

uint32_t sparc_window_reg(const sparc_t *s, int window, int r)
{
    const int n = s->model.nwindows;
    window %= n;
    r &= 15;
    if (window == s->cwp) {
        return s->r[8 + r];
    }
    if (r < 8 && window == (s->cwp + 1) % n) {
        return s->r[24 + r];
    }
    return s->w[window * 16 + r];
}

void sparc_set_window_reg(sparc_t *s, int window, int r, uint32_t v)
{
    const int n = s->model.nwindows;
    window %= n;
    r &= 15;
    s->w[window * 16 + r] = v;
    if (window == s->cwp) {
        s->r[8 + r] = v;
    } else if (r < 8 && window == (s->cwp + 1) % n) {
        s->r[24 + r] = v;
    }
}

static inline uint32_t R(const sparc_t *s, int r)
{
    return s->r[r];
}

static inline void W(sparc_t *s, int r, uint32_t v)
{
    if (r) {
        s->r[r] = v;
    }
}

uint32_t sparc_get_psr(const sparc_t *s)
{
    return (uint32_t)s->model.impl << 28 | (uint32_t)s->model.ver << 24 | (uint32_t)s->icc << 20 |
           (uint32_t)s->ec << 13 | (uint32_t)s->ef << 12 | (uint32_t)s->pil << 8 | (uint32_t)s->s << 7 |
           (uint32_t)s->ps << 6 | (uint32_t)s->et << 5 | s->cwp;
}

void sparc_set_psr(sparc_t *s, uint32_t psr)
{
    s->icc = (psr >> 20) & 15;
    s->ec = 0;                          /* no coprocessor */
    s->ef = s->model.fpu_ver ? ((psr >> 12) & 1) : 0;
    s->pil = (psr >> 8) & 15;
    s->s = (psr >> 7) & 1;
    s->ps = (psr >> 6) & 1;
    s->et = (psr >> 5) & 1;
    set_cwp(s, (uint8_t)((psr & 31) % s->model.nwindows));
    update_attn(s);
}

void sparc_init(sparc_t *s, const sparc_model_t *model, const sparc_bus_t *bus)
{
    memset(s, 0, sizeof(*s));
    s->model = *model;
    if (s->model.nwindows < 2 || s->model.nwindows > SPARC_MAX_WINDOWS) {
        s->model.nwindows = 8;
    }
    s->bus = *bus;
    s->ftag = 2;
    s->fsr = (uint32_t)(s->model.fpu_ver & 7u) << 17;
    load_window(s);
}

void sparc_reset(sparc_t *s)
{
    s->et = 0;
    s->ef = 0;
    s->s = 1;
    s->pc = 0;
    s->npc = 4;
    s->error_mode = false;
    s->last_tt = SPARC_TT_RESET;
    s->tbr &= ~0xFF0u;
    s->fsr = (uint32_t)(s->model.fpu_ver & 7u) << 17;
    s->irl = 0;
    update_attn(s);
}

void sparc_set_irl(sparc_t *s, int level)
{
    s->irl = (uint8_t)(level & 15);
    update_attn(s);
}

/* ---- Traps ---- */

static void trap(sparc_t *s, int tt)
{
    s->traps++;
    s->last_tt = (uint8_t)tt;
    s->tbr = (s->tbr & ~0xFF0u) | (uint32_t)(tt & 0xFF) << 4;
    if (!s->et) {
        s->error_mode = true;           /* (the machine's watchdog resets it) */
        s->attn = 1;
        sparc_end_run(s);
        return;
    }
    s->et = 0;
    s->ps = s->s;
    s->s = 1;
    set_cwp(s, (uint8_t)((s->cwp + s->model.nwindows - 1) % s->model.nwindows));
    update_attn(s);
    W(s, 17, s->pc);
    W(s, 18, s->npc);
    s->pc = s->tbr;
    s->npc = s->tbr + 4;
    s->budget -= CLK_TRAP;
}

/* ---- Condition codes ---- */

static inline uint8_t nz(uint32_t r)
{
    return (uint8_t)((r >> 31 ? ICC_N : 0) | (r == 0 ? ICC_Z : 0));
}

static inline uint8_t add_cc(uint32_t a, uint32_t b, uint32_t r)
{
    uint32_t v = (a & b & ~r) | (~a & ~b & r);
    uint32_t c = (a & b) | ((a | b) & ~r);
    return (uint8_t)(nz(r) | (v >> 31 ? ICC_V : 0) | (c >> 31 ? ICC_C : 0));
}

static inline uint8_t sub_cc(uint32_t a, uint32_t b, uint32_t r)
{
    uint32_t v = (a & ~b & ~r) | (~a & b & r);
    uint32_t c = (~a & b) | (r & (~a | b));
    return (uint8_t)(nz(r) | (v >> 31 ? ICC_V : 0) | (c >> 31 ? ICC_C : 0));
}

static bool cond(const sparc_t *s, int c)
{
    const int n = (s->icc >> 3) & 1, z = (s->icc >> 2) & 1, v = (s->icc >> 1) & 1, cy = s->icc & 1;
    bool r;
    switch (c & 7) {
    case 0: r = false; break;                   /* never / always */
    case 1: r = z; break;                       /* e / ne */
    case 2: r = z | (n ^ v); break;             /* le / g */
    case 3: r = n ^ v; break;                   /* l / ge */
    case 4: r = cy | z; break;                  /* leu / gu */
    case 5: r = cy; break;                      /* cs / cc */
    case 6: r = n; break;                       /* neg / pos */
    default: r = v; break;                      /* vs / vc */
    }
    return (c & 8) ? !r : r;
}

/* ---- Memory ---- */

static inline int data_asi(const sparc_t *s)
{
    return s->s ? SPARC_ASI_SUPER_DATA : SPARC_ASI_USER_DATA;
}

/* ---- Instructions ---- */

/* A delayed control transfer to target (taken), annulling its delay slot
 * as the annul bit says
 */
static inline void branch(sparc_t *s, bool taken, bool annul, bool always, uint32_t target)
{
    if (taken) {
        if (annul && always) {
            s->pc = target;             /* BA,a: the delay slot skipped */
            s->npc = target + 4;
            s->budget--;
        } else {
            s->pc = s->npc;
            s->npc = target;
        }
    } else if (annul) {
        s->pc = s->npc + 4;             /* not taken with a: the delay slot skipped */
        s->npc += 8;
        s->budget--;                       /* (its second cycle) */
    } else {
        s->pc = s->npc;
        s->npc += 4;
        s->budget--;                       /* (its second cycle) */
    }
}

static inline void next(sparc_t *s)
{
    s->pc = s->npc;
    s->npc += 4;
}

static void arith(sparc_t *s, uint32_t insn)
{
    const int rd = (insn >> 25) & 31, op3 = (insn >> 19) & 63, rs1 = (insn >> 14) & 31;
    const uint32_t a = R(s, rs1);
    const uint32_t b = (insn & 0x2000) ? (uint32_t)((int32_t)(insn << 19) >> 19) : R(s, insn & 31);
    uint32_t r;
    switch (op3) {
    case 0x00: W(s, rd, a + b); break;                          /* ADD */
    case 0x01: W(s, rd, a & b); break;                          /* AND */
    case 0x02: W(s, rd, a | b); break;                          /* OR */
    case 0x03: W(s, rd, a ^ b); break;                          /* XOR */
    case 0x04: W(s, rd, a - b); break;                          /* SUB */
    case 0x05: W(s, rd, a & ~b); break;                         /* ANDN */
    case 0x06: W(s, rd, a | ~b); break;                         /* ORN */
    case 0x07: W(s, rd, ~(a ^ b)); break;                       /* XNOR */
    case 0x08: W(s, rd, a + b + (s->icc & ICC_C)); break;       /* ADDX */
    case 0x0C: W(s, rd, a - b - (s->icc & ICC_C)); break;       /* SUBX */
    case 0x10: r = a + b; s->icc = add_cc(a, b, r); W(s, rd, r); break;
    case 0x11: r = a & b; s->icc = nz(r); W(s, rd, r); break;
    case 0x12: r = a | b; s->icc = nz(r); W(s, rd, r); break;
    case 0x13: r = a ^ b; s->icc = nz(r); W(s, rd, r); break;
    case 0x14: r = a - b; s->icc = sub_cc(a, b, r); W(s, rd, r); break;
    case 0x15: r = a & ~b; s->icc = nz(r); W(s, rd, r); break;
    case 0x16: r = a | ~b; s->icc = nz(r); W(s, rd, r); break;
    case 0x17: r = ~(a ^ b); s->icc = nz(r); W(s, rd, r); break;
    case 0x18: r = a + b + (s->icc & ICC_C); s->icc = add_cc(a, b, r); W(s, rd, r); break;
    case 0x1C: r = a - b - (s->icc & ICC_C); s->icc = sub_cc(a, b, r); W(s, rd, r); break;
    case 0x20: case 0x22: {                                     /* TADDcc, TADDccTV */
        r = a + b;
        uint8_t icc = add_cc(a, b, r);
        if ((a | b) & 3) {
            icc |= ICC_V;
        }
        if (op3 == 0x22 && (icc & ICC_V)) {
            trap(s, SPARC_TT_TAG_OVERFLOW);
            return;
        }
        s->icc = icc;
        W(s, rd, r);
        break;
    }
    case 0x21: case 0x23: {                                     /* TSUBcc, TSUBccTV */
        r = a - b;
        uint8_t icc = sub_cc(a, b, r);
        if ((a | b) & 3) {
            icc |= ICC_V;
        }
        if (op3 == 0x23 && (icc & ICC_V)) {
            trap(s, SPARC_TT_TAG_OVERFLOW);
            return;
        }
        s->icc = icc;
        W(s, rd, r);
        break;
    }
    case 0x24: {                                                /* MULScc */
        uint32_t nv = ((s->icc >> 3) ^ (s->icc >> 1)) & 1;
        uint32_t op1 = nv << 31 | a >> 1;
        uint32_t op2 = (s->y & 1) ? b : 0;
        r = op1 + op2;
        s->y = (s->y >> 1) | (a & 1) << 31;
        s->icc = add_cc(op1, op2, r);
        W(s, rd, r);
        break;
    }
    case 0x25: W(s, rd, a << (b & 31)); break;                  /* SLL */
    case 0x26: W(s, rd, a >> (b & 31)); break;                  /* SRL */
    case 0x27: W(s, rd, (uint32_t)((int32_t)a >> (b & 31))); break;     /* SRA */
    default:
        trap(s, SPARC_TT_ILLEGAL);
        return;
    }
    next(s);
}

/* V8's multiply and divide (UMUL, SMUL, UDIV, SDIV and their cc forms) */
static void muldiv(sparc_t *s, uint32_t insn)
{
    const int rd = (insn >> 25) & 31, op3 = (insn >> 19) & 63, rs1 = (insn >> 14) & 31;
    const uint32_t a = R(s, rs1);
    const uint32_t b = (insn & 0x2000) ? (uint32_t)((int32_t)(insn << 19) >> 19) : R(s, insn & 31);
    const bool cc = op3 & 0x10;
    uint32_t r;
    uint8_t v = 0;
    switch (op3 & 0x0F) {
    case 0x0A: {
        uint64_t p = (uint64_t)a * b;
        s->y = (uint32_t)(p >> 32);
        r = (uint32_t)p;
        break;
    }
    case 0x0B: {
        int64_t p = (int64_t)(int32_t)a * (int32_t)b;
        s->y = (uint32_t)((uint64_t)p >> 32);
        r = (uint32_t)p;
        break;
    }
    case 0x0E: {
        if (b == 0) {
            trap(s, SPARC_TT_DIV_ZERO);
            return;
        }
        uint64_t q = ((uint64_t)s->y << 32 | a) / b;
        if (q > 0xFFFFFFFFu) {
            q = 0xFFFFFFFFu;
            v = ICC_V;
        }
        r = (uint32_t)q;
        break;
    }
    default: {
        if (b == 0) {
            trap(s, SPARC_TT_DIV_ZERO);
            return;
        }
        int64_t n = (int64_t)((uint64_t)s->y << 32 | a);
        int64_t q;
        if (n == INT64_MIN && (int32_t)b == -1) {
            q = INT64_MAX;
        } else {
            q = n / (int32_t)b;
        }
        if (q > INT32_MAX) {
            q = INT32_MAX;
            v = ICC_V;
        } else if (q < INT32_MIN) {
            q = INT32_MIN;
            v = ICC_V;
        }
        r = (uint32_t)q;
        break;
    }
    }
    if (cc) {
        s->icc = nz(r) | v;
    }
    W(s, rd, r);
    next(s);
}

static void control(sparc_t *s, uint32_t insn)
{
    const int rd = (insn >> 25) & 31, op3 = (insn >> 19) & 63, rs1 = (insn >> 14) & 31;
    const uint32_t a = R(s, rs1);
    const uint32_t b = (insn & 0x2000) ? (uint32_t)((int32_t)(insn << 19) >> 19) : R(s, insn & 31);
    const int n = s->model.nwindows;
    switch (op3) {
    case 0x28:                                                  /* RDY (V8: RDASR, STBAR) */
        if (s->model.v8 && rs1 != 0) {
            if (rs1 == 15 && rd == 0) {
                break;                                          /* STBAR */
            }
            trap(s, SPARC_TT_ILLEGAL);
            return;
        }
        W(s, rd, s->y);
        break;
    case 0x29: case 0x2A: case 0x2B:                            /* RDPSR, RDWIM, RDTBR */
        if (!s->s) {
            trap(s, SPARC_TT_PRIVILEGED);
            return;
        }
        W(s, rd, op3 == 0x29 ? sparc_get_psr(s) : op3 == 0x2A ? s->wim : s->tbr);
        break;
    case 0x30:                                                  /* WRY (V8: WRASR) */
        if (s->model.v8 && rd != 0) {
            trap(s, SPARC_TT_ILLEGAL);
            return;
        }
        s->y = a ^ b;
        break;
    case 0x31: {                                                /* WRPSR */
        if (!s->s) {
            trap(s, SPARC_TT_PRIVILEGED);
            return;
        }
        uint32_t v = a ^ b;
        if ((v & 31) >= (uint32_t)n) {
            trap(s, SPARC_TT_ILLEGAL);
            return;
        }
        sparc_set_psr(s, v);
        break;
    }
    case 0x32:                                                  /* WRWIM */
        if (!s->s) {
            trap(s, SPARC_TT_PRIVILEGED);
            return;
        }
        s->wim = (a ^ b) & (n >= 32 ? 0xFFFFFFFFu : (1u << n) - 1);
        break;
    case 0x33:                                                  /* WRTBR */
        if (!s->s) {
            trap(s, SPARC_TT_PRIVILEGED);
            return;
        }
        s->tbr = ((a ^ b) & 0xFFFFF000u) | (s->tbr & 0xFF0u);
        break;
    case 0x38: {                                                /* JMPL */
        uint32_t target = a + b;
        if (target & 3) {
            trap(s, SPARC_TT_ALIGN);
            return;
        }
        W(s, rd, s->pc);
        s->pc = s->npc;
        s->npc = target;
        s->budget -= CLK_JMPL - 1;
        return;
    }
    case 0x39: {                                                /* RETT */
        uint32_t target = a + b;
        uint8_t new_cwp = (uint8_t)((s->cwp + 1) % n);
        if (s->et) {
            trap(s, s->s ? SPARC_TT_ILLEGAL : SPARC_TT_PRIVILEGED);
            return;
        }
        if (!s->s) {
            trap(s, SPARC_TT_PRIVILEGED);       /* (error mode: traps are disabled) */
            return;
        }
        if (s->wim & (1u << new_cwp)) {
            trap(s, SPARC_TT_WINDOW_UNDERFLOW);
            return;
        }
        if (target & 3) {
            trap(s, SPARC_TT_ALIGN);
            return;
        }
        s->et = 1;
        s->pc = s->npc;
        s->npc = target;
        s->s = s->ps;
        set_cwp(s, new_cwp);
        update_attn(s);
        s->budget -= CLK_JMPL - 1;
        return;
    }
    case 0x3A: {                                                /* Ticc */
        if (cond(s, (insn >> 25) & 15)) {
            trap(s, SPARC_TT_TRAP + (int)((a + b) & 0x7F));
            return;
        }
        break;
    }
    case 0x3B:                                                  /* IFLUSH (V8: FLUSH) */
        break;                                                  /* (no instruction cache kept) */
    case 0x3C: case 0x3D: {                                     /* SAVE, RESTORE */
        uint8_t new_cwp = (uint8_t)(op3 == 0x3C ? (s->cwp + n - 1) % n : (s->cwp + 1) % n);
        if (s->wim & (1u << new_cwp)) {
            trap(s, op3 == 0x3C ? SPARC_TT_WINDOW_OVERFLOW : SPARC_TT_WINDOW_UNDERFLOW);
            return;
        }
        uint32_t r = a + b;                                     /* (the old window's registers) */
        set_cwp(s, new_cwp);
        W(s, rd, r);
        break;
    }
    default:
        trap(s, SPARC_TT_ILLEGAL);
        return;
    }
    next(s);
}

#include "sparc_fpu.h"

static void memory(sparc_t *s, uint32_t insn)
{
    const int rd = (insn >> 25) & 31, op3 = (insn >> 19) & 63, rs1 = (insn >> 14) & 31;
    const bool imm = insn & 0x2000;
    const uint32_t addr = R(s, rs1) + (imm ? (uint32_t)((int32_t)(insn << 19) >> 19) : R(s, insn & 31));
    int asi = data_asi(s);

    if (op3 >= 0x20) {
        if (op3 >= 0x30) {
            trap(s, SPARC_TT_CP_DISABLED);
            return;
        }
        fpu_load_store(s, insn, asi, addr);
        return;
    }
    if (op3 & 0x10) {                                           /* alternate space */
        if (imm) {
            trap(s, SPARC_TT_ILLEGAL);
            return;
        }
        if (!s->s) {
            trap(s, SPARC_TT_PRIVILEGED);
            return;
        }
        asi = (insn >> 5) & 0xFF;
    }
    uint32_t v, v2;
    switch (op3 & 0x0F) {
    case 0x00:                                                  /* LD */
        if (addr & 3) { trap(s, SPARC_TT_ALIGN); return; }
        if (s->bus.read(s->bus.ctx, asi, addr, 4, &v)) { trap(s, SPARC_TT_DATA_ACCESS); return; }
        W(s, rd, v);
        s->budget -= CLK_LOAD - 1;
        break;
    case 0x01: case 0x09:                                       /* LDUB, LDSB */
        if (s->bus.read(s->bus.ctx, asi, addr, 1, &v)) { trap(s, SPARC_TT_DATA_ACCESS); return; }
        W(s, rd, (op3 & 0x08) ? (uint32_t)(int8_t)v : (v & 0xFF));
        s->budget -= CLK_LOAD - 1;
        break;
    case 0x02: case 0x0A:                                       /* LDUH, LDSH */
        if (addr & 1) { trap(s, SPARC_TT_ALIGN); return; }
        if (s->bus.read(s->bus.ctx, asi, addr, 2, &v)) { trap(s, SPARC_TT_DATA_ACCESS); return; }
        W(s, rd, (op3 & 0x08) ? (uint32_t)(int16_t)v : (v & 0xFFFF));
        s->budget -= CLK_LOAD - 1;
        break;
    case 0x03:                                                  /* LDD */
        if (addr & 7) { trap(s, SPARC_TT_ALIGN); return; }
        if (s->bus.read(s->bus.ctx, asi, addr, 4, &v) || s->bus.read(s->bus.ctx, asi, addr + 4, 4, &v2)) {
            trap(s, SPARC_TT_DATA_ACCESS);
            return;
        }
        W(s, rd & ~1, v);
        W(s, rd | 1, v2);
        s->budget -= CLK_LDD - 1;
        break;
    case 0x04:                                                  /* ST */
        if (addr & 3) { trap(s, SPARC_TT_ALIGN); return; }
        if (s->bus.write(s->bus.ctx, asi, addr, 4, R(s, rd))) { trap(s, SPARC_TT_DATA_ACCESS); return; }
        s->budget -= CLK_STORE - 1;
        break;
    case 0x05:                                                  /* STB */
        if (s->bus.write(s->bus.ctx, asi, addr, 1, R(s, rd) & 0xFF)) { trap(s, SPARC_TT_DATA_ACCESS); return; }
        s->budget -= CLK_STORE - 1;
        break;
    case 0x06:                                                  /* STH */
        if (addr & 1) { trap(s, SPARC_TT_ALIGN); return; }
        if (s->bus.write(s->bus.ctx, asi, addr, 2, R(s, rd) & 0xFFFF)) { trap(s, SPARC_TT_DATA_ACCESS); return; }
        s->budget -= CLK_STORE - 1;
        break;
    case 0x07:                                                  /* STD */
        if (addr & 7) { trap(s, SPARC_TT_ALIGN); return; }
        if (s->bus.write(s->bus.ctx, asi, addr, 4, R(s, rd & ~1)) ||
            s->bus.write(s->bus.ctx, asi, addr + 4, 4, R(s, rd | 1))) {
            trap(s, SPARC_TT_DATA_ACCESS);
            return;
        }
        s->budget -= CLK_STD - 1;
        break;
    case 0x0D:                                                  /* LDSTUB */
        if (s->bus.ldstub) {
            if (s->bus.ldstub(s->bus.ctx, asi, addr, &v)) { trap(s, SPARC_TT_DATA_ACCESS); return; }
        } else if (s->bus.read(s->bus.ctx, asi, addr, 1, &v) || s->bus.write(s->bus.ctx, asi, addr, 1, 0xFF)) {
            trap(s, SPARC_TT_DATA_ACCESS);
            return;
        }
        W(s, rd, v & 0xFF);
        s->budget -= CLK_ATOMIC - 1;
        break;
    case 0x0F:                                                  /* SWAP (V8) */
        if (!s->model.v8) { trap(s, SPARC_TT_ILLEGAL); return; }
        if (addr & 3) { trap(s, SPARC_TT_ALIGN); return; }
        if (s->bus.read(s->bus.ctx, asi, addr, 4, &v) || s->bus.write(s->bus.ctx, asi, addr, 4, R(s, rd))) {
            trap(s, SPARC_TT_DATA_ACCESS);
            return;
        }
        W(s, rd, v);
        s->budget -= CLK_ATOMIC - 1;
        break;
    default:
        trap(s, SPARC_TT_ILLEGAL);
        return;
    }
    next(s);
}

/* An instruction from the code page the last fetch found, or through the
 * bus (and the page noted for the next ones); false: the fetch failed
 */
static inline bool fetch(sparc_t *s, uint32_t *insn)
{
    const uint32_t tag = (s->pc & ~0xFFFu) | s->s;
    if (s->ftag == tag) {
        /* (bytes and shifts: the P4's RISC-V has no byte swap, __builtin_bswap32
           is a call into its ROM) */
        const uint8_t *p = s->fpage + (s->pc & 0xFFF);
        *insn = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
        return true;
    }
    const int asi = s->s ? SPARC_ASI_SUPER_INSN : SPARC_ASI_USER_INSN;
    if (s->bus.fetch(s->bus.ctx, asi, s->pc, insn)) {
        return false;
    }
    if (s->bus.fetch_page) {
        s->fpage = s->bus.fetch_page(s->bus.ctx, asi, s->pc);
        s->ftag = s->fpage ? tag : 2;
    }
    return true;
}

/* One instruction (or a trap): 1 if an instruction ran */
static inline __attribute__((always_inline)) int step(sparc_t *s)
{
    if (s->attn) {
        if (s->error_mode) {
            return 0;
        }
        if (s->et && s->irl && (s->irl == 15 || s->irl > s->pil)) {
            trap(s, SPARC_TT_INTERRUPT + s->irl);
            return 0;
        }
        if (s->hook) {
            s->hook(s);
        }
    }
    uint32_t insn;
    if (!fetch(s, &insn)) {
        trap(s, SPARC_TT_INSN_ACCESS);
        return 0;
    }
    s->budget--;
    switch (insn >> 30) {
    case 0: {                                                   /* SETHI, branches, UNIMP */
        const int op2 = (insn >> 22) & 7;
        const uint32_t target = s->pc + ((uint32_t)((int32_t)(insn << 10) >> 10) << 2);
        const int c = (insn >> 25) & 15;
        const bool annul = insn & 0x20000000u;
        switch (op2) {
        case 4:                                                 /* SETHI */
            W(s, (insn >> 25) & 31, insn << 10);
            next(s);
            break;
        case 2:                                                 /* Bicc */
            branch(s, cond(s, c), annul, (c & 7) == 0, target);
            break;
        case 6:                                                 /* FBfcc */
            if (!s->ef) {
                trap(s, SPARC_TT_FP_DISABLED);
            } else {
                branch(s, fpu_cond(s->fsr, c), annul, (c & 7) == 0, target);
            }
            break;
        case 7:                                                 /* CBccc: no coprocessor */
            trap(s, SPARC_TT_CP_DISABLED);
            break;
        default:                                                /* UNIMP and the unassigned */
            trap(s, SPARC_TT_ILLEGAL);
            break;
        }
        break;
    }
    case 1: {                                                   /* CALL */
        const uint32_t pc = s->pc;
        W(s, 15, pc);
        s->pc = s->npc;
        s->npc = pc + (insn << 2);
        break;
    }
    case 2: {
        const int op3 = (insn >> 19) & 63;
        if (op3 < 0x28) {
            if (op3 < 0x20 && ((op3 & 0x0E) == 0x0A || (op3 & 0x0E) == 0x0E)) {
                if (s->model.v8) {
                    muldiv(s, insn);            /* UMUL, SMUL, UDIV, SDIV (cc) */
                } else {
                    trap(s, SPARC_TT_ILLEGAL);  /* (V7: none) */
                }
                break;
            }
            arith(s, insn);
        } else if (op3 == 0x34) {
            fpu_op1(s, insn);                                   /* FPop1 */
        } else if (op3 == 0x35) {
            fpu_op2(s, insn);                                   /* FPop2 */
        } else if (op3 == 0x36 || op3 == 0x37) {
            trap(s, SPARC_TT_CP_DISABLED);
        } else {
            control(s, insn);
        }
        break;
    }
    default:
        memory(s, insn);
        break;
    }
    return 1;
}

void sparc_step(sparc_t *s)
{
    update_attn(s);                     /* (a hook set since) */
    s->insns += (uint64_t)step(s);
    s->clk_base = sparc_clk(s);
    s->run_len = s->budget = 0;
}

uint64_t sparc_run(sparc_t *s, uint64_t until)
{
    uint64_t now = sparc_clk(s);
    uint64_t len = until > now ? until - now : 0;
    s->clk_base = now;
    s->run_len = s->budget = (int32_t)(len > 0x40000000u ? 0x40000000u : len);
    update_attn(s);
    uint32_t n = 0;
    while (s->budget > 0) {
        n += (uint32_t)step(s);
    }
    s->clk_base = sparc_clk(s);
    s->run_len = s->budget = 0;
    s->insns += n;
    return n;
}
