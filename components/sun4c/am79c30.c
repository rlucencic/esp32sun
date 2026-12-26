/*
 * The AMD Am79C30A (am79c30.h), from its data sheet in the 1992 AMD
 * Telecommunications Products book: Table 2 (the direct registers: 0 CR
 * write, IR read; 1 DR; 2 DSR1; 3 DER; 4 DCTB/DCRB; 5 BBTB/BBRB; 6
 * BCTB/BCRB; 7 DSR2), Table 3 (the indirect registers' addresses and byte
 * sequences, "whenever the CR is loaded, any previous commands are
 * automatically terminated"), Table 1 (IR: bit 4 the Bb/Bc buffer
 * interrupt, masked by MCR4 bit 3; "the INT pin can be disabled by setting
 * INIT register bit 2"), the MUX's channel codes (Ba the MAP 3, Bb the
 * MPI 4), the Bb and Bc buffers' 125 us frame ("must be accessed within
 * 122.4 us"), INIT's modes (00 idle, the reset default; 01 active voice and
 * data; 10 active data only; 11 power down), MFSB's reset value 40H.
 *
 * Choices the sheet leaves open: write-only and unused addresses read 0;
 * "perform 1-7" (88H, "4 bytes loaded" in the table) takes the 14 bytes of
 * DLC registers 1-7 in order, as the other groups do theirs; the
 * coefficients have "no default value upon power-up": zeros here.
 */
#include <math.h>
#include <string.h>
#include "am79c30.h"

#define NEVER   UINT64_MAX
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

enum { IR_BBUFF = 0x10, INIT_INT_OFF = 0x04, MCR4_INT_EN = 0x08, CH_BA = 3, CH_BB = 4 };
enum { MMR1_ALAW = 0x01, MMR1_GR = 0x04, MMR1_GER = 0x08, MMR2_DTMF = 0x08, MMR2_GEN = 0x10, MMR3_DLB2 = 0x04 };
#define MAP_GR      34                  /* (map[]: the GR code, LSB first) */
#define MAP_GER     36
#define MAP_FTGR    40
#define MAP_ATGR    42
#define MAP_MMR1    44
#define MAP_MMR2    45
#define MAP_MMR3    46

/* ---- The main audio processor's receive path ---- */

/* G.711: a mu-law or A-law byte as a 16-bit sample */
static int16_t mulaw(uint8_t u)
{
    u = (uint8_t)~u;
    int t = (((u & 0x0F) << 3) + 0x84) << ((u & 0x70) >> 4);
    return (int16_t)((u & 0x80) ? 0x84 - t : t - 0x84);
}

static int16_t alaw(uint8_t a)
{
    a ^= 0x55;
    int seg = (a & 0x70) >> 4, t = (a & 0x0F) << 4;
    t += seg ? 0x108 : 8;
    if (seg > 1) {
        t <<= seg - 1;
    }
    return (int16_t)((a & 0x80) ? t : -t);
}

/* A gain code's four CSD terms Ai = (-1)^Si 2^-Mi (LSB: S1 M1 S0 M0, MSB:
 * S3 M3 S2 M2), the data sheet's coefficient format */
static void csd_terms(const uint8_t *code, float A[4])
{
    uint8_t f[4] = { (uint8_t)(code[0] & 15), (uint8_t)(code[0] >> 4), (uint8_t)(code[1] & 15), (uint8_t)(code[1] >> 4) };
    for (int i = 0; i < 4; i++) {
        A[i] = ((f[i] & 8) ? -1.0f : 1.0f) / (float)(1u << (f[i] & 7));
    }
}

/* GR (and GX, STG): 1 + A3(1 + A2(1 + A1(1 + A0))): the sheet's codes give
 * their dB so (0808 0, 9F91 -6, 91F9 -12, A2A2 -3, 000E +12, 8B7C -18;
 * 9008 nothing) */
static float gain_gr(const uint8_t *code)
{
    float A[4];
    csd_terms(code, A);
    return 1.0f + A[3] * (1.0f + A[2] * (1.0f + A[1] * (1.0f + A[0])));
}

/* GER: (1 + A0)(1 + A1)(1 + A2)(1 + A3): Table 6's codes so (0099 0 dB,
 * 000F +18, 40DD +6, AAAA -10; 0008 nothing) */
static float gain_ger(const uint8_t *code)
{
    float A[4];
    csd_terms(code, A);
    return (1.0f + A[0]) * (1.0f + A[1]) * (1.0f + A[2]) * (1.0f + A[3]);
}

static void update_gain(am79c30_t *a)
{
    float g = 1.0f, ger = 1.0f;
    if (a->map[MAP_MMR1] & MMR1_GR) {
        g *= gain_gr(&a->map[MAP_GR]);
    }
    if (a->map[MAP_MMR1] & MMR1_GER) {
        ger = gain_ger(&a->map[MAP_GER]);
        g *= ger;
    }
    if (a->map[MAP_MMR3] & MMR3_DLB2) {
        g = 0.0f;                               /* (the D/A looped back: EAR and LS off) */
        ger = 0.0f;
    }
    if (g < 0.0f) {
        g = -g;                                 /* (a sign only inverts the wave) */
    }
    if (ger < 0.0f) {
        ger = -ger;
    }
    a->gain_q12 = (int32_t)(g * 4096.0f + 0.5f);
    a->ger_q12 = (int32_t)(ger * 4096.0f + 0.5f);
}

