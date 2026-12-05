/*
 * The NCR 53C90 (ncr53c90.h), from NCR's 1988 data sheet: the register
 * map (p. 29), the command register and the command summary (pp. 29-30),
 * the status, interrupt, sequence step, FIFO flags, configuration, clock
 * conversion and test registers (pp. 31-34), the bus delay module's
 * timings (p. 35: bus free 1200 ns, arbitration 2200 ns, reset hold 25
 * us, selection abort 200 us, the select/reselect timeout clock of 8192
 * CLK periods times the clock conversion factor), the reset levels (p. 37),
 * the SCSI bus reset (p. 38), the commands (pp. 39-44) and the sequence
 * steps (pp. 45-46).
 *
 * Choices the sheet leaves open: the reserved read addresses (9-F) and
 * reserved bits read 0 (the 53C90A's manual: status bit 7 "is reserved by
 * NCR in the 53C90"); the command after a Reset Chip frees the command
 * register and, if it isn't the NOP the sheet asks for, runs as well; a
 * timeout register of 0 times out at once (the timer is compared with it);
 * a clock conversion factor of 0 counts as 8 (the later chips' meaning).
 */
#include <string.h>
#include "ncr53c90.h"

#define NEVER   UINT64_MAX

enum {
    INT_RESET = 0x80, INT_ILLEGAL = 0x40, INT_DISCONNECT = 0x20, INT_BUS_SERVICE = 0x10, INT_FUNCTION = 0x08,
    ST_GROSS = 0x40, ST_PARITY = 0x20, ST_COUNT_ZERO = 0x10, ST_COMPLETE = 0x08,
    CFG_RESET_INT_OFF = 0x40, CFG_TEST = 0x08,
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
}

static void flush_fifo(ncr53c90_t *c)
{
    c->fifo_n = 0;
    c->fifo[0] = 0;                             /* the bottom element to zero */
}

/* The soft reset (R: a SCSI bus reset, and the hard reset) and the
 * disconnect reset it includes (D)
 */
static void soft_reset(ncr53c90_t *c)
{
    c->status &= ~ST_COUNT_ZERO;
    c->seq = 0;
    c->sel_enabled = c->sel_dma = false;
    c->target = c->initiator = false;
    clear_commands(c);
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
    hard_reset(c);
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
 * its state; the interrupt unless the configuration disables it
 */
static void bus_reset_seen(ncr53c90_t *c)
{
    soft_reset(c);
    if (!(c->config & CFG_RESET_INT_OFF)) {
        report(c, INT_RESET, 0);
    }
}

static void load_counter(ncr53c90_t *c)
{
    c->counter = c->count;
    c->status &= ~ST_COUNT_ZERO;
}

static void illegal(ncr53c90_t *c)
{
    clear_commands(c);
    report(c, INT_ILLEGAL, c->seq);
}

static void start(ncr53c90_t *c, uint8_t v);

/* The bottom command done: the top one falls and runs */
static void next_command(ncr53c90_t *c)
{
    c->busy = false;
    if (c->top_valid) {
        c->top_valid = false;
        start(c, c->cmd_top);
    }
}

static void start(ncr53c90_t *c, uint8_t v)
{
    const bool dma = (v & 0x80) != 0;
    const bool connected = c->target || c->initiator;
    c->cmd = v;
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
           and Stop: arbitration (won: nobody else arbitrates), selection,
           then no device answers: the timeout, the selection abort delay
           and the disconnect interrupt (sequence step 0) */
        if (connected || (dma && c->sel_enabled && c->sel_dma)) {
            illegal(c);
            return;
        }
        if (dma) {
            load_counter(c);
        }
        c->sel_enabled = false;
        c->busy = true;
        c->done_at = c->now + nanoseconds(c, 1200 + 2200) + clocks(c, (uint64_t)c->timeout * 8192u * ccf(c)) +
                     nanoseconds(c, 200000);
        return;
    case 0x44:                                  /* Enable Selection/Reselection: no interrupt */
        if (connected) {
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
        if (connected) {
            illegal(c);
            return;
        }
        if (dma) {
            load_counter(c);
        }
        c->sel_enabled = c->sel_dma = false;
        report(c, INT_FUNCTION, c->seq);
        break;
    default:
        /* A target or initiator command while disconnected (always, with
           nobody on the bus), or a code the 53C90 hasn't */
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
    while (c->busy && c->done_at <= now) {
        c->now = c->done_at;
        /* (the only command that runs is a selection: it times out) */
        clear_commands(c);
        report(c, INT_DISCONNECT, 0);
    }
    c->now = now > c->now ? now : c->now;
}

uint64_t ncr53c90_next_event(const ncr53c90_t *c)
{
    return c->busy ? c->done_at : NEVER;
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
            memmove(c->fifo, c->fifo + 1, 15);
            c->fifo_n--;
        }
        return v;
    }
    case 3:
        return c->cmd;
    case 4:                                     /* the latched bits; the phase lines released: 000 */
        return c->status & (ST_GROSS | ST_PARITY | ST_COUNT_ZERO | ST_COMPLETE);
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
        if (c->fifo_n == 16) {
            c->fifo[15] = v;                    /* the top overwritten */
            c->status |= ST_GROSS;
        } else {
            c->fifo[c->fifo_n++] = v;
        }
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
