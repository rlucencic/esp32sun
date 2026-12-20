/*
 * SPARC V7/V8 IEEE 754 FPU (Weitek 3170, FSR version 3): included by sparc.c.
 *
 * Implements LDF/LDDF/LDFSR/STF/STDF/STFSR/STDFQ, FBfcc, FPop1 (single and
 * double arithmetic, sqrt, conversions, mov/neg/abs) and FPop2 (FCMP/FCMPE).
 * Unimplemented/quad ops set FSR.ftt = 3 (unimplemented_FPop) and trap
 * SPARC_TT_FP_EXCEPTION so SunOS's kernel emulator can handle them.
 */
#include <fenv.h>
#include <math.h>

enum {
    FSR_FTT_NONE = 0,
    FSR_FTT_IEEE = 1,
    FSR_FTT_UNIMP = 3,
};

/* FSR exception bits (in cexc bits 4:0, aexc bits 9:5, TEM bits 27:23):
 * bit 4 NV, bit 3 OF, bit 2 UF, bit 1 DZ, bit 0 NX
 */
enum { FEX_NV = 16, FEX_OF = 8, FEX_UF = 4, FEX_DZ = 2, FEX_NX = 1 };

static inline float fpu_get_s(const sparc_t *s, int r)
{
    float v;
    memcpy(&v, &s->f[r & 31], 4);
    return v;
}

static inline void fpu_set_s(sparc_t *s, int r, float v)
{
    uint32_t u;
    memcpy(&u, &v, 4);
    s->f[r & 31] = u;
}

static inline double fpu_get_d(const sparc_t *s, int r)
{
    uint64_t u = (uint64_t)s->f[r & 30] << 32 | s->f[(r & 30) | 1];
    double v;
    memcpy(&v, &u, 8);
    return v;
}

static inline void fpu_set_d(sparc_t *s, int r, double v)
{
    uint64_t u;
    memcpy(&u, &v, 8);
    s->f[r & 30] = (uint32_t)(u >> 32);
    s->f[(r & 30) | 1] = (uint32_t)u;
}

static inline void fpu_set_ftt(sparc_t *s, unsigned ftt)
{
    s->fsr = (s->fsr & ~(7u << 14)) | ((ftt & 7u) << 14);
}

static int fpu_begin_round(const sparc_t *s)
{
    static const int rm[4] = { FE_TONEAREST, FE_TOWARDZERO, FE_UPWARD, FE_DOWNWARD };
    int old = fegetround();
    fesetround(rm[(s->fsr >> 30) & 3]);
    feclearexcept(FE_ALL_EXCEPT);
    return old;
}

/* Finish an IEEE 754 FPop: record cexc/aexc, trap if enabled by TEM.
 * Returns true if an fp_exception trap was raised (result must NOT be written).
 */
static bool fpu_end_round(sparc_t *s, int old_rm)
{
    int fe = fetestexcept(FE_ALL_EXCEPT);
    fesetround(old_rm);
    uint32_t cexc = 0;
    if (fe & FE_INVALID)   cexc |= FEX_NV;
    if (fe & FE_OVERFLOW)  cexc |= FEX_OF;
    if (fe & FE_UNDERFLOW) cexc |= FEX_UF;
    if (fe & FE_DIVBYZERO) cexc |= FEX_DZ;
    if (fe & FE_INEXACT)   cexc |= FEX_NX;
    uint32_t tem = (s->fsr >> 23) & 0x1Fu;
    if (cexc & tem) {
        s->fsr = (s->fsr & ~0x1Fu) | cexc;
        fpu_set_ftt(s, FSR_FTT_IEEE);
        trap(s, SPARC_TT_FP_EXCEPTION);
        return true;
    }
    s->fsr = (s->fsr & ~0x1Fu) | cexc | (cexc << 5);
    fpu_set_ftt(s, FSR_FTT_NONE);
    return false;
}

/* FBfcc condition evaluation (SPARC V8 Appendix B, Table B-3):
 * fcc: 0 '=', 1 '<', 2 '>', 3 '?' (unordered)
 */
