/*
 * The Intel 82072 floppy disk controller (i82072.h), from its data sheet
 * (Intel Microprocessor and Peripheral Handbook vol. II, 1987, 3-31 to
 * 3-65): table 5B's commands, the main status register's bits (7 RQM, 6
 * DIO, 5 NDM, 4 CB, 3-0 the units seeking), the data rate select register
 * (7 software reset, 6 power down, 5 PLL, 4-2 precompensation, 1-0 the
 * rate), table 11's step rate, the CONFIGURE and DUMPREG layouts and their
 * defaults (MOFF 6, MON 5, polling off), the status registers.
 *
 * Choices the sheet leaves to the board, as this machine wires them: a
 * drive's ready line is its presence (the machine's drive_present());
 * without a diskette it gives no index pulses and reports write protected
 * (the common 3.5" drive's behaviour); the motor-on delay (index pulses)
 * holds back the commands that read or write the surface, not the seeks.
 */
#include <string.h>
#include "i82072.h"

#define NEVER   UINT64_MAX

enum {
    MSR_RQM = 0x80, MSR_DIO = 0x40, MSR_NDM = 0x20, MSR_CB = 0x10,
    ST0_IC_ABNORMAL = 0x40, ST0_IC_INVALID = 0x80, ST0_SE = 0x20, ST0_EC = 0x10, ST0_NR = 0x08,
    ST3_WP = 0x40, ST3_RDY = 0x20, ST3_T0 = 0x10,
};

static void set_irq(i82072_t *c, bool on)
{
    if (on != c->irq) {
        c->irq = on;
        if (c->cfg.irq) {
            c->cfg.irq(c->cfg.ctx, on);
        }
    }
}

static bool present(const i82072_t *c, int unit)
{
    return c->cfg.drive_present ? c->cfg.drive_present(c->cfg.ctx, unit) : false;
}

/* Table 11's step rate time, in the machine's units: (16 - SRT) ms at
 * 500 kbit/s, twice that at 250, 5/3 at 300, half at 1 Mbit/s
 */
static uint64_t step_time(const i82072_t *c)
{
    static const uint32_t us_per_count[4] = { 1000, 1667, 2000, 500 };     /* DSR 00 500K, 01 300K, 10 250K, 11 1M */
    uint32_t n = 16 - (c->srt_hut >> 4);
    return (uint64_t)c->cfg.time_hz * n * us_per_count[c->dsr & 3] / 1000000u;
}

static void start_result(i82072_t *c, const uint8_t *bytes, int n, bool interrupt)
{
    memcpy(c->res, bytes, (size_t)n);
    c->res_len = (uint8_t)n;
    c->res_n = 0;
    c->phase = FDC_RESULT;
    if (interrupt) {
        set_irq(c, true);
    }
}

static void to_idle(i82072_t *c)
{
    c->phase = FDC_IDLE;
    c->cmd_n = 0;
}

/* The registers' power-on and reset values (SPECIFY's kept by a reset) */
static void reset_state(i82072_t *c, bool hard)
{
    to_idle(c);
    c->res_n = c->res_len = 0;
    c->moff_mon = 0x65;                         /* HSDA 0, MOFF 110, MON 0101 */
    c->eis_fifo = 0x10;                         /* EIS 0, EFIFO 0, POLL 1 (off), FIFOTHR 0 */
    c->pretrk = 0;
    for (int u = 0; u < 4; u++) {
        c->pcn[u] = 0;
        c->seek[u].busy = c->seek[u].done = false;
    }
    c->motor = false;
    if (hard) {
        c->dsr = 0x02;                          /* 250 kbit/s, the 8272A's */
    }
    set_irq(c, false);
}

void i82072_init(i82072_t *c, const i82072_config_t *cfg)
{
    memset(c, 0, sizeof(*c));
    c->cfg = *cfg;
    i82072_reset(c, 0);
}

void i82072_reset(i82072_t *c, uint64_t now)
{
    c->now = now;
    c->reset_held = false;
    reset_state(c, true);
}

/* ---- Seeks (SEEK, RELATIVE SEEK, RECALIBRATE): a step each step time,
 * the head moving where a drive answers; the end raises INT ---- */

static void seek_start(i82072_t *c, int unit, int target, int dir, int steps)
{
    c->seek[unit].busy = true;
    c->seek[unit].done = false;
    c->seek[unit].target = target;
    c->seek[unit].dir = dir;
    c->seek[unit].steps_left = steps;
    c->seek[unit].next_step = c->now + step_time(c);
}

static void seek_end(i82072_t *c, int unit, uint8_t st0)
{
    c->seek[unit].busy = false;
    c->seek[unit].done = true;
    c->seek[unit].st0 = st0;
    set_irq(c, true);
}

