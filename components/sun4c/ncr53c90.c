/*
 * The NCR 53C90 (ncr53c90.h), from NCR's 1988 data sheet: the register
 * map (p. 29), the command register and the command summary (pp. 29-30),
 * the status, interrupt, sequence step, FIFO flags, configuration, clock
 * conversion and test registers (pp. 31-34), the bus delay module's
 * timings (p. 35: bus free 1200 ns, arbitration 2200 ns, reset hold 25
 * us, selection abort 200 us, the select/reselect timeout clock of 8192
 * CLK periods times the clock conversion factor), the reset levels (p. 37),
 * the SCSI bus reset (p. 38), the commands (pp. 39-44) and the sequence
 * steps (pp. 45-46); the 53C90A/B manual (1991) where it says more of the
 * initiator commands (pp. 28-30: a DMA Transfer Information ends when the
 * counter is zero, the FIFO empty and the target asks for the next byte;
 * without DMA a received byte ends it, every message byte the last one;
 * ATN dropped before the last message out byte; the disconnect interrupt
 * 15-35 CLK cycles after BSY goes false).
 *
 * Choices the sheets leave open: the reserved read addresses (9-F) and
 * reserved bits read 0 (the 53C90A's manual: status bit 7 "is reserved by
 * NCR in the 53C90"); the command after a Reset Chip frees the command
 * register and, if it isn't the NOP the sheet asks for, runs as well; a
 * timeout register of 0 times out at once (the timer is compared with it);
 * a clock conversion factor of 0 counts as 8 (the later chips' meaning);
 * the transfer counter counts the bytes the DMA port moves (NetBSD's
 * esp driver reads it so: a data out's residue is the counter plus the
 * FIFO); a selection whose bytes run out while the target still wants
 * command bytes ends at step 4 (its own bytes all sent), the phase lines
 * showing the command phase; the bus at the sheet's asynchronous rate,
 * 3 MB/s, a byte every 333 ns; a target's own time for a command (its
 * busy_us: seek, rotation, its transfer) overlaps the data phase's bytes
 * on the bus.
 */
#include <string.h>
#include "ncr53c90.h"

#define NEVER   UINT64_MAX
#define BYTE_NS 333u                            /* asynchronous: "over 3.0 Mbytes per second" (p. 22) */

enum {
    INT_RESET = 0x80, INT_ILLEGAL = 0x40, INT_DISCONNECT = 0x20, INT_BUS_SERVICE = 0x10, INT_FUNCTION = 0x08,
    ST_GROSS = 0x40, ST_PARITY = 0x20, ST_COUNT_ZERO = 0x10, ST_COMPLETE = 0x08,
    CFG_RESET_INT_OFF = 0x40, CFG_TEST = 0x08,
};

/* What the running command waits for or does next */
enum {
    ST_NONE,
    ST_ARBITRATE,                               /* a selection: arbitration, then the target answers or not */
    ST_TIMEOUT,                                 /* nobody answered: the timeout and the abort delay */
    ST_SEL_MSG,                                 /* a selection with ATN: its message byte */
    ST_SEL_CMD,                                 /* a selection's command bytes */
    ST_XFER,                                    /* Transfer Information, Transfer Pad */
    ST_ICCS,                                    /* Initiator Command Complete Steps */
    ST_END,                                     /* done: its interrupt at done_at */
};

static uint64_t clocks(const ncr53c90_t *c, uint64_t n)
{
    return n * c->cfg.time_hz / c->cfg.clock_hz;
}

static uint64_t nanoseconds(const ncr53c90_t *c, uint64_t ns)
{
    return ns * c->cfg.time_hz / 1000000000u;
}

static unsigned ccf(const ncr53c90_t *c)
{
    return c->ccf & 7 ? c->ccf & 7 : 8;
}

static void set_pin(ncr53c90_t *c, bool on)
{
    if (on != c->int_pin) {
        c->int_pin = on;
        if (c->cfg.irq) {
            c->cfg.irq(c->cfg.ctx, on);
        }
    }
}