static bool fpu_cond(uint32_t fsr, int c)
{
    const unsigned fcc = (fsr >> 10) & 3u;
    const bool e = fcc == 0, l = fcc == 1, g = fcc == 2, u = fcc == 3;
    switch (c & 15) {
    case 0x0: return false;             /* FBN */
    case 0x1: return l || g || u;       /* FBNE */
    case 0x2: return l || g;            /* FBLG */
    case 0x3: return u || l;            /* FBUL */
    case 0x4: return l;                 /* FBL */
    case 0x5: return u || g;            /* FBUG */
    case 0x6: return g;                 /* FBG */
    case 0x7: return u;                 /* FBU */
    case 0x8: return true;              /* FBA */
    case 0x9: return e;                 /* FBE */
    case 0xA: return u || e;            /* FBUE */
    case 0xB: return g || e;            /* FBGE */
    case 0xC: return u || g || e;       /* FBUGE */
    case 0xD: return l || e;            /* FBLE */
    case 0xE: return u || l || e;       /* FBULE */
    default:  return e || l || g;       /* FBO */
    }
}

static void fpu_load_store(sparc_t *s, uint32_t insn, int asi, uint32_t addr)
{
    if (!s->ef) {
        trap(s, SPARC_TT_FP_DISABLED);
        return;
    }
    const int rd = (insn >> 25) & 31, op3 = (insn >> 19) & 63;
    uint32_t v, v2;
    switch (op3) {
    case 0x20:                                                  /* LDF */
        if (addr & 3) { trap(s, SPARC_TT_ALIGN); return; }
        if (s->bus.read(s->bus.ctx, asi, addr, 4, &v)) { trap(s, SPARC_TT_DATA_ACCESS); return; }
        s->f[rd] = v;
        s->budget -= CLK_LOAD - 1;
        break;
    case 0x21:                                                  /* LDFSR */
        if (addr & 3) { trap(s, SPARC_TT_ALIGN); return; }
        if (s->bus.read(s->bus.ctx, asi, addr, 4, &v)) { trap(s, SPARC_TT_DATA_ACCESS); return; }
        /* Writable: RD(31:30), TEM(27:23), NS(22), fcc(11:10), aexc(9:5), cexc(4:0);
         * ver(19:17) fixed to model, ftt(16:14) & qne(13) cleared */
        s->fsr = (v & 0xCFC00FFFu) | ((uint32_t)(s->model.fpu_ver & 7u) << 17);
        s->budget -= CLK_LOAD - 1;
        break;
    case 0x23:                                                  /* LDDF */
        if (addr & 7) { trap(s, SPARC_TT_ALIGN); return; }
        if (s->bus.read(s->bus.ctx, asi, addr, 4, &v) || s->bus.read(s->bus.ctx, asi, addr + 4, 4, &v2)) {
            trap(s, SPARC_TT_DATA_ACCESS);
            return;
        }
        s->f[rd & 30] = v;
        s->f[(rd & 30) | 1] = v2;
        s->budget -= CLK_LDD - 1;
        break;
    case 0x24:                                                  /* STF */
        if (addr & 3) { trap(s, SPARC_TT_ALIGN); return; }
        if (s->bus.write(s->bus.ctx, asi, addr, 4, s->f[rd])) { trap(s, SPARC_TT_DATA_ACCESS); return; }
        s->budget -= CLK_STORE - 1;
        break;
    case 0x25:                                                  /* STFSR */
        if (addr & 3) { trap(s, SPARC_TT_ALIGN); return; }
        if (s->bus.write(s->bus.ctx, asi, addr, 4, s->fsr)) { trap(s, SPARC_TT_DATA_ACCESS); return; }
        fpu_set_ftt(s, FSR_FTT_NONE);
        s->budget -= CLK_STORE - 1;
        break;
    case 0x26:                                                  /* STDFQ */
        if (!s->s) { trap(s, SPARC_TT_PRIVILEGED); return; }
        if (addr & 7) { trap(s, SPARC_TT_ALIGN); return; }
        if (s->bus.write(s->bus.ctx, asi, addr, 4, 0) || s->bus.write(s->bus.ctx, asi, addr + 4, 4, 0)) {
            trap(s, SPARC_TT_DATA_ACCESS);
            return;
        }
        s->budget -= CLK_STD - 1;
        break;
    case 0x27:                                                  /* STDF */
        if (addr & 7) { trap(s, SPARC_TT_ALIGN); return; }
        if (s->bus.write(s->bus.ctx, asi, addr, 4, s->f[rd & 30]) ||
            s->bus.write(s->bus.ctx, asi, addr + 4, 4, s->f[(rd & 30) | 1])) {
            trap(s, SPARC_TT_DATA_ACCESS);
            return;
        }
        s->budget -= CLK_STD - 1;
        break;
    default:
        trap(s, SPARC_TT_ILLEGAL);
        return;
    }
    next(s);
}