static int16_t receive(am79c30_t *a, uint8_t byte)
{
    int32_t s = (a->map[MAP_MMR1] & MMR1_ALAW) ? alaw(byte) : mulaw(byte);
    int64_t v = ((int64_t)s * a->gain_q12) >> 12;
    if (a->map[MAP_MMR2] & MMR2_GEN) {
        /* Programmable tone generator: f = FTGR * (8000 / 512) Hz, amplitude ATGR */
        int32_t tone = 0;
        int n_tones = (a->map[MAP_MMR2] & MMR2_DTMF) ? 2 : 1;
        for (int i = 0; i < n_tones; i++) {
            uint8_t f = a->map[MAP_FTGR + i];
            uint8_t amp = a->map[MAP_ATGR + i];
            a->tone_phase[i] = (uint16_t)((a->tone_phase[i] + f) & 511);
            if (f && amp) {
                double rad = (2.0 * M_PI * a->tone_phase[i]) / 512.0;
                tone += (int32_t)(sin(rad) * ((double)amp * 16000.0 / 255.0));
            }
        }
        v += ((int64_t)tone * a->ger_q12) >> 12;
    }
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

static void update_irq(am79c30_t *a)
{
    bool on = a->ir != 0 && !(a->init & INIT_INT_OFF);
    if (on != a->irq) {
        a->irq = on;
        if (a->cfg.irq) {
            a->cfg.irq(a->cfg.ctx, on);
        }
    }
}

/* The MAP and the MPI's Bb channel connected (or tone generator on), the chip active: frames run */
static bool bb_running(const am79c30_t *a)
{
    if ((a->init & 3) != 1) {
        return false;
    }
    if (a->map[MAP_MMR2] & MMR2_GEN) {
        return true;
    }
    for (int i = 0; i < 3; i++) {
        int hi = a->mcr[i] >> 4, lo = a->mcr[i] & 15;
        if ((hi == CH_BA && lo == CH_BB) || (hi == CH_BB && lo == CH_BA)) {
            return true;
        }
    }
    return false;
}

static uint64_t frame_time(const am79c30_t *a)
{
    return a->cfg.time_hz / 8000u;
}

/* The frames start or stop as the registers change */
static void plan(am79c30_t *a)
{
    if (!bb_running(a)) {
        a->next_frame = NEVER;
    } else if (a->next_frame == NEVER) {
        a->next_frame = a->now + frame_time(a);
    }
}

void am79c30_init(am79c30_t *a, const am79c30_config_t *cfg)
{
    memset(a, 0, sizeof(*a));
    a->cfg = *cfg;
    am79c30_reset(a, 0);
}

void am79c30_reset(am79c30_t *a, uint64_t now)
{
    am79c30_config_t cfg = a->cfg;
    bool irq = a->irq;
    memset(a, 0, sizeof(*a));
    a->cfg = cfg;
    a->irq = irq;
    a->now = now;
    a->bbrb = a->bcrb = 0xFF;
    a->bbtb = a->bctb = 0xFF;                   /* (ours: silence until the software writes) */
    a->next_frame = NEVER;
    update_gain(a);
    update_irq(a);
}

/* An indirect register's bytes: their storage and number; `ro` read only
 * (reads 0 from `zero`: nothing on the ISDN side), `wo` write only
 */
typedef struct {
    uint8_t *p;
    int n;
    bool ro, wo;
} ireg_t;

#define RW(ptr, len)    ((ireg_t){ .p = (ptr), .n = (len) })
#define RO(ptr, len)    ((ireg_t){ .p = (ptr), .n = (len), .ro = true })
#define WO(ptr, len)    ((ireg_t){ .p = (ptr), .n = (len), .wo = true })

static ireg_t ireg(am79c30_t *a, uint8_t cr)
{
    static uint8_t zero[16];
    static uint8_t mfsb;
    switch (cr) {
    case 0x21: return RW(&a->init, 1);
    case 0x20: return RW(&a->init2, 1);
    case 0xA1: return RO(zero, 1);            /* LSR */
    case 0xA2: case 0xA3: case 0xA4: return RW(&a->liu[cr - 0xA0], 1);
    case 0xA5: return RW(&a->liu[2], 3);            /* LPR, LMR1, LMR2 */
    case 0xA6: return RW(&a->liu[6], 1);
    case 0xA7: mfsb = 0x40; return RO(&mfsb, 1);  /* MFSB: no multiframe sync */
    case 0xA8: return WO(&a->liu[0], 1);   /* MFQB */
    case 0x41: case 0x42: case 0x43: case 0x44: return RW(&a->mcr[cr - 0x41], 1);
    case 0x45: return RW(a->mcr, 4);
    case 0x61: return RW(&a->map[0], 16);           /* X filter */
    case 0x62: return RW(&a->map[16], 16);          /* R filter */
    case 0x63: case 0x64: case 0x65: case 0x66: case 0x67: case 0x68:
        return RW(&a->map[32 + 2 * (cr - 0x63)], 2);    /* GX, GR, GER, STG, FTGR, ATGR */
    case 0x69: return RW(&a->map[44], 1);           /* MMR1 */
    case 0x6A: return RW(&a->map[45], 1);           /* MMR2 */
    case 0x6B: return RW(a->map, 46);               /* MAP 1-10 */
    case 0x6C: case 0x6D: case 0x6E: return RW(&a->map[46 + cr - 0x6C], 1);  /* MMR3, STRA, STRF */
    case 0x81: return RW(&a->dlc[0], 3);
    case 0x82: return RW(&a->dlc[3], 3);
    case 0x83: case 0x84: case 0x85: return RW(&a->dlc[6 + 2 * (cr - 0x83)], 2);   /* TAR, DRLR, DTCR */
    case 0x86: case 0x87: return RW(&a->dlc[12 + cr - 0x86], 1);   /* DMR1, DMR2 */
    case 0x88: return RW(a->dlc, 14);               /* DLC 1-7 */
    case 0x89: return RO(zero, 2);            /* DRCR: nothing received */
    case 0x8A: case 0x8B: case 0x8C: case 0x8D: case 0x8E: case 0x8F:
        return RW(&a->dlc[14 + cr - 0x8A], 1);      /* RNGR1-2, FRAR4, SRAR4, DMR3, DMR4 */
    case 0x90: return RW(&a->dlc[16], 4);           /* DLC 12-15 */
    case 0x91: return RO(zero, 1);            /* ASR */
    case 0x92: return RW(&a->dlc[20], 1);           /* EFCR */
    case 0xC0: return RW(&a->pp[0], 1);             /* PPCR1 */
    case 0xC1: return RO(zero, 1);            /* PPSR */
    case 0xC2: return RW(&a->pp[1], 1);             /* PPIER */
    case 0xC3: case 0xC4: case 0xC5: return WO(&a->pp[2 + cr - 0xC3], 1);  /* MTDR, CITDR0-1 (their read halves: 0) */
    case 0xC8: return RW(&a->pp[5], 1);             /* PPCR2 */
    default: return RW(zero, 0);
    }
}

uint64_t am79c30_next_event(const am79c30_t *a)
{
    return a->next_frame;
}

void am79c30_sync(am79c30_t *a, uint64_t now)
{
    while (a->next_frame <= now) {
        a->now = a->next_frame;
        if (a->cfg.sample_out) {
            a->cfg.sample_out(a->cfg.ctx, receive(a, a->bbtb));
        }
        a->bbrb = 0xFF;                         /* the microphone: silence */
        if (a->mcr[3] & MCR4_INT_EN) {
            a->ir |= IR_BBUFF;
        }
        a->next_frame += frame_time(a);
    }
    a->now = now > a->now ? now : a->now;
    update_irq(a);
}

uint8_t am79c30_read(am79c30_t *a, int reg, uint64_t now)
{
    am79c30_sync(a, now);
    switch (reg & 7) {
    case 0: {                                   /* IR: cleared by its read */
        uint8_t v = a->ir;
        a->ir = 0;
        update_irq(a);
        return v;
    }
    case 1: {
        ireg_t r = ireg(a, a->cr);
        if (a->pos >= r.n || r.wo) {
            a->pos++;
            return 0;
        }
        return r.p[a->pos++];
    }
    case 5:
        return a->bbrb;
    case 6:
        return a->bcrb;
    default:                                    /* DSR1, DER, DCRB, DSR2: no D channel */
        return 0;
    }
}

void am79c30_write(am79c30_t *a, int reg, uint8_t v, uint64_t now)
{
    am79c30_sync(a, now);
    switch (reg & 7) {
    case 0:                                     /* CR: a new register selected */
        a->cr = v;
        a->pos = 0;
        break;
    case 1: {
        ireg_t r = ireg(a, a->cr);
        if (a->pos < r.n && !r.ro) {
            r.p[a->pos] = v;
        }
        a->pos++;
        if (a->cr == 0x21 || (a->cr >= 0x41 && a->cr <= 0x45)) {
            plan(a);                            /* (INIT, the MUX: the frames start or stop) */
            update_irq(a);
        } else if (a->cr >= 0x61 && a->cr <= 0x6E) {
            update_gain(a);                     /* (the MAP's registers) */
            plan(a);                            /* (MMR2.GEN can start/stop frames) */
        }
        break;
    }
    case 5:
        a->bbtb = v;
        break;
    case 6:
        a->bctb = v;
        break;
    default:                                    /* DCTB: no D channel */
        break;
    }
}