/* An interrupt: reported now, or behind the one not yet serviced */
static void report(ncr53c90_t *c, uint8_t intr, uint8_t seq)
{
    if (c->int_pin) {
        if (c->stacked_valid) {
            c->stacked.intr |= intr;            /* (a third: the sheet stacks two; merged here) */
        } else {
            c->stacked = (ncr53c90_report_t){ .intr = intr, .seq = seq };
            c->stacked_valid = true;
        }
        return;
    }
    c->intr = intr;
    c->seq = seq;
    set_pin(c, true);
}

/* The command register emptied (a disconnect, a timeout, an illegal command) */
static void clear_commands(ncr53c90_t *c)
{
    c->cmd = 0;
    c->top_valid = false;
    c->busy = false;
    c->dma_wait = false;
    c->stage = ST_NONE;
    c->bus_time = 0;
}

static void flush_fifo(ncr53c90_t *c)
{
    c->fifo_n = 0;
    c->fifo[0] = 0;                             /* the bottom element to zero */
}

static void fifo_drop(ncr53c90_t *c, int n)
{
    if (n >= c->fifo_n) {
        c->fifo_n = 0;
        return;
    }
    memmove(c->fifo, c->fifo + n, (size_t)(c->fifo_n - n));
    c->fifo_n -= n;
}

static void fifo_put(ncr53c90_t *c, uint8_t v)
{
    if (c->fifo_n == 16) {
        c->fifo[15] = v;                        /* the top overwritten */
        c->status |= ST_GROSS;
    } else {
        c->fifo[c->fifo_n++] = v;
    }
}

/* The disconnect reset (D, p. 37): out of the initiator and target modes,
 * the command register empty, the bus's signals released
 */
static void disconnect(ncr53c90_t *c)
{
    c->target = c->initiator = false;
    c->conn = -1;
    c->atn = c->ack = false;
    c->lines = 0;
    c->cdb_n = 0;
    clear_commands(c);
}

/* The soft reset (R: a SCSI bus reset, and the hard reset) */
static void soft_reset(ncr53c90_t *c)
{
    c->status &= ~ST_COUNT_ZERO;
    c->seq = 0;
    c->sel_enabled = c->sel_dma = false;
    disconnect(c);
}

/* The hard reset (H: the RESET pin, Reset Chip) */
static void hard_reset(ncr53c90_t *c)
{
    soft_reset(c);
    c->ccf = 2;
    c->config &= 0x07;                          /* the bus ID isn't initialized (p. 37) */
    c->test = 0;
    flush_fifo(c);
    c->period = 5;
    c->offset = 0;
    c->rst_until = 0;                           /* RSTO released */
    c->intr = 0;
    c->status = 0;
    c->stacked_valid = false;
    c->reset_held = false;
    set_pin(c, false);
}

void ncr53c90_init(ncr53c90_t *c, const ncr53c90_config_t *cfg)
{
    memset(c, 0, sizeof(*c));
    c->cfg = *cfg;
    c->conn = -1;
    hard_reset(c);
}

void ncr53c90_attach(ncr53c90_t *c, int id, scsi_target_t *t)
{
    c->targets[id & 7] = t;
}

void ncr53c90_reset_pin(ncr53c90_t *c, bool on, uint64_t now)
{
    ncr53c90_sync(c, now);
    if (on) {
        hard_reset(c);
    }
    c->reset_pin = on;
}

/* A SCSI bus reset seen on RSTI (p. 38): the chip disconnects and resets
 * its state; the targets drop what they were doing; the interrupt unless
 * the configuration disables it
 */
static void bus_reset_seen(ncr53c90_t *c)
{
    soft_reset(c);
    for (int id = 0; id < 8; id++) {
        if (c->targets[id]) {
            scsi_bus_reset(c->targets[id]);
        }
    }
    if (!(c->config & CFG_RESET_INT_OFF)) {
        report(c, INT_RESET, 0);
    }
}

static void load_counter(ncr53c90_t *c)
{
    c->counter = c->count ? c->count : 65536u;
    c->status &= ~ST_COUNT_ZERO;
}