static void fpu_op1(sparc_t *s, uint32_t insn)
{
    if (!s->ef) {
        trap(s, SPARC_TT_FP_DISABLED);
        return;
    }
    const int rd = (insn >> 25) & 31, rs1 = (insn >> 14) & 31, rs2 = insn & 31;
    const unsigned opf = (insn >> 5) & 0x1FFu;

    /* Non-trapping bit ops */
    switch (opf) {
    case 0x001: s->f[rd] = s->f[rs2]; fpu_set_ftt(s, FSR_FTT_NONE); next(s); return;                /* FMOVs */
    case 0x005: s->f[rd] = s->f[rs2] ^ 0x80000000u; fpu_set_ftt(s, FSR_FTT_NONE); next(s); return;  /* FNEGs */
    case 0x009: s->f[rd] = s->f[rs2] & 0x7FFFFFFFu; fpu_set_ftt(s, FSR_FTT_NONE); next(s); return;  /* FABSs */
    default: break;
    }

    int old_rm = fpu_begin_round(s);
    float rf = 0.0f;
    double rd_val = 0.0;
    int32_t ri = 0;
    int res_kind = 0;                                           /* 1: float, 2: double, 3: int32 */

    switch (opf) {
    case 0x029: rf = sqrtf(fpu_get_s(s, rs2)); res_kind = 1; break;                         /* FSQRTs */
    case 0x02A: rd_val = sqrt(fpu_get_d(s, rs2)); res_kind = 2; break;                      /* FSQRTd */
    case 0x041: rf = fpu_get_s(s, rs1) + fpu_get_s(s, rs2); res_kind = 1; break;            /* FADDs */
    case 0x042: rd_val = fpu_get_d(s, rs1) + fpu_get_d(s, rs2); res_kind = 2; break;        /* FADDd */
    case 0x045: rf = fpu_get_s(s, rs1) - fpu_get_s(s, rs2); res_kind = 1; break;            /* FSUBs */
    case 0x046: rd_val = fpu_get_d(s, rs1) - fpu_get_d(s, rs2); res_kind = 2; break;        /* FSUBd */
    case 0x049: rf = fpu_get_s(s, rs1) * fpu_get_s(s, rs2); res_kind = 1; break;            /* FMULs */
    case 0x04A: rd_val = fpu_get_d(s, rs1) * fpu_get_d(s, rs2); res_kind = 2; break;        /* FMULd */
    case 0x069: rd_val = (double)fpu_get_s(s, rs1) * (double)fpu_get_s(s, rs2); res_kind = 2; break; /* FsMULd */
    case 0x04D: rf = fpu_get_s(s, rs1) / fpu_get_s(s, rs2); res_kind = 1; break;            /* FDIVs */
    case 0x04E: rd_val = fpu_get_d(s, rs1) / fpu_get_d(s, rs2); res_kind = 2; break;        /* FDIVd */
    case 0x0C4: rf = (float)(int32_t)s->f[rs2]; res_kind = 1; break;                        /* FiTOs */
    case 0x0C8: rd_val = (double)(int32_t)s->f[rs2]; res_kind = 2; break;                   /* FiTOd */
    case 0x0C6: rf = (float)fpu_get_d(s, rs2); res_kind = 1; break;                         /* FdTOs */
    case 0x0C9: rd_val = (double)fpu_get_s(s, rs2); res_kind = 2; break;                    /* FsTOd */
    case 0x0D1: {                                                                           /* FsTOi (trunc) */
        float a = fpu_get_s(s, rs2);
        if (isnan(a) || a >= 2147483648.0f) { feraiseexcept(FE_INVALID); ri = 0x7FFFFFFF; }
        else if (a < -2147483648.0f) { feraiseexcept(FE_INVALID); ri = (int32_t)0x80000000u; }
        else { ri = (int32_t)a; if ((float)ri != a) feraiseexcept(FE_INEXACT); }
        res_kind = 3;
        break;
    }
    case 0x0D2: {                                                                           /* FdTOi (trunc) */
        double a = fpu_get_d(s, rs2);
        if (isnan(a) || a >= 2147483648.0) { feraiseexcept(FE_INVALID); ri = 0x7FFFFFFF; }
        else if (a < -2147483648.0) { feraiseexcept(FE_INVALID); ri = (int32_t)0x80000000u; }
        else { ri = (int32_t)a; if ((double)ri != a) feraiseexcept(FE_INEXACT); }
        res_kind = 3;
        break;
    }
    default:
        fesetround(old_rm);
        fpu_set_ftt(s, FSR_FTT_UNIMP);
        trap(s, SPARC_TT_FP_EXCEPTION);
        return;
    }

    if (fpu_end_round(s, old_rm)) {
        return;
    }
    if (res_kind == 1) {
        fpu_set_s(s, rd, rf);
    } else if (res_kind == 2) {
        fpu_set_d(s, rd, rd_val);
    } else {
        s->f[rd] = (uint32_t)ri;
    }
    next(s);
}

