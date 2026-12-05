#pragma once

/*
 * The NCR 53C90 Enhanced SCSI Processor (Sun's "ESP", the SPARCstation 1's
 * SCSI controller), from NCR's data sheet (1988 NCR Standard Products Data
 * Book, "53C90 Enhanced SCSI Processor", pp. 22-48; the 53C90A/B manual of
 * 1991 where it says what the 53C90 did): the registers at A3-A0 (transfer
 * count and counter, the 16-byte FIFO, the two-deep command register,
 * status, the interrupt register, the sequence step, the FIFO flags, the
 * configuration register, the clock conversion factor, the select/reselect
 * timeout, the synchronous period and offset, the test register), the
 * command set's groups (miscellaneous, disconnected, target, initiator),
 * stacked interrupts, the hard reset and the SCSI bus reset, the INT/ pin.
 *
 * The SCSI bus has no other device on it yet: a selection or reselection
 * times out (after the arbitration, the select/reselect timeout and the
 * selection abort delay) with the disconnect interrupt, as the chip
 * reports it; nobody selects the chip; a target or initiator command is
 * illegal (the chip stays disconnected). No command reaches a phase that
 * moves bytes, so the DMA request is never raised and the DMA port isn't
 * modelled; parity has nothing to check. Not here either: the test
 * register's forced modes (it's stored), RESETO (the SCSI reset's
 * watchdog output: not wired on the SPARCstation 1).
 *
 * No machine here: time is the machine's (`time_hz` units a second).
 */
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t clock_hz;              /* the CLK input */
    uint32_t time_hz;               /* the machine's time units a second */
    void *ctx;
    void (*irq)(void *ctx, bool on);    /* INT/ (asserted: on) */
} ncr53c90_config_t;

/* An interrupt's three registers (the interrupt, the status's latched
 * bits, the sequence step): a second one waits behind the first
 */
typedef struct {
    uint8_t intr, status, seq;
} ncr53c90_report_t;

typedef struct {
    ncr53c90_config_t cfg;
    uint64_t now;
    bool reset_pin;                 /* the RESET input held */
    bool reset_held;                /* a Reset Chip waits in the command register for the next command */
    /* registers */
    uint16_t count;                 /* the transfer count register (written) */
    uint16_t counter;               /* the transfer counter */
    uint8_t fifo[16];
    int fifo_n;
    uint8_t cmd;                    /* the command register's bottom (the last executed or executing) */
    uint8_t cmd_top;                /* its top (waiting) */
    bool top_valid;
    bool busy;                      /* the bottom command runs (until done_at) */
    uint64_t done_at;
    uint8_t status;                 /* the latched bits: 6 gross error, 5 parity, 4 count zero, 3 transfer complete */
    uint8_t intr, seq;
    bool int_pin;
    ncr53c90_report_t stacked;
    bool stacked_valid;
    uint8_t config, ccf, timeout, period, offset, dest, test;
    /* the sequencer's modes */
    bool target, initiator;
    bool sel_enabled, sel_dma;
    /* a SCSI bus reset (RSTO, on the bus and back through RSTI) */
    uint64_t rst_until;
} ncr53c90_t;

void ncr53c90_init(ncr53c90_t *c, const ncr53c90_config_t *cfg);
/* The RESET pin: held (on) resets the chip; released, it runs */
void ncr53c90_reset_pin(ncr53c90_t *c, bool on, uint64_t now);
/* A register access (A3-A0: 0-15) */
uint8_t ncr53c90_read(ncr53c90_t *c, int reg, uint64_t now);
void ncr53c90_write(ncr53c90_t *c, int reg, uint8_t v, uint64_t now);
void ncr53c90_sync(ncr53c90_t *c, uint64_t now);
/* When something will next happen (UINT64_MAX: nothing planned) */
uint64_t ncr53c90_next_event(const ncr53c90_t *c);