/* Bytes through the DMA port: the counter runs down, count zero at 0 */
static void counted(ncr53c90_t *c, int n)
{
    c->counter -= (uint32_t)n <= c->counter ? (uint32_t)n : c->counter;
    if (n && c->counter == 0) {
        c->status |= ST_COUNT_ZERO;
    }
}

static void illegal(ncr53c90_t *c)
{
    clear_commands(c);
    report(c, INT_ILLEGAL, c->seq);
}

static scsi_target_t *connected(const ncr53c90_t *c)
{
    return c->conn >= 0 ? c->targets[c->conn] : NULL;
}

/* The ATN line, as the connected target sees it (MESSAGE OUT while held) */
static void set_atn(ncr53c90_t *c, bool on)
{
    c->atn = on;
    scsi_target_t *t = connected(c);
    if (t) {
        scsi_attention(t, on);
    }
}

/* The phase lines (MSG, C/D, I/O) of a target's phase */
static uint8_t phase_lines(scsi_phase_t p)
{
    switch (p) {
    case SCSI_PHASE_DATA_IN: return 1;
    case SCSI_PHASE_COMMAND: return 2;
    case SCSI_PHASE_STATUS: return 3;
    case SCSI_PHASE_MSG_OUT: return 6;
    case SCSI_PHASE_MSG_IN: return 7;
    default: return 0;                          /* data out (and bus free: released) */
    }
}

static void start(ncr53c90_t *c, uint8_t v);

/* The bottom command done: the top one falls and runs */
static void next_command(ncr53c90_t *c)
{
    c->busy = false;
    c->stage = ST_NONE;
    if (c->top_valid) {
        c->top_valid = false;
        start(c, c->cmd_top);
    }
}

/* The command ends with an interrupt once its bytes have crossed the bus
 * and `wait` more (the target's own time before it asserts REQ); `clear`:
 * the command register cleared (a phase change ended it early)
 */
static void end_with(ncr53c90_t *c, uint8_t intr, uint8_t seq, uint64_t wait, bool clear)
{
    c->stage = ST_END;
    c->end_intr = intr;
    c->end_seq = seq;
    c->end_clear = clear;
    c->done_at = c->now + c->bus_time + wait;
    c->bus_time = 0;
}

static uint64_t microseconds(const ncr53c90_t *c, uint64_t us)
{
    return us * c->cfg.time_hz / 1000000u;
}

/* The target's time after its command phase before its next phase: its
 * busy_us, less the data phase's bytes on the bus that overlap it
 */
static uint64_t target_wait(const ncr53c90_t *c, const scsi_target_t *t)
{
    uint64_t busy = microseconds(c, t->busy_us);
    uint64_t data = t->phase == SCSI_PHASE_DATA_IN || t->phase == SCSI_PHASE_DATA_OUT
                        ? nanoseconds(c, (uint64_t)scsi_data_left(t) * BYTE_NS) : 0;
    return busy > data ? busy - data : 0;
}

/* The next byte to send: 1, 0 none left (the FIFO empty, and with DMA the
 * counter at 0), -1 the DMA controller hasn't it yet (the command waits)
 */
static int out_byte(ncr53c90_t *c, uint8_t *b)
{
    if (c->fifo_n == 0) {
        if (!(c->cmd & 0x80) || c->counter == 0) {
            return 0;
        }
        if (!c->cfg.dma_from_memory || c->cfg.dma_from_memory(c->cfg.ctx, b, 1) != 1) {
            c->dma_wait = true;
            return -1;
        }
        counted(c, 1);
        return 1;
    }
    *b = c->fifo[0];
    fifo_drop(c, 1);
    return 1;
}

/* No bytes to send after this one: the last message out byte drops ATN */
static bool out_last(const ncr53c90_t *c)
{
    return c->fifo_n == 0 && (!(c->cmd & 0x80) || c->counter == 0);
}

/* A DMA command receiving: the FIFO's bytes out to memory; false: the
 * DMA controller didn't take them all (the command waits)
 */
static bool drain(ncr53c90_t *c)
{
    if (!(c->cmd & 0x80) || c->fifo_n == 0) {
        return true;
    }
    int k = c->cfg.dma_to_memory ? c->cfg.dma_to_memory(c->cfg.ctx, c->fifo, c->fifo_n) : 0;
    fifo_drop(c, k);
    counted(c, k);
    if (c->fifo_n) {
        c->dma_wait = true;
        return false;
    }
    return true;
}