static void fpu_op2(sparc_t *s, uint32_t insn)
{
    if (!s->ef) {
        trap(s, SPARC_TT_FP_DISABLED);
        return;
    }
    const int rs1 = (insn >> 14) & 31, rs2 = insn & 31;
    const unsigned opf = (insn >> 5) & 0x1FFu;
    double a, b;
    bool exc_on_unord = false;
    switch (opf) {
    case 0x051: a = fpu_get_s(s, rs1); b = fpu_get_s(s, rs2); break;                        /* FCMPs */
    case 0x052: a = fpu_get_d(s, rs1); b = fpu_get_d(s, rs2); break;                        /* FCMPd */
    case 0x055: a = fpu_get_s(s, rs1); b = fpu_get_s(s, rs2); exc_on_unord = true; break;   /* FCMPEs */
    case 0x056: a = fpu_get_d(s, rs1); b = fpu_get_d(s, rs2); exc_on_unord = true; break;   /* FCMPEd */
    default:
        fpu_set_ftt(s, FSR_FTT_UNIMP);
        trap(s, SPARC_TT_FP_EXCEPTION);
        return;
    }
    unsigned fcc;
    uint32_t cexc = 0;
    if (isnan(a) || isnan(b)) {
        fcc = 3;
        if (exc_on_unord) {
            cexc = FEX_NV;
        }
    } else if (a == b) {
        fcc = 0;
    } else if (a < b) {
        fcc = 1;
    } else {
        fcc = 2;
    }
    uint32_t tem = (s->fsr >> 23) & 0x1Fu;
    if (cexc & tem) {
        s->fsr = (s->fsr & ~0x1Fu) | cexc;
        fpu_set_ftt(s, FSR_FTT_IEEE);
        trap(s, SPARC_TT_FP_EXCEPTION);
        return;
    }
    s->fsr = (s->fsr & ~((3u << 10) | 0x1Fu)) | (fcc << 10) | cexc | (cexc << 5);
    fpu_set_ftt(s, FSR_FTT_NONE);
    next(s);
}