static void seek_step(i82072_t *c, int unit)
{
    typeof(c->seek[0]) *s = &c->seek[unit];
    bool drive = present(c, unit);
    if (s->target < 0) {                        /* recalibrate: until track 0, at most 256 pulses */
        if (drive && c->head_cyl[unit] == 0) {
            c->pcn[unit] = 0;
            seek_end(c, unit, ST0_SE | (uint8_t)unit);
            return;
        }
        if (s->steps_left-- == 0) {
            seek_end(c, unit, ST0_IC_ABNORMAL | ST0_SE | ST0_EC | (uint8_t)unit);
            return;
        }
        if (drive && c->head_cyl[unit] > 0) {
            c->head_cyl[unit]--;
        }
    } else if (s->target == 256) {              /* relative: a count of pulses */
        if (s->steps_left-- == 0) {
            seek_end(c, unit, (drive ? 0 : ST0_IC_ABNORMAL | ST0_NR) | ST0_SE | (uint8_t)unit);
            return;
        }
        c->pcn[unit] = (uint8_t)(c->pcn[unit] + s->dir);
        if (drive) {
            c->head_cyl[unit] += s->dir;
            c->head_cyl[unit] = c->head_cyl[unit] < 0 ? 0 : c->head_cyl[unit] > 85 ? 85 : c->head_cyl[unit];
        }
    } else {                                    /* seek: PCN toward NCN */
        if (c->pcn[unit] == s->target) {
            seek_end(c, unit, (drive ? 0 : ST0_IC_ABNORMAL | ST0_NR) | ST0_SE | (uint8_t)unit);
            return;
        }
        int d = c->pcn[unit] < s->target ? 1 : -1;
        c->pcn[unit] = (uint8_t)(c->pcn[unit] + d);
        if (drive) {
            c->head_cyl[unit] += d;
            c->head_cyl[unit] = c->head_cyl[unit] < 0 ? 0 : c->head_cyl[unit] > 85 ? 85 : c->head_cyl[unit];
        }
    }
    s->next_step += step_time(c);
}

uint64_t i82072_next_event(const i82072_t *c)
{
    uint64_t t = NEVER;
    for (int u = 0; u < 4; u++) {
        if (c->seek[u].busy && c->seek[u].next_step < t) {
            t = c->seek[u].next_step;
        }
    }
    return t;
}

void i82072_sync(i82072_t *c, uint64_t now)
{
    for (;;) {
        uint64_t t = i82072_next_event(c);
        if (t > now) {
            break;
        }
        c->now = t;
        for (int u = 0; u < 4; u++) {
            if (c->seek[u].busy && c->seek[u].next_step == t) {
                seek_step(c, u);
            }
        }
    }
    c->now = now > c->now ? now : c->now;
}

/* ---- Commands (table 5B) ---- */

/* The bytes a command takes, from its first (0: invalid) */
static int command_length(uint8_t b)
{
    switch (b & 0x1F) {
    case 0x02: case 0x05: case 0x06: case 0x09: case 0x0C:
        return 9;                               /* READ TRACK, WRITE (DELETED) DATA, READ (DELETED) DATA */
    case 0x03: return 3;                        /* SPECIFY */
    case 0x04: return 2;                        /* SENSE DRIVE STATUS */
    case 0x07: return 2;                        /* RECALIBRATE */
    case 0x08: return 1;                        /* SENSE INTERRUPT STATUS */
    case 0x0A: return 2;                        /* READ ID */
    case 0x0B: return 1;                        /* MOTOR ON/OFF */
    case 0x0D: return 6;                        /* FORMAT TRACK */
    case 0x0E: return 1;                        /* DUMPREG */
    case 0x0F: return 3;                        /* SEEK, RELATIVE SEEK */
    case 0x13: return 4;                        /* CONFIGURE */
    default: return 0;
    }
}