static void run(ncr53c90_t *c);

/* ---- The selection sequences (pp. 39, 46-47) ---- */

static void select_answer(ncr53c90_t *c)
{
    int id = c->dest & 7;
    scsi_target_t *t = c->targets[id];
    bool with_atn = (c->cmd & 0x7F) != 0x41;
    if (id == (c->config & 7) || !t || !scsi_present(t) || !scsi_select(t, with_atn)) {
        /* nobody: the timeout and the selection abort delay */
        c->stage = ST_TIMEOUT;
        c->done_at = c->now + clocks(c, (uint64_t)c->timeout * 8192u * ccf(c)) + nanoseconds(c, 200000);
        return;
    }
    c->conn = id;
    c->initiator = true;
    set_atn(c, with_atn);
    c->ack = false;
    c->cdb_n = 0;
    c->lines = phase_lines(t->phase);
    c->stage = with_atn ? ST_SEL_MSG : ST_SEL_CMD;
    run(c);
}

/* The command bytes (a selection's or Transfer Information's) while the
 * target wants them: 2 the CDB went whole to the target (its time before
 * the next phase in *wait), 0 the bytes ran out first, -1 waiting for DMA
 */
static int send_command(ncr53c90_t *c, scsi_target_t *t, uint64_t *wait)
{
    while (t->phase == SCSI_PHASE_COMMAND) {
        uint8_t b;
        int got = out_byte(c, &b);
        if (got <= 0) {
            return got;
        }
        c->cdb[c->cdb_n++] = b;
        c->bus_time += nanoseconds(c, BYTE_NS);
        int need = scsi_cdb_length(c->cdb[0]);
        if (c->cdb_n >= (need ? need : 6) || c->cdb_n == (int)sizeof(c->cdb)) {
            scsi_command(t, c->cdb, c->cdb_n);
            c->cdb_n = 0;
            *wait = target_wait(c, t);
            return 2;
        }
    }
    return 0;
}

static void run_select(ncr53c90_t *c, scsi_target_t *t)
{
    const uint8_t done = INT_BUS_SERVICE | INT_FUNCTION;
    if (c->stage == ST_SEL_MSG) {
        if (t->phase != SCSI_PHASE_MSG_OUT) {
            end_with(c, done, 0, 0, false);     /* not message out; ATN on */
            return;
        }
        uint8_t b;
        int got = out_byte(c, &b);
        if (got < 0) {
            return;
        }
        if (got == 0) {
            end_with(c, done, 0, 0, false);
            return;
        }
        bool stop = (c->cmd & 0x7F) == 0x43;
        if (!stop) {
            set_atn(c, false);                  /* dropped before the message byte's ACK */
        }
        scsi_message_out(t, b);
        c->bus_time += nanoseconds(c, BYTE_NS);
        if (stop) {
            end_with(c, done, 1, 0, false);     /* one message byte sent, ATN on */
            return;
        }
        if (t->phase != SCSI_PHASE_COMMAND) {
            end_with(c, done, 2, 0, false);     /* not command phase */
            return;
        }
        c->stage = ST_SEL_CMD;
    }
    if (t->phase != SCSI_PHASE_COMMAND && c->cdb_n == 0) {
        end_with(c, done, 2, 0, false);
        return;
    }
    uint64_t wait = 0;
    int r = send_command(c, t, &wait);
    if (r < 0) {
        return;
    }
    bool more = c->fifo_n > 0 || ((c->cmd & 0x80) && c->counter > 0);
    end_with(c, done, r == 2 && more ? 3 : 4, wait, false);
}

/* ---- Transfer Information and Transfer Pad (pp. 42-43; 53C90A p. 29) ---- */

