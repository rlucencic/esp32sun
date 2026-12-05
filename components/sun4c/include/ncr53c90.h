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
 * The chip as an initiator (the SPARCstation 1 never acts as a target):
 * targets on the bus (esp32emu's components/scsi, one at an ID: disks, a
 * CD-ROM) answer its selections; the selection sequences with their
 * sequence steps, Transfer Information in every information phase,
 * Initiator Command Complete Steps, Message Accepted (then the target's
 * next phase or the disconnect), Transfer Pad, Set ATN (the line held to
 * the target, scsi_attention(): it stays in MESSAGE OUT for more messages
 * until the last byte drops it); bytes through the
 * FIFO or the DMA port (the machine's DMA controller takes or gives them,
 * or the transfer waits for ncr53c90_dma_ready()). Asynchronous transfers
 * at the sheet's rate (3 MB/s); a target's own time for a command (seek,
 * rotation) before its next phase. An absent ID times out as before. Not
 * here: synchronous transfers (the offset register is stored; targets
 * never ask for them), reselection (targets never disconnect), parity, the
 * test register's forced modes, RESETO (not wired on the SPARCstation 1).
 *
 * No machine here: time is the machine's (`time_hz` units a second).
 */
#include <stdbool.h>
#include <stdint.h>
#include "scsi.h"

typedef struct {
    uint32_t clock_hz;              /* the CLK input */
    uint32_t time_hz;               /* the machine's time units a second */
    void *ctx;
    void (*irq)(void *ctx, bool on);    /* INT/ (asserted: on) */
    /* The DMA port (DREQ, DACK/): bytes to memory or from memory, the
     * number the DMA controller took or gave; fewer: it can't now (the
     * transfer waits for ncr53c90_dma_ready()). NULL: none taken
     */
    int (*dma_to_memory)(void *ctx, const uint8_t *bytes, int n);
    int (*dma_from_memory)(void *ctx, uint8_t *bytes, int n);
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
    uint32_t counter;               /* the transfer counter (0-65536: a count of 0 loads 65536) */
    uint8_t fifo[16];
    int fifo_n;
    uint8_t cmd;                    /* the command register's bottom (the last executed or executing) */
    uint8_t cmd_top;                /* its top (waiting) */
    bool top_valid;
    bool busy;                      /* the bottom command runs (its next step at done_at) */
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

    /* The SCSI bus: the targets at each ID (NULL: nobody), the one connected */
    scsi_target_t *targets[8];
    int conn;                       /* -1: disconnected */
    bool atn;                       /* ATN asserted */
    bool ack;                       /* ACK held after a message in byte (till Message Accepted) */
    uint8_t lines;                  /* the bus's MSG, C/D, I/O as the target last asserted them with REQ */
    uint8_t cdb[16];                /* the command bytes the target has taken */
    int cdb_n;
    /* the running command's progress */
    int stage;
    uint8_t xphase;                 /* the phase a transfer began in */
    uint8_t sub;                    /* how far it got (a byte received, waiting for the DMA) */
    bool dma_wait;                  /* waiting for the DMA controller (ncr53c90_dma_ready()) */
    uint64_t bus_time;              /* the bytes it moved so far, on the bus */
    uint8_t end_intr, end_seq;      /* the interrupt it ends with (at done_at) */
    bool end_clear;                 /* ... and the command register cleared (ended early) */
} ncr53c90_t;

void ncr53c90_init(ncr53c90_t *c, const ncr53c90_config_t *cfg);
/* A target at a SCSI ID (NULL: nobody there) */
void ncr53c90_attach(ncr53c90_t *c, int id, scsi_target_t *t);
/* The RESET pin: held (on) resets the chip; released, it runs */
void ncr53c90_reset_pin(ncr53c90_t *c, bool on, uint64_t now);
/* A register access (A3-A0: 0-15) */
uint8_t ncr53c90_read(ncr53c90_t *c, int reg, uint64_t now);
void ncr53c90_write(ncr53c90_t *c, int reg, uint8_t v, uint64_t now);
/* The DMA controller can move bytes again: a transfer waiting goes on */
void ncr53c90_dma_ready(ncr53c90_t *c, uint64_t now);
void ncr53c90_sync(ncr53c90_t *c, uint64_t now);
/* When something will next happen (UINT64_MAX: nothing planned) */
uint64_t ncr53c90_next_event(const ncr53c90_t *c);
