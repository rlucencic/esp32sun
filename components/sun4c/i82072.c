/*
 * The Intel 82072 floppy disk controller (i82072.h), from its data sheet
 * (Intel Microprocessor and Peripheral Handbook vol. II, 1987, 3-31 to
 * 3-65): table 5B's commands, the main status register's bits (7 RQM, 6
 * DIO, 5 NDM, 4 CB, 3-0 the units seeking), the data rate select register
 * (7 software reset, 6 power down, 5 PLL, 4-2 precompensation, 1-0 the
 * rate), table 11's step rate, the CONFIGURE and DUMPREG layouts and their
 * defaults (MOFF 6, MON 5, polling off), the status registers (the
 * 8272A's), the FIFO's service requests in non-DMA mode (3-39: reading,
 * INT and RQM when it holds 16 - threshold bytes or a sector's last byte,
 * till it's empty; writing, from the execution phase's start till it's
 * full, again at threshold bytes left; TC drops them), the data commands
 * (3-52 to 3-55: the implied seek, multi-sector and multi-track transfers,
 * TC ending the transfer with the current sector finished, the missing
 * sector after two index pulses, the result's ID by table 3-55), READ ID
 * and FORMAT TRACK (3-55, 3-57).
 *
 * DUMPREG's last bytes: the sheet's tables give MOFF/MON, PRETRK, then
 * EIS/EFIFO/POLL/FIFOTHR; the PROM 2.9's floppy open compares its CONFIGURE
 * (64 5E 00) with the dump and fails ("Floppy chip registers read back
 * incorrectly") unless EIS/FIFOTHR comes before PRETRK, CONFIGURE's order
 * and the 82077's: the PROM, written for the SPARCstation 1's chip, is
 * taken.
 *
 * Choices the sheet leaves to the board, as this machine wires them: a
 * drive's ready line is its presence (the machine's drive_of(): a drive
 * the unit reaches);
 * without a diskette it gives no index pulses and reports write protected
 * (the common 3.5" drive's behaviour); the disk turns whenever a diskette
 * is in (no motor-on delay: MON isn't waited for); the head loads at once
 * (no HLT). A track is laid out as the IBM System 34 format's 3.5" one:
 * 146 bytes from the index to the first sector (gap 4a, sync, index mark,
 * gap 1), each sector its ID field (22), gap 2 (22), the data field's
 * sync and mark (16), 512 data bytes, the CRC, then gap 3 sharing out the
 * rest of the track. A read whose last sector reached EOT without TC sets
 * EN when it ends, but the TC may still come while the host empties the
 * FIFO (the sheet: no result phase before the FIFO is empty). FORMAT
 * fills the image's sectors with the filler when the IDs fit its geometry
 * and the data rate is its own (another layout can't be kept in a raw
 * image: the command completes, the image unchanged).
 */
#include <stddef.h>
#include <string.h>
#include "i82072.h"

#define NEVER   UINT64_MAX

enum {
    MSR_RQM = 0x80, MSR_DIO = 0x40, MSR_NDM = 0x20, MSR_CB = 0x10,
    ST0_IC_ABNORMAL = 0x40, ST0_IC_INVALID = 0x80, ST0_SE = 0x20, ST0_EC = 0x10, ST0_NR = 0x08,
    ST1_EN = 0x80, ST1_DE = 0x20, ST1_OR = 0x10, ST1_ND = 0x04, ST1_NW = 0x02, ST1_MA = 0x01,
    ST2_CM = 0x40, ST2_DD = 0x20, ST2_WC = 0x10, ST2_BC = 0x02,
    ST3_WP = 0x40, ST3_RDY = 0x20, ST3_T0 = 0x10,
};

/* Commands (the low five bits) */
enum {
    OP_READ_TRACK = 0x02, OP_WRITE = 0x05, OP_READ = 0x06, OP_WRITE_DELETED = 0x09, OP_READ_ID = 0x0A,
    OP_READ_DELETED = 0x0C, OP_FORMAT = 0x0D,
};

/* A data command's stages */
enum {
    X_SEEK = 1,                                 /* the implied seek */
    X_FIND,                                     /* looking for the sector's ID */
    X_DATA,                                     /* the data field's bytes */
    X_CRC,                                      /* its CRC: then the sector's done */
    X_DRAIN,                                    /* (reading) waiting for the host to empty the FIFO */
    X_READ_ID,                                  /* READ ID: the next ID field */
    X_FMT_INDEX,                                /* FORMAT: the index pulse it starts at */
    X_FMT_SECTOR,                               /* ... the next sector's ID */
    X_FMT_END,                                  /* ... the index pulse it ends at */
};