static void run_transfer(ncr53c90_t *c, scsi_target_t *t)
{
    const bool dma = (c->cmd & 0x80) != 0, pad = (c->cmd & 0x7F) == 0x18;
    const scsi_phase_t phase = (scsi_phase_t)c->xphase;
    uint64_t wait = 0;
    switch (phase) {
    case SCSI_PHASE_DATA_IN:
        if (pad) {                              /* received and discarded, the counter says how many */
            uint8_t sink[64];
            while (c->counter && t->phase == SCSI_PHASE_DATA_IN) {
                uint32_t n = scsi_data_in(t, sink, c->counter < sizeof(sink) ? c->counter : (uint32_t)sizeof(sink));
                if (!n) {
                    break;
                }
                counted(c, (int)n);
                c->bus_time += nanoseconds(c, (uint64_t)n * BYTE_NS);
            }
            break;
        }
        if (!dma) {                             /* one byte into the FIFO */
            uint8_t b;
            if (scsi_data_in(t, &b, 1) == 1) {
                fifo_put(c, b);
                c->bus_time += nanoseconds(c, BYTE_NS);
            }
            break;
        }
        for (;;) {                              /* through the FIFO to memory, 16 at a time */
            if (!drain(c)) {
                return;
            }
            if (c->counter == 0 || t->phase != SCSI_PHASE_DATA_IN) {
                break;
            }
            uint32_t n = scsi_data_in(t, c->fifo, c->counter < 16 ? c->counter : 16);
            if (!n) {
                break;                          /* (a read error: the target went to status) */
            }
            c->fifo_n = (int)n;
            c->bus_time += nanoseconds(c, (uint64_t)n * BYTE_NS);
        }
        break;
    case SCSI_PHASE_DATA_OUT:
        for (;;) {
            if (pad) {                          /* null bytes, as many as the counter */
                if (c->fifo_n == 0 && c->counter) {
                    int n = c->counter < 16 ? (int)c->counter : 16;
                    memset(c->fifo, 0, (size_t)n);
                    c->fifo_n = n;
                    counted(c, n);
                }
            } else if (dma && c->fifo_n < 16 && c->counter) {   /* the FIFO filled from memory */
                int want = 16 - c->fifo_n;
                want = (uint32_t)want < c->counter ? want : (int)c->counter;
                int k = c->cfg.dma_from_memory ? c->cfg.dma_from_memory(c->cfg.ctx, c->fifo + c->fifo_n, want) : 0;
                c->fifo_n += k;
                counted(c, k);
                if (c->fifo_n == 0) {
                    c->dma_wait = true;
                    return;
                }
            }
            if (c->fifo_n == 0 || t->phase != SCSI_PHASE_DATA_OUT) {
                break;
            }
            uint32_t n = scsi_data_out(t, c->fifo, (uint32_t)c->fifo_n);
            fifo_drop(c, (int)n);
            c->bus_time += nanoseconds(c, (uint64_t)n * BYTE_NS);
            if (t->phase != SCSI_PHASE_DATA_OUT || n == 0) {
                break;
            }
        }
        if (t->phase != SCSI_PHASE_DATA_OUT) {  /* the command done: the drive's time (it overlapped the bytes) */
            uint64_t busy = microseconds(c, t->busy_us);
            wait = busy > c->bus_time ? busy - c->bus_time : 0;
        }
        break;
    case SCSI_PHASE_COMMAND:
        if (send_command(c, t, &wait) < 0) {
            return;
        }
        break;
    case SCSI_PHASE_STATUS:                     /* a byte at a time */
        if (c->sub == 0) {
            uint8_t s = scsi_status(t);
            c->bus_time += nanoseconds(c, BYTE_NS);
            c->sub = 1;
            if (pad) {
                counted(c, 1);
            } else {
                fifo_put(c, s);
            }
        }
        if (!pad && !drain(c)) {
            return;
        }
        break;
    case SCSI_PHASE_MSG_IN:
        if (c->sub == 1) {                      /* the last byte received, its DMA done now */
            if (!drain(c)) {
                return;
            }
            end_with(c, INT_FUNCTION, 0, 0, false);
            return;
        }
        if (!pad && !drain(c)) {
            return;
        }
        while (t->phase == SCSI_PHASE_MSG_IN) {
            uint8_t m = scsi_message_in(t);
            c->bus_time += nanoseconds(c, BYTE_NS);
            if (pad) {                          /* (no ACK held) */
                counted(c, 1);
                if (c->counter == 0) {
                    break;
                }
                continue;
            }
            fifo_put(c, m);
            if (!dma || c->counter <= (uint32_t)c->fifo_n) {  /* the last byte: ACK held, function complete */
                c->ack = true;
                c->sub = 1;
                if (!drain(c)) {
                    return;
                }
                end_with(c, INT_FUNCTION, 0, 0, false);
                return;
            }
            if (!drain(c)) {
                return;
            }
        }
        break;
    case SCSI_PHASE_MSG_OUT:
        while (t->phase == SCSI_PHASE_MSG_OUT) {
            uint8_t b = 0;
            int got = pad ? (c->counter ? 1 : 0) : out_byte(c, &b);
            if (got < 0) {
                return;
            }
            if (got == 0) {
                break;
            }
            if (pad) {
                counted(c, 1);
            }
            if (pad ? c->counter == 0 : out_last(c)) {
                set_atn(c, false);              /* dropped before the last byte's ACK */
            }
            scsi_message_out(t, b);
            c->bus_time += nanoseconds(c, BYTE_NS);
        }
        break;
    default:
        break;
    }
    /* The target asks for its next byte: in the same phase (the transfer
       done) or another (ended early: the command register cleared), or
       it let go of BSY (the disconnect) */
    if (t->phase == SCSI_PHASE_FREE) {
        end_with(c, INT_DISCONNECT, 0, clocks(c, 25), true);
        return;
    }
    bool changed = t->phase != phase;
    bool done = (dma || pad) ? c->counter == 0 && c->fifo_n == 0 : true;
    end_with(c, INT_BUS_SERVICE, 0, wait, changed && !done);
}