static void execute(i82072_t *c)
{
    const uint8_t *k = c->cmd;
    int unit = k[1] & 3;
    switch (k[0] & 0x1F) {
    case 0x03:                                  /* SPECIFY */
        c->srt_hut = k[1];
        c->hlt_nd = k[2];
        to_idle(c);
        break;
    case 0x04: {                                /* SENSE DRIVE STATUS */
        bool drive = present(c, unit);
        uint8_t st3 = (uint8_t)((k[1] & 7) | (drive ? ST3_RDY | ST3_WP : 0) |
                                (drive && c->head_cyl[unit] == 0 ? ST3_T0 : 0));
        start_result(c, &st3, 1, false);
        break;
    }
    case 0x07:                                  /* RECALIBRATE */
        c->pcn[unit] = 0;
        to_idle(c);
        seek_start(c, unit, -1, -1, 256);
        break;
    case 0x08: {                                /* SENSE INTERRUPT STATUS: a finished seek's, else invalid */
        for (int u = 0; u < 4; u++) {
            if (c->seek[u].done) {
                c->seek[u].done = false;
                uint8_t r[2] = { c->seek[u].st0, c->pcn[u] };
                bool more = false;
                for (int v = 0; v < 4; v++) {
                    more |= c->seek[v].done;
                }
                if (!more) {
                    set_irq(c, false);
                }
                start_result(c, r, 2, false);
                return;
            }
        }
        uint8_t r = ST0_IC_INVALID;
        start_result(c, &r, 1, false);
        break;
    }
    case 0x0B:                                  /* MOTOR ON/OFF */
        c->motor = (k[0] & 0x80) != 0;
        to_idle(c);
        break;
    case 0x0E: {                                /* DUMPREG */
        uint8_t r[10] = { c->pcn[0], c->pcn[1], c->pcn[2], c->pcn[3], c->srt_hut, c->hlt_nd, c->sc_eot,
                          c->moff_mon, c->pretrk, c->eis_fifo };
        start_result(c, r, 10, false);
        break;
    }
    case 0x0F:                                  /* SEEK, RELATIVE SEEK */
        to_idle(c);
        if (k[0] & 0x80) {
            seek_start(c, unit, 256, (k[0] & 0x40) ? 1 : -1, k[2]);
        } else {
            seek_start(c, unit, k[2], 0, 0);
        }
        break;
    case 0x13:                                  /* CONFIGURE: no result phase */
        c->moff_mon = k[1];
        c->eis_fifo = k[2] & 0x7F;
        c->pretrk = k[3];
        to_idle(c);
        break;
    default:
        /* READ/WRITE DATA, READ TRACK, READ ID, FORMAT: with no diskette in
           the drive no index pulse comes, and the command waits for one as
           the 82072 does (images: TODO.md) */
        if ((k[0] & 0x1F) == 0x05 || (k[0] & 0x1F) == 0x06 || (k[0] & 0x1F) == 0x09 || (k[0] & 0x1F) == 0x0C ||
            (k[0] & 0x1F) == 0x02) {
            c->sc_eot = k[6];
        } else if ((k[0] & 0x1F) == 0x0D) {
            c->sc_eot = k[3];
        }
        c->phase = FDC_EXEC;
        break;
    }
}

static void command_byte(i82072_t *c, uint8_t v)
{
    if (c->phase == FDC_IDLE) {
        c->cmd_len = (uint8_t)command_length(v);
        if (c->cmd_len == 0) {                  /* INVALID: ST0 80 in the result phase */
            uint8_t r = ST0_IC_INVALID;
            start_result(c, &r, 1, false);
            return;
        }
        c->phase = FDC_COMMAND;
        c->cmd_n = 0;
    }
    c->cmd[c->cmd_n++] = v;
    if (c->cmd_n == c->cmd_len) {
        execute(c);
    }
}

/* ---- The bus ---- */

static uint8_t msr(const i82072_t *c)
{
    if (c->reset_held) {
        return 0;
    }
    uint8_t v = 0;
    for (int u = 0; u < 4; u++) {
        v |= c->seek[u].busy ? (uint8_t)(1 << u) : 0;
    }
    switch (c->phase) {
    case FDC_IDLE:
        return v | MSR_RQM;
    case FDC_COMMAND:
        return v | MSR_RQM | MSR_CB;
    case FDC_EXEC:
        return v | MSR_CB | ((c->hlt_nd & 1) ? MSR_NDM : 0);
    default:
        return v | MSR_RQM | MSR_DIO | MSR_CB;
    }
}

uint8_t i82072_read(i82072_t *c, int a0, uint64_t now)
{
    i82072_sync(c, now);
    if (!a0) {
        uint8_t v = msr(c);
        if (c->phase == FDC_RESULT) {           /* (a completion interrupt: cleared by this read) */
            bool seeks = false;
            for (int u = 0; u < 4; u++) {
                seeks |= c->seek[u].done;
            }
            if (!seeks) {
                set_irq(c, false);
            }
        }
        return v;
    }
    if (c->phase != FDC_RESULT || c->reset_held) {
        return 0;
    }
    uint8_t v = c->res[c->res_n++];
    if (c->res_n == c->res_len) {
        to_idle(c);
    }
    return v;
}

void i82072_write(i82072_t *c, int a0, uint8_t v, uint64_t now)
{
    i82072_sync(c, now);
    if (!a0) {                                  /* the data rate select register */
        c->dsr = v;
        if (v & 0x80) {
            c->reset_held = true;
            reset_state(c, false);
        } else if (c->reset_held) {
            c->reset_held = false;
        }
        return;
    }
    if (c->reset_held || (c->phase != FDC_IDLE && c->phase != FDC_COMMAND)) {
        return;
    }
    command_byte(c, v);
}

void i82072_tc(i82072_t *c, uint64_t now)
{
    i82072_sync(c, now);
    (void)c;                                    /* (no transfer runs without an image yet) */
}