/* The track (bytes from the index) */
#define TRACK_LEAD  146                         /* gap 4a, sync, the index mark, gap 1 */
#define ID_FIELD    22                          /* sync, the ID mark, C H R N, CRC */
#define DATA_START  60                          /* the first data byte, from the sector's start */
#define SECTOR_BODY 574                         /* to the data field's CRC's end */

/* The drive a unit's commands reach, -1 none */
static int drv(const i82072_t *c, int unit)
{
    int d = c->cfg.drive_of ? c->cfg.drive_of(c->cfg.ctx, unit) : -1;
    return d >= 0 && d < 4 ? d : -1;
}

static int threshold(const i82072_t *c)
{
    return (c->eis_fifo & 0x0F) + 1;
}

static bool nondma(const i82072_t *c)
{
    return (c->hlt_nd & 1) != 0;
}

static void update_irq(i82072_t *c)
{
    bool on = c->int_result || (c->phase == FDC_EXEC && nondma(c) && c->req);
    for (int u = 0; u < 4; u++) {
        on |= c->seek[u].done;
    }
    if (on != c->irq) {
        c->irq = on;
        if (c->cfg.irq) {
            c->cfg.irq(c->cfg.ctx, on);
        }
    }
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

/* The DSR's data rate, kbit/s */
static unsigned rate(const i82072_t *c)
{
    static const uint16_t kbps[4] = { 500, 300, 250, 1000 };
    return kbps[c->dsr & 3];
}

static void start_result(i82072_t *c, const uint8_t *bytes, int n, bool interrupt)
{
    memcpy(c->res, bytes, (size_t)n);
    c->res_len = (uint8_t)n;
    c->res_n = 0;
    c->phase = FDC_RESULT;
    c->req = false;
    c->fifo_n = 0;
    if (interrupt) {
        c->int_result = true;
    }
    update_irq(c);
}

static void to_idle(i82072_t *c)
{
    c->phase = FDC_IDLE;
    c->cmd_n = 0;
    c->x.stage = 0;
    c->req = false;
    c->fifo_n = 0;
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
    c->int_result = false;
    if (hard) {
        c->dsr = 0x02;                          /* 250 kbit/s, the 8272A's */
    }
    update_irq(c);
}

void i82072_init(i82072_t *c, const i82072_config_t *cfg)
{
    memset(c, 0, sizeof(*c));
    c->cfg = *cfg;
    for (int u = 0; u < 4; u++) {
        c->changed[u] = true;
    }
    i82072_reset(c, 0);
}

void i82072_reset(i82072_t *c, uint64_t now)
{
    c->now = now;
    c->reset_held = false;
    reset_state(c, true);
}

bool i82072_diskette_geometry(uint32_t bytes, i82072_diskette_t *d)
{
    memset(d, 0, sizeof(*d));
    d->cylinders = 80;
    d->heads = 2;
    if (bytes == 80u * 2 * 18 * 512) {
        d->sectors = 18;
        d->kbps = 500;
        return true;
    }
    if (bytes == 80u * 2 * 9 * 512) {
        d->sectors = 9;
        d->kbps = 250;
        return true;
    }
    return false;
}

void i82072_insert(i82072_t *c, int drive, const i82072_diskette_t *d, uint64_t now)
{
    i82072_sync(c, now);
    drive &= 3;
    c->disk_in[drive] = d != NULL;
    if (d) {
        c->disk[drive] = *d;
        c->index0[drive] = c->now;              /* (turning from here: the first index pulse now) */
    }
    c->changed[drive] = true;
}

bool i82072_disk_changed(const i82072_t *c, int drive)
{
    return c->changed[drive & 3];
}

/* ---- The diskette turning ---- */

/* The machine's time units a byte takes at the diskette's rate */
static uint64_t byte_time(const i82072_t *c, int unit)
{
    return (uint64_t)c->cfg.time_hz * 8u / (c->disk[unit].kbps * 1000u);
}

static uint64_t rev_time(const i82072_t *c)
{
    return c->cfg.time_hz / 5u;                 /* 300 rpm */
}

/* The first time at or after `after` the head is over byte `offset` of the track */
static uint64_t at_byte(const i82072_t *c, int unit, uint32_t offset, uint64_t after)
{
    uint64_t rev = rev_time(c), first = c->index0[unit] + offset * byte_time(c, unit);
    if (after <= first) {
        return first;
    }
    return first + (after - first + rev - 1) / rev * rev;
}

static uint64_t next_index(const i82072_t *c, int unit, uint64_t after)
{
    return at_byte(c, unit, 0, after);
}

/* Bytes of a track at the diskette's rate, its sectors' spacing */
static uint32_t sector_len(const i82072_t *c, int unit, int sectors)
{
    uint32_t track = c->disk[unit].kbps * 1000u / 8u / 5u;
    uint32_t used = TRACK_LEAD + (uint32_t)sectors * SECTOR_BODY;
    return SECTOR_BODY + (track > used ? (track - used) / (uint32_t)sectors : 0);
}

static uint32_t sector_start(const i82072_t *c, int unit, int k)
{
    return TRACK_LEAD + (uint32_t)k * sector_len(c, unit, c->disk[unit].sectors);
}

/* The head can read address marks: a diskette, written at the rate the
 * DSR selects, the head on one of its tracks
 */
static bool marks(const i82072_t *c, int drive, int head)
{
    const i82072_diskette_t *d = &c->disk[drive];
    return c->disk_in[drive] && d->kbps == rate(c) && c->head_cyl[drive] >= 0 && c->head_cyl[drive] < d->cylinders &&
           head < d->heads;
}

static uint32_t image_offset(const i82072_t *c, int unit, int head, int r)
{
    const i82072_diskette_t *d = &c->disk[unit];
    return (((uint32_t)c->head_cyl[unit] * d->heads + (uint32_t)head) * d->sectors + (uint32_t)(r - 1)) * 512u;
}

/* A step pulse: the head moves (where a drive answers); with a diskette
 * in, the disk change line clears
 */
static void step_pulse(i82072_t *c, int drive, int dir)
{
    if (drive < 0) {
        return;
    }
    c->head_cyl[drive] += dir;
    c->head_cyl[drive] = c->head_cyl[drive] < 0 ? 0 : c->head_cyl[drive] > 85 ? 85 : c->head_cyl[drive];
    if (c->disk_in[drive]) {
        c->changed[drive] = false;
    }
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
    update_irq(c);
}

static void seek_step(i82072_t *c, int unit)
{
    struct i82072_seek *s = &c->seek[unit];
    int dv = drv(c, unit);
    bool drive = dv >= 0;
    if (s->target < 0) {                        /* recalibrate: until track 0, at most 256 pulses */
        if (drive && c->head_cyl[dv] == 0) {
            c->pcn[unit] = 0;
            seek_end(c, unit, ST0_SE | (uint8_t)unit);
            return;
        }
        if (s->steps_left-- == 0) {
            seek_end(c, unit, ST0_IC_ABNORMAL | ST0_SE | ST0_EC | (uint8_t)unit);
            return;
        }
        step_pulse(c, dv, -1);
    } else if (s->target == 256) {              /* relative: a count of pulses */
        if (s->steps_left-- == 0) {
            seek_end(c, unit, (drive ? 0 : ST0_IC_ABNORMAL | ST0_NR) | ST0_SE | (uint8_t)unit);
            return;
        }
        c->pcn[unit] = (uint8_t)(c->pcn[unit] + s->dir);
        step_pulse(c, dv, s->dir);
    } else {                                    /* seek: PCN toward NCN */
        if (c->pcn[unit] == s->target) {
            seek_end(c, unit, (drive ? 0 : ST0_IC_ABNORMAL | ST0_NR) | ST0_SE | (uint8_t)unit);
            return;
        }
        int d = c->pcn[unit] < s->target ? 1 : -1;
        c->pcn[unit] = (uint8_t)(c->pcn[unit] + d);
        step_pulse(c, dv, d);
    }
    s->next_step += step_time(c);
}

/* ---- The data commands ---- */

static bool reading(const i82072_t *c)
{
    return c->x.op == OP_READ || c->x.op == OP_READ_DELETED || c->x.op == OP_READ_TRACK || c->x.op == OP_READ_ID;
}

/* The result phase: ST0-2 and an ID */
static void data_result(i82072_t *c, uint8_t cc, uint8_t hh, uint8_t rr, uint8_t nn)
{
    i82072_xfer_t *x = &c->x;
    uint8_t st0 = (uint8_t)(x->st0 | (x->head << 2) | x->unit);
    if ((x->st1 | (x->st2 & ~ST2_CM)) && !(st0 & 0xC0)) {   /* (CM alone: a normal end) */
        st0 |= ST0_IC_ABNORMAL;
    }
    const uint8_t r[7] = { st0, x->st1, x->st2, cc, hh, rr, nn };
    x->stage = 0;
    start_result(c, r, 7, true);
}

/* The end of a transfer: the result's ID by the sheet's table (3-55) */
static void transfer_result(i82072_t *c)
{
    i82072_xfer_t *x = &c->x;
    if (!x->started) {                          /* (nothing moved: the ID where it stopped) */
        data_result(c, x->c, x->h, x->r, x->n);
        return;
    }
    if (x->last_r < x->eot) {
        data_result(c, x->c, x->h0, (uint8_t)(x->last_r + 1), x->n);
    } else if (!x->mt) {
        data_result(c, (uint8_t)(x->c + 1), x->h0, 1, x->n);
    } else {
        data_result(c, x->last_h ? (uint8_t)(x->c + 1) : x->c, (uint8_t)(x->h0 ^ 1), 1, x->n);
    }
}

/* A failure before any data: abnormal, the error bits, the ID as given */
static void fail(i82072_t *c, uint8_t st0, uint8_t st1, uint8_t st2)
{
    c->x.st0 |= st0 | ST0_IC_ABNORMAL;
    c->x.st1 |= st1;
    c->x.st2 |= st2;
    data_result(c, c->x.c, c->x.h, c->x.r, c->x.n);
}

/* Looking for the sector's ID (or any, READ ID): found, its ID field's
 * end; else the second index pulse (no address marks: MA; marks, none
 * matching: ND)
 */
static void find(i82072_t *c)
{
    i82072_xfer_t *x = &c->x;
    int u = x->drive;
    if (!c->disk_in[u]) {                       /* no index pulses: the command waits for them */
        x->next = NEVER;
        return;
    }
    x->give_up = next_index(c, u, c->now + 1) + rev_time(c);
    x->next = x->give_up;
    if (!marks(c, u, x->head)) {
        return;
    }
    const i82072_diskette_t *d = &c->disk[u];
    if (x->stage == X_READ_ID) {                /* the next ID field to pass */
        uint64_t best = NEVER;
        for (int k = 0; k < d->sectors; k++) {
            uint64_t t = at_byte(c, u, sector_start(c, u, k) + ID_FIELD, c->now + 1);
            if (t < best) {
                best = t;
                x->r = (uint8_t)(k + 1);
            }
        }
        x->next = best;
        x->pos = -1;
        return;
    }
    bool match = x->c == c->head_cyl[u] && x->h == x->head && x->n == 2 && x->r >= 1 && x->r <= d->sectors;
    if (x->op == OP_READ_TRACK && x->r >= 1 && x->r <= d->sectors) {
        if (!match) {
            x->st1 |= ST1_ND;                   /* READ TRACK: the sectors in their order, a different ID noted */
        }
        match = true;
    }
    if (x->op == OP_READ_DELETED && x->sk) {    /* (every sector a normal one: skipped, never found) */
        match = false;
    }
    if (match) {
        uint64_t t = at_byte(c, u, sector_start(c, u, x->r - 1) + ID_FIELD, c->now + 1);
        if (t <= x->give_up) {
            x->next = t;
            x->pos = -1;                        /* (found) */
        }
    }
}

static void start_find(i82072_t *c)
{
    c->x.stage = X_FIND;
    c->x.pos = 0;
    find(c);
}

/* A sector's data field done: on to the next, or the end */
static void sector_done(i82072_t *c)
{
    i82072_xfer_t *x = &c->x;
    x->last_r = x->r;
    x->last_h = x->head;
    x->started = true;
    bool stop = x->tc || (x->st1 & (ST1_OR | ST1_DE)) || (x->st2 & ST2_CM);
    if (!stop && x->r >= x->eot) {
        if (x->mt && x->head == 0) {            /* multi-track: on to side 1's first sector */
            x->head = 1;
            x->h ^= 1;
            x->r = 1;
            start_find(c);
            return;
        }
        if (!reading(c)) {
            x->st1 |= ST1_EN;                   /* past the cylinder's end without TC */
        }
        stop = true;
    } else if (!stop) {
        x->r++;
        start_find(c);
        return;
    }
    if (reading(c)) {
        x->stage = X_DRAIN;                     /* the result once the host has the bytes */
        x->next = NEVER;
        if (c->fifo_n == 0) {
            if (!x->tc && !(x->st1 & (ST1_OR | ST1_DE)) && !(x->st2 & ST2_CM) && x->r >= x->eot) {
                x->st1 |= ST1_EN;
            }
            transfer_result(c);
        }
        return;
    }
    transfer_result(c);
}

/* The non-DMA request as the FIFO fills and empties (3-39) */
static void fifo_pushed(i82072_t *c, bool last_of_sector)
{
    int need = 16 - threshold(c);
    if (c->fifo_n >= (need > 0 ? need : 1) || last_of_sector) {
        c->req = true;
    }
    update_irq(c);
}

static void exec_event(i82072_t *c)
{
    i82072_xfer_t *x = &c->x;
    int u = x->drive;
    switch (x->stage) {
    case X_SEEK:
        while (c->pcn[x->unit] != x->c) {       /* (the steps done: the head where they took it) */
            int d = c->pcn[x->unit] < x->c ? 1 : -1;
            c->pcn[x->unit] = (uint8_t)(c->pcn[x->unit] + d);
            step_pulse(c, u, d);
        }
        if (x->op == OP_FORMAT) {
            x->stage = X_FMT_INDEX;
            x->next = c->disk_in[u] ? next_index(c, u, c->now) : NEVER;
        } else {
            start_find(c);
        }
        break;
    case X_FIND:
    case X_READ_ID:
        if (x->pos != -1) {                     /* the second index pulse: not found */
            if (!marks(c, u, x->head)) {
                fail(c, 0, ST1_MA, 0);
            } else {
                fail(c, 0, ST1_ND, x->c != c->head_cyl[u] ? (uint8_t)(ST2_WC | (x->c == 0xFF ? ST2_BC : 0)) : 0);
            }
            break;
        }
        if (x->stage == X_READ_ID) {
            data_result(c, (uint8_t)c->head_cyl[u], x->head, x->r, 2);
            break;
        }
        /* the ID: the data field begins after gap 2 and its mark */
        if (reading(c)) {
            if (!c->disk[u].read(c->disk[u].ctx, image_offset(c, u, x->head, x->r), x->sector, 512)) {
                x->st1 |= ST1_DE;
                x->st2 |= ST2_DD;
            }
            if (x->op == OP_READ_DELETED) {
                x->st2 |= ST2_CM;               /* READ DELETED on a normal sector: read, then the end */
            }
        }
        x->stage = X_DATA;
        x->pos = 0;
        x->next = c->now + (DATA_START - ID_FIELD) * byte_time(c, u);
        break;
    case X_DATA:
        if (reading(c)) {
            if (!x->tc && !(x->st1 & ST1_OR)) {
                if (c->fifo_n == 16) {          /* the host didn't keep up: overrun */
                    x->st1 |= ST1_OR;
                } else {
                    c->fifo[c->fifo_n++] = x->sector[x->pos];
                    fifo_pushed(c, x->pos == 511);
                }
            }
        } else {
            uint8_t b = 0;
            if (c->fifo_n > 0) {
                b = c->fifo[0];
                memmove(c->fifo, c->fifo + 1, (size_t)--c->fifo_n);
            } else if (!x->tc && !(x->st1 & ST1_OR)) {
                x->st1 |= ST1_OR;               /* underrun: the rest of the field zeros */
            }
            x->sector[x->pos] = b;
            if (!x->tc && !(x->st1 & ST1_OR) && c->fifo_n <= threshold(c)) {
                c->req = true;
            }
            if (x->st1 & ST1_OR) {
                c->req = false;
            }
            update_irq(c);
        }
        if (++x->pos < 512) {
            x->next += byte_time(c, u);
            break;
        }
        if (!reading(c)) {
            if (!c->disk[u].write(c->disk[u].ctx, image_offset(c, u, x->head, x->r), x->sector, 512)) {
                x->st1 |= ST1_DE;
            }
        }
        x->stage = X_CRC;
        x->next += 3 * byte_time(c, u);         /* (the last byte's time, then the CRC's two) */
        break;
    case X_CRC:
        sector_done(c);
        break;
    case X_FMT_INDEX:
        x->stage = X_FMT_SECTOR;
        x->formatted = 0;
        x->next = c->now + TRACK_LEAD * byte_time(c, u);
        break;
    case X_FMT_SECTOR: {
        if (c->fifo_n < 4) {                    /* the ID's bytes not there in time: underrun */
            x->st1 |= ST1_OR;
            data_result(c, x->c, x->h, x->r, x->n);
            break;
        }
        uint8_t id[4];
        memcpy(id, c->fifo, 4);
        c->fifo_n -= 4;
        memmove(c->fifo, c->fifo + 4, (size_t)c->fifo_n);
        x->c = id[0];
        x->h = id[1];
        x->r = id[2];
        x->n = id[3];
        const i82072_diskette_t *d = &c->disk[u];
        if (d->kbps == rate(c) && id[0] == c->head_cyl[u] && id[1] == x->head && id[3] == 2 && id[2] >= 1 &&
            id[2] <= d->sectors && x->head < d->heads && c->head_cyl[u] < d->cylinders) {
            memset(x->sector, x->fill, 512);
            if (!d->write(d->ctx, image_offset(c, u, x->head, id[2]), x->sector, 512)) {
                x->st1 |= ST1_DE;
            }
        }
        c->req = c->fifo_n <= threshold(c);
        update_irq(c);
        uint64_t t = c->now + (SECTOR_BODY + x->gpl) * byte_time(c, u);
        if (++x->formatted >= x->sc || t >= next_index(c, u, c->now + 1)) {
            x->stage = X_FMT_END;
            c->req = false;
            update_irq(c);
            x->next = next_index(c, u, c->now + 1);
        } else {
            x->next = t;
        }
        break;
    }
    case X_FMT_END:
        data_result(c, x->c, x->h, x->r, x->n);
        break;
    default:
        x->next = NEVER;
        break;
    }
}

/* A data command's parameters taken: its execution phase */
static void start_data(i82072_t *c)
{
    const uint8_t *k = c->cmd;
    i82072_xfer_t *x = &c->x;
    memset(x, 0, offsetof(i82072_xfer_t, sector));
    x->op = k[0] & 0x1F;
    x->unit = k[1] & 3;
    x->head = (k[1] >> 2) & 1;
    x->mt = (k[0] & 0x80) != 0;
    x->sk = (k[0] & 0x20) != 0;
    c->phase = FDC_EXEC;
    c->fifo_n = 0;
    c->req = false;
    x->drive = (int8_t)drv(c, x->unit);
    int u = x->drive;
    if (x->op == OP_READ_ID) {
        x->h = x->head;
        if (u < 0) {
            fail(c, ST0_NR, 0, 0);
            return;
        }
        x->stage = X_READ_ID;
        find(c);
        return;
    }
    if (x->op == OP_FORMAT) {
        x->n = k[2];
        x->sc = k[3];
        x->gpl = k[4];
        x->fill = k[5];
        x->c = (uint8_t)c->pcn[x->unit];
        x->h = x->head;
        c->sc_eot = x->sc;
    } else {
        x->c = k[2];
        x->h = k[3];
        x->r = k[4];
        x->n = k[5];
        x->eot = k[6];
        x->gpl = k[7];
        x->dtl = k[8];
        c->sc_eot = x->eot;
    }
    x->h0 = x->h;
    if (u < 0) {                                /* the drive's RDY low: not ready, at once */
        fail(c, ST0_NR, 0, 0);
        return;
    }
    bool writes = x->op == OP_WRITE || x->op == OP_WRITE_DELETED || x->op == OP_FORMAT;
    if (writes && c->disk_in[u] && c->disk[u].write_protected) {
        fail(c, 0, ST1_NW, 0);
        return;
    }
    if (writes) {
        c->req = true;                          /* the FIFO wants bytes from the start */
        update_irq(c);
    }
    if (x->op != OP_FORMAT && (c->eis_fifo & 0x40) && c->pcn[x->unit] != x->c) {  /* the implied seek */
        x->stage = X_SEEK;
        int steps = c->pcn[x->unit] > x->c ? c->pcn[x->unit] - x->c : x->c - c->pcn[x->unit];
        x->next = c->now + (uint64_t)steps * step_time(c);
        return;
    }
    if (x->op == OP_FORMAT) {
        x->stage = X_FMT_INDEX;
        x->next = c->disk_in[u] ? next_index(c, u, c->now) : NEVER;
        return;
    }
    if (x->op == OP_READ_TRACK) {               /* from the index: the sectors in their order */
        x->r = 1;
        x->mt = x->sk = false;
    }
    start_find(c);
}

uint64_t i82072_next_event(const i82072_t *c)
{
    uint64_t t = NEVER;
    for (int u = 0; u < 4; u++) {
        if (c->seek[u].busy && c->seek[u].next_step < t) {
            t = c->seek[u].next_step;
        }
    }
    if (c->phase == FDC_EXEC && c->x.stage && c->x.next < t) {
        t = c->x.next;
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
        if (c->phase == FDC_EXEC && c->x.stage && c->x.next == t) {
            exec_event(c);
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
        int d = drv(c, unit);
        bool wp = d < 0 || !c->disk_in[d] || c->disk[d].write_protected;
        uint8_t st3 = (uint8_t)((k[1] & 7) | (d >= 0 ? ST3_RDY | (wp ? ST3_WP : 0) : 0) |
                                (d >= 0 && c->head_cyl[d] == 0 ? ST3_T0 : 0));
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
    case 0x0E: {                                /* DUMPREG: CONFIGURE's bytes in CONFIGURE's order (below) */
        uint8_t r[10] = { c->pcn[0], c->pcn[1], c->pcn[2], c->pcn[3], c->srt_hut, c->hlt_nd, c->sc_eot,
                          c->moff_mon, c->eis_fifo, c->pretrk };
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
    default:                                    /* the data commands, READ ID, FORMAT */
        start_data(c);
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
        if (c->x.stage == X_SEEK) {
            v |= (uint8_t)(1 << c->x.unit);
        }
        if (!nondma(c)) {
            return v | MSR_CB;
        }
        return (uint8_t)(v | MSR_CB | MSR_NDM | (c->req ? MSR_RQM | (reading(c) ? MSR_DIO : 0) : 0));
    default:
        return v | MSR_RQM | MSR_DIO | MSR_CB;
    }
}

uint8_t i82072_read(i82072_t *c, int a0, uint64_t now)
{
    i82072_sync(c, now);
    if (!a0) {
        uint8_t v = msr(c);
        if (c->phase == FDC_RESULT && c->int_result) {  /* the result's interrupt: cleared by the status read */
            c->int_result = false;
            update_irq(c);
        }
        return v;
    }
    if (c->reset_held) {
        return 0;
    }
    if (c->phase == FDC_EXEC) {                 /* the data FIFO */
        if (c->fifo_n == 0 || !reading(c)) {
            return 0;
        }
        uint8_t v = c->fifo[0];
        memmove(c->fifo, c->fifo + 1, (size_t)--c->fifo_n);
        if (c->fifo_n == 0) {
            c->req = false;
            if (c->x.stage == X_DRAIN) {
                i82072_xfer_t *x = &c->x;
                if (!x->tc && !(x->st1 & (ST1_OR | ST1_DE)) && !(x->st2 & ST2_CM) && x->r >= x->eot) {
                    x->st1 |= ST1_EN;
                }
                transfer_result(c);
            }
        }
        update_irq(c);
        return v;
    }
    if (c->phase != FDC_RESULT) {
        return 0;
    }
    if (c->int_result) {
        c->int_result = false;
        update_irq(c);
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
    if (c->reset_held) {
        return;
    }
    if (c->phase == FDC_EXEC) {                 /* the data FIFO (writing, formatting) */
        if (!reading(c) && c->fifo_n < 16 && !c->x.tc) {
            c->fifo[c->fifo_n++] = v;
            if (c->fifo_n == 16) {
                c->req = false;
            }
            update_irq(c);
        }
        return;
    }
    if (c->phase != FDC_IDLE && c->phase != FDC_COMMAND) {
        return;
    }
    command_byte(c, v);
}

void i82072_tc(i82072_t *c, uint64_t now)
{
    i82072_sync(c, now);
    if (c->phase != FDC_EXEC || !c->x.stage) {
        return;
    }
    i82072_xfer_t *x = &c->x;
    x->tc = true;
    c->req = false;
    if (reading(c)) {
        c->fifo_n = 0;                          /* the host wants no more */
    }
    update_irq(c);
    switch (x->stage) {
    case X_FIND:                                /* between sectors: the end now */
        transfer_result(c);
        break;
    case X_DRAIN:
        transfer_result(c);
        break;
    default:                                    /* in a sector: it's finished first */
        break;
    }
}