/* ---- Initiator Command Complete Steps (p. 43): the status and the
 * message bytes; ACK held after the message ---- */

static void run_iccs(ncr53c90_t *c, scsi_target_t *t)
{
    if (!drain(c)) {
        return;
    }
    if (c->sub == 0) {                          /* the status byte */
        if (t->phase != SCSI_PHASE_STATUS) {
            end_with(c, INT_BUS_SERVICE, 0, 0, true);
            return;
        }
        c->sub = 1;
        c->bus_time += nanoseconds(c, BYTE_NS);
        fifo_put(c, scsi_status(t));
        if (!drain(c)) {
            return;
        }
    }
    if (c->sub == 1) {                          /* the message byte */
        if (t->phase != SCSI_PHASE_MSG_IN) {    /* ended early: no message in phase */
            end_with(c, t->phase == SCSI_PHASE_FREE ? INT_DISCONNECT : INT_BUS_SERVICE, 0, 0, true);
            return;
        }
        c->sub = 2;
        c->bus_time += nanoseconds(c, BYTE_NS);
        c->ack = true;
        fifo_put(c, scsi_message_in(t));
        if (!drain(c)) {
            return;
        }
    }
    end_with(c, INT_FUNCTION, 0, 0, false);
}

/* The running command goes on (begun, its time come, the DMA ready) */
static void run(ncr53c90_t *c)
{
    scsi_target_t *t = connected(c);
    switch (c->stage) {
    case ST_SEL_MSG:
    case ST_SEL_CMD:
        run_select(c, t);
        break;
    case ST_XFER:
        run_transfer(c, t);
        break;
    case ST_ICCS:
        run_iccs(c, t);
        break;
    default:
        break;
    }
}

/* Its time come */
static void step(ncr53c90_t *c)
{
    switch (c->stage) {
    case ST_ARBITRATE:
        select_answer(c);
        break;
    case ST_TIMEOUT:
        disconnect(c);
        report(c, INT_DISCONNECT, 0);
        break;
    case ST_END: {
        scsi_target_t *t = connected(c);
        if (c->end_intr & INT_DISCONNECT) {
            uint8_t intr = c->end_intr;
            disconnect(c);
            report(c, intr, 0);
            break;
        }
        /* (with ACK held the target waits in message in, BSY still on) */
        c->lines = c->ack ? phase_lines(SCSI_PHASE_MSG_IN) : t ? phase_lines(t->phase) : 0;
        report(c, c->end_intr, c->end_seq);
        if (c->end_clear) {
            clear_commands(c);
        } else {
            next_command(c);
        }
        break;
    }
    default:
        clear_commands(c);
        break;
    }
}

