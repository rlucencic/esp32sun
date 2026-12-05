#pragma once

/*
 * The Intel 82072 floppy disk controller (the SPARCstation 1's), from
 * Intel's data sheet (Microprocessor and Peripheral Handbook vol. II, 1987,
 * pp. 3-31 to 3-65): the 8272A's commands (no SCAN) and its own (CONFIGURE,
 * DUMPREG, MOTOR ON/OFF, RELATIVE SEEK), the main status register (read)
 * and the data rate select register (write) at A0 0, the 16-byte FIFO at
 * A0 1, the drive control timers (SPECIFY's step rate, CONFIGURE's motor
 * delays counted in index pulses), the INT line.
 *
 * The drive is the machine's: present on the units it says, its track 0,
 * write protect and ready lines, a diskette or none (no diskette: no index
 * pulses, so a command that waits for them waits, as on the real one).
 * Reading and writing sectors of an image comes later (TODO.md): a disk
 * command now finds no diskette.
 *
 * No machine here: time is the machine's (`time_hz` units a second).
 */
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t time_hz;
    void *ctx;
    void (*irq)(void *ctx, bool on);                /* the INT pin */
    /* Whether a drive answers on unit 0-3 now (the machine's select wiring) */
    bool (*drive_present)(void *ctx, int unit);
} i82072_config_t;

typedef struct {
    i82072_config_t cfg;
    uint64_t now;
    /* phases */
    enum { FDC_IDLE, FDC_COMMAND, FDC_EXEC, FDC_RESULT } phase;
    uint8_t cmd[9], cmd_n, cmd_len;
    uint8_t res[10], res_n, res_len;
    bool irq;
    bool reset_held;                /* the DSR's software reset bit set */
    /* registers */
    uint8_t dsr;
    uint8_t srt_hut, hlt_nd;        /* SPECIFY */
    uint8_t moff_mon;               /* CONFIGURE: HSDA, MOFF, MON */
    uint8_t eis_fifo;               /* CONFIGURE: EIS, EFIFO, POLL, FIFOTHR */
    uint8_t pretrk;
    uint8_t sc_eot;                 /* the last format's SC or read/write's EOT (DUMPREG) */
    uint8_t pcn[4];                 /* present cylinder numbers */
    /* seeks: one at a time per unit, overlapped across units */
    struct {
        bool busy;
        int target;                 /* cylinder to reach; -1: recalibrate */
        int steps_left;             /* relative seek / recalibrate pulse budget */
        int dir;
        uint64_t next_step;
        bool done;                  /* its interrupt pending (SENSE INTERRUPT reports it) */
        uint8_t st0;
    } seek[4];
    /* the drive's head (one drive's mechanism per unit) */
    int head_cyl[4];
    /* the motor */
    bool motor;
} i82072_t;

void i82072_init(i82072_t *c, const i82072_config_t *cfg);
/* The RESET pin (power on, the machine's reset) */
void i82072_reset(i82072_t *c, uint64_t now);
uint8_t i82072_read(i82072_t *c, int a0, uint64_t now);
void i82072_write(i82072_t *c, int a0, uint8_t v, uint64_t now);
/* The TC pin (the SPARCstation 1's auxiliary register bit 2) */
void i82072_tc(i82072_t *c, uint64_t now);
void i82072_sync(i82072_t *c, uint64_t now);
uint64_t i82072_next_event(const i82072_t *c);