static void start(ncr53c90_t *c, uint8_t v)
{
    const bool dma = (v & 0x80) != 0;
    const bool conn = c->target || c->initiator;
    scsi_target_t *t = connected(c);
    c->cmd = v;
    c->bus_time = 0;
    c->dma_wait = false;
    switch (v & 0x7F) {
    case 0x00:                                  /* NOP (the DMA one loads the counter) */
        if (dma) {
            load_counter(c);
        }
        break;
    case 0x01:                                  /* Flush FIFO */
        flush_fifo(c);
        break;
    case 0x40: case 0x41: case 0x42: case 0x43:
        /* Reselect, Select without ATN, Select with ATN, Select with ATN
           and Stop: arbitration (won: nobody else arbitrates), then the
           target answers, or the timeout */
        if (conn || (dma && c->sel_enabled && c->sel_dma)) {
            illegal(c);
            return;
        }
        if (dma) {
            load_counter(c);
        }
        c->sel_enabled = false;
        c->busy = true;
        if ((v & 0x7F) == 0x40) {               /* Reselect: the chip as a target; no initiator selects it */
            c->stage = ST_TIMEOUT;
            c->done_at = c->now + nanoseconds(c, 1200 + 2200) +
                         clocks(c, (uint64_t)c->timeout * 8192u * ccf(c)) + nanoseconds(c, 200000);
            return;
        }
        c->stage = ST_ARBITRATE;
        c->done_at = c->now + nanoseconds(c, 1200 + 2200);
        return;
    case 0x44:                                  /* Enable Selection/Reselection: no interrupt */
        if (conn) {
            illegal(c);
            return;
        }
        if (dma) {
            load_counter(c);
        }
        c->sel_enabled = true;
        c->sel_dma = dma;
        break;
    case 0x45:                                  /* Disable Selection/Reselection: function complete */
        if (conn) {
            illegal(c);
            return;
        }
        if (dma) {
            load_counter(c);
        }
        c->sel_enabled = c->sel_dma = false;
        report(c, INT_FUNCTION, c->seq);
        break;
    case 0x10:                                  /* Transfer Information */
    case 0x18:                                  /* Transfer Pad */
    case 0x11:                                  /* Initiator Command Complete Steps */
        if (!c->initiator || !t || c->ack) {    /* (also with ACK still held: illegal, p. 44) */
            illegal(c);
            return;
        }
        if (dma) {
            load_counter(c);
        }
        c->busy = true;
        c->stage = (v & 0x7F) == 0x11 ? ST_ICCS : ST_XFER;
        c->xphase = (uint8_t)t->phase;
        c->sub = 0;
        run(c);
        return;
    case 0x12:                                  /* Message Accepted: ACK released; the target's next phase or BSY gone */
        if (!c->initiator || !t) {
            illegal(c);
            return;
        }
        c->ack = false;
        c->busy = true;
        if (t->phase == SCSI_PHASE_FREE) {
            end_with(c, INT_DISCONNECT, 0, clocks(c, 25), true);
        } else {
            end_with(c, INT_BUS_SERVICE, 0, nanoseconds(c, BYTE_NS), false);
        }
        return;
    case 0x1A:                                  /* Set ATN: no interrupt */
        if (!c->initiator || !t) {
            illegal(c);
            return;
        }
        set_atn(c, true);
        break;
    default:
        /* A target command (the chip is never selected), a disconnected
           command while connected, or a code the 53C90 hasn't */
        illegal(c);
        return;
    }
    next_command(c);
}

static void command(ncr53c90_t *c, uint8_t v)
{
    switch (v & 0x7F) {
    case 0x02:                                  /* Reset Chip: at once; held till the next command */
        hard_reset(c);
        c->cmd = v;
        c->reset_held = true;
        return;
    case 0x03:                                  /* Reset SCSI Bus: RSTO for 130 x CCF clocks, back on RSTI */
        c->rst_until = c->now + clocks(c, 130u * ccf(c));
        bus_reset_seen(c);
        return;
    }
    if (c->reset_held) {                        /* the command that frees the register after a Reset Chip */
        c->reset_held = false;
    }
    if (c->busy) {
        if (c->top_valid) {
            c->status |= ST_GROSS;              /* the top of the command register overwritten */
        }
        c->cmd_top = v;
        c->top_valid = true;
        return;
    }
    start(c, v);
}

void ncr53c90_sync(ncr53c90_t *c, uint64_t now)
{
    while (c->busy && !c->dma_wait && c->done_at <= now) {
        c->now = c->done_at;
        step(c);
    }
    c->now = now > c->now ? now : c->now;
}

void ncr53c90_dma_ready(ncr53c90_t *c, uint64_t now)
{
    ncr53c90_sync(c, now);
    if (c->busy && c->dma_wait) {
        c->dma_wait = false;
        run(c);
    }
}

uint64_t ncr53c90_next_event(const ncr53c90_t *c)
{
    return c->busy && !c->dma_wait && c->stage != ST_NONE ? c->done_at : NEVER;
}

static uint8_t read_interrupt(ncr53c90_t *c)
{
    uint8_t v = c->intr;
    if (c->int_pin) {                           /* clears the interrupt, the status's latched bits, the step */
        c->intr = 0;
        c->seq = 0;
        c->status &= ST_COUNT_ZERO;
        if (c->stacked_valid) {
            c->intr = c->stacked.intr;
            c->seq = c->stacked.seq;
            c->status |= c->stacked.status;
            c->stacked_valid = false;
        } else {
            set_pin(c, false);
        }
        if (c->now < c->rst_until && !(c->config & CFG_RESET_INT_OFF)) {
            report(c, INT_RESET, 0);            /* the SCSI reset still active: a new interrupt */
        }
    }
    return v;
}

uint8_t ncr53c90_read(ncr53c90_t *c, int reg, uint64_t now)
{
    ncr53c90_sync(c, now);
    switch (reg & 15) {
    case 0:
        return (uint8_t)c->counter;
    case 1:
        return (uint8_t)(c->counter >> 8);
    case 2: {                                   /* the FIFO: empty, it reads the bottom element */
        uint8_t v = c->fifo[0];
        if (c->fifo_n > 0 && !c->reset_pin) {
            fifo_drop(c, 1);
        }
        return v;
    }
    case 3:
        return c->cmd;
    case 4:                                     /* the latched bits; the phase lines (released: 000) */
        return (uint8_t)((c->status & (ST_GROSS | ST_PARITY | ST_COUNT_ZERO | ST_COMPLETE)) |
                         (c->conn >= 0 ? c->lines : 0));
    case 5:
        return c->reset_pin ? c->intr : read_interrupt(c);
    case 6:
        return c->seq & 7;
    case 7:
        return (uint8_t)(c->fifo_n & 0x1F);
    case 8:
        return c->config;
    default:
        return 0;                               /* write only or reserved */
    }
}

void ncr53c90_write(ncr53c90_t *c, int reg, uint8_t v, uint64_t now)
{
    ncr53c90_sync(c, now);
    if (c->reset_pin) {
        return;
    }
    if (c->reset_held && (reg & 15) != 3) {     /* locked in reset till a command comes */
        return;
    }
    switch (reg & 15) {
    case 0:
        c->count = (uint16_t)((c->count & 0xFF00) | v);
        break;
    case 1:
        c->count = (uint16_t)((c->count & 0x00FF) | v << 8);
        break;
    case 2:
        fifo_put(c, v);
        break;
    case 3:
        command(c, v);
        break;
    case 4:
        c->dest = v & 7;
        break;
    case 5:
        c->timeout = v;
        break;
    case 6:
        c->period = v & 0x1F;
        break;
    case 7:
        c->offset = v & 0x0F;
        break;
    case 8:
        c->config = v;
        break;
    case 9:
        c->ccf = v & 7;
        break;
    case 10:
        if (c->config & CFG_TEST) {
            c->test = v & 7;
        }
        break;
    default:
        break;
    }
}
